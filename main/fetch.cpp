// Pages for the previews: https only, never an address of the LAN, one at a time.
#include "board.h"
#include "esp_crt_bundle.h"
#include "esp_http_client.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include <lwip/netdb.h>

static std::deque<Fetch> jobs;  // under core.mu
static const size_t CAP = 256 << 10;

struct Head { std::string type, to; };
static esp_err_t on_event(esp_http_client_event_t* e) {
    if (e->event_id != HTTP_EVENT_ON_HEADER) return ESP_OK;
    Head* h = (Head*)e->user_data;
    if (!strcasecmp(e->header_key, "Location")) h->to = e->header_value;
    if (!strcasecmp(e->header_key, "Content-Type")) h->type = e->header_value;
    return ESP_OK;
}

static void get(Fetch& f) {
    long long until = core.now_ms() + 20000;
    for (int hop = 0; hop < 5 && core.now_ms() < until; hop++) {
        std::string host = url_host(f.url);
        if (host.empty()) return;
        // the address is looked up here, checked, and that very one is connected to: a second look-up could say another
        addrinfo want = {}, *got = nullptr;
        want.ai_family = AF_INET, want.ai_socktype = SOCK_STREAM;
        if (getaddrinfo(host.c_str(), "443", &want, &got) || !got) return;
        uint32_t ip = ntohl(((sockaddr_in*)got->ai_addr)->sin_addr.s_addr);
        freeaddrinfo(got);
        if (!public_ip(ip)) return;
        char at[40];
        snprintf(at, sizeof at, "https://%u.%u.%u.%u", (unsigned)(ip >> 24), (unsigned)(ip >> 16 & 255), (unsigned)(ip >> 8 & 255), (unsigned)(ip & 255));
        std::string path = f.url.substr(8 + host.size(), f.url.find('#') - 8 - host.size()), url = at + (path.empty() || path[0] != '/' ? "/" + path : path);
        Head h;
        esp_http_client_config_t c = {};
        c.url = url.c_str(), c.common_name = host.c_str(), c.crt_bundle_attach = esp_crt_bundle_attach, c.timeout_ms = 8000;
        c.user_agent = "Mozilla/5.0 (compatible; iSekur)", c.disable_auto_redirect = true, c.event_handler = on_event, c.user_data = &h, c.buffer_size = 4096, c.buffer_size_tx = 2048;
        esp_http_client_handle_t cl = esp_http_client_init(&c);
        if (!cl) return;
        esp_http_client_set_header(cl, "Host", host.c_str());
        esp_http_client_set_header(cl, "Accept", "text/html,application/xhtml+xml,application/json,*/*;q=0.5");
        int code = 0;
        if (esp_http_client_open(cl, 0) == ESP_OK && esp_http_client_fetch_headers(cl) != ESP_FAIL) code = esp_http_client_get_status_code(cl);
        f.type = h.type.substr(0, h.type.find(';'));
        for (auto& ch : f.type) ch = (char)tolower((unsigned char)ch);
        f.type = trim(f.type);
        bool text = f.type.empty() || f.type.rfind("text/html", 0) == 0 || f.type.rfind("application/", 0) == 0;
        if (code == 200 && text) {
            std::vector<char> b(4096);
            int n;
            while (f.body.size() < CAP && core.now_ms() < until && (n = esp_http_client_read(cl, b.data(), b.size())) > 0) {
                size_t from = f.body.size() > 8 ? f.body.size() - 8 : 0;
                f.body.append(b.data(), n);
                if (f.body.find("</head", from) != std::string::npos) break;  // the rest isn't needed
            }
        }
        esp_http_client_close(cl), esp_http_client_cleanup(cl);
        if (code >= 301 && code <= 308) { if ((f.url = url_join(f.url, h.to)).empty()) return; continue; }
        f.status = code;
        return;
    }
}

static void task(void*) {
    for (;;) {
        Fetch f;
        bool any = false;
        {
            std::lock_guard<std::recursive_mutex> l(core.mu);
            if ((any = !jobs.empty())) f = std::move(jobs.front()), jobs.pop_front();
        }
        if (!any) { vTaskDelay(pdMS_TO_TICKS(200)); continue; }
        get(f);
        std::lock_guard<std::recursive_mutex> l(core.mu);
        core.fetched(f);
    }
}
void fetch_start() {
    if (spawn(task, "fetch", 12288, nullptr)) core.fetch = [](const Fetch& f) { if (jobs.size() < 10) jobs.push_back(f); };  // a flood's later links get none
}
