#include "tiles.h"
#include "settings.h"
#include "wifi_mgr.h"
#include "http_util.h"

#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "esp_log.h"

/* From LVGL's bundled lodepng (CONFIG_LV_USE_LODEPNG). LVGL patches it: *out is an lv_draw_buf_t *
 * holding ARGB8888-sized storage (bytes R,G,B,A), freed with lv_draw_buf_destroy. */
unsigned lodepng_decode32(unsigned char **out, unsigned *w, unsigned *h, const unsigned char *in, size_t insize);

static const char *TAG = "tiles";

#define CACHE_SLOTS   30            /* 30 x 128 KB = 3.75 MB PSRAM */
#define WANTED_MAX    16
#define FAILED_MAX    16
#define RETRY_US      (30LL * 1000000)

typedef enum { SLOT_EMPTY = 0, SLOT_LOADING, SLOT_READY } slot_state_t;

typedef struct {
    tile_key_t key;
    slot_state_t state;
    bool pinned;
    uint32_t lru;
    uint16_t *px;
    lv_image_dsc_t dsc;
} slot_t;

static slot_t s_slots[CACHE_SLOTS];
static tile_key_t s_wanted[WANTED_MAX];
static int s_wanted_n;
static struct { tile_key_t key; int64_t at; } s_failed[FAILED_MAX];
static int s_failed_pos;
static uint32_t s_lru_clock;
static volatile uint32_t s_version;
static SemaphoreHandle_t s_mtx;
static TaskHandle_t s_task;

#define TILE_URL "https://tile.openstreetmap.org/%u/%lu/%lu.png"

const char *tiles_attribution(void)
{
    return "Map data: OpenStreetMap contributors";
}

static bool key_eq(const tile_key_t *a, const tile_key_t *b)
{
    return a->x == b->x && a->y == b->y && a->z == b->z;
}

static slot_t *find_slot(const tile_key_t *k)
{
    for (int i = 0; i < CACHE_SLOTS; i++) {
        if (s_slots[i].state != SLOT_EMPTY && key_eq(&s_slots[i].key, k)) return &s_slots[i];
    }
    return NULL;
}

static bool recently_failed(const tile_key_t *k, int64_t now)
{
    for (int i = 0; i < FAILED_MAX; i++) {
        if (s_failed[i].at && key_eq(&s_failed[i].key, k) && now - s_failed[i].at < RETRY_US) return true;
    }
    return false;
}

void tiles_update(const tile_key_t *keys, int n, const lv_image_dsc_t **out)
{
    if (n > WANTED_MAX) n = WANTED_MAX;
    bool missing = false;
    xSemaphoreTake(s_mtx, portMAX_DELAY);
    for (int i = 0; i < CACHE_SLOTS; i++) s_slots[i].pinned = false;
    for (int i = 0; i < n; i++) {
        slot_t *s = find_slot(&keys[i]);
        if (s && s->state == SLOT_READY) {
            s->pinned = true;
            s->lru = ++s_lru_clock;
            out[i] = &s->dsc;
        } else {
            out[i] = NULL;
            missing = true;
        }
    }
    memcpy(s_wanted, keys, n * sizeof(tile_key_t));
    s_wanted_n = n;
    xSemaphoreGive(s_mtx);
    if (missing && s_task) xTaskNotifyGive(s_task);
}

uint32_t tiles_version(void)
{
    return s_version;
}

/* pick the next on-screen tile that still needs downloading */
static bool next_job(tile_key_t *job)
{
    bool found = false;
    int64_t now = esp_timer_get_time();
    xSemaphoreTake(s_mtx, portMAX_DELAY);
    for (int i = 0; i < s_wanted_n && !found; i++) {
        if (!find_slot(&s_wanted[i]) && !recently_failed(&s_wanted[i], now)) {
            *job = s_wanted[i];
            found = true;
        }
    }
    xSemaphoreGive(s_mtx);
    return found;
}

static void mark_failed(const tile_key_t *k)
{
    xSemaphoreTake(s_mtx, portMAX_DELAY);
    s_failed[s_failed_pos].key = *k;
    s_failed[s_failed_pos].at = esp_timer_get_time();
    s_failed_pos = (s_failed_pos + 1) % FAILED_MAX;
    xSemaphoreGive(s_mtx);
}

/* reserve a slot for a new tile: empty first, then least recently used unpinned */
static slot_t *claim_slot(const tile_key_t *k)
{
    slot_t *best = NULL;
    xSemaphoreTake(s_mtx, portMAX_DELAY);
    for (int i = 0; i < CACHE_SLOTS; i++) {
        slot_t *s = &s_slots[i];
        if (s->state == SLOT_EMPTY) { best = s; break; }
        if (s->state == SLOT_READY && !s->pinned && (!best || s->lru < best->lru)) best = s;
    }
    if (best) {
        best->key = *k;
        best->state = SLOT_LOADING;
    }
    xSemaphoreGive(s_mtx);
    return best;
}

static void tiles_task(void *arg)
{
    http_session_t sess = { 0 };
    http_buf_t buf;
    http_buf_init(&buf, 256 * 1024);

    for (;;) {
        tile_key_t job;
        if (!wifi_mgr_connected() || !next_job(&job)) {
            ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(1000));
            continue;
        }

        char url[128];
        snprintf(url, sizeof(url), TILE_URL,
                 (unsigned)job.z, (unsigned long)job.x, (unsigned long)job.y);
        int status;
        if (http_get(&sess, url, &buf, &status) != ESP_OK) {
            mark_failed(&job);
            if (status == 0) vTaskDelay(pdMS_TO_TICKS(500));
            continue;
        }

        unsigned char *out = NULL;
        unsigned w = 0, h = 0;
        unsigned err = lodepng_decode32(&out, &w, &h, (const unsigned char *)buf.data, buf.len);
        lv_draw_buf_t *img = (lv_draw_buf_t *)out;
        if (err || !img || w != TILE_SIZE || h != TILE_SIZE) {
            ESP_LOGW(TAG, "decode failed z%u/%lu/%lu (err %u, %ux%u)", job.z, (unsigned long)job.x,
                     (unsigned long)job.y, err, w, h);
            if (img) lv_draw_buf_destroy(img);
            mark_failed(&job);
            continue;
        }

        slot_t *slot = claim_slot(&job);
        if (slot) {
            uint16_t *d = slot->px;
            for (int y = 0; y < TILE_SIZE; y++) {
                const uint8_t *p = img->data + (size_t)y * img->header.stride;
                for (int x = 0; x < TILE_SIZE; x++, p += 4) {
                    *d++ = (uint16_t)(((p[0] & 0xF8) << 8) | ((p[1] & 0xFC) << 3) | (p[2] >> 3));
                }
            }
            xSemaphoreTake(s_mtx, portMAX_DELAY);
            slot->state = SLOT_READY;
            slot->lru = ++s_lru_clock;
            s_version++;
            xSemaphoreGive(s_mtx);
        }
        lv_draw_buf_destroy(img);
    }
}

void tiles_start(void)
{
    s_mtx = xSemaphoreCreateMutex();
    for (int i = 0; i < CACHE_SLOTS; i++) {
        slot_t *s = &s_slots[i];
        s->px = heap_caps_malloc(TILE_SIZE * TILE_SIZE * 2, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (!s->px) {
            ESP_LOGE(TAG, "only %d tile slots allocated", i);
            break;
        }
        s->dsc.header.magic = LV_IMAGE_HEADER_MAGIC;
        s->dsc.header.cf = LV_COLOR_FORMAT_RGB565;
        s->dsc.header.w = TILE_SIZE;
        s->dsc.header.h = TILE_SIZE;
        s->dsc.header.stride = TILE_SIZE * 2;
        s->dsc.data_size = TILE_SIZE * TILE_SIZE * 2;
        s->dsc.data = (const uint8_t *)s->px;
    }
    /* mark unallocated slots unusable */
    for (int i = 0; i < CACHE_SLOTS; i++) {
        if (!s_slots[i].px) s_slots[i].state = SLOT_LOADING;
    }
    xTaskCreatePinnedToCore(tiles_task, "tiles", 8 * 1024, NULL, 2, &s_task, 0);
}

bool tiles_debug_copy(uint16_t *dst)
{
    bool ok = false;
    xSemaphoreTake(s_mtx, portMAX_DELAY);
    for (int i = 0; i < CACHE_SLOTS && !ok; i++) {
        if (s_slots[i].state == SLOT_READY) {
            memcpy(dst, s_slots[i].px, TILE_SIZE * TILE_SIZE * 2);
            ESP_LOGI(TAG, "debug slot %d: z%u/%lu/%lu", i, s_slots[i].key.z,
                     (unsigned long)s_slots[i].key.x, (unsigned long)s_slots[i].key.y);
            ok = true;
        }
    }
    xSemaphoreGive(s_mtx);
    return ok;
}
