#include "settings.h"

#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "nvs_flash.h"
#include "nvs.h"
#include "esp_log.h"

static const char *TAG = "settings";
static const char *NS = "skytrace";
#define SETTINGS_BLOB_VER 1

static settings_t s_cfg;
static SemaphoreHandle_t s_mtx;
static volatile uint32_t s_version = 1;

typedef struct {
    uint32_t ver;
    settings_t cfg;
} blob_t;

static void defaults(settings_t *c)
{
    memset(c, 0, sizeof(*c));
    c->lat = 51.4700;           /* London Heathrow – change in Settings */
    c->lon = -0.4543;
    strcpy(c->loc_name, "London Heathrow");
    c->radius_nm = 60;
    c->refresh_s = 10;
    c->units = UNITS_AVIATION;
    c->brightness = 80;
    c->zoom = 9;
    c->dim_s = 0;
    c->flip = false;
    c->labels = true;
    c->hide_ground = false;
    c->clock_s = 300;
    c->watch[0] = 0;
}

static void save_locked(void)
{
    nvs_handle_t h;
    if (nvs_open(NS, NVS_READWRITE, &h) != ESP_OK) {
        ESP_LOGE(TAG, "nvs_open failed");
        return;
    }
    blob_t b = { .ver = SETTINGS_BLOB_VER, .cfg = s_cfg };
    nvs_set_blob(h, "cfg", &b, sizeof(b));
    nvs_commit(h);
    nvs_close(h);
}

void settings_init(void)
{
    s_mtx = xSemaphoreCreateMutex();
    defaults(&s_cfg);

    nvs_handle_t h;
    if (nvs_open(NS, NVS_READONLY, &h) == ESP_OK) {
        blob_t b;
        size_t len = sizeof(b);
        /* a blob from an older version is shorter: keep its fields, defaults for the new ones */
        const size_t v1_len = offsetof(blob_t, cfg) + SETTINGS_V1_SIZE;
        if (nvs_get_blob(h, "cfg", &b, &len) == ESP_OK && len >= v1_len && b.ver == SETTINGS_BLOB_VER) {
            memcpy(&s_cfg, &b.cfg, len == sizeof(b) ? sizeof(s_cfg) : SETTINGS_V1_SIZE);
            s_cfg.watch[sizeof(s_cfg.watch) - 1] = 0;
            s_cfg.ssid[sizeof(s_cfg.ssid) - 1] = 0;
            s_cfg.pass[sizeof(s_cfg.pass) - 1] = 0;
            s_cfg.loc_name[sizeof(s_cfg.loc_name) - 1] = 0;
            ESP_LOGI(TAG, "loaded settings (ssid '%s', %.4f, %.4f)", s_cfg.ssid, s_cfg.lat, s_cfg.lon);
        } else {
            ESP_LOGW(TAG, "no stored settings, using defaults");
        }
        nvs_close(h);
    }
    /* sanity */
    if (s_cfg.radius_nm < 5 || s_cfg.radius_nm > 250) s_cfg.radius_nm = 60;
    if (s_cfg.refresh_s < 5) s_cfg.refresh_s = 5;
    if (s_cfg.zoom < 3 || s_cfg.zoom > 14) s_cfg.zoom = 9;
    if (s_cfg.units > UNITS_AVIATION) s_cfg.units = UNITS_AVIATION;
    if (s_cfg.brightness < 5 || s_cfg.brightness > 100) s_cfg.brightness = 80;
}

void settings_get(settings_t *out)
{
    xSemaphoreTake(s_mtx, portMAX_DELAY);
    *out = s_cfg;
    xSemaphoreGive(s_mtx);
}

void settings_set(const settings_t *in)
{
    xSemaphoreTake(s_mtx, portMAX_DELAY);
    if (memcmp(&s_cfg, in, sizeof(s_cfg)) != 0) {
        s_cfg = *in;
        save_locked();
        s_version++;
    }
    xSemaphoreGive(s_mtx);
}

uint32_t settings_version(void)
{
    return s_version;
}

void settings_factory_reset(void)
{
    xSemaphoreTake(s_mtx, portMAX_DELAY);
    nvs_handle_t h;
    if (nvs_open(NS, NVS_READWRITE, &h) == ESP_OK) {
        nvs_erase_all(h);
        nvs_commit(h);
        nvs_close(h);
    }
    defaults(&s_cfg);
    s_version++;
    xSemaphoreGive(s_mtx);
}
