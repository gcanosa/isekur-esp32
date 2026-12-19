// /e2e: iSekur's encrypted chat, the same on the wire, so an ESP32 and a full iSekur talk to each other.
// key = scrypt(password, salt, N 2^15, r 8, p 1); lines are AES-256-GCM, "+iSE2 " b64(nonce | ciphertext | tag), the AAD naming the sender
// (a query: "i" or "r", who invited; a channel: "#chan nick"). Queries agree on a key with CTCP ISEKUR-E2E, -OK, -ACK, -BAD, -OFF;
// a channel's key is the password's, salt "isekur-chan:#chan". Keys stay in memory, but a channel's in autojoin goes in e2e_keys, as iSekur does.
// ponytail: password only, no forward secrecy, as iSekur.
#include "irc.h"
#include <algorithm>
#include <cstring>
#ifdef ESP_PLATFORM
#include "esp_random.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "psa/crypto.h"
#else
#include <openssl/evp.h>
#include <openssl/hmac.h>
#include <openssl/rand.h>
#endif

static const char* OK_TOKEN = "isekur-e2e-ok";
static const char* ACK_TOKEN = "isekur-e2e-ack";
static const char* OFF_TOKEN = "isekur-e2e-off";

// ---- the primitives: PSA on the board, OpenSSL for the tests on a PC ------------------------
static std::string rnd(size_t n) {
    std::string s(n, '\0');
#ifdef ESP_PLATFORM
    esp_fill_random(&s[0], n);
#else
    if (RAND_bytes((unsigned char*)&s[0], (int)n) != 1) abort();
#endif
    return s;
}
static std::string hmac(const std::string& key, const std::string& msg) {  // SHA-256; "" if it failed
    unsigned char out[32];
#ifdef ESP_PLATFORM
    psa_key_attributes_t a = PSA_KEY_ATTRIBUTES_INIT;
    psa_set_key_type(&a, PSA_KEY_TYPE_HMAC), psa_set_key_usage_flags(&a, PSA_KEY_USAGE_SIGN_MESSAGE), psa_set_key_algorithm(&a, PSA_ALG_HMAC(PSA_ALG_SHA_256));
    psa_key_id_t id = 0;
    size_t n = 0;
    if (key.empty() || psa_import_key(&a, (const uint8_t*)key.data(), key.size(), &id) != PSA_SUCCESS) return "";
    bool ok = psa_mac_compute(id, PSA_ALG_HMAC(PSA_ALG_SHA_256), (const uint8_t*)msg.data(), msg.size(), out, sizeof out, &n) == PSA_SUCCESS;
    psa_destroy_key(id);
    if (!ok) return "";
#else
    unsigned n = 0;
    if (!HMAC(EVP_sha256(), key.data(), (int)key.size(), (const unsigned char*)msg.data(), msg.size(), out, &n)) return "";
#endif
    return std::string((char*)out, 32);
}
std::string hmac256(const std::string& key, const std::string& msg) { return hmac(key, msg); }
std::string rnd_bytes(size_t n) { return rnd(n); }
std::string sha256(const std::string& msg) {
    unsigned char out[32];
#ifdef ESP_PLATFORM
    size_t n = 0;
    if (psa_hash_compute(PSA_ALG_SHA_256, (const uint8_t*)msg.data(), msg.size(), out, sizeof out, &n) != PSA_SUCCESS) return "";
#else
    unsigned n = 0;
    if (!EVP_Digest(msg.data(), msg.size(), out, &n, EVP_sha256(), nullptr)) return "";
#endif
    return std::string((char*)out, 32);
}
std::string pbkdf2_sha256(const std::string& pass, const std::string& salt, uint32_t iter) {  // one 32-byte block, as SCRAM wants; "" if it failed
#ifdef ESP_PLATFORM
    psa_key_attributes_t a = PSA_KEY_ATTRIBUTES_INIT;  // the key goes in once, not every round
    psa_set_key_type(&a, PSA_KEY_TYPE_HMAC), psa_set_key_usage_flags(&a, PSA_KEY_USAGE_SIGN_MESSAGE), psa_set_key_algorithm(&a, PSA_ALG_HMAC(PSA_ALG_SHA_256));
    psa_key_id_t id = 0;
    if (pass.empty() || psa_import_key(&a, (const uint8_t*)pass.data(), pass.size(), &id) != PSA_SUCCESS) return "";
    std::string in = salt + std::string("\0\0\0\1", 4), out(32, '\0');
    uint8_t d[32];
    size_t n;
    bool ok = true;
    for (uint32_t i = 0; i < iter && ok; i++) {
        ok = psa_mac_compute(id, PSA_ALG_HMAC(PSA_ALG_SHA_256), (const uint8_t*)in.data(), in.size(), d, sizeof d, &n) == PSA_SUCCESS;
        in.assign((char*)d, 32);
        for (int k = 0; k < 32; k++) out[k] ^= d[k];
        if (i % 1000 == 999) vTaskDelay(1);
    }
    psa_destroy_key(id);
    return ok ? out : "";
#else
    std::string u = hmac(pass, salt + std::string("\0\0\0\1", 4)), t = u;
    for (uint32_t i = 1; i < iter && !u.empty(); i++) {
        u = hmac(pass, u);
        for (size_t k = 0; k < u.size(); k++) t[k] ^= u[k];
    }
    return u.empty() ? "" : t;
#endif
}
static bool gcm(bool seal, const std::string& key, const std::string& nonce, const std::string& aad, const std::string& in, std::string& out) {  // seal: in -> ct|tag; else ct|tag -> plain
    if (key.size() != 32 || (!seal && in.size() < 16)) return false;
#ifdef ESP_PLATFORM
    psa_key_attributes_t a = PSA_KEY_ATTRIBUTES_INIT;
    psa_set_key_type(&a, PSA_KEY_TYPE_AES), psa_set_key_bits(&a, 256), psa_set_key_usage_flags(&a, PSA_KEY_USAGE_ENCRYPT | PSA_KEY_USAGE_DECRYPT), psa_set_key_algorithm(&a, PSA_ALG_GCM);
    psa_key_id_t id = 0;
    if (psa_import_key(&a, (const uint8_t*)key.data(), 32, &id) != PSA_SUCCESS) return false;
    out.assign(in.size() + 16, '\0');
    size_t n = 0;
    auto f = seal ? psa_aead_encrypt : psa_aead_decrypt;
    bool ok = f(id, PSA_ALG_GCM, (const uint8_t*)nonce.data(), nonce.size(), (const uint8_t*)aad.data(), aad.size(), (const uint8_t*)in.data(), in.size(), (uint8_t*)&out[0], out.size(), &n) == PSA_SUCCESS;
    psa_destroy_key(id);
    out.resize(ok ? n : 0);
    return ok;
#else
    EVP_CIPHER_CTX* x = EVP_CIPHER_CTX_new();
    int n = 0, m = 0;
    std::string body = seal ? in : in.substr(0, in.size() - 16), tag = seal ? std::string(16, '\0') : in.substr(in.size() - 16);
    out.assign(body.size() + 16, '\0');
    auto K = (const unsigned char*)key.data(), N = (const unsigned char*)nonce.data(), A = (const unsigned char*)aad.data(), B = (const unsigned char*)body.data();
    bool ok = seal ? EVP_EncryptInit_ex(x, EVP_aes_256_gcm(), nullptr, K, N) == 1 && EVP_EncryptUpdate(x, nullptr, &n, A, (int)aad.size()) == 1 &&
                         EVP_EncryptUpdate(x, (unsigned char*)&out[0], &n, B, (int)body.size()) == 1 && EVP_EncryptFinal_ex(x, (unsigned char*)&out[0] + n, &m) == 1 &&
                         EVP_CIPHER_CTX_ctrl(x, EVP_CTRL_GCM_GET_TAG, 16, &out[body.size()]) == 1
                   : EVP_DecryptInit_ex(x, EVP_aes_256_gcm(), nullptr, K, N) == 1 && EVP_DecryptUpdate(x, nullptr, &n, A, (int)aad.size()) == 1 &&
                         EVP_DecryptUpdate(x, (unsigned char*)&out[0], &n, B, (int)body.size()) == 1 && EVP_CIPHER_CTX_ctrl(x, EVP_CTRL_GCM_SET_TAG, 16, &tag[0]) == 1 &&
                         EVP_DecryptFinal_ex(x, (unsigned char*)&out[0] + n, &m) == 1;
    EVP_CIPHER_CTX_free(x);
    out.resize(ok ? (seal ? body.size() + 16 : body.size()) : 0);
    return ok;
#endif
}

// ---- scrypt (RFC 7914) in 4 MB instead of 32 --------------------------------------------------
// ROMix keeps every 8th of its N blocks and works the others out again from the one before when it needs them:
// the same key, about 4x the work. ponytail: a few seconds on the board, in a task of its own
static void salsa8(uint32_t B[16]) {
    uint32_t x[16];
    memcpy(x, B, sizeof x);
    auto R = [](uint32_t a, int b) { return (a << b) | (a >> (32 - b)); };
    for (int i = 0; i < 8; i += 2) {
        x[4] ^= R(x[0] + x[12], 7), x[8] ^= R(x[4] + x[0], 9), x[12] ^= R(x[8] + x[4], 13), x[0] ^= R(x[12] + x[8], 18);
        x[9] ^= R(x[5] + x[1], 7), x[13] ^= R(x[9] + x[5], 9), x[1] ^= R(x[13] + x[9], 13), x[5] ^= R(x[1] + x[13], 18);
        x[14] ^= R(x[10] + x[6], 7), x[2] ^= R(x[14] + x[10], 9), x[6] ^= R(x[2] + x[14], 13), x[10] ^= R(x[6] + x[2], 18);
        x[3] ^= R(x[15] + x[11], 7), x[7] ^= R(x[3] + x[15], 9), x[11] ^= R(x[7] + x[3], 13), x[15] ^= R(x[11] + x[7], 18);
        x[1] ^= R(x[0] + x[3], 7), x[2] ^= R(x[1] + x[0], 9), x[3] ^= R(x[2] + x[1], 13), x[0] ^= R(x[3] + x[2], 18);
        x[6] ^= R(x[5] + x[4], 7), x[7] ^= R(x[6] + x[5], 9), x[4] ^= R(x[7] + x[6], 13), x[5] ^= R(x[4] + x[7], 18);
        x[11] ^= R(x[10] + x[9], 7), x[8] ^= R(x[11] + x[10], 9), x[9] ^= R(x[8] + x[11], 13), x[10] ^= R(x[9] + x[8], 18);
        x[12] ^= R(x[15] + x[14], 7), x[13] ^= R(x[12] + x[15], 9), x[14] ^= R(x[13] + x[12], 13), x[15] ^= R(x[14] + x[13], 18);
    }
    for (int i = 0; i < 16; i++) B[i] += x[i];
}
static void blockmix(uint32_t* B, uint32_t* Y, size_t r) {
    uint32_t X[16];
    memcpy(X, B + (2 * r - 1) * 16, sizeof X);
    for (size_t i = 0; i < 2 * r; i++) {
        for (int k = 0; k < 16; k++) X[k] ^= B[i * 16 + k];
        salsa8(X);
        memcpy(Y + i * 16, X, sizeof X);
    }
    for (size_t i = 0; i < r; i++) memcpy(B + i * 16, Y + 2 * i * 16, 64), memcpy(B + (i + r) * 16, Y + (2 * i + 1) * 16, 64);
}
static std::string pbkdf2_1(const std::string& pass, const std::string& salt, size_t len) {  // one iteration, as scrypt uses it
    std::string o;
    for (uint32_t i = 1; o.size() < len; i++) {
        std::string u = hmac(pass, salt + std::string{(char)(i >> 24), (char)(i >> 16), (char)(i >> 8), (char)i});
        if (u.empty()) return "";
        o += u;
    }
    return o.substr(0, len);
}
bool scrypt(const std::string& pass, const std::string& salt, uint32_t N, uint32_t r, uint32_t p, std::string& out, size_t len) {
    const uint32_t K = 8;  // keep every 8th
    if (N < K || (N & (N - 1)) || !r || !p || r > 16 || p > 16) return false;
    const size_t w = 32 * r;
    std::string B = pbkdf2_1(pass, salt, p * w * 4);
    if (B.empty()) return false;
    std::vector<uint32_t> X(w), Y(w), T(w), V((size_t)(N / K) * w);
    for (uint32_t i = 0; i < p; i++) {
        unsigned char* b = (unsigned char*)&B[i * w * 4];
        for (size_t k = 0; k < w; k++) X[k] = b[4 * k] | b[4 * k + 1] << 8 | b[4 * k + 2] << 16 | (uint32_t)b[4 * k + 3] << 24;
        for (uint32_t n = 0; n < N; n++) {
            if (n % K == 0) memcpy(&V[(size_t)(n / K) * w], X.data(), w * 4);
            blockmix(X.data(), Y.data(), r);
        }
        for (uint32_t n = 0; n < N; n++) {
            uint32_t j = X[(2 * r - 1) * 16] & (N - 1);
            memcpy(T.data(), &V[(size_t)(j / K) * w], w * 4);
            for (uint32_t s = 0; s < j % K; s++) blockmix(T.data(), Y.data(), r);
            for (size_t k = 0; k < w; k++) X[k] ^= T[k];
            blockmix(X.data(), Y.data(), r);
        }
        for (size_t k = 0; k < w; k++) for (int s = 0; s < 4; s++) b[4 * k + s] = (unsigned char)(X[k] >> (8 * s));
    }
    out = pbkdf2_1(pass, B, len);
    std::fill(B.begin(), B.end(), 0), std::fill(V.begin(), V.end(), 0), std::fill(X.begin(), X.end(), 0);
    return !out.empty();
}
std::string e2e_key(const std::string& pass, const std::string& salt) {
    std::string k;
    return scrypt(pass, salt, 1 << 15, 8, 1, k, 32) ? k : "";
}

std::string e2e_seal(const std::string& key, const std::string& plain, const std::string& aad) {
    std::string nonce = rnd(12), ct;
    return gcm(true, key, nonce, aad, plain, ct) ? b64(nonce + ct) : "";
}
bool e2e_open(const std::string& key, const std::string& sealed, std::string& plain, const std::string& aad) {
    std::string raw = unb64(sealed);
    return raw.size() >= 28 && gcm(false, key, raw.substr(0, 12), aad, raw.substr(12), plain);
}
static std::string aad_q(bool initiator) { return initiator ? "i" : "r"; }
static std::string aad_c(const std::string& chan, const std::string& nick) { return irc_lower(chan) + " " + irc_lower(nick); }

// ---- the client's side -----------------------------------------------------------------------------
bool Core::e2e_on(const Buffer* b) const {
    Server* s = b->srv;
    if (!s) return false;
    if (b->type == BT::CHANNEL) return s->chan_e2e.count(irc_lower(b->name)) > 0;
    auto e = b->type == BT::QUERY ? s->e2e.find(irc_lower(b->name)) : s->e2e.end();
    return e != s->e2e.end() && e->second.ok;
}
std::string Core::e2e_out(Buffer* b, const std::string& body) {  // what goes to the server for body; "" if it couldn't be sealed
    Server* s = b->srv;
    if (b->type == BT::CHANNEL) return "+iSE2 " + e2e_seal(s->chan_e2e[irc_lower(b->name)], body, aad_c(b->name, s->nick));
    E2E& e = s->e2e[irc_lower(b->name)];
    return "+iSE2 " + e2e_seal(e.key, body, aad_q(e.mine));
}
bool Core::e2e_in(Server* s, const std::string& to, const std::string& from, bool chan, std::string& text) {  // a +iSE2 line opened in place; false: not one
    if (text.rfind("+iSE2 ", 0) != 0) return false;
    std::string plain;
    bool self = irc_lower(from) == irc_lower(s->nick);
    if (chan) {
        auto e = s->chan_e2e.find(irc_lower(to));
        if (e != s->chan_e2e.end() && e2e_open(e->second, text.substr(6), plain, aad_c(to, from))) return text = plain, true;
        text = std::string("[\xf0\x9f\x94\x92 encrypted: can't open it, ") + (e == s->chan_e2e.end() ? "no password (/e2e " + to + " password)" : "wrong password?") + "]";
        return false;
    }
    auto e = s->e2e.find(irc_lower(self ? to : from));
    if (e != s->e2e.end() && e2e_open(e->second.key, text.substr(6), plain, aad_q(self == e->second.mine))) return text = plain, true;
    text = std::string("[\xf0\x9f\x94\x92 encrypted: can't open it, ") + (e == s->e2e.end() ? "no /e2e chat" : "wrong password?") + "]";
    return false;
}

void Core::e2e_note(Server* s, const std::string& nick, LK k, const std::string& text) {
    Buffer* q = find(s, nick);
    if (q) print(q, k, text), changed(q);
    if (!q || active != q) print(s->status, k, text);
}
static void ctcp(Core& c, Server* s, const std::string& nick, const std::string& body) { c.send(s, "PRIVMSG " + nick + " :\1" + body + "\1"); }

void Core::make_key(Server* s, const std::string& pass, const std::string& salt, std::function<void(Server*, const std::string&)> then) {
    std::string name = s->name;
    auto done = [this, name, then](const std::string& key) {
        Server* x = by_name(name);  // it may be gone by then
        if (x && key.empty()) print(x->status, LK::ERROR, "Couldn't make the key: no memory for it right now. Try again");
        if (x) then(x, key);
    };
    if (kdf) kdf(pass, salt, done);
    else done(e2e_key(pass, salt));
}

void Core::e2e_cmd(Buffer* b, std::string args) {  // /e2e | nick password | #chan password | off [nick|#chan]
    Server* s = b->srv;
    auto err = [&](const std::string& e) { print(b, LK::ERROR, e); };
    if (!s) return err("Go to a network's tab first");
    std::string w = word(args), pass = trim(args);
    if (w.empty()) {
        if (s->e2e.empty() && s->chan_e2e.empty()) print(b, LK::INFO, "No encrypted chats. Start one with /e2e nick or /e2e #channel");
        for (auto& [k, e] : s->e2e) print(b, LK::INFO, e.nick + ": " + (e.ok ? "encrypted" : e.key.empty() ? "invited you (/e2e " + e.nick + ")" : "waiting for the other side") +
                                   (e.pend.empty() ? "" : "; a new invitation is waiting (/e2e " + e.nick + " takes it)"));
        for (auto& [k, key] : s->chan_e2e) print(b, LK::INFO, k + ": encrypted");
        return;
    }
    if (w == "off") {
        std::string n = pass.empty() && b->type != BT::STATUS ? b->name : word(pass);
        if (!n.empty() && s->chantypes.find(n[0]) != std::string::npos) {
            if (!s->chan_e2e.erase(irc_lower(n))) return err("No encryption in " + n);
            e2e_keep(s);
            Buffer* c = find(s, n);
            if (c) changed(c);
            return print(c ? c : b, LK::INFO, "Encryption in " + n + " turned off; you send plain text again");
        }
        auto e = n.empty() ? s->e2e.end() : s->e2e.find(irc_lower(n));
        if (e == s->e2e.end()) return err("No encrypted chat with " + (n.empty() ? "anyone here" : n));
        if (s->state == SS::CONNECTED) ctcp(*this, s, n, "ISEKUR-E2E-OFF" + (e->second.key.empty() ? "" : " " + e2e_seal(e->second.key, OFF_TOKEN, "")));
        s->e2e.erase(e);
        if (Buffer* q = find(s, n)) changed(q);
        return e2e_note(s, n, LK::INFO, "Encryption with " + n + " turned off");
    }
    bool chan = s->chantypes.find(w[0]) != std::string::npos;
    Buffer* t = nullptr;
    if (chan) {
        t = find(s, w);
        if (!t) return err("Join " + w + " first");
    } else {
        if (s->state != SS::CONNECTED) return err("Not connected");
        if (irc_lower(w) == irc_lower(s->nick)) return err("/e2e takes a nick or a channel");
        if (bufs.size() >= MAX_BUFS && !find(s, w)) return err("Too many tabs: /close some");
        t = find(s, w) ? find(s, w) : open(s, BT::QUERY, w);
    }
    select(t);
    auto go = [this, chan, w, name = s->name](const std::string& pw) {  // the password is here: typed after the nick, or asked for (hidden)
        Server* x = by_name(name);
        if (!x) return;
        if (chan) {
            Buffer* c = find(x, w);
            if (!c) return;
            print(c, LK::INFO, "Making the key (a few seconds)...");
            return make_key(x, pw, "isekur-chan:" + irc_lower(w), [this, w](Server* x, const std::string& key) {
                Buffer* c = find(x, w);
                if (key.empty() || !c) return;
                x->chan_e2e[irc_lower(w)] = key;
                e2e_keep(x);
                bool kept = ("," + opt("server." + x->name, "e2e_keys")).find("," + irc_lower(w) + ":") != std::string::npos;
                changed(c);
                print(c, LK::INFO, "\xf0\x9f\x94\x92 Encryption in " + c->name + " is on: only people with the same password can read what you send. " + (kept ? "Kept in the config for autojoin. " : "") + "/e2e off turns it off");
            });
        }
        if (x->state != SS::CONNECTED) return print(find(x, w) ? find(x, w) : x->status, LK::ERROR, "Not connected");
        Buffer* q = find(x, w) ? find(x, w) : open(x, BT::QUERY, w);
        E2E& e = x->e2e[irc_lower(w)];
        e.nick = w;
        if (!e.pend.empty()) e = E2E{w, e.pend, "", false, false, ""};  // they asked again: answer that one
        bool accept = !e.salt.empty() && e.key.empty() && !e.mine;
        if (!accept) e = E2E{w, rnd(16), "", true, false, ""};
        std::string salt = e.salt;
        print(q, LK::INFO, "Making the key (a few seconds)...");
        make_key(x, pw, salt, [this, w, accept, salt](Server* x, const std::string& key) {
            auto it = x->e2e.find(irc_lower(w));
            if (it == x->e2e.end() || it->second.salt != salt || key.empty()) return;  // ended or started again meanwhile
            it->second.key = key;
            Buffer* q = find(x, w);
            if (accept) ctcp(*this, x, w, "ISEKUR-E2E-OK " + e2e_seal(key, OK_TOKEN, ""));
            else ctcp(*this, x, w, "ISEKUR-E2E " + b64(salt));
            if (q) print(q, LK::INFO, accept ? "Checking the password with " + w + "..." : "Asked " + w + " for an encrypted chat; waiting for them to type the password");
        });
    };
    if (pass.empty()) ask(t, "password for " + w, go);
    else go(pass);
}

void Core::e2e_ctcp(Server* s, const std::string& nick, const std::string& verb, const std::string& arg) {
    std::string k = irc_lower(nick), plain;
    auto it = s->e2e.find(k);
    auto mismatch = [&] { s->e2e.erase(k), e2e_note(s, nick, LK::ERROR, "Password mismatch with " + nick + ": nothing is encrypted. Start again with /e2e " + nick); };
    if (verb == "ISEKUR-E2E") {
        std::string salt = unb64(arg);
        if (salt.size() != 16) return;
        if (it != s->e2e.end() && it->second.ok) {  // a chat that is on keeps its key: anyone could send this
            it->second.pend = salt;
            return e2e_note(s, nick, LK::INFO, nick + " sent a new invitation (a restart?). Your encrypted chat goes on as it is; /e2e " + nick + " takes the new one, /e2e off " + nick + " ends it");
        }
        if (s->e2e.size() >= 20 && it == s->e2e.end()) return;  // ponytail: a flood of invitations can't fill the memory
        s->e2e[k] = E2E{nick, salt, "", false, false, ""};
        e2e_note(s, nick, LK::INFO, nick + " wants an encrypted conversation. To accept: /e2e " + nick);
    } else if (verb == "ISEKUR-E2E-OK") {
        if (it == s->e2e.end() || it->second.key.empty() || it->second.ok || !it->second.mine) return;
        if (!e2e_open(it->second.key, arg, plain, "") || plain != OK_TOKEN) return ctcp(*this, s, nick, "ISEKUR-E2E-BAD"), mismatch();
        it->second.ok = true;
        ctcp(*this, s, nick, "ISEKUR-E2E-ACK " + e2e_seal(it->second.key, ACK_TOKEN, ""));
        e2e_note(s, nick, LK::INFO, "\xf0\x9f\x94\x92 Encrypted chat with " + nick + " is on");
    } else if (verb == "ISEKUR-E2E-ACK") {
        if (it == s->e2e.end() || it->second.key.empty() || it->second.ok) return;
        if (!e2e_open(it->second.key, arg, plain, "") || plain != ACK_TOKEN) return mismatch();
        it->second.ok = true;
        e2e_note(s, nick, LK::INFO, "\xf0\x9f\x94\x92 Encrypted chat with " + nick + " is on");
    } else if (verb == "ISEKUR-E2E-BAD") {
        if (it != s->e2e.end() && !it->second.ok) mismatch();
    } else if (verb == "ISEKUR-E2E-OFF") {
        if (it == s->e2e.end()) return;
        if (it->second.ok && !(e2e_open(it->second.key, arg, plain, "") && plain == OFF_TOKEN))
            return e2e_note(s, nick, LK::ERROR, nick + " asked to turn encryption off without proving they hold the key, so it stays on. /e2e off " + nick + " ends it here");
        s->e2e.erase(it);
        e2e_note(s, nick, LK::INFO, nick + " turned encryption off; messages are plain text again");
    }
    if (Buffer* q = find(s, nick)) changed(q);
}

// the keys of autojoin channels in [server.x] e2e_keys ("#chan:b64key,..."): a restart doesn't ask again. The key, not the password
void Core::e2e_keep(Server* s) {
    std::string v;
    for (auto& x : split(opt("server." + s->name, "autojoin"), ',')) {
        std::string r = x, ch = irc_lower(word(r));
        if (auto k = s->chan_e2e.find(ch); k != s->chan_e2e.end()) v += (v.empty() ? "" : ",") + ch + ":" + b64(k->second);
    }
    std::string& was = cfg["server." + s->name]["e2e_keys"];
    if (v != was) was = v, save = true;
}
void Core::e2e_load(Server* s) {
    for (auto& e : split(opt("server." + s->name, "e2e_keys"), ',')) {
        size_t c = e.rfind(':');
        std::string key = c == std::string::npos ? "" : unb64(e.substr(c + 1));
        if (key.size() == 32) s->chan_e2e[irc_lower(e.substr(0, c))] = key;
    }
}
