#include "daystats.h"
#include "airlines.h"

#include <ctype.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "esp_timer.h"
#include "esp_log.h"
#include "esp_heap_caps.h"
#include "nvs.h"

static const char *TAG = "stats";

#define NVS_NS        "skytrace"
#define NVS_KEY       "stats"
#define STORE_VER     1
#define MAX_COUNTS    40                 /* different airlines / types tracked per day */
#define BLOOM_BYTES   2048               /* "seen today" set: ~3 % false positives at 2000 aircraft */
#define SAVE_EVERY_US (15LL * 60 * 1000000)

typedef struct {
    uint32_t ver;
    int32_t day;
    uint16_t unique, military;
    uint16_t hours[24];
    stats_rec_t highest, fastest, closest;
    stats_count_t airlines[MAX_COUNTS], types[MAX_COUNTS];
    uint8_t n_airlines, n_types;
    uint8_t bloom[BLOOM_BYTES];
} store_t;

static store_t *s;                /* PSRAM */
static SemaphoreHandle_t s_mtx;
static volatile uint32_t s_version;
static bool s_dirty;
static int64_t s_saved_us;

/* ------------------------------------------------------------------ seen set */

static uint32_t mix(uint32_t h)
{
    h ^= h >> 16;
    h *= 0x85EBCA6B;
    h ^= h >> 13;
    h *= 0xC2B2AE35;
    h ^= h >> 16;
    return h;
}

/* adds the address; true if it was not in the set yet */
static bool bloom_add(const char *hex)
{
    uint32_t v = (uint32_t)strtoul(hex, NULL, 16) ^ (hex[0] == '~' ? 0x1000000u : 0);   /* ~ = non-ICAO */
    bool fresh = false;
    for (uint32_t k = 0; k < 3; k++) {
        uint32_t bit = mix(v + k * 0x9E3779B9u) % (BLOOM_BYTES * 8);
        uint8_t m = (uint8_t)(1u << (bit & 7));
        if (!(s->bloom[bit >> 3] & m)) {
            fresh = true;
            s->bloom[bit >> 3] |= m;
        }
    }
    return fresh;
}

/* ------------------------------------------------------------------ helpers */

static void count(stats_count_t *arr, uint8_t *n, const char *code, const char *name)
{
    if (!code[0]) return;
    for (int i = 0; i < *n; i++) {
        if (strcmp(arr[i].code, code) == 0) {
            arr[i].n++;
            if (!arr[i].name[0] && name[0]) strlcpy(arr[i].name, name, sizeof(arr[i].name));
            return;
        }
    }
    if (*n >= MAX_COUNTS) return;
    stats_count_t *c = &arr[(*n)++];
    strlcpy(c->code, code, sizeof(c->code));
    strlcpy(c->name, name, sizeof(c->name));
    c->n = 1;
}

static void record(stats_rec_t *r, const aircraft_t *a, int32_t v, bool lower_is_better)
{
    if (r->set && (lower_is_better ? v >= r->value : v <= r->value)) return;
    r->set = true;
    r->value = v;
    strlcpy(r->name, a->flight[0] ? a->flight : a->reg[0] ? a->reg : a->hex, sizeof(r->name));
    strlcpy(r->type, a->type, sizeof(r->type));
}

/* "RYR1234" -> "RYR"; "" for callsigns that aren't airline flights (registrations, ...) */
static void airline_code(const char *call, char *out)
{
    out[0] = 0;
    if (strlen(call) < 4) return;
    for (int i = 0; i < 3; i++) {
        if (!isalpha((unsigned char)call[i])) return;
    }
    if (!isdigit((unsigned char)call[3])) return;
    memcpy(out, call, 3);
    out[3] = 0;
}

static int32_t today(int *hour)
{
    time_t now = time(NULL);
    struct tm tm;
    localtime_r(&now, &tm);
    if (tm.tm_year < 124) return 0;   /* clock not set yet */
    if (hour) *hour = tm.tm_hour;
    return (tm.tm_year + 1900) * 10000 + (tm.tm_mon + 1) * 100 + tm.tm_mday;
}

static void save(void)
{
    nvs_handle_t h;
    if (nvs_open(NVS_NS, NVS_READWRITE, &h) != ESP_OK) return;
    esp_err_t e = nvs_set_blob(h, NVS_KEY, s, sizeof(*s));
    if (e == ESP_OK) e = nvs_commit(h);
    nvs_close(h);
    if (e != ESP_OK) ESP_LOGW(TAG, "save failed: %s", esp_err_to_name(e));
    s_dirty = false;
    s_saved_us = esp_timer_get_time();
}

static void reset_day(int32_t day)
{
    memset(s, 0, sizeof(*s));
    s->ver = STORE_VER;
    s->day = day;
}

/* ------------------------------------------------------------------ API */

void daystats_init(void)
{
    s_mtx = xSemaphoreCreateMutex();
    s = heap_caps_calloc(1, sizeof(*s), MALLOC_CAP_SPIRAM);
    assert(s);
    nvs_handle_t h;
    if (nvs_open(NVS_NS, NVS_READONLY, &h) == ESP_OK) {
        size_t len = sizeof(*s);
        if (nvs_get_blob(h, NVS_KEY, s, &len) != ESP_OK || len != sizeof(*s) || s->ver != STORE_VER) {
            memset(s, 0, sizeof(*s));
        }
        nvs_close(h);
    }
    if (s->n_airlines > MAX_COUNTS) s->n_airlines = 0;
    if (s->n_types > MAX_COUNTS) s->n_types = 0;
    s_saved_us = esp_timer_get_time();
    ESP_LOGI(TAG, "day %ld: %u aircraft", (long)s->day, s->unique);
}

void daystats_add(const aircraft_t *list, int n)
{
    int hour = 0;
    int32_t day = today(&hour);
    if (!day) return;

    xSemaphoreTake(s_mtx, portMAX_DELAY);
    if (day != s->day) {
        if (s->day) ESP_LOGI(TAG, "new day, yesterday %u aircraft", s->unique);
        reset_day(day);
        s_dirty = true;
    }
    for (int i = 0; i < n; i++) {
        const aircraft_t *a = &list[i];
        if (bloom_add(a->hex)) {
            s->unique++;
            s->hours[hour]++;
            if (a->military) s->military++;
            char al[4];
            airline_code(a->flight, al);
            const char *an = al[0] ? airline_name(al) : NULL;
            count(s->airlines, &s->n_airlines, al, an ? an : a->owner);
            count(s->types, &s->n_types, a->type, a->desc);
            s_dirty = true;
        }
        if (a->on_ground) continue;
        if (a->has_alt) record(&s->highest, a, a->alt_ft, false);
        if (a->has_gs) record(&s->fastest, a, (int32_t)a->gs_kt, false);
        record(&s->closest, a, (int32_t)(a->dist_nm * 100), true);
    }
    s_version++;
    bool save_now = s_dirty && esp_timer_get_time() - s_saved_us > SAVE_EVERY_US;
    if (save_now) save();
    xSemaphoreGive(s_mtx);
}

static int cmp_count(const void *a, const void *b)
{
    return (int)((const stats_count_t *)b)->n - (int)((const stats_count_t *)a)->n;
}

static void top(const stats_count_t *src, int n, stats_count_t *dst, int *n_out)
{
    stats_count_t tmp[MAX_COUNTS];
    memcpy(tmp, src, n * sizeof(tmp[0]));
    qsort(tmp, n, sizeof(tmp[0]), cmp_count);
    memset(dst, 0, STATS_TOP * sizeof(*dst));
    memcpy(dst, tmp, (n < STATS_TOP ? n : STATS_TOP) * sizeof(*dst));
    *n_out = n;
}

void daystats_get(stats_t *out)
{
    memset(out, 0, sizeof(*out));
    xSemaphoreTake(s_mtx, portMAX_DELAY);
    out->valid = s->day != 0 && s->day == today(NULL);
    if (out->valid) {
        out->day = s->day;
        out->unique = s->unique;
        out->military = s->military;
        memcpy(out->hours, s->hours, sizeof(out->hours));
        out->highest = s->highest;
        out->fastest = s->fastest;
        out->closest = s->closest;
        top(s->airlines, s->n_airlines, out->airlines, &out->n_airlines);
        top(s->types, s->n_types, out->types, &out->n_types);
    }
    out->version = s_version;
    xSemaphoreGive(s_mtx);
}

uint32_t daystats_version(void)
{
    return s_version;
}
