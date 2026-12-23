// /backup and /restore, iSekur's .isebak: "iSEBAK1" salt(16) nonce|ciphertext|tag, scrypt + AES-256-GCM (as /e2e),
// the header authenticated too. Inside, records "<size>\t<path>\n<bytes>". The same file both ways: a board's backup
// restores in iSekur and iSekur's here (isekur.conf, its "enc:" passwords opened with its secret.key; plugins, themes skipped).
// Where it goes: the SD card's backups/ folder, and https://<board>/backup.isebak while the board is on; a file sent to
// https://<board>/restore.isebak is what /restore reads first.
#include <cstdio>
#include <dirent.h>
#include <sys/stat.h>
#include "irc.h"

static const std::string MAGIC = "iSEBAK1";
static const size_t SALT = 16;

std::string backup_seal(const std::vector<std::pair<std::string, std::string>>& files, const std::string& key, const std::string& salt) {
    std::string body;
    for (auto& [p, d] : files) body += std::to_string(d.size()) + "\t" + p + "\n" + d;
    std::string sealed = e2e_seal(key, body, MAGIC);
    std::fill(body.begin(), body.end(), 0);
    return sealed.empty() ? "" : MAGIC + salt + unb64(sealed);
}

std::string backup_salt(const std::string& in) { return in.size() >= MAGIC.size() + SALT + 28 && in.compare(0, MAGIC.size(), MAGIC) == 0 ? in.substr(MAGIC.size(), SALT) : ""; }

bool backup_open(const std::string& in, const std::string& key, std::vector<std::pair<std::string, std::string>>& out, std::string& err) {
    out.clear();
    std::string body;
    if (backup_salt(in).empty()) return err = "not an iSekur backup", false;
    if (key.empty() || !e2e_open(key, b64(in.substr(MAGIC.size() + SALT)), body, MAGIC)) return err = "wrong passphrase, or the file is damaged", false;
    for (size_t at = 0; at < body.size();) {
        size_t tab = body.find('\t', at), nl = body.find('\n', at);
        if (tab == std::string::npos || nl == std::string::npos || tab >= nl || tab == at || tab - at > 12 ||
            body.find_first_not_of("0123456789", at) != tab) return err = "the backup is damaged", false;
        size_t sz = (size_t)strtoull(body.c_str() + at, nullptr, 10), data = nl + 1;
        if (sz > body.size() - data) return err = "the backup is damaged", false;
        out.push_back({body.substr(tab + 1, nl - tab - 1), body.substr(data, sz)});
        at = data + sz;
    }
    std::fill(body.begin(), body.end(), 0);
    return true;
}

static std::string card_dir(const Core& c) {  // <card>/backups, next to logs/
    if (c.log_dir.empty()) return "";
    std::string d = c.log_dir.substr(0, c.log_dir.rfind('/')) + "/backups";
    mkdir(d.c_str(), 0700);
    return d;
}

void Core::backup_cmd(Buffer* b, const std::string& args) {
    select(b = home);  // about the board, not a chat: its lines are in the home tab, and you are taken there
    std::string pass = trim(args);
    if (pass.size() < 8) return print(b, LK::ERROR, "/backup <passphrase>: 8 characters or more, and keep it: the file can't be opened without it");
    std::vector<std::pair<std::string, std::string>> files = {{"isekur.conf", ini_write(cfg)}};
    if (board_files) for (auto& f : board_files()) files.push_back(f);  // the board's certificate, as iSekur's bnc.crt/bnc.key
    std::string salt = rnd_bytes(SALT);
    print(b, LK::INFO, "Making the backup (a few seconds)...");
    auto done = [this, files, salt](const std::string& key) mutable {
        std::string f = backup_seal(files, key, salt);
        for (auto& x : files) std::fill(x.second.begin(), x.second.end(), 0);
        if (f.empty()) return print(home, LK::ERROR, "The backup failed");
        backup_file = f;
        std::string where = "https://<board>/backup.isebak, while the board is on";
        if (std::string d = card_dir(*this); !d.empty()) {
            time_t t = time(nullptr);
            char n[40];
            strftime(n, sizeof n, "/isekur-%Y%m%d-%H%M%S.isebak", localtime(&t));
            FILE* o = fopen((d + n).c_str(), "wb");
            bool ok = o && fwrite(f.data(), 1, f.size(), o) == f.size();
            if (o) ok = fclose(o) == 0 && ok;
            if (o && !ok) remove((d + n).c_str());  // half a backup: /restore would take it for the newest
            where = ok ? "the SD card, backups" + std::string(n) + ", and " + where : where + " (the SD card didn't take it)";
        }
        print(home, LK::INFO, "Backup ready (" + std::to_string(f.size()) + " bytes): " + where + ". It holds your settings, networks and passwords; /restore <passphrase> puts it back");
    };
    if (kdf) kdf(pass, salt, done);
    else done(e2e_key(pass, salt));
}

// what /restore reads: the file sent through the webchat, else the SD card's newest (or the one named)
static std::string restore_source(Core& c, const std::string& name, std::string& from) {
    if (name.empty() && !c.restore_file.empty()) return from = "the file you sent", c.restore_file;
    std::string d = card_dir(c), pick = name;
    if (d.empty()) return from = "", "";
    if (pick.empty())
        if (DIR* dir = opendir(d.c_str())) {
            while (dirent* e = readdir(dir)) {
                std::string n = e->d_name;
                if (n.size() > 7 && n.compare(n.size() - 7, 7, ".isebak") == 0 && n > pick) pick = n;  // the names sort by date
            }
            closedir(dir);
        }
    if (pick.empty() || pick.find('/') != std::string::npos || pick[0] == '.') return from = "", "";
    std::string out;
    if (FILE* f = fopen((d + "/" + pick).c_str(), "rb")) {
        char buf[4096];
        for (size_t n; (n = fread(buf, 1, sizeof buf, f)) > 0 && out.size() < (1u << 20);) out.append(buf, n);
        fclose(f);
    }
    from = "backups/" + pick;
    return out;
}

// the restored settings: iSekur's sealed passwords opened; what only this board has (its login, Wi-Fi, SD pins) kept when the backup has none
Ini backup_settings(const std::vector<std::pair<std::string, std::string>>& files, const Ini& now) {
    std::string conf, key;
    for (auto& [p, d] : files) {
        if (p == "isekur.conf") conf = d;
        if (p == "secret.key" && d.size() == 32) key = d;
    }
    Ini in = ini_parse(conf, false);
    for (auto& [sec, kv] : in)
        for (auto& [k, v] : kv) {
            if (k == "perform") {  // a line at a time, each sealed or not
                std::string all;
                for (size_t at = 0; at <= v.size();) {
                    size_t e = std::min(v.find("&&", at), v.size());
                    std::string p = trim(v.substr(at, e - at)), d;
                    if (p.rfind("enc:", 0) == 0) p = e2e_open(key, p.substr(4), d, "") ? d : "";
                    if (!p.empty()) all += (all.empty() ? "" : " && ") + p;
                    at = e + 2;
                }
                v = all;
            } else if (v.rfind("enc:", 0) == 0) {
                std::string d;
                v = e2e_open(key, v.substr(4), d, "") ? d : "";  // no secret.key: as if unset
            }
        }
    auto keep = [&](const char* sec, const char* k) {
        auto s = in.find(sec);
        if ((s == in.end() || s->second[k].empty()) && now.count(sec)) in[sec] = now.at(sec);
    };
    if (in["login"]["hash"].rfind("pbkdf2$", 0) != 0) in.erase("login"), keep("login", "hash");  // iSekur has no [login]; a foreign hash never locks you out
    keep("wifi", "ssid"), keep("sd", "pins");
    return in;
}

void Core::restore_cmd(Buffer* b, const std::string& args) {
    select(b = home);  // about the board, not a chat: its lines are in the home tab, and you are taken there
    std::string pass = trim(args), name, from;  // the passphrase may have spaces: a last word ending .isebak is the file
    if (size_t sp = pass.rfind(' '); sp != std::string::npos && pass.size() > 7 && pass.compare(pass.size() - 7, 7, ".isebak") == 0)
        name = pass.substr(sp + 1), pass = trim(pass.substr(0, sp));
    if (pass.empty()) return print(b, LK::ERROR, "/restore <passphrase> [file.isebak]: from the file sent to https://<board>/restore.isebak, else the SD card's newest backup");
    std::string f = restore_source(*this, name, from);
    if (f.empty()) return print(b, LK::ERROR, from.empty() ? "No backup to restore: send one to https://<board>/restore.isebak, or put it in the SD card's backups folder" : from + ": can't read it");
    std::string salt = backup_salt(f);
    if (salt.empty()) return print(b, LK::ERROR, from + ": not an iSekur backup");
    print(b, LK::INFO, "Opening " + from + " (a few seconds)...");
    auto done = [this, f, from](const std::string& key) {
        std::vector<std::pair<std::string, std::string>> files;
        std::string err;
        if (!backup_open(f, key, files, err)) return print(home, LK::ERROR, from + ": " + err);
        bool has_conf = false;
        for (auto& x : files) has_conf |= x.first == "isekur.conf";
        if (!has_conf) return print(home, LK::ERROR, from + ": no settings in it");
        cfg = backup_settings(files, cfg), save = true, restore_file.clear();
        if (board_restore) board_restore(files);  // its certificate, if it has the board's
        print(home, LK::INFO, "Restored from " + from + ": the board starts again with it");
        if (reboot) reboot();
    };
    if (kdf) kdf(pass, salt, done);
    else done(e2e_key(pass, salt));
}
