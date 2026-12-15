// The SD card for the logs: mounted when one is there, let go when it's taken out or stops taking writes.
// sd.pins picks the wiring: clk,mosi,miso,cs is an SPI module, clk,cmd,d0 the SD bus one line wide.
#include "board.h"
#include <atomic>
#include "driver/sdmmc_host.h"
#include "driver/sdspi_host.h"
#include "esp_log.h"
#include "esp_vfs_fat.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "sdmmc_cmd.h"

static const char* TAG = "sd";
static const char* MOUNT = "/sdcard";
static sdmmc_card_t* card;
static std::atomic<bool> again{false};
static int spi[4] = {-1, -1, -1, -1};  // the bus as set up now

static void let_go(const char* why) {  // the core first: nothing is written after this
    {
        std::lock_guard<std::recursive_mutex> l(core.mu);
        core.card_gone(why);
    }
    if (card) esp_vfs_fat_sdcard_unmount(MOUNT, card), card = nullptr;
}
static bool mount(const std::vector<int>& p) {
    esp_vfs_fat_mount_config_t m = {};
    m.format_if_mount_failed = false;  // never: it's your card
    m.max_files = 4, m.allocation_unit_size = 16 * 1024;
    esp_err_t e;
    if (p.size() == 4) {
        if (spi[0] != p[0] || spi[1] != p[1] || spi[2] != p[2]) {
            if (spi[0] >= 0) spi_bus_free(SPI2_HOST), spi[0] = -1;
            spi_bus_config_t b = {};
            b.sclk_io_num = p[0], b.mosi_io_num = p[1], b.miso_io_num = p[2], b.quadwp_io_num = b.quadhd_io_num = -1, b.max_transfer_sz = 4096;
            if (spi_bus_initialize(SPI2_HOST, &b, SPI_DMA_CH_AUTO) != ESP_OK) return false;
            spi[0] = p[0], spi[1] = p[1], spi[2] = p[2];
        }
        sdmmc_host_t h = SDSPI_HOST_DEFAULT();
        h.slot = SPI2_HOST;
        sdspi_device_config_t d = SDSPI_DEVICE_CONFIG_DEFAULT();
        d.host_id = SPI2_HOST, d.gpio_cs = (gpio_num_t)p[3];
        e = esp_vfs_fat_sdspi_mount(MOUNT, &h, &d, &m, &card);
    } else {
        sdmmc_host_t h = SDMMC_HOST_DEFAULT();
        sdmmc_slot_config_t s = SDMMC_SLOT_CONFIG_DEFAULT();
        s.width = 1, s.clk = (gpio_num_t)p[0], s.cmd = (gpio_num_t)p[1], s.d0 = (gpio_num_t)p[2], s.flags |= SDMMC_SLOT_FLAG_INTERNAL_PULLUP;
        e = esp_vfs_fat_sdmmc_mount(MOUNT, &h, &s, &m, &card);
    }
    if (e != ESP_OK) card = nullptr;
    return e == ESP_OK;
}

static void task(void*) {
    std::string tried;  // say why a card didn't mount once per pin setting, not every 10 s
    for (;;) {
        vTaskDelay(pdMS_TO_TICKS(card ? 3000 : 10000));
        if (again.exchange(false)) let_go("sd.pins changed: the card is let go and looked for again"), tried.clear();
        if (card) {
            bool gone;
            {
                std::lock_guard<std::recursive_mutex> l(core.mu);
                gone = core.log_dir.empty();  // a write failed
            }
            if (gone || sdmmc_get_status(card) != ESP_OK) let_go("The SD card is gone: logging stops until it is back");
            continue;
        }
        std::string pins;
        {
            std::lock_guard<std::recursive_mutex> l(core.mu);
            pins = core.opt("sd", "pins");
        }
        std::vector<int> p;
        for (auto& x : split(pins, ',')) p.push_back(atoi(trim(x).c_str()));
        if (p.size() != 3 && p.size() != 4) continue;
        if (!mount(p)) {
            if (tried != pins) {
                ESP_LOGI(TAG, "no card on %s (or not FAT)", pins.c_str());
                tried = pins;
            }
            continue;
        }
        ESP_LOGI(TAG, "card in: %s", card->cid.name);
        std::lock_guard<std::recursive_mutex> l(core.mu);
        core.card_in(std::string(MOUNT) + "/logs");
    }
}
static std::string status() {
    uint64_t total = 0, free = 0;
    if (!card || esp_vfs_fat_info(MOUNT, &total, &free) != ESP_OK) return "";
    char b[96];
    snprintf(b, sizeof b, "SD card: %.1f GB, %.1f GB free", total / 1e9, free / 1e9);
    return b;
}
void sd_start() {
    core.sd_apply = [] { again = true; };
    core.sd_status = status;
    for (const char* t : {"vfs_fat_sdmmc", "vfs_fat_sdspi", "sdmmc_common", "sdmmc_init", "sdmmc_sd", "sdmmc_req", "sdspi_host", "sdspi_transaction", "SD_HOST"}) esp_log_level_set(t, ESP_LOG_NONE);  // no card: these would say so every 10 s; one line below says it once
    xTaskCreate(task, "sd", 4096, nullptr, 3, nullptr);  // internal RAM: the card driver's buffers are on its stack
}
