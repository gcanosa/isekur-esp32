// One task per network: connect (TLS or not), lines in, lines out, reconnect.
#include "board.h"
#include <cerrno>
#include <fcntl.h>
#include <sys/select.h>
#include "esp_crt_bundle.h"
#include "esp_netif.h"
#include "esp_tls.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static void nap(int ms) { vTaskDelay(pdMS_TO_TICKS(ms)); }

// writes it all; false: the connection is gone or stuck
static bool put(esp_tls_t* t, const std::string& d) {
    long long until = core.now_ms() + 15000;
    for (size_t at = 0; at < d.size();) {
        errno = 0;
        ssize_t n = esp_tls_conn_write(t, d.data() + at, d.size() - at);
        if (n > 0) at += n;
        else if ((n == ESP_TLS_ERR_SSL_WANT_READ || n == ESP_TLS_ERR_SSL_WANT_WRITE || (n < 0 && errno == EAGAIN)) && core.now_ms() < until) nap(20);
        else return false;
    }
    return true;
}

// until it drops; why
static std::string talk(esp_tls_t* t, int fd, Server* s, unsigned gen) {
    static const size_t N = 2048;
    std::unique_ptr<char[]> buf(new char[N]);
    for (;;) {
        std::string out;
        bool stop;
        {
            std::lock_guard<std::recursive_mutex> l(core.mu);
            stop = s->dead || !s->want || s->gen != gen;
            for (auto& x : core.take(s)) out += x;
        }
        if (!out.empty() && !put(t, out)) return "the connection broke";
        if (stop) return "as asked";
        if (esp_tls_get_bytes_avail(t) <= 0) {
            fd_set r;
            FD_ZERO(&r);
            FD_SET(fd, &r);
            timeval tv = {0, 100000};
            if (select(fd + 1, &r, nullptr, nullptr, &tv) <= 0) continue;
        }
        errno = 0;  // mbedtls says what went wrong in n: an old EAGAIN would keep a dead connection
        ssize_t n = esp_tls_conn_read(t, buf.get(), N);
        if (n > 0) {
            std::lock_guard<std::recursive_mutex> l(core.mu);
            core.feed(s, buf.get(), n);
        } else if (n == 0) return "the server closed the connection";
        else if (n != ESP_TLS_ERR_SSL_WANT_READ && n != ESP_TLS_ERR_SSL_WANT_WRITE && errno != EAGAIN) return "the connection broke";
    }
}

static void task(void* arg) {
    std::shared_ptr<Server> s = std::move(*(std::shared_ptr<Server>*)arg);
    delete (std::shared_ptr<Server>*)arg;
    for (;;) {
        std::string host;
        int port;
        bool tls, verify, cert = false;
        unsigned gen;
        {
            std::unique_lock<std::recursive_mutex> l(core.mu);
            if (s->dead) break;
            std::string sec = "server." + s->name;
            host = core.opt(sec, "host"), port = atoi(core.opt(sec, "port").c_str()), tls = core.on(sec, "tls"), verify = core.on(sec, "tls_verify"), gen = s->gen;
            bool sts = !tls && core.clock_ok && core.sts_target(s.get(), port);  // the server asked for TLS: that, checked, on its port
            if (sts) tls = verify = true;
            cert = tls && core.on(sec, "tls_cert") && !board_crt.empty();
            // certificates have dates: no TLS before the clock is set
            bool clock = !tls || !verify || time(nullptr) > 1700000000;
            if (!s->want || host.empty() || core.now_ms() < s->retry_at || !clock || !esp_netif_get_default_netif() || !esp_netif_is_netif_up(esp_netif_get_default_netif())) { l.unlock(), nap(200); continue; }
            s->state = SS::CONNECTING, s->status->web_dirty = true;
            core.print(s->status, LK::INFO, "Connecting to " + host + ":" + std::to_string(port) + (tls ? verify ? sts ? " (TLS, STS)" : " (TLS)" : " (TLS, certificate not checked)" : " (not encrypted)"));
        }
        esp_tls_cfg_t cfg = {};
        cfg.timeout_ms = 15000, cfg.is_plain_tcp = !tls;
        if (tls && verify) cfg.crt_bundle_attach = esp_crt_bundle_attach;
        else cfg.skip_common_name = true;
        if (cert)  // the board's own: CertFP, SASL EXTERNAL
            cfg.clientcert_buf = (const unsigned char*)board_crt.c_str(), cfg.clientcert_bytes = board_crt.size() + 1,
            cfg.clientkey_buf = (const unsigned char*)board_key.c_str(), cfg.clientkey_bytes = board_key.size() + 1;
        esp_tls_t* t = esp_tls_init();
        int fd = -1;
        std::string why;
        if (!t) why = "out of memory";
        else if (esp_tls_conn_new_sync(host.c_str(), host.size(), port, &cfg, t) != 1 || esp_tls_get_conn_sockfd(t, &fd) != ESP_OK) {
            int code = 0, flags = 0;
            esp_tls_error_handle_t eh = nullptr;
            esp_err_t e = esp_tls_get_error_handle(t, &eh) == ESP_OK ? esp_tls_get_and_clear_last_error(eh, &code, &flags) : ESP_FAIL;
            why = flags ? "the server's certificate isn't valid (a self-signed one: /set server." + s->name + ".tls_verify false)" : "can't connect (" + std::string(esp_err_to_name(e)) + ")";
        } else {
            fcntl(fd, F_SETFL, fcntl(fd, F_GETFL, 0) | O_NONBLOCK);
            { std::lock_guard<std::recursive_mutex> l(core.mu); s->conn_tls = tls && verify; core.connected(s.get()); }
            why = talk(t, fd, s.get(), gen);
        }
        if (t) esp_tls_conn_destroy(t);
        std::lock_guard<std::recursive_mutex> l(core.mu);
        bool again = s->gen != gen;  // /reconnect, /connect: now, not after the wait
        core.disconnected(s.get(), why);
        if (again) s->retry_at = 0, s->fails = 0;
    }
    s.reset();
    finish();
}

void net_start(std::shared_ptr<Server> s) {
    auto* p = new std::shared_ptr<Server>(s);
    if (!spawn(task, "irc", 12288, p)) delete p;
}
