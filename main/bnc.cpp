// The bouncer's sockets: TLS only (the board's certificate, the webchat's), up to 3 clients, a task each.
// What they say is bouncer.cpp's. IPv6 and IPv4
#include "board.h"
#include <atomic>
#include <cerrno>
#include <sys/select.h>
#include <sys/socket.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include "esp_log.h"
#include "esp_tls.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static const char* TAG = "bnc";
static std::atomic<int> want{0}, clients{0}, again{0}, listening{0};  // again: /bnc restart, one more each time; listening: the port while it does
static std::string crt, key;  // set before the first listen, then never again

static bool put(esp_tls_t* t, const std::string& d) {
    long long until = core.now_ms() + 15000;
    for (size_t at = 0; at < d.size();) {
        errno = 0;
        ssize_t n = esp_tls_conn_write(t, d.data() + at, d.size() - at);
        if (n > 0) at += n;
        else if ((n == ESP_TLS_ERR_SSL_WANT_READ || n == ESP_TLS_ERR_SSL_WANT_WRITE || errno == EAGAIN) && core.now_ms() < until) vTaskDelay(pdMS_TO_TICKS(20));
        else return false;
    }
    return true;
}

struct Conn { int fd; std::string ip; };
static void client(void* a) {
    Conn c = *(Conn*)a;
    delete (Conn*)a;
    int on = 1, idle = 60, every = 15, count = 4;  // a client that vanished gives its place back
    setsockopt(c.fd, SOL_SOCKET, SO_KEEPALIVE, &on, sizeof on), setsockopt(c.fd, IPPROTO_TCP, TCP_KEEPIDLE, &idle, sizeof idle);
    setsockopt(c.fd, IPPROTO_TCP, TCP_KEEPINTVL, &every, sizeof every), setsockopt(c.fd, IPPROTO_TCP, TCP_KEEPCNT, &count, sizeof count);
    timeval hs = {10, 0};
    setsockopt(c.fd, SOL_SOCKET, SO_RCVTIMEO, &hs, sizeof hs), setsockopt(c.fd, SOL_SOCKET, SO_SNDTIMEO, &hs, sizeof hs);
    esp_tls_cfg_server_t cfg = {};
    cfg.servercert_buf = (const unsigned char*)crt.c_str(), cfg.servercert_bytes = crt.size() + 1;
    cfg.serverkey_buf = (const unsigned char*)key.c_str(), cfg.serverkey_bytes = key.size() + 1;
    esp_tls_t* tls = esp_tls_init();
    auto bc = std::make_shared<BncClient>();
    bc->ip = c.ip;
    if (!tls || esp_tls_server_session_create(&cfg, c.fd, tls) != 0) {
        ESP_LOGW(TAG, "%s: no TLS", c.ip.c_str());
    } else {
        {
            std::lock_guard<std::recursive_mutex> l(core.mu);
            core.bnc_add(bc);
        }
        std::string in;
        char buf[1024];
        long long start = core.now_ms();
        for (bool alive = true; alive;) {
            std::string out;
            {
                std::lock_guard<std::recursive_mutex> l(core.mu);
                for (auto& x : bc->out) out += x + "\r\n";
                bc->out.clear(), bc->out_bytes = 0, bc->room = 256 * 1024;
                alive = !bc->done && (bc->on || core.now_ms() - start < 30000);  // 30 s to log in
            }
            if (!out.empty() && !put(tls, out)) break;
            if (!alive) break;
            if (esp_tls_get_bytes_avail(tls) <= 0) {
                fd_set r;
                FD_ZERO(&r);
                FD_SET(c.fd, &r);
                timeval tv = {0, 100000};
                if (select(c.fd + 1, &r, nullptr, nullptr, &tv) <= 0) continue;
            }
            errno = 0;  // as net.cpp
            ssize_t n = esp_tls_conn_read(tls, buf, sizeof buf);
            if (n == 0) break;
            if (n < 0) {
                if (n == ESP_TLS_ERR_SSL_WANT_READ || n == ESP_TLS_ERR_SSL_WANT_WRITE || errno == EAGAIN) continue;
                break;
            }
            in.append(buf, n);
            if (in.size() > 8192) break;  // no IRC line is that long
            for (size_t nl; (nl = in.find('\n')) != std::string::npos;) {
                std::string line = in.substr(0, nl);
                in.erase(0, nl + 1);
                while (!line.empty() && line.back() == '\r') line.pop_back();
                std::string u, p;
                {
                    std::lock_guard<std::recursive_mutex> l(core.mu);
                    core.bnc_line(*bc, line);
                    if (bc->want_auth) u = bc->user, p = bc->pass;
                }
                if (u.empty() && p.empty()) continue;
                bool ok = login_ok(u, p, c.ip, nullptr, true);  // slow on purpose, and the same lockout as SSH and the webchat
                std::fill(p.begin(), p.end(), 0);
                ESP_LOGI(TAG, "login %s from %s", ok ? "accepted" : "refused", c.ip.c_str());
                std::lock_guard<std::recursive_mutex> l(core.mu);
                core.bnc_login(*bc, ok);
            }
        }
        std::lock_guard<std::recursive_mutex> l(core.mu);
        if (bc->on) core.print(core.home, LK::INFO, "Bouncer: " + bc->user + " left (" + bc->ip + ")");
        core.bnc_drop(bc->id);
    }
    if (tls) esp_tls_server_session_delete(tls);
    close(c.fd);
    clients--;
    finish();
}

static void listener(void*) {
    int ls = -1, port = 0, seen = 0;
    for (;;) {
        if (int w = want, a = again; w != port || a != seen) {
            seen = a;
            if (ls >= 0) {
                close(ls), ls = -1;
                ESP_LOGI(TAG, "stopped");
                if (!w) { std::lock_guard<std::recursive_mutex> l(core.mu); core.info_note(core.home, "BNC off: /bnc start, or /set bnc.enabled on"); }  // stopped, not restarted
            }
            port = w;
            if (port) {
                // IPv6 and IPv4 on one socket (lwIP: an IPv6 one bound to :: takes both); IPv4 alone if that fails
                sockaddr_in6 a6 = {};
                a6.sin6_family = AF_INET6, a6.sin6_port = htons(port), a6.sin6_addr = in6addr_any;
                sockaddr_in a = {};
                a.sin_family = AF_INET, a.sin_port = htons(port), a.sin_addr.s_addr = htonl(INADDR_ANY);
                int one = 1, zero = 0;
                ls = socket(AF_INET6, SOCK_STREAM, 0);
                if (ls >= 0) setsockopt(ls, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one), setsockopt(ls, IPPROTO_IPV6, IPV6_V6ONLY, &zero, sizeof zero);
                if (ls >= 0 && bind(ls, (sockaddr*)&a6, sizeof a6)) close(ls), ls = -1;
                if (ls < 0) {
                    ls = socket(AF_INET, SOCK_STREAM, 0);
                    if (ls >= 0) setsockopt(ls, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
                    if (ls >= 0 && bind(ls, (sockaddr*)&a, sizeof a)) close(ls), ls = -1;
                }
                if (ls < 0 || listen(ls, 2)) {
                    ESP_LOGE(TAG, "can't listen on %d", port);
                    if (ls >= 0) close(ls), ls = -1;
                } else {
                    ESP_LOGI(TAG, "bouncer on port %d (TLS)", port);
                    std::lock_guard<std::recursive_mutex> l(core.mu);
                    core.info_note(core.home, "BNC on port " + std::to_string(port) + " (TLS)");
                }
            }
            listening = ls >= 0 ? port : 0;
        }
        if (ls < 0) { vTaskDelay(pdMS_TO_TICKS(1000)); continue; }
        fd_set r;
        FD_ZERO(&r);
        FD_SET(ls, &r);
        timeval tv = {1, 0};
        if (select(ls + 1, &r, nullptr, nullptr, &tv) <= 0) continue;
        int fd = accept(ls, nullptr, nullptr);
        if (fd < 0) continue;
        if (clients >= 3) { close(fd); continue; }  // ponytail: 3 at a time, each a TLS session in PSRAM
        clients++;
        if (!spawn(client, "bncc", 12288, new Conn{fd, peer_ip(fd)})) close(fd), clients--;
    }
}

void bnc_listen(int port, bool restart) {  // 0: none. From the main task: the certificate may have to be made, and that writes flash
    static bool started = false;
    if (port && crt.empty() && !certificate(crt, key)) { ESP_LOGE(TAG, "no certificate"); return; }
    if (restart) again++;
    want = port;
    if (!started && port) started = spawn(listener, "bnc", 4096, nullptr);
}
std::string bnc_state() {
    int p = listening, n = clients;
    return p ? "listening on port " + std::to_string(p) + " (TLS), " + std::to_string(n) + (n == 1 ? " connection" : " connections") : "";
}
