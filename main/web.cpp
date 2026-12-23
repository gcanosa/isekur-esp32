// The webchat: iSekur's own page over HTTPS, its WebSocket messages from webmsg.cpp.
#include "board.h"
#include <algorithm>
#include "esp_https_server.h"
#include "esp_log.h"
#include <ctime>
#include "mbedtls/asn1.h"
#include "mbedtls/oid.h"
#include "mbedtls/pk.h"
#include "mbedtls/x509_crt.h"
#include "psa/crypto.h"

static const char* TAG = "web";
static const time_t SESSION_TTL = 7 * 24 * 3600;
static const size_t MAX_OUT = 2 << 20;
extern const uint8_t page_start[] asm("_binary_index_html_gz_start"), page_end[] asm("_binary_index_html_gz_end");
extern const uint8_t fav_start[] asm("_binary_favicon_32_png_start"), fav_end[] asm("_binary_favicon_32_png_end");
extern const uint8_t icon_start[] asm("_binary_icon_192_png_start"), icon_end[] asm("_binary_icon_192_png_end");
extern const uint8_t big_start[] asm("_binary_icon_512_png_start"), big_end[] asm("_binary_icon_512_png_end");
extern const uint8_t mask_start[] asm("_binary_icon_maskable_512_png_start"), mask_end[] asm("_binary_icon_maskable_512_png_end");
extern const uint8_t apple_start[] asm("_binary_apple_touch_icon_png_start"), apple_end[] asm("_binary_apple_touch_icon_png_end");

// everything here under core.mu
static httpd_handle_t server;
static std::map<std::string, long long> logins;  // cookie -> until (ms since boot). ponytail: in RAM, a reboot asks for the password again
static unsigned logins_gen;                      // web_logout() calls: a password checked before one doesn't log in after it
static std::map<int, uint64_t> clients;          // a WebSocket's fd -> the first message that is for it (what came before is in its snapshot)
static std::deque<std::string> outbox;           // messages to every browser; only the server's task sends them
static uint64_t out_first = 0;                   // the number of outbox[0]
static bool queued = false;

static std::string ua_short(httpd_req_t* r);
static esp_err_t ws_send(int fd, const std::string& s) {
    httpd_ws_frame_t f = {};
    f.final = true, f.type = HTTPD_WS_TYPE_TEXT, f.payload = (uint8_t*)s.data(), f.len = s.size();
    return httpd_ws_send_frame_async(server, fd, &f);
}

static void flush(void*) {
    std::deque<std::string> msgs;
    std::map<int, uint64_t> to;
    uint64_t first;
    {
        std::lock_guard<std::recursive_mutex> l(core.mu);
        msgs.swap(outbox), first = out_first, out_first += msgs.size(), to = clients, queued = false;
    }
    for (auto& [fd, from] : to)
        for (size_t i = from > first ? from - first : 0; i < msgs.size(); i++)
            if (ws_send(fd, msgs[i]) != ESP_OK) { httpd_sess_trigger_close(server, fd); break; }  // it reconnects and gets everything again
}

static void cast(const std::string& j) {  // Core::cast, under core.mu
    if (core.locked && j.rfind("{\"t\":\"lock\"", 0) != 0 && j.rfind("{\"t\":\"ss", 0) != 0) return;  // /lock: only the box (and a screensaver under it)
    static size_t bytes;
    if (outbox.empty()) bytes = 0;
    if ((bytes += j.size()) > MAX_OUT) {  // the browsers can't keep up: they start over
        for (auto& c : clients) httpd_sess_trigger_close(server, c.first);
        out_first += outbox.size(), outbox.clear(), bytes = 0;
        return;
    }
    outbox.push_back(j);
    if (!queued) queued = httpd_queue_work(server, flush, nullptr) == ESP_OK;
}

static std::string header(httpd_req_t* r, const char* k) {
    size_t n = httpd_req_get_hdr_value_len(r, k);
    std::string v(n + 1, '\0');
    if (!n || n > 512 || httpd_req_get_hdr_value_str(r, k, &v[0], v.size()) != ESP_OK) return "";
    v.resize(n);
    return v;
}
static std::string cookie(httpd_req_t* r) {
    char v[80];
    size_t n = sizeof v;
    return httpd_req_get_cookie_val(r, "isekur_sid", v, &n) == ESP_OK ? v : "";
}
static bool authed(httpd_req_t* r) {
    std::lock_guard<std::recursive_mutex> l(core.mu);
    auto it = logins.find(cookie(r));
    return it != logins.end() && it->second > core.now_ms();
}
static bool open_ok(httpd_req_t* r) { return authed(r) && !core.locked; }  // /lock: no files in or out while locked
// browsers send Origin on WebSocket and POST: it must be this page (no other site may use the login)
static bool same_origin(httpd_req_t* r) { std::string o = header(r, "Origin"); return !o.empty() && o == "https://" + header(r, "Host"); }

static esp_err_t answer(httpd_req_t* r, const char* status, const char* type, const void* d, size_t n, const char* cache = "no-store") {
    httpd_resp_set_status(r, status);
    httpd_resp_set_type(r, type);
    httpd_resp_set_hdr(r, "Cache-Control", cache);
    httpd_resp_set_hdr(r, "X-Content-Type-Options", "nosniff");
    httpd_resp_set_hdr(r, "X-Frame-Options", "DENY");
    httpd_resp_set_hdr(r, "Referrer-Policy", "no-referrer");
    httpd_resp_set_hdr(r, "Content-Security-Policy", "default-src 'self'; script-src 'self' 'unsafe-inline'; style-src 'self' 'unsafe-inline'; img-src 'self' data: https:; media-src 'self' https:; frame-ancestors 'none'");
    return httpd_resp_send(r, (const char*)d, n);
}
static esp_err_t answer(httpd_req_t* r, const char* status, const std::string& json) { return answer(r, status, "application/json", json.data(), json.size()); }

static const char SETUP_PAGE[] = R"(<!DOCTYPE html><html><head><meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1"><title>iSekur setup</title><link rel="icon" href="/favicon-32.png">
<style>body{font:16px system-ui,sans-serif;background:#0e0f17;color:#ddd;max-width:26em;margin:2em auto;padding:0 1em}h1{font-size:1.4em;text-align:center;margin:.3em 0 1em}.logo{display:block;margin:0 auto}#ver{text-align:center;color:#777;font-size:.8em;margin-top:2em}label{display:block;margin:.9em 0 .2em}
input,select,button{width:100%;box-sizing:border-box;padding:.55em;font:inherit;border-radius:6px;border:1px solid #444;background:#1a1b26;color:#eee}button{margin-top:1.4em;background:#3d59a1;border:0}
small{color:#999}#msg{margin-top:1.2em;white-space:pre-line}.err{color:#f7768e}a{color:#7aa2f7}</style></head><body>
<img class="logo" src="/icon-192.png" alt="" width="96" height="96"><h1>iSekur setup</h1><form id="f">
<label>Your user name, for SSH and the webchat</label><input name="user" required maxlength="32" pattern="[A-Za-z0-9._\-]+" autocomplete="username">
<label>Its password <small>(10 characters or more)</small></label><input name="pass" type="password" required minlength="10" maxlength="128" autocomplete="new-password">
<label>Wi-Fi network <small><a href="#" id="rescan">look again</a></small></label><select id="nets"><option value="">Looking...</option></select>
<input name="ssid" id="ssid" placeholder="its name" maxlength="32" style="margin-top:.4em;display:none">
<label>Wi-Fi password <small>(none for an open network)</small></label><input name="wpass" type="password" maxlength="63" autocomplete="off">
<button>Save</button></form><div id="msg"></div><div id="ver">iSekur v)" ISEKUR_VERSION R"(</div>
<script>
const $=s=>document.querySelector(s),nets=$('#nets'),ssid=$('#ssid'),msg=$('#msg');
function scan(){nets.innerHTML='<option value="">Looking...</option>';fetch('/scan').then(r=>r.json()).then(l=>{nets.innerHTML='';
 for(const n of l){const o=document.createElement('option');o.value=n.ssid;o.textContent=n.ssid+'  ('+n.rssi+' dBm'+(n.open?', open':'')+')';nets.append(o)}
 const o=document.createElement('option');o.value='\u0001';o.textContent='Another network...';nets.append(o);pick()}).catch(()=>{nets.innerHTML='<option value="\u0001">Type its name</option>';pick()})}
function pick(){const other=nets.value=='\u0001';ssid.style.display=other?'':'none';if(!other)ssid.value=nets.value}
nets.onchange=pick;$('#rescan').onclick=e=>{e.preventDefault();scan()};scan();
$('#f').onsubmit=async e=>{e.preventDefault();const d=Object.fromEntries(new FormData(e.target));msg.className='';msg.textContent='Saving...';
 const r=await fetch('/setup',{method:'POST',headers:{'Content-Type':'application/json'},body:JSON.stringify(d)}).then(r=>r.json()).catch(()=>({error:'The board did not answer'}));
 if(r.error){msg.className='err';msg.textContent=r.error;return}
 e.target.style.display='none';if(!d.ssid){msg.textContent='Saved. Reloading...';setTimeout(()=>location.reload(),1500);return}
 msg.textContent='Saved. Joining '+d.ssid+'...';const t0=Date.now();
 const poll=()=>fetch('/setup').then(r=>r.json()).then(s=>{if(s.ip){msg.innerHTML='';msg.append('On '+s.ssid+' at '+s.ip+'.\nWebchat: ');const a=document.createElement('a');a.href='https://'+s.ip;a.textContent=a.href;msg.append(a,'\nSSH: ssh '+d.user+'@'+s.ip+'\n\nGo back to your own network now; this one closes in 2 minutes.');return}
  if(Date.now()-t0>45000)msg.textContent='Not on '+d.ssid+' yet: is the password right? It keeps trying; reload this page to change it.';setTimeout(poll,2000)}).catch(()=>setTimeout(poll,2000));poll()};
</script></body></html>)";
static bool no_login() {
    std::lock_guard<std::recursive_mutex> l(core.mu);
    return core.cfg["login"]["hash"].empty();
}
// before there is a login: a page to choose it and the Wi-Fi, only to whoever is on the setup network (iSekur-XXXX)
static bool setup_ok(httpd_req_t* r) { return no_login() && via_setup_net(httpd_req_to_sockfd(r)); }
static esp_err_t get_scan(httpd_req_t* r) {
    if (!setup_ok(r)) return answer(r, "403 Forbidden", "[]");
    std::string o = "[";
    for (auto& w : wifi_scan_now()) if (!w.ssid.empty()) o += (o.size() > 1 ? "," : "") + std::string("{\"ssid\":") + json_str(w.ssid) + ",\"rssi\":" + std::to_string(w.rssi) + ",\"open\":" + (w.open ? "true" : "false") + "}";
    return answer(r, "200 OK", o + "]");
}
static esp_err_t get_setup(httpd_req_t* r) {  // where the board went: the page asks after the login is set, so no_login() may be over
    if (!via_setup_net(httpd_req_to_sockfd(r))) return answer(r, "403 Forbidden", "{}");
    return answer(r, "200 OK", net_state());
}
static esp_err_t post_setup(httpd_req_t* r) {
    if (!same_origin(r)) return answer(r, "403 Forbidden", "{\"error\":\"Not from this page\"}");
    if (!setup_ok(r)) return answer(r, "403 Forbidden", "{\"error\":\"The login is set already: log in, then /wifi\"}");
    if (r->content_len > 1024) return ESP_FAIL;
    std::string body(r->content_len, '\0');
    for (size_t at = 0; at < body.size();) {
        int n = httpd_req_recv(r, &body[at], body.size() - at);
        if (n <= 0) return ESP_FAIL;
        at += n;
    }
    auto m = json_flat(body);
    std::string e, hash;
    for (int turn = 0; turn < 2 && e.empty(); turn++) {  // looked at, then (hashed off the lock, it takes a second) looked at again and set
        if (turn) hash = hash_password(m["pass"]);
        std::lock_guard<std::recursive_mutex> l(core.mu);
        if (!core.cfg["login"]["hash"].empty()) e = "The login is set already";
        else if (!m["ssid"].empty()) e = Core::wifi_check(m["ssid"], m["wpass"]);
        if (e.empty()) e = core.login_check(m["user"], m["pass"]);
        if (!turn || !e.empty()) continue;
        core.set_login(m["user"], hash);
        if (e.empty() && !m["ssid"].empty()) e = core.set_wifi(m["ssid"], m["wpass"]);
        if (e.empty()) core.print(core.home, LK::INFO, "The setup page set the login (" + m["user"] + ")" + (m["ssid"].empty() ? "" : " and the Wi-Fi (" + m["ssid"] + ")"));
    }
    ESP_LOGI(TAG, "setup: %s", e.empty() ? "saved" : e.c_str());
    return answer(r, e.empty() ? "200 OK" : "400 Bad Request", e.empty() ? "{\"ok\":true}" : "{\"error\":" + json_str(e) + "}");
}

static esp_err_t get_page(httpd_req_t* r) {
    if (no_login()) {
        static const char NO[] = "No login yet: set it on the serial console, or from the setup network (iSekur-XXXX)";
        if (!via_setup_net(httpd_req_to_sockfd(r))) return answer(r, "403 Forbidden", "text/plain", NO, sizeof NO - 1);
        return answer(r, "200 OK", "text/html; charset=utf-8", SETUP_PAGE, sizeof SETUP_PAGE - 1);
    }
    static const std::string tag = "\"" + b64(sha256(std::string((const char*)page_start, page_end - page_start)).substr(0, 12)) + "\"";
    httpd_resp_set_hdr(r, "ETag", tag.c_str());
    if (header(r, "If-None-Match").find(tag) != std::string::npos) return answer(r, "304 Not Modified", "text/html; charset=utf-8", "", 0, "no-cache");  // the browser has this very page
    httpd_resp_set_hdr(r, "Content-Encoding", "gzip");
    return answer(r, "200 OK", "text/html; charset=utf-8", page_start, page_end - page_start, "no-cache");
}
static esp_err_t get_favicon(httpd_req_t* r) { return answer(r, "200 OK", "image/png", fav_start, fav_end - fav_start); }
static esp_err_t get_icon(httpd_req_t* r) { return answer(r, "200 OK", "image/png", icon_start, icon_end - icon_start); }
static esp_err_t get_big(httpd_req_t* r) { return answer(r, "200 OK", "image/png", big_start, big_end - big_start); }
static esp_err_t get_mask(httpd_req_t* r) { return answer(r, "200 OK", "image/png", mask_start, mask_end - mask_start); }
static esp_err_t get_apple(httpd_req_t* r) { return answer(r, "200 OK", "image/png", apple_start, apple_end - apple_start); }
static esp_err_t get_manifest(httpd_req_t* r) {
    static const std::string j = "{\"name\":\"iSekur Webchat\",\"short_name\":\"iSekur\",\"id\":\"/\",\"start_url\":\"/\",\"scope\":\"/\",\"display\":\"standalone\",\"background_color\":\"#000000\","
                                 "\"theme_color\":\"#0e0f17\",\"icons\":[{\"src\":\"/icon-192.png\",\"sizes\":\"192x192\",\"type\":\"image/png\"},"
                                 "{\"src\":\"/icon-512.png\",\"sizes\":\"512x512\",\"type\":\"image/png\"},{\"src\":\"/icon-maskable-512.png\",\"sizes\":\"512x512\",\"type\":\"image/png\",\"purpose\":\"maskable\"}]}";
    return answer(r, "200 OK", "application/manifest+json", j.data(), j.size());
}
static esp_err_t get_sw(httpd_req_t* r) {  // notifications only, as iSekur's
    static const std::string j = "self.oninstall = () => self.skipWaiting();\nself.onactivate = e => e.waitUntil(clients.claim());\nself.onnotificationclick = e => {\n  e.notification.close();\n"
                                 "  e.waitUntil(clients.matchAll({type: \"window\", includeUncontrolled: true}).then(cs => {\n    if (!cs.length) return clients.openWindow(\"/\");\n"
                                 "    cs[0].postMessage(e.notification.data);\n    return cs[0].focus();\n  }));\n};\n";
    return answer(r, "200 OK", "text/javascript", j.data(), j.size());
}
static esp_err_t get_session(httpd_req_t* r) {
    httpd_resp_set_hdr(r, "X-Build", ISEKUR_VERSION " " __DATE__ " " __TIME__);
    return authed(r) ? answer(r, "200 OK", "{\"user\":\"\"}") : answer(r, "401 Unauthorized", "{}");
}
static esp_err_t post_login(httpd_req_t* r) {
    if (!same_origin(r)) return answer(r, "403 Forbidden", "{}");
    if (r->content_len > 1024) return ESP_FAIL;
    std::string body(r->content_len, '\0');
    for (size_t at = 0; at < body.size();) {
        int n = httpd_req_recv(r, &body[at], body.size() - at);
        if (n <= 0) return ESP_FAIL;
        at += n;
    }
    auto m = json_flat(body);
    int wait = 0;
    std::string ip = peer_ip(httpd_req_to_sockfd(r));
    unsigned gen;
    { std::lock_guard<std::recursive_mutex> l(core.mu); gen = logins_gen; }
    bool ok = login_ok(m["user"], m["pass"], ip, &wait);
    ESP_LOGI(TAG, "login %s from %s", ok ? "accepted" : "refused", ip.c_str());
    {
        std::string ua = ua_short(r), from = ip + (ua.empty() ? "" : ", " + ua);
        std::lock_guard<std::recursive_mutex> l(core.mu);
        if (ok) core.print(core.home, LK::INFO, "Webchat login: " + from);
        else if (!wait) core.print(core.home, LK::ERROR, "\u2715 Webchat login failed: " + from);
    }
    if (wait) return answer(r, "429 Too Many Requests", "{\"wait\":" + std::to_string(wait) + "}");
    if (!ok) return answer(r, "401 Unauthorized", "{}");
    static const char* H = "0123456789abcdef";
    std::string sid;
    for (unsigned char c : random_bytes(32)) sid += H[c >> 4], sid += H[c & 15];
    {
        std::lock_guard<std::recursive_mutex> l(core.mu);
        if (gen != logins_gen) return answer(r, "401 Unauthorized", "{}");
        while (logins.size() >= 16) logins.erase(std::min_element(logins.begin(), logins.end(), [](auto& a, auto& b) { return a.second < b.second; }));
        logins[sid] = core.now_ms() + SESSION_TTL * 1000LL;
    }
    std::string c = "isekur_sid=" + sid + "; Path=/; HttpOnly; Secure; SameSite=Strict; Max-Age=" + std::to_string(SESSION_TTL);
    httpd_resp_set_hdr(r, "Set-Cookie", c.c_str());
    return answer(r, "200 OK", "{}");
}
static esp_err_t post_logout(httpd_req_t* r) {
    if (same_origin(r)) {
        std::lock_guard<std::recursive_mutex> l(core.mu);
        logins.erase(cookie(r));
    }
    httpd_resp_set_hdr(r, "Set-Cookie", "isekur_sid=; Path=/; Max-Age=0");
    return answer(r, "200 OK", "{}");
}

// dropzone: the page sends a file's bytes; it waits here (PSRAM) and goes on to the file host from the fetch task
static esp_err_t post_upload(httpd_req_t* r) {
    if (!open_ok(r) || !same_origin(r)) return answer(r, "403 Forbidden", "{\"error\":\"Log in first\"}");
    char q[512] = "", v[400] = "";
    httpd_req_get_url_query_str(r, q, sizeof q);
    int buf = httpd_query_key_value(q, "buf", v, sizeof v) == ESP_OK ? atoi(v) : 0;
    std::string name;
    if (httpd_query_key_value(q, "name", v, sizeof v) == ESP_OK)
        for (size_t i = 0; v[i]; i++) {  // %XX
            if (v[i] == '%' && isxdigit((unsigned char)v[i + 1]) && isxdigit((unsigned char)v[i + 2])) name += (char)strtol(std::string(v + i + 1, 2).c_str(), nullptr, 16), i += 2;
            else name += v[i] == '+' ? ' ' : v[i];
        }
    std::string why;
    {
        std::lock_guard<std::recursive_mutex> l(core.mu);
        why = core.drop_check(buf, r->content_len);
    }
    if (!why.empty()) return answer(r, "400 Bad Request", "{\"error\":" + json_str(why) + "}");
    std::string data;
    data.resize(r->content_len);  // PSRAM: a big block
    for (size_t at = 0; at < data.size();) {
        int n = httpd_req_recv(r, &data[at], std::min<size_t>(data.size() - at, 16384));
        if (n == HTTPD_SOCK_ERR_TIMEOUT) continue;
        if (n <= 0) return ESP_FAIL;
        at += n;
    }
    {
        std::lock_guard<std::recursive_mutex> l(core.mu);
        core.drop_take(buf, name, std::move(data));
    }
    return answer(r, "200 OK", "{\"ok\":true}");
}

// /backup's file, to download; a file for /restore, sent here (the page's fetch or curl --data-binary)
static esp_err_t get_backup(httpd_req_t* r) {
    if (!open_ok(r)) return answer(r, "403 Forbidden", "{\"error\":\"Log in first\"}");
    std::string f;
    {
        std::lock_guard<std::recursive_mutex> l(core.mu);
        f = core.backup_file;
    }
    if (f.empty()) return answer(r, "404 Not Found", "{\"error\":\"Make one first: /backup <passphrase>\"}");
    httpd_resp_set_hdr(r, "Content-Disposition", "attachment; filename=\"isekur-esp32.isebak\"");
    return answer(r, "200 OK", "application/octet-stream", f.data(), f.size());
}
static esp_err_t post_restore(httpd_req_t* r) {
    if (!open_ok(r) || !same_origin(r)) return answer(r, "403 Forbidden", "{\"error\":\"Log in first\"}");
    if (r->content_len < 51 || r->content_len > (256u << 10)) return answer(r, "400 Bad Request", "{\"error\":\"Not an iSekur backup\"}");  // a backup is a few KB
    std::string data(r->content_len, '\0');
    for (size_t at = 0; at < data.size();) {
        int n = httpd_req_recv(r, &data[at], data.size() - at);
        if (n == HTTPD_SOCK_ERR_TIMEOUT) continue;
        if (n <= 0) return ESP_FAIL;
        at += n;
    }
    if (backup_salt(data).empty()) return answer(r, "400 Bad Request", "{\"error\":\"Not an iSekur backup\"}");
    {
        std::lock_guard<std::recursive_mutex> l(core.mu);
        core.restore_file = std::move(data);
        core.print(core.home, LK::INFO, "A backup came in (" + std::to_string(core.restore_file.size()) + " bytes): /restore <passphrase> puts it back");
    }
    return answer(r, "200 OK", "{\"ok\":true}");
}

// /update: a page to send a firmware file (its sha256 worked out in the browser, checked again here), and where it goes
static const char UPDATE_PAGE[] = R"(<!DOCTYPE html><meta charset=utf-8><meta name=viewport content="width=device-width"><title>iSekur update</title>
<style>body{font:16px system-ui;background:#111;color:#ddd;max-width:34em;margin:3em auto;padding:0 1em}button{font:inherit;padding:.4em 1em}</style>
<h2>Update the board's firmware</h2><p>The <b>isekur-esp32-n16r8.bin</b> of a release (or <code>build/isekur-esp32.bin</code>). The board checks it,
writes it to its other slot and starts it; if it doesn't run, the board goes back to this one.</p>
<input type=file id=f accept=.bin> <button id=go>Send</button><p id=st></p>
<script>go.onclick=async()=>{const x=f.files[0];if(!x)return;st.textContent='Sending...';const d=await x.arrayBuffer();
const h=[...new Uint8Array(await crypto.subtle.digest('SHA-256',d))].map(b=>b.toString(16).padStart(2,'0')).join('');
const r=await fetch('/update.bin?sha256='+h,{method:'POST',body:d});const j=await r.json().catch(()=>({}));
st.textContent=r.ok?'Sent ('+h.slice(0,12)+'...): the board writes it and starts again; the terminal and the chat say how it went.':(j.error||'Refused')};</script>)";
static esp_err_t get_update(httpd_req_t* r) {
    if (!open_ok(r)) return answer(r, "403 Forbidden", "text/plain", "Log in to the webchat first", 27);
    return answer(r, "200 OK", "text/html", UPDATE_PAGE, sizeof UPDATE_PAGE - 1);
}
static esp_err_t post_update(httpd_req_t* r) {
    if (!open_ok(r) || !same_origin(r)) return answer(r, "403 Forbidden", "{\"error\":\"Log in first\"}");
    char q[200] = "", sha[80] = "";
    httpd_req_get_url_query_str(r, q, sizeof q);
    if (httpd_query_key_value(q, "sha256", sha, sizeof sha) != ESP_OK) return answer(r, "400 Bad Request", "{\"error\":\"No sha256\"}");
    if (r->content_len < 256 || r->content_len > (4u << 20)) return answer(r, "400 Bad Request", "{\"error\":\"Not a firmware (4 MB at most)\"}");
    {
        std::lock_guard<std::recursive_mutex> l(core.mu);
        if (core.ota_busy) return answer(r, "409 Conflict", "{\"error\":\"An update is under way already\"}");
        core.ota_busy = true;
    }
    std::string data(r->content_len, '\0');  // PSRAM
    for (size_t at = 0; at < data.size();) {
        int n = httpd_req_recv(r, &data[at], std::min<size_t>(data.size() - at, 16384));
        if (n == HTTPD_SOCK_ERR_TIMEOUT) continue;
        if (n <= 0) { std::lock_guard<std::recursive_mutex> l(core.mu); core.ota_busy = false; return ESP_FAIL; }
        at += n;
    }
    std::string version, why = ota_check(data, sha, version);
    std::lock_guard<std::recursive_mutex> l(core.mu);
    if (!why.empty()) {
        core.ota_busy = false;
        core.print(core.home, LK::ERROR, "No update: the file sent: " + why);
        return answer(r, "400 Bad Request", "{\"error\":" + json_str(why) + "}");
    }
    core.update_got(std::move(data), sha, "the file sent", true);
    return answer(r, "200 OK", "{\"ok\":true}");
}

// "Chrome on macOS", as iSekur's notes say who logged in
static std::string ua_short(httpd_req_t* r) {
    std::string ua(200, 0);
    if (httpd_req_get_hdr_value_str(r, "User-Agent", &ua[0], ua.size()) != ESP_OK) return "";
    ua.resize(strlen(ua.c_str()));
    auto has = [&](const char* k) { return ua.find(k) != std::string::npos; };
    std::string b = has("Edg/") ? "Edge" : has("OPR/") ? "Opera" : has("Firefox/") || has("FxiOS/") ? "Firefox" : has("Chrome/") || has("CriOS/") ? "Chrome" : has("Safari/") ? "Safari" : "";
    std::string o = has("iPhone") ? "iPhone" : has("iPad") ? "iPad" : has("Android") ? "Android" : has("Mac OS X") ? "macOS" : has("Windows") ? "Windows" : has("CrOS") ? "ChromeOS" : has("Linux") ? "Linux" : "";
    return b.empty() ? o : o.empty() ? b : b + " on " + o;
}
static std::map<std::string, time_t> ws_ips;  // who has the webchat open, and when it was last seen: a browser coming back after 5 minutes is an attach

static esp_err_t ws_before(httpd_req_t* r) {
    if (authed(r) && same_origin(r)) return ESP_OK;
    answer(r, "403 Forbidden", "{}");
    return ESP_FAIL;
}
static esp_err_t ws_after(httpd_req_t* r) {
    int fd = httpd_req_to_sockfd(r);
    std::vector<std::string> snap;
    std::string ip = peer_ip(fd), ua = ua_short(r);
    {
        std::lock_guard<std::recursive_mutex> l(core.mu);
        if (time_t now = time(nullptr); !ws_ips.count(ip) || now - ws_ips[ip] > 300) core.print(core.home, LK::INFO, "\u25b6 Webchat attached: " + ip + (ua.empty() ? "" : ", " + ua));
        ws_ips[ip] = time(nullptr);
        snap = core.web_snapshot();
        clients[fd] = out_first + outbox.size();
        core.cast = cast;
    }
    for (auto& s : snap) if (ws_send(fd, s) != ESP_OK) return ESP_FAIL;
    return ESP_OK;
}
static esp_err_t ws_message(httpd_req_t* r) {
    httpd_ws_frame_t f = {};
    if (httpd_ws_recv_frame(r, &f, 0) != ESP_OK || f.len > 65536) return ESP_FAIL;
    std::string p(f.len, '\0');
    f.payload = (uint8_t*)&p[0];
    if (f.len && httpd_ws_recv_frame(r, &f, f.len) != ESP_OK) return ESP_FAIL;
    if (f.type != HTTPD_WS_TYPE_TEXT || !f.final) return ESP_OK;  // ponytail: browsers send these small messages whole
    std::vector<std::string> back;
    {
        std::lock_guard<std::recursive_mutex> l(core.mu);
        back = core.web_input(p);
    }
    for (auto& s : back) if (ws_send(httpd_req_to_sockfd(r), s) != ESP_OK) return ESP_FAIL;
    return ESP_OK;
}
static void on_close(httpd_handle_t, int fd) {
    {
        std::lock_guard<std::recursive_mutex> l(core.mu);
        clients.erase(fd);
        if (clients.empty()) core.cast = nullptr, out_first += outbox.size(), outbox.clear();
    }
    close(fd);
}

// this board's own certificate, made once. Self-signed: the browser asks the first time
bool certificate(std::string& crt, std::string& key) {
    crt = kept("web_crt"), key = kept("web_key");
    if (!crt.empty() && !key.empty()) return true;
    psa_key_attributes_t a = PSA_KEY_ATTRIBUTES_INIT;
    psa_set_key_type(&a, PSA_KEY_TYPE_ECC_KEY_PAIR(PSA_ECC_FAMILY_SECP_R1)), psa_set_key_bits(&a, 256);
    psa_set_key_usage_flags(&a, PSA_KEY_USAGE_SIGN_HASH | PSA_KEY_USAGE_EXPORT), psa_set_key_algorithm(&a, PSA_ALG_ECDSA(PSA_ALG_ANY_HASH));
    psa_key_id_t id = 0;
    mbedtls_pk_context pk;
    mbedtls_x509write_cert w;
    mbedtls_pk_init(&pk), mbedtls_x509write_crt_init(&w);
    std::string serial = random_bytes(16);
    serial[0] = (serial[0] & 0x7f) | 1;
    std::vector<unsigned char> b(4096);
    bool ok = psa_generate_key(&a, &id) == PSA_SUCCESS && !mbedtls_pk_copy_from_psa(id, &pk);
    if (ok) {
        mbedtls_x509write_crt_set_subject_key(&w, &pk), mbedtls_x509write_crt_set_issuer_key(&w, &pk);
        mbedtls_x509write_crt_set_version(&w, MBEDTLS_X509_CRT_VERSION_3), mbedtls_x509write_crt_set_md_alg(&w, MBEDTLS_MD_SHA256);
        ok = !mbedtls_x509write_crt_set_subject_name(&w, "CN=isekur") && !mbedtls_x509write_crt_set_issuer_name(&w, "CN=isekur") &&
             !mbedtls_x509write_crt_set_serial_raw(&w, (unsigned char*)&serial[0], serial.size()) && !mbedtls_x509write_crt_set_validity(&w, "20260101000000", "20460101000000") &&
             !mbedtls_x509write_crt_set_basic_constraints(&w, 0, -1) && !mbedtls_x509write_crt_pem(&w, b.data(), b.size());
        if (ok) crt = (char*)b.data();
        ok = ok && !mbedtls_pk_write_key_pem(&pk, b.data(), b.size());
        if (ok) key = (char*)b.data();
    }
    mbedtls_x509write_crt_free(&w), mbedtls_pk_free(&pk), psa_destroy_key(id);
    return ok && keep("web_crt", crt) && keep("web_key", key);
}

std::string board_crt, board_key, new_crt, new_key;

// ---- the webchat's certificate: signed by the board's own authority (CA), made once. A device that trusts the CA
// (/web app: install isekur-ca.crt) opens https://board without a warning, so the webchat installs as an app (PWA):
// browsers keep service workers and "Install" from untrusted origins. The bouncer keeps the self-signed one above (its fingerprint)
std::string web_ip, web_host;  // main: what the certificate must name (the Wi-Fi's address, the hostname)
static std::string ca_pem, leaf_ip;  // leaf_ip: the address the running certificate names
static std::string pem_of(mbedtls_x509write_cert& w, std::vector<unsigned char>& b) { return mbedtls_x509write_crt_pem(&w, b.data(), b.size()) ? "" : (char*)b.data(); }
static bool key_gen(mbedtls_pk_context& pk, psa_key_id_t& id) {
    psa_key_attributes_t a = PSA_KEY_ATTRIBUTES_INIT;
    psa_set_key_type(&a, PSA_KEY_TYPE_ECC_KEY_PAIR(PSA_ECC_FAMILY_SECP_R1)), psa_set_key_bits(&a, 256);
    psa_set_key_usage_flags(&a, PSA_KEY_USAGE_SIGN_HASH | PSA_KEY_USAGE_EXPORT), psa_set_key_algorithm(&a, PSA_ALG_ECDSA(PSA_ALG_ANY_HASH));
    return psa_generate_key(&a, &id) == PSA_SUCCESS && !mbedtls_pk_copy_from_psa(id, &pk);
}
static std::string serial_of() { std::string s = random_bytes(16); s[0] = (s[0] & 0x7f) | 1; return s; }
static bool ca_make(std::string& crt, std::string& key) {
    mbedtls_pk_context pk;
    mbedtls_x509write_cert w;
    psa_key_id_t id = 0;
    mbedtls_pk_init(&pk), mbedtls_x509write_crt_init(&w);
    std::vector<unsigned char> b(4096);
    std::string serial = serial_of(), name = "CN=iSekur " + web_host + " CA,O=iSekur";
    bool ok = key_gen(pk, id);
    if (ok) {
        mbedtls_x509write_crt_set_subject_key(&w, &pk), mbedtls_x509write_crt_set_issuer_key(&w, &pk);
        mbedtls_x509write_crt_set_version(&w, MBEDTLS_X509_CRT_VERSION_3), mbedtls_x509write_crt_set_md_alg(&w, MBEDTLS_MD_SHA256);
        ok = !mbedtls_x509write_crt_set_subject_name(&w, name.c_str()) && !mbedtls_x509write_crt_set_issuer_name(&w, name.c_str()) &&
             !mbedtls_x509write_crt_set_serial_raw(&w, (unsigned char*)&serial[0], serial.size()) && !mbedtls_x509write_crt_set_validity(&w, "20260101000000", "20460101000000") &&
             !mbedtls_x509write_crt_set_basic_constraints(&w, 1, 0) && !mbedtls_x509write_crt_set_key_usage(&w, MBEDTLS_X509_KU_KEY_CERT_SIGN | MBEDTLS_X509_KU_CRL_SIGN) &&
             !mbedtls_x509write_crt_set_subject_key_identifier(&w);
        if (ok) crt = pem_of(w, b), ok = !crt.empty();
        if (ok) ok = !mbedtls_pk_write_key_pem(&pk, b.data(), b.size()), key = (char*)b.data();
    }
    mbedtls_x509write_crt_free(&w), mbedtls_pk_free(&pk), psa_destroy_key(id);
    return ok;
}
// the https certificate for ip (and 192.168.4.1, the setup network's) and the hostname: 820 days, as iOS wants at most 825
static bool leaf_make(const std::string& ca_crt, const std::string& ca_key, const std::string& ip, std::string& crt, std::string& key) {
    mbedtls_pk_context pk, cak;
    mbedtls_x509_crt ca;
    mbedtls_x509write_cert w;
    psa_key_id_t id = 0;
    mbedtls_pk_init(&pk), mbedtls_pk_init(&cak), mbedtls_x509_crt_init(&ca), mbedtls_x509write_crt_init(&w);
    std::vector<unsigned char> b(4096);
    char issuer[256] = "";
    bool ok = !mbedtls_x509_crt_parse(&ca, (const unsigned char*)ca_crt.c_str(), ca_crt.size() + 1) &&
              !mbedtls_pk_parse_key(&cak, (const unsigned char*)ca_key.c_str(), ca_key.size() + 1, nullptr, 0) &&
              mbedtls_x509_dn_gets(issuer, sizeof issuer, &ca.subject) > 0 && key_gen(pk, id);
    // the names: IPv4 as its 4 bytes, the rest as DNS names
    std::vector<std::string> ips = {"192.168.4.1"}, names = {web_host, web_host + ".local", web_host + ".lan", web_host + ".home"};
    if (!ip.empty() && ip != ips[0]) ips.insert(ips.begin(), ip);
    std::vector<std::string> raw;
    for (auto& a : ips) { unsigned x[4]; if (sscanf(a.c_str(), "%u.%u.%u.%u", &x[0], &x[1], &x[2], &x[3]) == 4) raw.push_back({(char)x[0], (char)x[1], (char)x[2], (char)x[3]}); }
    std::vector<mbedtls_x509_san_list> san(raw.size() + names.size());
    for (size_t i = 0; i < san.size(); i++) {
        const std::string& v = i < raw.size() ? raw[i] : names[i - raw.size()];
        san[i] = {};
        san[i].node.type = i < raw.size() ? MBEDTLS_X509_SAN_IP_ADDRESS : MBEDTLS_X509_SAN_DNS_NAME;
        san[i].node.san.unstructured_name.p = (unsigned char*)v.data(), san[i].node.san.unstructured_name.len = v.size();
        san[i].next = i + 1 < san.size() ? &san[i + 1] : nullptr;
    }
    static const char srv[] = MBEDTLS_OID_SERVER_AUTH;
    mbedtls_asn1_sequence eku = {};
    eku.buf.tag = MBEDTLS_ASN1_OID, eku.buf.p = (unsigned char*)srv, eku.buf.len = sizeof srv - 1;
    // from yesterday, if the clock is set (NTP); else from the start of 2026
    time_t now = time(nullptr), from = now > 1767225600 ? now - 86400 : 1767225600, to = from + 820LL * 86400;
    char nb[16], na[16];
    struct tm t;
    strftime(nb, sizeof nb, "%Y%m%d%H%M%S", gmtime_r(&from, &t)), strftime(na, sizeof na, "%Y%m%d%H%M%S", gmtime_r(&to, &t));
    std::string serial = serial_of(), subject = "CN=" + web_host + ",O=iSekur";
    if (ok) {
        mbedtls_x509write_crt_set_subject_key(&w, &pk), mbedtls_x509write_crt_set_issuer_key(&w, &cak);
        mbedtls_x509write_crt_set_version(&w, MBEDTLS_X509_CRT_VERSION_3), mbedtls_x509write_crt_set_md_alg(&w, MBEDTLS_MD_SHA256);
        ok = !mbedtls_x509write_crt_set_subject_name(&w, subject.c_str()) && !mbedtls_x509write_crt_set_issuer_name(&w, issuer) &&
             !mbedtls_x509write_crt_set_serial_raw(&w, (unsigned char*)&serial[0], serial.size()) && !mbedtls_x509write_crt_set_validity(&w, nb, na) &&
             !mbedtls_x509write_crt_set_basic_constraints(&w, 0, -1) && !mbedtls_x509write_crt_set_key_usage(&w, MBEDTLS_X509_KU_DIGITAL_SIGNATURE) &&
             !mbedtls_x509write_crt_set_ext_key_usage(&w, &eku) && !mbedtls_x509write_crt_set_subject_alternative_name(&w, san.data()) &&
             !mbedtls_x509write_crt_set_subject_key_identifier(&w) && !mbedtls_x509write_crt_set_authority_key_identifier(&w);
        if (ok) crt = pem_of(w, b), ok = !crt.empty();
        if (ok) ok = !mbedtls_pk_write_key_pem(&pk, b.data(), b.size()), key = (char*)b.data();
    }
    mbedtls_x509write_crt_free(&w), mbedtls_pk_free(&pk), mbedtls_pk_free(&cak), mbedtls_x509_crt_free(&ca), psa_destroy_key(id);
    return ok;
}
// whether crt names ip and is good for 30 days more (when the clock knows)
static bool leaf_fits(const std::string& crt, const std::string& ip) {
    mbedtls_x509_crt x;
    mbedtls_x509_crt_init(&x);
    bool ok = !mbedtls_x509_crt_parse(&x, (const unsigned char*)crt.c_str(), crt.size() + 1) && x.ext_types & MBEDTLS_X509_EXT_SUBJECT_ALT_NAME;
    if (ok && !ip.empty()) {
        unsigned v[4] = {};
        sscanf(ip.c_str(), "%u.%u.%u.%u", &v[0], &v[1], &v[2], &v[3]);
        bool named = false;
        for (const mbedtls_x509_sequence* s = &x.subject_alt_names; s && !named; s = s->next)
            if (s->buf.len == 4 && (s->buf.tag & MBEDTLS_ASN1_TAG_VALUE_MASK) == MBEDTLS_X509_SAN_IP_ADDRESS)
                named = s->buf.p[0] == v[0] && s->buf.p[1] == v[1] && s->buf.p[2] == v[2] && s->buf.p[3] == v[3];
        ok = named;
    }
    if (ok && time(nullptr) > 1767225600) {
        time_t soon = time(nullptr) + 30 * 86400;
        struct tm t;
        gmtime_r(&soon, &t);
        mbedtls_x509_time s = {t.tm_year + 1900, t.tm_mon + 1, t.tm_mday, t.tm_hour, t.tm_min, t.tm_sec};
        ok = (x.valid_to.year != s.year ? x.valid_to.year > s.year : x.valid_to.mon != s.mon ? x.valid_to.mon > s.mon : x.valid_to.day > s.day);
    }
    mbedtls_x509_crt_free(&x);
    return ok;
}
// the CA (made once), then the https certificate, made again when the address it names is not the board's any more
static bool web_cert(std::string& crt, std::string& key) {
    std::string cak = kept("web_ca_key");
    ca_pem = kept("web_ca_crt");
    if ((ca_pem.empty() || cak.empty()) && !(ca_make(ca_pem, cak) && keep("web_ca_crt", ca_pem) && keep("web_ca_key", cak))) return false;
    crt = kept("web_leaf_crt"), key = kept("web_leaf_key");
    if (crt.empty() || key.empty() || !leaf_fits(crt, web_ip)) {
        if (!leaf_make(ca_pem, cak, web_ip, crt, key) || !keep("web_leaf_crt", crt) || !keep("web_leaf_key", key)) return false;
        ESP_LOGI(TAG, "the webchat's certificate names %s and %s now", web_ip.empty() ? "192.168.4.1" : web_ip.c_str(), web_host.c_str());
    }
    leaf_ip = web_ip;
    return true;
}
static esp_err_t get_ca(httpd_req_t* r) {  // public: what a device installs to trust the webchat
    httpd_resp_set_hdr(r, "Content-Disposition", "attachment; filename=\"isekur-ca.crt\"");
    return answer(r, "200 OK", "application/x-x509-ca-cert", ca_pem.data(), ca_pem.size());
}

// a restored certificate: used only if it reads and its key is its own (else a bad file would leave no webchat); flash from main
bool board_cert_check(const std::string& crt, const std::string& key) {
    mbedtls_x509_crt x;
    mbedtls_pk_context pk;
    mbedtls_x509_crt_init(&x), mbedtls_pk_init(&pk);
    bool ok = !mbedtls_x509_crt_parse(&x, (const unsigned char*)crt.c_str(), crt.size() + 1) &&
              !mbedtls_pk_parse_key(&pk, (const unsigned char*)key.c_str(), key.size() + 1, nullptr, 0) && !mbedtls_pk_check_pair(&x.pk, &pk);
    mbedtls_x509_crt_free(&x), mbedtls_pk_free(&pk);
    return ok;
}
void board_cert_keep() {  // main task: what /restore left
    std::string c, k;
    {
        std::lock_guard<std::recursive_mutex> l(core.mu);
        c.swap(new_crt), k.swap(new_key);
    }
    if (!c.empty() && keep("web_crt", c) && keep("web_key", k)) ESP_LOGI(TAG, "the backup's certificate is the board's now");
}
void board_cert_load() {
    if (!certificate(board_crt, board_key)) { ESP_LOGE(TAG, "no certificate"); return; }
    mbedtls_x509_crt x;
    mbedtls_x509_crt_init(&x);
    if (!mbedtls_x509_crt_parse(&x, (const unsigned char*)board_crt.c_str(), board_crt.size() + 1)) {
        std::string h = sha256(std::string((const char*)x.raw.p, x.raw.len)), fp;
        char b[4];
        for (unsigned char ch : h) snprintf(b, sizeof b, "%02x", ch), fp += b;
        std::lock_guard<std::recursive_mutex> l(core.mu);
        core.cert_fp = fp;
    }
    mbedtls_x509_crt_free(&x);
}

static int web_port = 0;  // the port it listens on, while it does
// port 80: everything to https, so an address typed without https:// (the setup network's, on a phone) still opens the page
static httpd_handle_t plain;
static esp_err_t get_ca(httpd_req_t* r);
static esp_err_t to_https(httpd_req_t* r) {
    if (!strcmp(r->uri, "/isekur-ca.crt")) return get_ca(r);  // over plain http too: a device fetches it before it trusts https
    char host[64] = "";
    httpd_req_get_hdr_value_str(r, "Host", host, sizeof host);
    std::string h = host;
    if (h.empty() || h.find_first_of("/\\\"<> ") != std::string::npos) h = "192.168.4.1";
    if (h[0] != '[' && h.find(':') != std::string::npos) h.resize(h.find(':'));  // the port asked for is 80's
    std::string to = "https://" + h + (web_port == 443 ? "" : ":" + std::to_string(web_port)) + "/";
    httpd_resp_set_status(r, "301 Moved Permanently");
    httpd_resp_set_hdr(r, "Location", to.c_str());
    return httpd_resp_send(r, nullptr, 0);
}
static void plain_start(bool on) {
    if (!on || plain) {
        if (!on && plain) httpd_stop(plain), plain = nullptr;
        return;
    }
    httpd_config_t c = HTTPD_DEFAULT_CONFIG();
    c.server_port = 80, c.ctrl_port = ESP_HTTPD_DEF_CTRL_PORT + 2,  /* +1: the https one's */ c.max_open_sockets = 2, c.max_uri_handlers = 1, c.stack_size = 3072;
    c.task_caps = MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT, c.uri_match_fn = httpd_uri_match_wildcard, c.lru_purge_enable = true;
    if (httpd_start(&plain, &c) != ESP_OK) { plain = nullptr; return; }
    httpd_uri_t u = {};
    u.uri = "/*", u.method = HTTP_GET, u.handler = to_https;
    httpd_register_uri_handler(plain, &u);
}
std::string web_state() {
    std::lock_guard<std::recursive_mutex> l(core.mu);
    if (!server) return "";
    size_t n = clients.size();
    return "listening on https port " + std::to_string(web_port) + ", " + std::to_string(n) + (n == 1 ? " browser" : " browsers");
}

void web_logout() {
    std::lock_guard<std::recursive_mutex> l(core.mu);
    logins.clear(), logins_gen++;
    for (auto& c : clients) httpd_sess_trigger_close(server, c.first);
}
void web_start(bool on) {
    if (!on) {
        httpd_handle_t h;
        {
            std::lock_guard<std::recursive_mutex> l(core.mu);
            h = server, core.cast = nullptr;
        }
        if (h) httpd_ssl_stop(h);
        plain_start(false);
        std::lock_guard<std::recursive_mutex> l(core.mu);
        server = nullptr, clients.clear(), out_first += outbox.size(), outbox.clear(), queued = false;
        if (h) ESP_LOGI(TAG, "stopped");
        return;
    }
    int& port = web_port;
    int want;
    {
        std::lock_guard<std::recursive_mutex> l(core.mu);
        want = atoi(core.opt("web", "port").c_str());
    }
    if (server && port == want && leaf_ip == web_ip) return;
    if (server) web_start(false);  // web.port changed: the listener moves
    port = want;
    static std::string crt, key;
    if (!web_cert(crt, key)) { ESP_LOGE(TAG, "no certificate"); return; }
    httpd_ssl_config_t c = HTTPD_SSL_CONFIG_DEFAULT();
    c.servercert = (const uint8_t*)crt.c_str(), c.servercert_len = crt.size() + 1;
    c.prvtkey_pem = (const uint8_t*)key.c_str(), c.prvtkey_len = key.size() + 1;
    c.port_secure = port, c.httpd.max_open_sockets = 7, c.httpd.max_uri_handlers = 26, c.httpd.max_resp_headers = 10, c.httpd.stack_size = 16384;
    c.httpd.close_fn = on_close, c.httpd.keep_alive_enable = true, c.httpd.keep_alive_idle = 30, c.httpd.keep_alive_interval = 10, c.httpd.keep_alive_count = 4;
    // ponytail: one task serves everybody, so a client that connects and says nothing holds the rest up for these 2 s; a task per connection if that ever hurts
    c.httpd.recv_wait_timeout = 2, c.tls_handshake_timeout_ms = 1500;
    httpd_handle_t h = nullptr;
    if (esp_err_t e = httpd_ssl_start(&h, &c); e != ESP_OK) { ESP_LOGE(TAG, "can't start: %s", esp_err_to_name(e)); return; }
    { std::lock_guard<std::recursive_mutex> l(core.mu); server = h; }
    auto add = [&](const char* uri, httpd_method_t m, esp_err_t (*f)(httpd_req_t*)) {
        httpd_uri_t u = {};
        u.uri = uri, u.method = m, u.handler = f;
        if (f == ws_message) u.is_websocket = true, u.ws_pre_handshake_cb = ws_before, u.ws_post_handshake_cb = ws_after;
        ESP_ERROR_CHECK(httpd_register_uri_handler(h, &u));
    };
    add("/", HTTP_GET, get_page), add("/favicon.ico", HTTP_GET, get_favicon), add("/favicon-32.png", HTTP_GET, get_favicon);
    add("/icon-192.png", HTTP_GET, get_icon), add("/apple-touch-icon.png", HTTP_GET, get_apple), add("/icon-512.png", HTTP_GET, get_big), add("/icon-maskable-512.png", HTTP_GET, get_mask), add("/manifest.json", HTTP_GET, get_manifest), add("/sw.js", HTTP_GET, get_sw);
    add("/session", HTTP_GET, get_session), add("/login", HTTP_POST, post_login), add("/logout", HTTP_POST, post_logout), add("/ws", HTTP_GET, ws_message), add("/upload", HTTP_POST, post_upload);
    add("/backup.isebak", HTTP_GET, get_backup), add("/restore.isebak", HTTP_POST, post_restore);
    add("/update", HTTP_GET, get_update), add("/update.bin", HTTP_POST, post_update);
    add("/isekur-ca.crt", HTTP_GET, get_ca), add("/scan", HTTP_GET, get_scan), add("/setup", HTTP_GET, get_setup), add("/setup", HTTP_POST, post_setup);
    plain_start(web_port != 80);
    ESP_LOGI(TAG, "webchat on port %d", port);
    if (!web_ip.empty()) { std::lock_guard<std::recursive_mutex> l(core.mu); core.info_note(core.home, "Webchat on https://" + web_ip + (port == 443 ? "" : ":" + std::to_string(port))); }
}
