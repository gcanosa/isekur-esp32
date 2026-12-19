// Pages for the previews: https only, never an address of the LAN, one at a time.
#include "board.h"
#include "esp_crt_bundle.h"
#include "esp_http_client.h"
#include "esp_random.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include <lwip/netdb.h>

static std::deque<Fetch> jobs;  // under core.mu
static std::deque<Upload> ups;
static const size_t CAP = 256 << 10;

struct Head { std::string type, to; };
static esp_err_t on_event(esp_http_client_event_t* e) {
    if (e->event_id != HTTP_EVENT_ON_HEADER) return ESP_OK;
    Head* h = (Head*)e->user_data;
    if (!strcasecmp(e->header_key, "Location")) h->to = e->header_value;
    if (!strcasecmp(e->header_key, "Content-Type")) h->type = e->header_value;
    return ESP_OK;
}

static void get(Fetch& f, size_t cap = CAP, bool any = false, int secs = 20) {  // any: whatever the type, the whole of it (up to cap)
    // certificates have dates: just after a boot the clock is waited for
    for (long long by = core.now_ms() + 15000; time(nullptr) < 1700000000 && core.now_ms() < by;) vTaskDelay(pdMS_TO_TICKS(200));
    long long until = core.now_ms() + secs * 1000LL;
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
        bool post = !f.post.empty();
        if (post) esp_http_client_set_method(cl, HTTP_METHOD_POST), esp_http_client_set_header(cl, "Content-Type", "text/plain; charset=utf-8");
        if (esp_http_client_open(cl, post ? f.post.size() : 0) == ESP_OK && (!post || esp_http_client_write(cl, f.post.data(), f.post.size()) == (int)f.post.size()) &&
            esp_http_client_fetch_headers(cl) != ESP_FAIL)
            code = esp_http_client_get_status_code(cl);
        f.type = h.type.substr(0, h.type.find(';'));
        for (auto& ch : f.type) ch = (char)tolower((unsigned char)ch);
        f.type = trim(f.type);
        bool text = any || f.type.empty() || f.type.rfind("text/html", 0) == 0 || f.type.rfind("application/", 0) == 0;
        if ((code == 200 || (post && code / 100 == 2)) && text) {
            std::vector<char> b(4096);
            int n;
            if (any) if (long long len = esp_http_client_get_content_length(cl); len > 0 && (size_t)len <= cap) f.body.reserve(len);
            while (f.body.size() < cap && core.now_ms() < until && (n = esp_http_client_read(cl, b.data(), b.size())) > 0) {
                size_t from = f.body.size() > 8 ? f.body.size() - 8 : 0;
                f.body.append(b.data(), n);
                if (!any && f.body.find("</head", from) != std::string::npos) break;  // the rest isn't needed
            }
            if (any && (f.body.size() >= cap || core.now_ms() >= until || !esp_http_client_is_complete_data_received(cl))) code = 0, f.body.clear();  // too big, too slow or cut short: none of it
        }
        esp_http_client_close(cl), esp_http_client_cleanup(cl);
        if (!post && code >= 301 && code <= 308) { if ((f.url = url_join(f.url, h.to)).empty()) return; continue; }
        f.status = code;
        return;
    }
}

// dropzone: a form post with the file to each host in turn until one takes it
static bool post(Upload& u, const std::string& host) {
    struct Svc { const char *name, *url, *field; } const S[] = {{"litterbox", "https://litterbox.catbox.moe/resources/internals/api.php", "fileToUpload"},
                                                              {"catbox", "https://catbox.moe/user/api.php", "fileToUpload"}, {"uguu", "https://uguu.se/upload", "files[]"}};
    const Svc* s = nullptr;
    for (auto& x : S) if (host == x.name) s = &x;
    Svc own = {"", host.c_str(), u.field.empty() ? "file" : u.field.c_str()};  // your own address: a form post of the file in that field
    if (!s && host.rfind("https://", 0) == 0) s = &own;
    if (!s) return false;
    std::string bd = "----isekur" + std::to_string(esp_random()), head, tail = "\r\n--" + bd + "--\r\n";
    auto field = [&](const char* k, const std::string& v) { head += "--" + bd + "\r\nContent-Disposition: form-data; name=\"" + k + "\"\r\n\r\n" + v + "\r\n"; };
    if (host != "uguu" && s != &own) field("reqtype", "fileupload");
    if (host == "litterbox") field("time", u.expire);
    head += "--" + bd + "\r\nContent-Disposition: form-data; name=\"" + s->field + "\"; filename=\"" + u.name + "\"\r\nContent-Type: application/octet-stream\r\n\r\n";
    esp_http_client_config_t c = {};
    c.url = s->url, c.method = HTTP_METHOD_POST, c.crt_bundle_attach = esp_crt_bundle_attach, c.timeout_ms = 30000, c.user_agent = "iSekur";
    esp_http_client_handle_t cl = esp_http_client_init(&c);
    if (!cl) return u.err = "no memory", false;
    std::string type = "multipart/form-data; boundary=" + bd, resp;
    esp_http_client_set_header(cl, "Content-Type", type.c_str());
    bool ok = esp_http_client_open(cl, head.size() + u.data.size() + tail.size()) == ESP_OK;
    auto put = [&](const std::string& d) { for (size_t at = 0; ok && at < d.size();) { int n = esp_http_client_write(cl, d.data() + at, std::min<size_t>(d.size() - at, 8192)); ok = n > 0, at += n > 0 ? n : 0; } };
    put(head), put(u.data), put(tail);
    int code = ok && esp_http_client_fetch_headers(cl) >= 0 ? esp_http_client_get_status_code(cl) : 0;
    char b[512];
    for (int n; ok && resp.size() < 4096 && (n = esp_http_client_read(cl, b, sizeof b)) > 0;) resp.append(b, n);
    esp_http_client_close(cl), esp_http_client_cleanup(cl);
    std::string url = trim(resp);
    if (host == "uguu") {  // {"success":true,"files":[{... "url":"https:\/\/..."}]}
        size_t at = resp.find("\"url\":\"");
        url.clear();
        for (size_t i = at == std::string::npos ? resp.size() : at + 7; i < resp.size() && resp[i] != '"'; i++) if (resp[i] != '\\') url += resp[i];
    }
    bool good = code == 200 && url.rfind("https://", 0) == 0 && url.size() < 300 && url.find_first_of(" \t\r\n\"<>") == std::string::npos;
    if (!good) u.err = host + (code ? " said " + std::to_string(code) + (resp.size() < 120 ? ": " + trim(resp) : "") : " couldn't be reached");
    else u.url = url, u.host = host;
    return good;
}

static void task(void*) {
    for (;;) {
        Fetch f;
        bool any = false;
        {
            std::lock_guard<std::recursive_mutex> l(core.mu);
            if ((any = !jobs.empty())) f = std::move(jobs.front()), jobs.pop_front();
        }
        if (!any) {
            Upload u;
            {
                std::lock_guard<std::recursive_mutex> l(core.mu);
                if ((any = !ups.empty())) u = std::move(ups.front()), ups.pop_front();
            }
            if (!any) { vTaskDelay(pdMS_TO_TICKS(200)); continue; }
            std::string why;
            for (auto& h : split(u.services, ' ')) if (!h.empty() && post(u, h)) break; else if (!u.err.empty()) why += (why.empty() ? "" : "; ") + u.err, u.err.clear();
            if (u.url.empty()) u.err = why.empty() ? "no host" : why;
            u.data = std::string();  // the PSRAM back
            std::lock_guard<std::recursive_mutex> l(core.mu);
            core.uploaded(u);
            continue;
        }
        get(f);
        std::lock_guard<std::recursive_mutex> l(core.mu);
        core.fetched(f);
    }
}
// a whole file (an update), from the calling task: https, a public address, redirects followed (GitHub's go to its CDN)
bool fetch_file(const std::string& url, size_t cap, std::string& out) {
    Fetch f;
    f.url = url;
    get(f, cap, true, 180);
    out = std::move(f.body);
    return f.status == 200 && !out.empty();
}

// a POST of text (a paste): the status and what it answered; https, a public address
int fetch_post(const std::string& url, const std::string& text, std::string& out) {
    Fetch f;
    f.url = url, f.post = text;
    get(f, 4096, true, 30);
    out = std::move(f.body);
    return f.status;
}

void fetch_start() {
    if (!spawn(task, "fetch", 12288, nullptr)) return;
    core.fetch = [](const Fetch& f) { if (jobs.size() < 10) jobs.push_back(f); };  // a flood's later links get none
    core.upload = [](Upload&& u) { ups.push_back(std::move(u)); };
}
