// /update: a new firmware from update.url (a GitHub release's isekur-esp32-n16r8.bin, with its .sha256 beside it) or sent to
// https://<board>/update; checked here before the board writes a byte: its sha256, the chip, the project. ota.cpp writes it
// to the other slot and starts it; the bootloader goes back to this one if the new one doesn't run a minute.
#include "irc.h"

static uint32_t le32(const std::string& s, size_t at) { return (uint8_t)s[at] | (uint8_t)s[at + 1] << 8 | (uint8_t)s[at + 2] << 16 | (uint32_t)(uint8_t)s[at + 3] << 24; }
static std::string cstr(const std::string& s, size_t at, size_t n) { std::string v = s.substr(at, n); return v.substr(0, v.find('\0')); }

// "" if img is an isekur-esp32 firmware for this chip whose sha256 is sha (hex); version: the one inside
std::string ota_check(const std::string& img, const std::string& sha, std::string& version) {
    static const char* H = "0123456789abcdef";
    std::string want, got;
    for (char ch : sha) if (!isspace((unsigned char)ch)) want += (char)tolower((unsigned char)ch);
    for (unsigned char ch : sha256(img)) got += H[ch >> 4], got += H[ch & 15];
    if (want.size() != 64 || want.find_first_not_of(H) != std::string::npos) return "no sha256 to check it with";
    if (want != got) return "its sha256 isn't the one given: damaged, or not that file";
    // esp_image_header_t (24 bytes), the first segment's header (8), then esp_app_desc_t
    if (img.size() < 256 || (uint8_t)img[0] != 0xE9) return "not a firmware image";
    if (((uint8_t)img[12] | (uint8_t)img[13] << 8) != 9) return "a firmware for another chip (this is an ESP32-S3)";
    if (le32(img, 32) != 0xABCD5432) return "not a firmware image";
    if (cstr(img, 32 + 48, 32) != "isekur-esp32") return "not isekur-esp32's firmware (" + cstr(img, 32 + 48, 32) + ")";
    version = cstr(img, 32 + 16, 32);
    return "";
}

void Core::update_cmd(Buffer* b, const std::string& args) {
    select(b = home);
    std::string a = trim(args), url = a.rfind("https://", 0) == 0 ? a : opt("update", "url");
    if (!ota_flash) return print(b, LK::ERROR, "Updates are the board's");
    if (a.empty() || a == "status") {
        print(b, LK::INFO, "Running iSekur " ISEKUR_VERSION ", " + ota_info());
        return print(b, LK::INFO, url.empty() ? "No update.url: /set update.url https://.../isekur-esp32-n16r8.bin, or send a firmware to https://<board>/update"
                                              : "/update now asks, then gets " + url + " (and its .sha256); /update rollback goes back to the one before");
    }
    if (a == "rollback") {
        std::string e = ota_rollback();
        return print(b, e.empty() ? LK::INFO : LK::ERROR, e.empty() ? "Going back to the firmware before" : e);
    }
    if (a != "now" && a != "force" && a.rfind("https://", 0) != 0) return print(b, LK::ERROR, "/update [status | now | force | rollback | https://...bin]");
    if (ota_busy) return print(b, LK::ERROR, "An update is under way already");
    if (url.empty()) return print(b, LK::ERROR, "Set update.url first (/update says how), or give the address: /update https://.../isekur-esp32-n16r8.bin");
    if (url.rfind("https://", 0) != 0) return print(b, LK::ERROR, "update.url must be https://");
    // ponytail: asked before the download, so the same box works in the console and the webchat; the version is said once it is here
    bool force = a == "force";
    ask(b, "confirmation (yes)", [this, url, force](const std::string& yes) {
        if (irc_lower(yes) != "yes") return print(home, LK::INFO, "Not updated");
        if (ota_busy) return print(home, LK::ERROR, "An update is under way already");
        ota_busy = true, ota_force = force;
        print(home, LK::INFO, "Getting " + url + " ...");
        ota_get(url);
    }, false, "Update the firmware?",
    {"From " + url,
     "It is downloaded, checked (sha256, chip, project), written to the other slot, and the board restarts: you are off the networks for a minute. What you set stays.",
     "If the new firmware doesn't run for a minute, the board goes back to this one by itself (/update rollback does it by hand).",
     "!Don't switch the board off while it writes. A firmware runs with all your passwords: the sha256 catches a damaged download, not a bad source."});
}

// the image is here (from update.url or the page): checked, then to flash; from: where it came from
void Core::update_got(std::string img, const std::string& sha, const std::string& from, bool force) {
    ota_busy = false, force |= ota_force, ota_force = false;
    std::string version, e = img.empty() ? sha : ota_check(img, sha, version);  // no image: sha says why
    if (!e.empty()) return print(home, LK::ERROR, "No update: " + from + ": " + e);
    if (version == ISEKUR_VERSION && !force) return print(home, LK::INFO, "Already running iSekur " + version + " (/update force puts it on again)");
    print(home, LK::INFO, "iSekur " + version + " (" + std::to_string(img.size() / 1024) + " KB, sha256 right): writing it, then the board starts again with it");
    ota_flash(std::move(img));
}

// check_updates: once a day the release's <update.url>.version (a line like 0.2.0-esp32), the first time two minutes after
// the start (the Wi-Fi and the clock first). Nothing is fetched while update.url is empty
static std::vector<int> ver_nums(const std::string& v) {  // "0.10.2-esp32" -> 0 10 2
    std::vector<int> n;
    for (size_t i = 0; i < v.size() && (isdigit((unsigned char)v[i]) || v[i] == '.');) {
        n.push_back(atoi(v.c_str() + i));
        while (i < v.size() && isdigit((unsigned char)v[i])) i++;
        if (i < v.size() && v[i] == '.') i++;
    }
    return n;
}
bool ver_newer(const std::string& a, const std::string& b) { auto x = ver_nums(a), y = ver_nums(b); return !x.empty() && x > y; }

void Core::update_tick() {
    long long now = now_ms();
    std::string url = opt("update", "url");
    bool fw = ota_peek && url.rfind("https://", 0) == 0, themes = get_file && !user_themes.empty();
    if (ota_busy || !on("general", "check_updates") || !(fw || themes) || now < update_at) return;
    if (!update_at && now < 120000) { update_at = 120000; return; }
    update_at = now + 24 * 3600 * 1000LL;
    if (fw) ota_peek(url + ".version");
    if (themes) theme_catalog([this](bool ok) {  // the catalog's themes you have: said once for each new version
        std::string all, list;
        bool fresh = false;
        ThemeCat c = theme_cat();
        for (auto& n : c.upd) {
            std::string key = n + ":" + c.info[n]["sha256"].substr(0, 12);
            fresh |= (" " + opt("store.themes", "told") + " ").find(" " + key + " ") == std::string::npos;
            all += (all.empty() ? "" : " ") + key, list += (list.empty() ? "" : ", ") + n;
        }
        if (!ok || !fresh) return;
        cfg["store.themes"]["told"] = all, save = true;
        info_note(home, "\x02\u2191 Theme update" + std::string(c.upd.size() > 1 ? "s" : "") + ":\x02 " + list + " \u00b7 /theme update");
    });
}
void Core::update_seen(const std::string& got) {
    std::string v = trim(got.substr(0, got.find('\n')));
    if (v.size() > 32 || v.find_first_not_of("0123456789.-abcdefghijklmnopqrstuvwxyz") != std::string::npos || !ver_newer(v, ISEKUR_VERSION)) v.clear();
    if (v == update_ver) return;
    update_ver = v;
    if (!v.empty()) print(home, LK::INFO, "iSekur " + v + " is out (this is " ISEKUR_VERSION "): /update now puts it on");
    if (cast) cast("{\"t\":\"update\",\"ver\":" + json_str(update_ver) + "}");
}
