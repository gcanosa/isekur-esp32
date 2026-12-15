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
        return print(b, LK::INFO, url.empty() ? "No update.url yet: /set update.url https://github.com/<owner>/isekur-esp32/releases/latest/download/isekur-esp32-n16r8.bin, "
                                                "then /update now; or send a firmware to https://<board>/update"
                                              : "/update now gets " + url + " (and its .sha256); /update rollback goes back to the one before");
    }
    if (a == "rollback") {
        std::string e = ota_rollback();
        return print(b, e.empty() ? LK::INFO : LK::ERROR, e.empty() ? "Going back to the firmware before" : e);
    }
    if (a != "now" && a != "force" && a.rfind("https://", 0) != 0) return print(b, LK::ERROR, "/update [status | now | force | rollback | https://...bin]");
    if (ota_busy) return print(b, LK::ERROR, "An update is under way already");
    if (url.empty()) return print(b, LK::ERROR, "Set update.url first (/update says how), or give the address: /update https://.../isekur-esp32-n16r8.bin");
    if (url.rfind("https://", 0) != 0) return print(b, LK::ERROR, "update.url must be https://");
    ota_busy = true, ota_force = a == "force";
    print(b, LK::INFO, "Getting " + url + " ...");
    ota_get(url);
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
