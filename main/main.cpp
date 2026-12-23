// The board: settings in NVS, the USB console, Wi-Fi, the clock; then the client, SSH and the webchat.
#include "board.h"
#include <atomic>
#include <deque>
#include <sys/socket.h>
#include <arpa/inet.h>
#include "driver/temperature_sensor.h"
#include "esp_chip_info.h"
#include "esp_console.h"
#include "esp_flash.h"
#include "esp_idf_version.h"
#include "esp_ota_ops.h"
#include "esp_private/esp_clk.h"
#include "esp_event.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_mac.h"
#include "esp_netif.h"
#include "esp_netif_sntp.h"
#include "esp_pm.h"
#include "esp_random.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/idf_additions.h"
#include "freertos/task.h"
#include "esp_app_desc.h"
#include "esp_cpu_utils.h"
#include "esp_debug_helpers.h"
#include "esp_private/panic_internal.h"
#include "xtensa_context.h"
#include "nvs_flash.h"
#include "psa/crypto.h"
#if CONFIG_ETH_USE_OPENETH
#include "esp_eth.h"
#include "esp_eth_mac_openeth.h"
#endif

static const char* TAG = "isekur";
Core core;
static esp_netif_t* netif;
// asked for by a command (any task), done by the main loop: its stack is in internal RAM, so it may write flash
static std::atomic<bool> do_wifi{false}, do_web{false}, do_reboot{false}, do_ntp{false}, do_power{true}, do_bnc{true}, web_again{false}, bnc_again{false};
static std::atomic<long long> wifi_retry{0};
// the setup network: an access point of its own while there is no Wi-Fi to join
static std::atomic<bool> sta_up{false}, ap_on{false};
static std::atomic<long long> sta_down_at{1}, sta_up_at{0};
static esp_netif_t* ap_netif;

// ---- the last crash ----------------------------------------------------------------
// kept in RTC memory, which a restart leaves alone (a power cut doesn't), so it can be read without the serial cable
struct Crash { uint32_t magic, n, bt[24]; char task[16], why[160]; };
static RTC_NOINIT_ATTR Crash crash;
static const uint32_t CRASHED = 0x15ec0de1;
extern "C" void __real_esp_panic_handler(panic_info_t*);
extern "C" void IRAM_ATTR __wrap_esp_panic_handler(panic_info_t* i) {
    const char* why = g_panic_abort && g_panic_abort_details ? g_panic_abort_details : i->reason ? i->reason : i->description;
    strlcpy(crash.why, why ? why : "?", sizeof crash.why);
    strlcpy(crash.task, pcTaskGetName(xTaskGetCurrentTaskHandleForCore(i->core)), sizeof crash.task);
    crash.n = 0;
    if (auto f = (const XtExcFrame*)i->frame) {
        esp_backtrace_frame_t at = {(uint32_t)f->pc, (uint32_t)f->a1, (uint32_t)f->a0, i->frame};
        do crash.bt[crash.n++] = esp_cpu_process_stack_pc(at.pc);
        while (crash.n < 24 && at.next_pc && esp_backtrace_get_next_frame(&at));
    }
    crash.magic = CRASHED;
    __real_esp_panic_handler(i);
}
static void crash_report() {
    esp_reset_reason_t r = esp_reset_reason();
    if (r == ESP_RST_POWERON || r == ESP_RST_SW) { crash.magic = 0; return; }  // switched on, or a restart asked for
    const char* how = r == ESP_RST_PANIC ? "a crash" : r == ESP_RST_INT_WDT || r == ESP_RST_TASK_WDT || r == ESP_RST_WDT ? "a watchdog" : r == ESP_RST_BROWNOUT ? "the power dipped" : nullptr;
    if (!how) return;
    std::string s = std::string("The board restarted by itself: ") + how;
    if (crash.magic == CRASHED) {
        s += std::string(". Task ") + crash.task + ": " + crash.why + ". Backtrace (" + std::string(esp_app_get_elf_sha256_str()).substr(0, 8) + "):";
        for (uint32_t i = 0; i < crash.n && i < 24; i++) { char x[12]; snprintf(x, sizeof x, " %08lx", (unsigned long)crash.bt[i]); s += x; }
    }
    ESP_LOGE(TAG, "%s", s.c_str());
    core.print(core.home, LK::ERROR, s);
}

// ---- NVS -------------------------------------------------------------------------
std::string kept(const char* key) {
    nvs_handle_t h;
    size_t n = 0;
    std::string v;
    if (nvs_open(TAG, NVS_READONLY, &h) != ESP_OK) return v;
    if (nvs_get_blob(h, key, nullptr, &n) == ESP_OK && n) {
        v.resize(n);
        if (nvs_get_blob(h, key, &v[0], &n) != ESP_OK) v.clear();
    }
    nvs_close(h);
    return v;
}
bool keep(const char* key, const std::string& v) {
    nvs_handle_t h;
    esp_err_t e = nvs_open(TAG, NVS_READWRITE, &h);
    if (e == ESP_OK) {
        e = nvs_set_blob(h, key, v.data(), v.size());
        if (e == ESP_OK) e = nvs_commit(h);
        nvs_close(h);
    }
    if (e != ESP_OK) ESP_LOGE(TAG, "%s not saved: %s", key, esp_err_to_name(e));
    return e == ESP_OK;
}

// ---- tasks -----------------------------------------------------------------------
// no core of its own: FreeRTOS runs each task on whichever core is free; the Wi-Fi driver alone is pinned (core 0, above all of these)
bool spawn(void (*f)(void*), const char* name, size_t stack, void* arg, int prio) {
    if (xTaskCreateWithCaps(f, name, stack, arg, prio, nullptr, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT) == pdPASS) return true;
    ESP_LOGE(TAG, "no memory for the task %s", name);
    return false;
}
void finish() { vTaskDeleteWithCaps(nullptr); }

// ---- the login ---------------------------------------------------------------------
std::string random_bytes(size_t n) {
    std::string s(n, '\0');
    esp_fill_random(&s[0], n);
    return s;
}
static const int ROUNDS = 10000;  // ponytail: ~a second here; a PC would take 200000. The lockout below is what stops guessing over the network

static std::string hex(const std::string& s) {
    std::string o;
    char b[3];
    for (unsigned char c : s) snprintf(b, sizeof b, "%02x", c), o += b;
    return o;
}
std::string hash_password(const std::string& pw) {
    std::string salt = hex(random_bytes(16));
    return "pbkdf2$sha256$" + std::to_string(ROUNDS) + "$" + salt + "$" + hex(pbkdf2_sha256(pw, salt, ROUNDS));
}

bool login_ok(const std::string& user, const std::string& pass, const std::string& ip, int* wait, bool bnc) {
    static std::mutex one;  // a guess at a time, whoever asks
    static std::map<std::string, std::pair<int, long long>> fails;  // lock_key(ip) -> (how many, locked until)
    std::lock_guard<std::mutex> g(one);
    const std::string key = lock_key(ip);
    long long now = core.now_ms();
    if (auto it = fails.find(key); it != fails.end() && it->second.second > now) {
        if (wait) *wait = (int)((it->second.second - now) / 1000) + 1;
        return false;
    }
    std::string u, h;
    {
        std::lock_guard<std::recursive_mutex> l(core.mu);
        u = core.cfg["login"]["user"], h = core.cfg["login"]["hash"];
        if (bnc && !core.cfg["bnc"]["password_hash"].empty()) h = core.cfg["bnc"]["password_hash"];  // /bnc password
    }
    auto p = split(h, '$');
    if (p.size() != 5 || p[4].size() != 64 || pass.size() > 256) return false;
    std::string got = hex(pbkdf2_sha256(pass, p[3], atoi(p[2].c_str())));
    unsigned char diff = (user != u) | (got.size() != 64);
    for (size_t i = 0; i < got.size() && i < 64; i++) diff |= got[i] ^ p[4][i];
    if (!diff) { fails.erase(key); return true; }
    if (fails.size() > 100) fails.clear();
    auto& f = fails[key];
    if (++f.first >= 5) f.second = now + std::min(3600, 60 << std::min(f.first - 5, 6)) * 1000LL;  // as iSekur: 5 tries, then 1, 2, 4... minutes
    return false;
}
std::string peer_ip(int fd) {
    sockaddr_storage a;
    socklen_t n = sizeof a;
    char b[64] = "?";
    if (!getpeername(fd, (sockaddr*)&a, &n)) {
        if (a.ss_family == AF_INET) inet_ntop(AF_INET, &((sockaddr_in*)&a)->sin_addr, b, sizeof b);
        else inet_ntop(AF_INET6, &((sockaddr_in6*)&a)->sin6_addr, b, sizeof b);
    }
    return strncasecmp(b, "::ffff:", 7) == 0 && strchr(b, '.') ? b + 7 : b;  // IPv4 through the IPv6 socket: as IPv4
}

// ---- the network ---------------------------------------------------------------------
static std::string address() {
    esp_netif_ip_info_t i = {};
    char b[16];
    if (!netif || esp_netif_get_ip_info(netif, &i) != ESP_OK || !i.ip.addr) return "";
    return esp_ip4addr_ntoa(&i.ip, b, sizeof b);
}
static void on_net(void*, esp_event_base_t base, int32_t id, void*) {
    if (base == WIFI_EVENT && id == WIFI_EVENT_STA_DISCONNECTED) {
        if (sta_up.exchange(false) || !sta_down_at) sta_down_at = core.now_ms();
        wifi_retry = core.now_ms() + (ap_on ? 15000 : 3000);  // each try moves the radio off the setup network's channel for a moment
    }
    if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) sta_up = true, sta_down_at = 0, sta_up_at = core.now_ms(), do_web = true;  // a new address: the certificate names it
    if (base == WIFI_EVENT && id == WIFI_EVENT_STA_CONNECTED && netif) esp_netif_create_ip6_linklocal(netif);  // IPv6: link-local, then SLAAC gives the rest
    if (base == IP_EVENT && (id == IP_EVENT_STA_GOT_IP || id == IP_EVENT_ETH_GOT_IP)) {
        do_ntp = true;  // asked before there was an address, the next try is 15 s and more away
        ESP_LOGI(TAG, "address %s: ssh <user>@%s or https://%s", address().c_str(), address().c_str(), address().c_str());
    }
}
static void wifi_join() {  // with the settings as they are now
    std::string n, p;
    {
        std::lock_guard<std::recursive_mutex> l(core.mu);
        n = core.cfg["wifi"]["ssid"], p = core.cfg["wifi"]["password"];
    }
    if (n.empty()) { ESP_LOGW(TAG, "no Wi-Fi yet. Type: wifi \"network\" \"password\", or join the setup network"); return; }
    wifi_config_t c = {};
    memcpy(c.sta.ssid, n.data(), std::min(n.size(), sizeof c.sta.ssid));
    memcpy(c.sta.password, p.data(), std::min(p.size(), sizeof c.sta.password));
    esp_wifi_disconnect();
    esp_wifi_set_config(WIFI_IF_STA, &c);
    wifi_retry = core.now_ms();
}
std::vector<WifiNet> wifi_scan_now() {
    std::vector<WifiNet> v;
#if !CONFIG_ETH_USE_OPENETH
    static std::mutex one;
    std::lock_guard<std::mutex> g(one);
    bool saved;
    {
        std::lock_guard<std::recursive_mutex> l(core.mu);
        saved = !core.cfg["wifi"]["ssid"].empty();
    }
    if (!sta_up) esp_wifi_disconnect();  // a scan can't run while the station is still trying to join
    if (esp_wifi_scan_start(nullptr, true) == ESP_OK) {
        uint16_t n = 24;
        std::vector<wifi_ap_record_t> r(n);
        if (esp_wifi_scan_get_ap_records(&n, r.data()) == ESP_OK)
            for (int i = 0; i < n; i++) v.push_back({std::string((char*)r[i].ssid, strnlen((char*)r[i].ssid, sizeof r[i].ssid)), r[i].rssi, r[i].authmode == WIFI_AUTH_OPEN});
    }
    if (!sta_up && saved) wifi_retry = core.now_ms() + 500;
#endif
    return v;
}
bool via_setup_net(int fd) {
#if CONFIG_ETH_USE_OPENETH
    (void)fd;
    return true;  // QEMU has no access point: its network stands in
#else
    sockaddr_storage a;
    socklen_t n = sizeof a;
    esp_netif_ip_info_t i = {};
    if (!ap_on || !ap_netif || getsockname(fd, (sockaddr*)&a, &n) || esp_netif_get_ip_info(ap_netif, &i) != ESP_OK) return false;
    uint32_t local = 0;
    if (a.ss_family == AF_INET) local = ((sockaddr_in*)&a)->sin_addr.s_addr;
    else if (IN6_IS_ADDR_V4MAPPED(&((sockaddr_in6*)&a)->sin6_addr)) memcpy(&local, &((sockaddr_in6*)&a)->sin6_addr.s6_addr[12], 4);
    return local && local == i.ip.addr;  // the address it was asked on, not the asker's: a home network may use 192.168.4.x too
#endif
}
std::string net_state() {
    std::string ssid;
    {
        std::lock_guard<std::recursive_mutex> l(core.mu);
        ssid = core.cfg["wifi"]["ssid"];
    }
    std::string ip = address();
#if !CONFIG_ETH_USE_OPENETH
    if (!sta_up) ip.clear();
#endif
    return "{\"ip\":" + json_str(ip) + ",\"ssid\":" + json_str(ssid) + "}";
}
static void ap_set(bool on) {
    ap_on = on;
    std::string msg;
    if (!on) {
        esp_wifi_set_mode(WIFI_MODE_STA);
        msg = "The setup network is closed: the board is on " + address();
    } else {
        if (!ap_netif) ap_netif = esp_netif_create_default_wifi_ap();
        std::string pw, port;
        {
            std::lock_guard<std::recursive_mutex> l(core.mu);
            pw = core.opt("wifi", "ap_password"), port = core.opt("web", "port");
        }
        uint8_t m[6] = {};
        esp_wifi_get_mac(WIFI_IF_AP, m);
        wifi_config_t c = {};
        int n = snprintf((char*)c.ap.ssid, sizeof c.ap.ssid, "iSekur-%02X%02X", m[4], m[5]);
        c.ap.ssid_len = n, c.ap.channel = 1, c.ap.max_connection = 4;
        c.ap.authmode = pw.empty() ? WIFI_AUTH_OPEN : WIFI_AUTH_WPA2_PSK;
        memcpy(c.ap.password, pw.data(), std::min(pw.size(), sizeof c.ap.password - 1));
        esp_wifi_set_mode(WIFI_MODE_APSTA);
        esp_wifi_set_config(WIFI_IF_AP, &c);
        msg = "Setup network " + std::string((char*)c.ap.ssid) + (pw.empty() ? " (open)" : "") + " is up: join it and open https://192.168.4.1" + (port == "443" ? "" : ":" + port) + " (or ssh there)";
    }
    ESP_LOGI(TAG, "%s", msg.c_str());
    std::lock_guard<std::recursive_mutex> l(core.mu);
    core.print(core.home, LK::INFO, msg);
}
// general.power_save: off, a server's line is read at once; on, the Wi-Fi wakes for each beacon (about 0.1 s) and the
// CPU runs at 80 MHz until there is work. ponytail: no light sleep, the USB console and the radio's timing would suffer
static void power_set() {
    bool on;
    {
        std::lock_guard<std::recursive_mutex> l(core.mu);
        on = core.on("general", "power_save");
    }
#if !CONFIG_ETH_USE_OPENETH
    esp_wifi_set_ps(on ? WIFI_PS_MIN_MODEM : WIFI_PS_NONE);
#endif
#if CONFIG_PM_ENABLE
    esp_pm_config_t c = {.max_freq_mhz = CONFIG_ESP_DEFAULT_CPU_FREQ_MHZ, .min_freq_mhz = on ? 80 : CONFIG_ESP_DEFAULT_CPU_FREQ_MHZ, .light_sleep_enable = false};
    if (esp_err_t e = esp_pm_configure(&c); e != ESP_OK) ESP_LOGW(TAG, "power: %s", esp_err_to_name(e));
#endif
    ESP_LOGI(TAG, "power saving %s", on ? "on" : "off");
}
static void net_up() {
    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());
    ESP_ERROR_CHECK(esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID, on_net, nullptr));
    ESP_ERROR_CHECK(esp_event_handler_register(IP_EVENT, ESP_EVENT_ANY_ID, on_net, nullptr));
#if CONFIG_ETH_USE_OPENETH  // QEMU's network card (sdkconfig.qemu)
    esp_netif_config_t nc = ESP_NETIF_DEFAULT_ETH();
    netif = esp_netif_new(&nc);
    eth_mac_config_t mc = ETH_MAC_DEFAULT_CONFIG();
    eth_phy_config_t pc = ETH_PHY_DEFAULT_CONFIG();
    pc.autonego_timeout_ms = 100;
    esp_eth_config_t ec = ETH_DEFAULT_CONFIG(esp_eth_mac_new_openeth(&mc), esp_eth_phy_new_generic(&pc));
    esp_eth_handle_t eth;
    ESP_ERROR_CHECK(esp_eth_driver_install(&ec, &eth));
    ESP_ERROR_CHECK(esp_netif_attach(netif, esp_eth_new_netif_glue(eth)));
    ESP_ERROR_CHECK(esp_eth_start(eth));
#else
    netif = esp_netif_create_default_wifi_sta();
#endif
    uint8_t m[6] = {};
    static char host[16];
    esp_read_mac(m, ESP_MAC_WIFI_SOFTAP);
    snprintf(host, sizeof host, "isekur-%02x%02x", m[4], m[5]);  // the setup network's name: two boards don't clash
    esp_netif_set_hostname(netif, host);
    web_host = host;
#if !CONFIG_ETH_USE_OPENETH
    wifi_init_config_t ic = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&ic));
    ESP_ERROR_CHECK(esp_wifi_set_storage(WIFI_STORAGE_RAM));  // our settings are the only copy
    ESP_ERROR_CHECK(esp_wifi_set_mode(WIFI_MODE_STA));
    ESP_ERROR_CHECK(esp_wifi_start());
    do_wifi = true;
#endif
}

// ---- the time ---------------------------------------------------------------------------
static std::string ntp_host;           // SNTP keeps the pointer
static std::atomic<long long> ntp_at{0};
static void ntp_start() {              // again with the server as it is set now
    esp_netif_sntp_deinit();
    {
        std::lock_guard<std::recursive_mutex> l(core.mu);
        ntp_host = core.opt("general", "ntp_server");
    }
    esp_sntp_config_t s = ESP_NETIF_SNTP_DEFAULT_CONFIG(ntp_host.c_str());
    s.sync_cb = [](timeval*) { ntp_at = core.now_ms(); };
    esp_netif_sntp_init(&s);
}
static std::string clock_status() {
    time_t t = time(nullptr);
    long long at = ntp_at;
    if (!at) return "Time: not set yet, nothing from " + ntp_host + " (general.ntp_server). TLS to IRC and twilight wait for it";
    return "Time: " + fmt_time(t, "%a %d %b %Y %H:%M %Z") + ", from " + ntp_host + " " + std::to_string((core.now_ms() - at) / 60000) + " min ago";
}

static std::string status() {
    std::string a = address(), o = "Address: " + (a.empty() ? "none, not on the network" : a);
    wifi_ap_record_t ap;
    if (esp_wifi_sta_get_ap_info(&ap) == ESP_OK) o += " on " + std::string((char*)ap.ssid) + ", " + std::to_string(ap.rssi) + " dBm";
    long up = (long)(core.now_ms() / 60000);
    o += "\nUp " + std::to_string(up / 1440) + "d " + std::to_string(up / 60 % 24) + "h " + std::to_string(up % 60) + "m";
    o += "\nFree memory: " + std::to_string(heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024) + " KB internal (lowest " + std::to_string(heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL) / 1024) + "), " +
         std::to_string(heap_caps_get_free_size(MALLOC_CAP_SPIRAM) / 1024) + " KB PSRAM";
    esp_ip6_addr_t v6[CONFIG_LWIP_IPV6_NUM_ADDRESSES];
    int n6 = netif ? esp_netif_get_all_ip6(netif, v6) : 0;
    for (int i = 0; i < n6; i++) {
        char b6[48];
        if (esp_netif_ip6_get_addr_type(&v6[i]) == ESP_IP6_ADDR_IS_GLOBAL || esp_netif_ip6_get_addr_type(&v6[i]) == ESP_IP6_ADDR_IS_UNIQUE_LOCAL)
            o += "\nIPv6: " + std::string(ip6addr_ntoa_r((const ip6_addr_t*)&v6[i], b6, sizeof b6));
    }
    if (std::string sd = core.sd_status(); !sd.empty()) o += "\n" + sd;
    return o + "\n" + clock_status() + "\nSSH host key: " + ssh_fingerprint;
}

// ---- /sysinfo: one part of the board's line, "" when there's nothing to say ----------------------
static std::string size(double n) {  // 1536 -> "1.5 KB"
    const char* u[] = {"B", "KB", "MB", "GB"};
    int i = 0;
    while (n >= 1024 && i < 3) n /= 1024, i++;
    char b[24];
    snprintf(b, sizeof b, i < 2 ? "%.0f %s" : "%.1f %s", n, u[i]);
    return b;
}
static std::string used(const char* what, size_t total, size_t free) {
    char b[80];
    snprintf(b, sizeof b, "%s %s / %s (%d%%)", what, size(total - free).c_str(), size(total).c_str(), total ? (int)((total - free) * 100 / total) : 0);
    return b;
}
static std::string sys_part(const std::string& p) {
    char b[160];
    if (p == "host") {
        const char* h = nullptr;
        if (netif) esp_netif_get_hostname(netif, &h);
        std::string a = address();
        return "Host: " + std::string(h && *h ? h : "isekur") + (a.empty() ? "" : " (" + a + ")");
    }
    if (p == "os") return "OS: iSekur " ISEKUR_VERSION " on ESP-IDF " + std::string(esp_get_idf_version()) + " (FreeRTOS)";
    if (p == "cpu") {
        esp_chip_info_t c;
        esp_chip_info(&c);
        int now = esp_clk_cpu_freq() / 1000000;
        snprintf(b, sizeof b, "CPU: %d x Xtensa LX7 @ %d MHz%s (ESP32-S3 rev %d.%d)", c.cores, CONFIG_ESP_DEFAULT_CPU_FREQ_MHZ,
                 now != CONFIG_ESP_DEFAULT_CPU_FREQ_MHZ ? (", now " + std::to_string(now)).c_str() : "", c.revision / 100, c.revision % 100);
        return b;
    }
    if (p == "load") {  // busy share of each core since the last /sysinfo (the first time: since boot)
        static uint64_t at, idle[2];
        uint64_t t = esp_timer_get_time(), span = t - at;
        std::string o = "Load:";
        for (int i = 0; i < 2; i++) {
            uint64_t id = ulTaskGetIdleRunTimeCounterForCore(i);
            int busy = span ? 100 - (int)std::min<uint64_t>(100, (id - idle[i]) * 100 / span) : 0;
            o += (i ? ", core 1 " : " core 0 ") + std::to_string(busy) + "%", idle[i] = id;
        }
        at = t;
        return o;
    }
    if (p == "uptime") {
        long s = (long)(esp_timer_get_time() / 1000000), d = s / 86400, h = s / 3600 % 24, m = s / 60 % 60;
        if (d) snprintf(b, sizeof b, "Uptime: %ldd %ldh %ldm", d, h, m);
        else if (h) snprintf(b, sizeof b, "Uptime: %ldh %ldm", h, m);
        else if (m) snprintf(b, sizeof b, "Uptime: %ldm", m);
        else snprintf(b, sizeof b, "Uptime: %lds", s);
        return b;
    }
    if (p == "memory")
        return used("Memory:", heap_caps_get_total_size(MALLOC_CAP_INTERNAL), heap_caps_get_free_size(MALLOC_CAP_INTERNAL)) + ", " +
               used("PSRAM", heap_caps_get_total_size(MALLOC_CAP_SPIRAM), heap_caps_get_free_size(MALLOC_CAP_SPIRAM));
    if (p == "flash") {
        uint32_t f = 0;
        esp_flash_get_size(nullptr, &f);
        const esp_partition_t* run = esp_ota_get_running_partition();
        return "Flash: " + size(f) + (run ? ", app slot " + std::string(run->label) + " " + size(run->size) : "");
    }
    if (p == "sd") { std::string s = core.sd_status ? core.sd_status() : ""; return s.empty() ? "SD card: none" : s; }
    if (p == "wifi") {
#if CONFIG_ETH_USE_OPENETH
        return "Network: Ethernet (emulator)";
#else
        wifi_ap_record_t ap;
        if (esp_wifi_sta_get_ap_info(&ap) != ESP_OK) return "Wi-Fi: not connected";
        snprintf(b, sizeof b, "Wi-Fi: %s, %d dBm, channel %d", (char*)ap.ssid, ap.rssi, ap.primary);
        return b;
#endif
    }
    if (p == "temp") {  // the chip's own sensor: a few degrees over the room once it has run a while
#if CONFIG_ETH_USE_OPENETH
        return "";  // QEMU has no sensor: reading it hangs
#endif
        static temperature_sensor_handle_t t = nullptr;
        temperature_sensor_config_t c = TEMPERATURE_SENSOR_CONFIG_DEFAULT(-10, 80);
        float v = 0;
        if (!t && temperature_sensor_install(&c, &t) != ESP_OK) return "";
        bool ok = temperature_sensor_enable(t) == ESP_OK && temperature_sensor_get_celsius(t, &v) == ESP_OK;
        temperature_sensor_disable(t);
        if (!ok) return "";
        snprintf(b, sizeof b, "Temp: %.0f °C", v);
        return b;
    }
    return "";
}

// /statusbar's items, short; the console asks at every redraw, so each is worked out at most every 5 s (temp 30 s)
// as iSekur's: 512M, 3.2G, 16G
static std::string human_bytes(unsigned long long n) {
    const char* u = "BKMGTP";
    double v = (double)n;
    while (v >= 1024 && u[1]) v /= 1024, u++;
    char b[32];
    snprintf(b, sizeof b, v < 10 && *u != 'B' ? "%.1f%c" : "%.0f%c", v, *u);
    std::string s = b;
    if (s.size() > 3 && s.compare(s.size() - 3, 2, ".0") == 0) s.erase(s.size() - 3, 2);
    return s;
}
static std::string bar_part(const std::string& p) {
    static std::map<std::string, std::pair<int64_t, std::string>> last;
    int64_t t = esp_timer_get_time();
    auto& [at, v] = last[p];
    if (at && t - at < (p == "temp" ? 30000000 : 5000000)) return v;
    char b[48] = "";
    if (p == "up") {
        snprintf(b, sizeof b, "u:%s", fmt_dur((long)(t / 1000000)).c_str());
    } else if (p == "cpu") {  // both cores, since the last time (the first: since boot)
        static uint64_t was, idle;
        uint64_t id = ulTaskGetIdleRunTimeCounterForCore(0) + ulTaskGetIdleRunTimeCounterForCore(1), span = 2 * (t - was);
        if (span) { int pct = 100 - (int)std::min<uint64_t>(100, (id - idle) * 100 / span); snprintf(b, sizeof b, "cpu:%d%%\t%d", pct, pct); }  // \t: the percent, for cpu_levels
        was = t, idle = id;
    } else if (p == "mem") {
        size_t fr = heap_caps_get_free_size(MALLOC_CAP_INTERNAL) + heap_caps_get_free_size(MALLOC_CAP_SPIRAM), all = heap_caps_get_total_size(MALLOC_CAP_INTERNAL) + heap_caps_get_total_size(MALLOC_CAP_SPIRAM);
        snprintf(b, sizeof b, "free:%s/%s\t%d", human_bytes(fr).c_str(), human_bytes(all).c_str(), all ? (int)((all - fr) * 100 / all) : 0);  // \t: RAM in use, for mem_levels
    } else if (p == "temp") {
        std::string s = sys_part("temp");  // "Temp: 41 °C"
        if (s.size() > 6) snprintf(b, sizeof b, "%s", ("temp:" + s.substr(6)).c_str());
    }
    at = t, v = b;
    return v;
}

// ---- the USB console: the same commands as everywhere else -----------------------------------
// what the home tab gets, printed here: also what comes later, like /wifi scan's networks
static long long serial_shown;
static void serial_print() {
    std::lock_guard<std::recursive_mutex> g(core.mu);
    Buffer* h = core.home;
    long long first = h->added - (long long)h->lines.size();
    for (long long n = std::max(serial_shown, first); n < h->added; n++) {
        std::string t;
        mirc_walk(h->lines[n - first].text, {}, [&](uint32_t c, const Style&) { if (c < 0x7f || c > 0x9f) utf8_put(t, c); });
        printf("%s\n", t.c_str());
    }
    serial_shown = h->added;
}
static int on_command(int argc, char** argv) {
    std::string l = "/" + std::string(argv[0] + (argv[0][0] == '/'));  // "/sysinfo" works here as in the other consoles
    for (int i = 1; i < argc; i++) l += strchr(argv[i], ' ') || !*argv[i] ? " \"" + std::string(argv[i]) + "\"" : " " + std::string(argv[i]);
    {
        std::lock_guard<std::recursive_mutex> g(core.mu);
        serial_print();
        core.exec(core.home, l);
    }
    serial_print();
    return 0;
}
static void console() {
    esp_console_repl_t* r = nullptr;
    esp_console_repl_config_t c = ESP_CONSOLE_REPL_CONFIG_DEFAULT();
    c.prompt = "isekur>", c.max_cmdline_length = 512, c.task_stack_size = 16384;
    ESP_ERROR_CHECK(esp_console_new_repl_stdio(&c, &r));
    for (auto& k : COMMANDS) {
        if (std::string(k.name) == "help" || std::string(k.name) == "detach") continue;  // the console has its own help
        esp_console_cmd_t e = {};
        e.command = k.name, e.help = k.summary, e.hint = *k.usage ? k.usage : nullptr, e.func = on_command;
        ESP_ERROR_CHECK(esp_console_cmd_register(&e));
        static std::deque<std::string> slashed;  // a deque: esp_console keeps the pointers, which push_back must not move
        slashed.push_back("/" + std::string(k.name));
        e.command = slashed.back().c_str(), e.help = nullptr, e.hint = nullptr;  // no help: listed once, without the slash
        ESP_ERROR_CHECK(esp_console_cmd_register(&e));
    }
    {
        std::lock_guard<std::recursive_mutex> g(core.mu);
        serial_shown = core.home->added;
    }
    spawn([](void*) { for (;;) vTaskDelay(pdMS_TO_TICKS(300)), serial_print(); }, "serial", 6144, nullptr, 1);
    ESP_ERROR_CHECK(esp_console_start_repl(r));
}

extern "C" void app_main() {
    esp_err_t e = nvs_flash_init();
    if (e == ESP_ERR_NVS_NO_FREE_PAGES || e == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        e = nvs_flash_init();
    }
    ESP_ERROR_CHECK(e);
    ESP_ERROR_CHECK(psa_crypto_init() == PSA_SUCCESS ? ESP_OK : ESP_FAIL);
    extern const char themes_start[] asm("_binary_themes_txt_start"), themes_end[] asm("_binary_themes_txt_end");
    themes_blob = std::string_view(themes_start, themes_end - themes_start);

    core.now_ms = [] { return (long long)(esp_timer_get_time() / 1000); };
    core.hash_pw = hash_password;
    core.check_pw = [](const std::string& pass, const std::string& h) {  // /lock: the same hash as the login's
        auto p = split(h, '$');
        if (p.size() != 5 || p[4].size() != 64 || pass.empty() || pass.size() > 256) return false;
        std::string got = hex(pbkdf2_sha256(pass, p[3], atoi(p[2].c_str())));
        unsigned char diff = got.size() != 64;
        for (size_t i = 0; i < got.size() && i < 64; i++) diff |= got[i] ^ p[4][i];
        return !diff;
    };
    core.cfg_load = [] { return kept("conf"); };
    core.board_status = status;
    core.sys_part = sys_part;
    core.bar_part = bar_part;
    core.start_net = net_start;
    core.wifi_apply = [] { do_wifi = true; };
    core.web_apply = [] { do_web = true; };
    core.login_changed = [] { web_logout(), do_web = do_bnc = true; };
    core.reboot = [] { do_reboot = true; };
    ota_start();
    core.board_files = [] { return std::vector<std::pair<std::string, std::string>>{{"bnc.crt", board_crt}, {"bnc.key", board_key}}; };
    core.board_restore = [](const std::vector<std::pair<std::string, std::string>>& f) {  // under mu
        std::string c, k;
        for (auto& [p, d] : f) {
            if (p == "bnc.crt") c = d;
            if (p == "bnc.key") k = d;
        }
        if (!c.empty() && !k.empty() && board_cert_check(c, k)) new_crt = c, new_key = k;
    };
    core.ntp_apply = [] { do_ntp = true; };
    core.power_apply = [] { do_power = true; };
    core.bnc_apply = [] { do_bnc = true; };
    core.serve_state = [](const std::string& w) { return w == "web" ? web_state() : bnc_state(); };
    core.serve_restart = [](const std::string& w) { if (w == "web") web_again = do_web = true; else bnc_again = do_bnc = true; };
    core.get_file = [](const std::string& url, size_t cap, std::function<void(bool, const std::string&)> done) {  // /theme: in a task of its own
        struct Job { std::string url; size_t cap; std::function<void(bool, const std::string&)> done; };
        auto* j = new Job{url, cap, std::move(done)};
        if (!spawn([](void* a) {
                Job* j = (Job*)a;
                std::string body;
                bool ok = fetch_file(j->url, j->cap, body);
                {
                    std::lock_guard<std::recursive_mutex> l(core.mu);
                    j->done(ok, body);
                }
                delete j;
                finish();
            }, "get", 8192, j)) {
            j->done(false, "");
            delete j;
        }
    };
    core.http_post = [](const std::string& url, const std::string& text, std::function<void(int, const std::string&)> done) {  // pasteguard: in a task of its own
        struct Job { std::string url, text; std::function<void(int, const std::string&)> done; };
        auto* j = new Job{url, text, std::move(done)};
        if (!spawn([](void* a) {
                Job* j = (Job*)a;
                std::string body;
                int status = fetch_post(j->url, j->text, body);
                {
                    std::lock_guard<std::recursive_mutex> l(core.mu);
                    j->done(status, body);
                }
                delete j;
                finish();
            }, "post", 8192, j)) {
            j->done(0, "");
            delete j;
        }
    };
    core.clock_status = clock_status;
#if !CONFIG_ETH_USE_OPENETH
    core.wifi_scan = [](std::function<void(const std::vector<WifiNet>&)> done) {
        using F = std::function<void(const std::vector<WifiNet>&)>;
        auto* d = new F(std::move(done));
        if (!spawn([](void* a) {
                F* d = (F*)a;
                auto v = wifi_scan_now();
                {
                    std::lock_guard<std::recursive_mutex> l(core.mu);
                    (*d)(v);
                }
                delete d;
                finish();
            }, "scan", 6144, d)) (*d)({}), delete d;
    };
#endif
    core.work = [](std::function<std::string()> job, std::function<void(const std::string&)> done) {  // password hashes, SCRAM, /e2e's keys: seconds, so never under mu
        struct Job { std::function<std::string()> job; std::function<void(const std::string&)> done; };
        auto* j = new Job{std::move(job), std::move(done)};
        if (spawn([](void* a) {
                Job* j = (Job*)a;
#if CONFIG_PM_ENABLE
                static esp_pm_lock_handle_t fast = [] { esp_pm_lock_handle_t h = nullptr; esp_pm_lock_create(ESP_PM_CPU_FREQ_MAX, 0, "kdf", &h); return h; }();
                if (fast) esp_pm_lock_acquire(fast);  // power_save or not: at full speed
#endif
                std::string r = j->job();
#if CONFIG_PM_ENABLE
                if (fast) esp_pm_lock_release(fast);
#endif
                {
                    std::lock_guard<std::recursive_mutex> l(core.mu);
                    j->done(r);
                }
                delete j;
                finish();
            }, "kdf", 12288, j, 2)) return true;  // below SSH, the webchat and IRC (5): typing never waits on it
        delete j;
        return false;
    };
    core.kdf = [](const std::string& pass, const std::string& salt, std::function<void(const std::string&)> done) {  // /e2e: scrypt takes seconds and 4 MB
        if (!core.work([pass, salt] { return e2e_key(pass, salt); }, done)) done("");
    };
    fetch_start();
    net_up();  // before the client: its tasks look at the network
    board_cert_load();  // the networks may want it (server.tls_cert)
    {
        std::lock_guard<std::recursive_mutex> l(core.mu);
        user_themes = kept("themes");  // before init(): the theme set may be one of them
        core.init(ini_parse(kept("conf"), false));
        setenv("TZ", tz_rule(core.opt("general", "timezone")).c_str(), 1), tzset();
        crash_report();
    }
    console();
    sd_start();
    do_web = do_ntp = true;
    bool ssh = false;
    for (;;) {
        std::string conf, themes;
        bool login, web, no_wifi, setup_ap, themes_save = false;
        {
            std::lock_guard<std::recursive_mutex> l(core.mu);
            core.tick();
            if (core.save) conf = ini_write(core.cfg), core.save = false;
            if (core.themes_save) themes = user_themes, themes_save = true, core.themes_save = false;
            login = !core.cfg["login"]["hash"].empty(), web = core.on("web", "enabled");
            no_wifi = core.cfg["wifi"]["ssid"].empty(), setup_ap = core.on("wifi", "setup_ap");
        }
        const char* lost = !conf.empty() && !keep("conf", conf) ? "The settings weren't saved" : nullptr;
        // a blob is written beside its old self: no room for both, and the old themes go first (the catalog has them, were the power to go now)
        if (themes_save && !keep("themes", themes) && !(keep("themes", "") && keep("themes", themes))) lost = "The catalog's themes weren't saved";
        if (lost) {
            std::lock_guard<std::recursive_mutex> l(core.mu);
            core.print(core.home, LK::ERROR, std::string(lost) + ": the board's flash has no room for them, and a restart loses the change. /theme remove one, then /save");
        }
        if (do_wifi.exchange(false)) wifi_join();
        if (long long at = wifi_retry; at && core.now_ms() >= at) wifi_retry = 0, esp_wifi_connect();
#if !CONFIG_ETH_USE_OPENETH
        // the setup network: while no Wi-Fi is saved, or (setup_ap) it has been gone 2 minutes; it closes 2 minutes after
        // the board is on the Wi-Fi, so the setup page can still show where it went
        if (long long now = core.now_ms(), down = sta_down_at; !ap_on && !sta_up && (no_wifi || (setup_ap && down && now - down > 120000))) ap_set(true), do_web = do_power = true;
        else if (ap_on && sta_up && now - sta_up_at > 120000) ap_set(false), do_web = do_power = true;
        bool setup = !login && ap_on;
#else
        bool setup = !login;  // QEMU: its network stands in for the setup one
        (void)no_wifi, (void)setup_ap;
#endif
        if (do_web.exchange(false)) {  // without a login only the setup page listens, and only on the setup network
            if (!login) ESP_LOGW(TAG, "no login yet: SSH and the webchat wait for one. Type: login <user> <password>, or use the setup network");
            else if (!ssh) ssh = true, ssh_start();
            if (web_again.exchange(false)) web_start(false);  // /web restart
            web_ip = address();
            { std::lock_guard<std::recursive_mutex> l(core.mu); core.board_ip = web_ip, core.board_host = web_host; }
            web_start((login && web) || setup);
        }
        if (do_ntp.exchange(false)) ntp_start();
        if (do_power.exchange(false)) power_set();
        if (do_bnc.exchange(false)) {  // the bouncer: on, and only once there is a login
            int port;
            {
                std::lock_guard<std::recursive_mutex> l(core.mu);
                port = core.on("bnc", "enabled") && login ? atoi(core.opt("bnc", "port").c_str()) : 0;
            }
            bnc_listen(port, bnc_again.exchange(false));
        }
        ota_main();
        if (do_reboot) {  // what came in since the save above (a /restore) is written first
            std::string last;
            {
                std::lock_guard<std::recursive_mutex> l(core.mu);
                for (auto& x : core.bufs) core.log_close(x.get());
                core.log_flush();
                if (core.save) last = ini_write(core.cfg), core.save = false;
            }
            if (!last.empty()) keep("conf", last);
            board_cert_keep();
            vTaskDelay(pdMS_TO_TICKS(500)), esp_restart();
        }
        vTaskDelay(pdMS_TO_TICKS(100));
    }
}
