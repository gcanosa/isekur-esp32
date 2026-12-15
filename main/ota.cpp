// The board's half of /update: the download (an "ota" task), the flash writes (the main task: flash work stops the cache,
// so never from a task whose stack is in PSRAM), and rollback: a new firmware is "pending" until it has run a minute,
// and the bootloader starts the old one again if it resets before that. update.cpp checks the image.
#include "board.h"
#include <atomic>
#include "esp_log.h"
#include "esp_ota_ops.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static const char* TAG = "ota";
static const size_t MAX = 4u << 20;  // a slot
static std::string img;              // to write, from the main task; under core.mu
static std::atomic<bool> want{false}, back{false};

static const char* state_of(const esp_partition_t* p) {
    esp_ota_img_states_t s;
    if (!p || esp_ota_get_state_partition(p, &s) != ESP_OK) return "";
    return s == ESP_OTA_IMG_PENDING_VERIFY ? ", new: kept after a minute" : s == ESP_OTA_IMG_VALID ? ", kept" : "";
}

static void get_task(void* a) {
    std::string* url = (std::string*)a, bin, sha;
    std::string why;
    if (!fetch_file(*url, MAX, bin)) why = "can't get it (https only, 4 MB at most)";
    else if (!fetch_file(*url + ".sha256", 1024, sha)) why = "can't get " + *url + ".sha256, so it can't be checked", bin.clear();
    {
        std::lock_guard<std::recursive_mutex> l(core.mu);
        core.update_got(std::move(bin), why.empty() ? sha.substr(0, sha.find_first_of(" \t\n")) : why, *url);
    }
    delete url;
    vTaskDelete(nullptr);
}

void ota_start() {
    core.ota_info = [] {
        const esp_partition_t* r = esp_ota_get_running_partition();
        return std::string("slot ") + (r ? r->label : "?") + state_of(r) + (esp_ota_get_next_update_partition(nullptr) ? "" : "; no slot for updates here (the emulator)");
    };
    core.ota_rollback = []() -> std::string {
        if (!esp_ota_check_rollback_is_possible()) return "No firmware before this one to go back to";
        back = true;
        return "";
    };
    core.ota_get = [](const std::string& url) {
        if (!spawn(get_task, "ota", 12288, new std::string(url))) core.update_got("", "out of memory", url);
    };
    core.ota_flash = [](std::string i) { img = std::move(i), want = true; };
    core.ota_peek = [](const std::string& url) {  // check_updates: a few bytes, in a small task of its own
        spawn([](void* a) {
            std::string* u = (std::string*)a, v;
            if (!fetch_file(*u, 256, v)) v.clear();
            {
                std::lock_guard<std::recursive_mutex> l(core.mu);
                core.update_seen(v);
            }
            delete u;
            vTaskDelete(nullptr);
        }, "upd", 8192, new std::string(url));
    };
}

// the main loop, each turn
void ota_main() {
    static bool checked = false;
    if (!checked && core.now_ms() > 60000) {  // it has run a minute: keep it
        checked = true;
        esp_ota_img_states_t s;
        const esp_partition_t* r = esp_ota_get_running_partition();
        if (r && esp_ota_get_state_partition(r, &s) == ESP_OK && s == ESP_OTA_IMG_PENDING_VERIFY && esp_ota_mark_app_valid_cancel_rollback() == ESP_OK) {
            std::lock_guard<std::recursive_mutex> l(core.mu);
            core.print(core.home, LK::INFO, "This firmware runs: it's kept (iSekur " ISEKUR_VERSION ")");
        }
    }
    if (back.exchange(false)) {
        ESP_LOGW(TAG, "rollback asked");
        vTaskDelay(pdMS_TO_TICKS(500));
        esp_ota_mark_app_invalid_rollback_and_reboot();  // only comes back if it couldn't
        std::lock_guard<std::recursive_mutex> l(core.mu);
        core.print(core.home, LK::ERROR, "Couldn't go back");
    }
    if (!want.exchange(false)) return;
    std::string i;
    {
        std::lock_guard<std::recursive_mutex> l(core.mu);
        i.swap(img);
    }
    const esp_partition_t* p = esp_ota_get_next_update_partition(nullptr);
    esp_ota_handle_t h = 0;
    esp_err_t e = !p ? ESP_ERR_NOT_FOUND : i.size() > p->size ? ESP_ERR_INVALID_SIZE : esp_ota_begin(p, i.size(), &h);
    for (size_t at = 0; e == ESP_OK && at < i.size(); at += 65536) {
        e = esp_ota_write(h, i.data() + at, std::min<size_t>(65536, i.size() - at));
        vTaskDelay(1);  // the others get a turn
    }
    if (h) e = e == ESP_OK ? esp_ota_end(h) : (esp_ota_abort(h), e);  // end checks the image as the bootloader will
    if (e == ESP_OK) e = esp_ota_set_boot_partition(p);
    std::string().swap(i);
    std::lock_guard<std::recursive_mutex> l(core.mu);
    if (e != ESP_OK) return core.print(core.home, LK::ERROR, std::string("The update wasn't written: ") + (!p ? "no slot for updates here" : esp_err_to_name(e)) + "; still the old one");
    ESP_LOGI(TAG, "written to %s", p->label);
    core.print(core.home, LK::INFO, std::string("Written to ") + p->label + ": starting it");
    if (core.reboot) core.reboot();
}
