// The SSH server: each login gets the terminal screen (tui.cpp) of the running client.
#include "board.h"
#include <atomic>
#include <sys/socket.h>
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include <libssh/callbacks.h>
#include <libssh/libssh.h>
#include <libssh/server.h>

static const char* TAG = "ssh";
static const int MAX_SESSIONS = 3;
static std::atomic<int> sessions{0};
std::string ssh_fingerprint;

struct Term {
    std::string ip, in;  // in: keys not handled yet
    int cols = 80, rows = 24, tries = 0;
    bool authed = false, shell = false, resized = false, exec = false;
    std::string cmd, user;  // an exec's command (ssh-copy-id's, or its "exit" probe); who logged in
    ssh_channel ch = nullptr;
    ssh_channel_callbacks_struct ccb = {};
};

static int on_password(ssh_session, const char* user, const char* pass, void* u) {
    Term* t = (Term*)u;
    if (++t->tries > 3) return SSH_AUTH_DENIED;
    t->authed = login_ok(user, pass, t->ip);
    if (t->authed) t->user = user;
    ESP_LOGI(TAG, "login %s from %s", t->authed ? "accepted" : "refused", t->ip.c_str());
    return t->authed ? SSH_AUTH_SUCCESS : SSH_AUTH_DENIED;
}
// a key from /login keys (ssh-copy-id put it there), for the login's user: no password
static int on_pubkey(ssh_session, const char* user, ssh_key k, char state, void* u) {
    Term* t = (Term*)u;
    char* b64 = nullptr;
    if (ssh_pki_export_pubkey_base64(k, &b64) != SSH_OK) return SSH_AUTH_DENIED;
    std::string type = ssh_key_type_to_char(ssh_key_type(k)) ? ssh_key_type_to_char(ssh_key_type(k)) : "", key = b64;
    ssh_string_free_char(b64);
    bool ok;
    {
        std::lock_guard<std::recursive_mutex> l(core.mu);
        ok = core.cfg["login"]["user"] == user && core.ssh_key_ok(type, key);
    }
    if (!ok || state == SSH_PUBLICKEY_STATE_NONE) return ok ? SSH_AUTH_SUCCESS : SSH_AUTH_DENIED;  // NONE: "would this key do?"
    if (state != SSH_PUBLICKEY_STATE_VALID) return SSH_AUTH_DENIED;
    t->authed = true, t->user = user;
    ESP_LOGI(TAG, "login accepted from %s (key)", t->ip.c_str());
    return SSH_AUTH_SUCCESS;
}
static int on_exec(ssh_session, ssh_channel, const char* cmd, void* u) {
    Term* t = (Term*)u;
    t->cmd = cmd ? cmd : "", t->exec = true;
    return 0;
}
static int on_data(ssh_session, ssh_channel, void* d, uint32_t n, int, void* u) {
    Term* t = (Term*)u;
    if (t->in.size() < 65536) t->in.append((char*)d, n);
    return n;
}
static int on_pty(ssh_session, ssh_channel, const char*, int w, int h, int, int, void* u) {
    Term* t = (Term*)u;
    t->cols = w, t->rows = h, t->resized = true;
    return 0;
}
static int on_resize(ssh_session s, ssh_channel c, int w, int h, int x, int y, void* u) { return on_pty(s, c, "", w, h, x, y, u); }
static int on_shell(ssh_session, ssh_channel, void* u) { ((Term*)u)->shell = true; return 0; }
static ssh_channel on_open(ssh_session s, void* u) {
    Term* t = (Term*)u;
    if (!t->authed || t->ch) return nullptr;  // one terminal a connection; no forwarding or sftp; exec only for ssh-copy-id
    if (!(t->ch = ssh_channel_new(s))) return nullptr;
    t->ccb.userdata = t;
    t->ccb.channel_data_function = on_data;
    t->ccb.channel_pty_request_function = on_pty;
    t->ccb.channel_pty_window_change_function = on_resize;
    t->ccb.channel_shell_request_function = on_shell;
    t->ccb.channel_exec_request_function = on_exec;
    ssh_callbacks_init(&t->ccb);
    ssh_set_channel_callbacks(t->ch, &t->ccb);
    return t->ch;
}

static bool put(ssh_channel ch, const std::string& s) {
    for (size_t at = 0; at < s.size();) {
        int n = ssh_channel_write(ch, s.data() + at, std::min<size_t>(s.size() - at, 8192));
        if (n <= 0) return false;
        at += n;
    }
    return true;
}

static void serve(ssh_session s) {
    Term t;
    t.ip = peer_ip(ssh_get_fd(s));
    long to = 15;
    ssh_options_set(s, SSH_OPTIONS_TIMEOUT, &to);
    int on = 1, idle = 60, every = 15, count = 4;  // a client that vanished gives its place back
    setsockopt(ssh_get_fd(s), SOL_SOCKET, SO_KEEPALIVE, &on, sizeof on);
    setsockopt(ssh_get_fd(s), IPPROTO_TCP, TCP_KEEPIDLE, &idle, sizeof idle);
    setsockopt(ssh_get_fd(s), IPPROTO_TCP, TCP_KEEPINTVL, &every, sizeof every);
    setsockopt(ssh_get_fd(s), IPPROTO_TCP, TCP_KEEPCNT, &count, sizeof count);
    setsockopt(ssh_get_fd(s), IPPROTO_TCP, TCP_NODELAY, &on, sizeof on);
    ssh_server_callbacks_struct scb = {};
    scb.userdata = &t;
    scb.auth_password_function = on_password;
    scb.auth_pubkey_function = on_pubkey;
    scb.channel_open_request_session_function = on_open;
    ssh_callbacks_init(&scb);
    ssh_set_server_callbacks(s, &scb);
    ssh_set_auth_methods(s, SSH_AUTH_METHOD_PASSWORD | SSH_AUTH_METHOD_PUBLICKEY);
    if (ssh_handle_key_exchange(s) != SSH_OK) { ESP_LOGW(TAG, "%s: %s", t.ip.c_str(), ssh_get_error(s)); return; }
    ssh_event ev = ssh_event_new();
    if (!ev) return;
    ssh_event_add_session(ev, s);
    bool ok = true;
    for (long long until = core.now_ms() + 60000; ok && !t.shell && !t.exec;)
        ok = ssh_event_dopoll(ev, 500) != SSH_ERROR && t.tries <= 3 && core.now_ms() < until;
    if (ok && t.exec) {  // no shell here: ssh-copy-id's command (keys on stdin, to its EOF) and its "exit" probe are all it takes
        int code = 1;
        std::string say;
        if (t.cmd.find("authorized_keys") != std::string::npos) {
            for (long long until = core.now_ms() + 30000; ok && !ssh_channel_is_eof(t.ch) && core.now_ms() < until;) ok = ssh_event_dopoll(ev, 200) != SSH_ERROR;
            int added = 0;
            for (auto& line : split(t.in, '\n')) {
                std::string l = trim(line), type = word(l), b64 = word(l);
                if (type.empty() || type[0] == '#') continue;
                ssh_key k = nullptr;  // one libssh can read, or it could never log in
                bool good = ssh_pki_import_pubkey_base64(b64.c_str(), ssh_key_type_from_name(type.c_str()), &k) == SSH_OK;
                ssh_key_free(k);
                std::lock_guard<std::recursive_mutex> lk(core.mu);
                std::string e = good ? core.ssh_key_add(line) : type + " keys don't work here";
                if (e.empty()) added++, core.print(core.home, LK::INFO, "SSH key added from " + t.ip + ": " + type + " " + trim(l) + " (/login keys)");
                else say += e + "\r\n";
            }
            code = added || say.empty() ? 0 : 1;
        } else if (t.cmd == "exit" || t.cmd == "true") code = 0;
        else say = "This is iSekur on a board: no shell, no commands. ssh in alone for its screen.\r\n";
        if (!say.empty()) ssh_channel_write_stderr(t.ch, say.data(), say.size());
        ssh_channel_request_send_exit_status(t.ch, code), ssh_channel_send_eof(t.ch);
        // the client closes once it has the status; only then this end, or it may miss it (ssh-copy-id then says it failed)
        for (long long until = core.now_ms() + 3000; !ssh_channel_is_closed(t.ch) && core.now_ms() < until && ssh_event_dopoll(ev, 100) != SSH_ERROR;) {}
        if (!ssh_channel_is_closed(t.ch)) ssh_channel_close(t.ch);
        ok = false;
    }
    if (ok) {
        Tui tui(core);
        {
            std::lock_guard<std::recursive_mutex> l(core.mu);
            static bool hinted = false;  // as iSekur's: who attached, and once, how to leave it running
            core.print(core.home, LK::INFO, "\u25b6 Attached: " + t.user + ", ssh from " + t.ip);
            if (!hinted) core.print(core.home, LK::INFO, "Alt+D (Option+D on a Mac) or /detach leaves iSekur running in the background"), hinted = true;
            if (core.lock_on() && !core.locked) core.set_lock(true);  // /lock: on every attach
        }
        ok = put(t.ch, Tui::enter());
        t.resized = true;
        while (ok && !tui.quit) {
            std::string out;
            {
                std::lock_guard<std::recursive_mutex> l(core.mu);
                if (t.resized) tui.resize(t.cols, t.rows), t.resized = false;
                if (!t.in.empty()) tui.input(t.in.data(), t.in.size()), t.in.clear();
                out = tui.render();
            }
            ok = (out.empty() || put(t.ch, out)) && ssh_channel_is_open(t.ch) && !ssh_channel_is_eof(t.ch) && ssh_event_dopoll(ev, 50) != SSH_ERROR;
        }
        if (ok) put(t.ch, Tui::leave() + "Detached: iSekur stays connected.\r\n"), ssh_channel_request_send_exit_status(t.ch, 0), ssh_channel_send_eof(t.ch), ssh_channel_close(t.ch);
    }
    ssh_event_remove_session(ev, s);
    ssh_event_free(ev);
    if (t.ch) ssh_remove_channel_callbacks(t.ch, &t.ccb);  // t goes before the session does
    ssh_set_server_callbacks(s, nullptr);
}

static void session_task(void* arg) {
    ssh_session s = (ssh_session)arg;
    serve(s);
    ssh_disconnect(s), ssh_free(s);
    sessions--;
    finish();
}

static void listen_task(void* arg) {
    ssh_bind b = (ssh_bind)arg;
    for (;;) {
        ssh_session s = ssh_new();
        if (!s) { vTaskDelay(pdMS_TO_TICKS(1000)); continue; }
        if (ssh_bind_accept(b, s) != SSH_OK) { ssh_free(s), vTaskDelay(pdMS_TO_TICKS(200)); continue; }
        if (sessions >= MAX_SESSIONS) { ssh_disconnect(s), ssh_free(s); continue; }
        sessions++;
        if (!spawn(session_task, "ssh", 65536, s))  // the ML-KEM key exchange (post-quantum) takes ~40 KB of stack: PSRAM
        sessions--, ssh_disconnect(s), ssh_free(s);
    }
}

void ssh_start() {
    ssh_init();
    std::string key = kept("ssh_key");
    ssh_key k = nullptr;
    if (key.empty()) {  // the first start: this board's own key
        char* pem = nullptr;
        if (ssh_pki_generate_key(SSH_KEYTYPE_ED25519, nullptr, &k) != SSH_OK || ssh_pki_export_privkey_base64(k, nullptr, nullptr, nullptr, &pem) != SSH_OK) { ESP_LOGE(TAG, "no host key"); return; }
        key = pem;
        ssh_string_free_char(pem);
        keep("ssh_key", key);
    } else if (ssh_pki_import_privkey_base64(key.c_str(), nullptr, nullptr, nullptr, &k) != SSH_OK) { ESP_LOGE(TAG, "the host key can't be read"); return; }
    unsigned char* h = nullptr;
    size_t n = 0;
    if (ssh_get_publickey_hash(k, SSH_PUBLICKEY_HASH_SHA256, &h, &n) == SSH_OK) {
        char* f = ssh_get_fingerprint_hash(SSH_PUBLICKEY_HASH_SHA256, h, n);
        if (f) ssh_fingerprint = f, ssh_string_free_char(f);
        ssh_clean_pubkey_hash(&h);
    }
    ssh_key_free(k);
    ssh_bind b = ssh_bind_new();
    bool no = false;
    ssh_bind_options_set(b, SSH_BIND_OPTIONS_PROCESS_CONFIG, &no);
    ssh_bind_options_set(b, SSH_BIND_OPTIONS_BINDADDR, "0.0.0.0");
    std::string port;
    {
        std::lock_guard<std::recursive_mutex> l(core.mu);
        port = core.opt("ssh", "port");
    }
    ssh_bind_options_set(b, SSH_BIND_OPTIONS_BINDPORT_STR, port.c_str());
    if (ssh_bind_options_set(b, SSH_BIND_OPTIONS_IMPORT_KEY_STR, key.c_str()) != SSH_OK || ssh_bind_listen(b) != SSH_OK) { ESP_LOGE(TAG, "%s", ssh_get_error(b)); return; }
    ESP_LOGI(TAG, "listening on port %s, host key %s", port.c_str(), ssh_fingerprint.c_str());
    spawn(listen_task, "sshd", 16384, b);
}
