/*
 * SkyTrace - live flight radar for the Guition JC3248W535 (ESP32-S3, 3.5" 480x320 touch)
 *
 *   Radar    : OpenStreetMap tiles + aircraft from the adsb.fi open data API
 *   Weather  : open-meteo.com current conditions and forecast
 *   Settings : Wi-Fi, home location, radar and display options (stored in NVS)
 */
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "nvs_flash.h"
#include "esp_log.h"
#include "esp_heap_caps.h"

#include "display.h"
#include "settings.h"
#include "wifi_mgr.h"
#include "services.h"
#include "tiles.h"
#include "ui.h"
#include "debug_console.h"
#include "ota.h"

static const char *TAG = "main";

void app_main(void)
{
    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        err = nvs_flash_init();
    }
    ESP_ERROR_CHECK(err);

    settings_init();
    settings_t cfg;
    settings_get(&cfg);

    display_init();
    display_set_flip(cfg.flip);
    display_set_brightness(cfg.brightness);
    display_set_dim_timeout(cfg.dim_s);

    wifi_mgr_init();
    ota_init();         /* after the event loop exists, before Wi-Fi connects */
    services_start();
    tiles_start();

    if (lvgl_lock(-1)) {
        ui_init();
        lvgl_unlock();
    }

    debug_console_start();

    if (cfg.ssid[0]) wifi_mgr_connect(cfg.ssid, cfg.pass);

    ESP_LOGI(TAG, "started; free internal %u KB, PSRAM %u KB",
             (unsigned)(heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024),
             (unsigned)(heap_caps_get_free_size(MALLOC_CAP_SPIRAM) / 1024));
}
