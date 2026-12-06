#include "services.h"
#include "settings.h"
#include "wifi_mgr.h"
#include "http_util.h"
#include "daystats.h"
#include "jpeg_decoder.h"

#include <string.h>
#include <stdlib.h>
#include <math.h>
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "esp_timer.h"
#include "esp_log.h"
#include "esp_heap_caps.h"
#include "cJSON.h"
#include "nvs.h"

static const char *TAG = "services";

#define AIRCRAFT_PARSE_MAX 1500
#define WEATHER_PERIOD_US  (10LL * 60 * 1000000)
#define WEATHER_RETRY_US   (60LL * 1000000)
#define EMERG_PERIOD_US    (30LL * 1000000)
#define ADSB_GAP_US        1100000          /* adsb.fi allows 1 request per second */

static SemaphoreHandle_t s_mtx;
static TaskHandle_t s_task;

/* shared state (guarded by s_mtx) */
static aircraft_t *s_ac;           /* AIRCRAFT_MAX */
static int s_ac_count, s_ac_total;
static int64_t s_ac_fetched_us;
static bool s_ac_ok;
static char s_ac_status[64] = "Waiting for Wi-Fi...";
static volatile uint32_t s_ac_version;
static volatile bool s_ac_force;

static char s_track_hex[8];        /* selected aircraft kept in the list */
static int64_t s_adsb_last_us;

static aircraft_t *s_em;           /* EMERG_MAX */
static int s_em_count;
static int64_t s_em_fetched_us;
static bool s_em_ok;
static char s_em_status[48] = "Checking...";
static volatile uint32_t s_em_version;
static volatile bool s_em_force;
static volatile bool s_em_demo;

static weather_t s_wx;
static volatile uint32_t s_wx_version;
static volatile bool s_wx_force;

static route_t s_route;
static char s_route_req[10];
static volatile bool s_route_pending;
static volatile uint32_t s_route_version;

static photo_t s_photo;
static char s_photo_req[8];
static volatile bool s_photo_pending;
static volatile uint32_t s_photo_version;

static geo_result_t s_geo[GEO_MAX];
static int s_geo_count;
static char s_geo_status[64];
static char s_geo_req[64];
static volatile bool s_geo_pending;
static volatile uint32_t s_geo_version;

/* ------------------------------------------------------------------ helpers */

static void *psram_malloc(size_t sz)
{
    void *p = heap_caps_malloc(sz, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    return p ? p : malloc(sz);
}

static void lock(void) { xSemaphoreTake(s_mtx, portMAX_DELAY); }
static void unlock(void) { xSemaphoreGive(s_mtx); }
static void wake(void) { if (s_task) xTaskNotifyGive(s_task); }

#define DEG2RAD(d) ((d) * M_PI / 180.0)
#define RAD2DEG(r) ((r) * 180.0 / M_PI)

double geo_distance_nm(double lat1, double lon1, double lat2, double lon2)
{
    double p1 = DEG2RAD(lat1), p2 = DEG2RAD(lat2);
    double dp = p2 - p1, dl = DEG2RAD(lon2 - lon1);
    double a = sin(dp / 2) * sin(dp / 2) + cos(p1) * cos(p2) * sin(dl / 2) * sin(dl / 2);
    return 2 * atan2(sqrt(a), sqrt(1 - a)) * 3440.065;
}

double geo_bearing(double lat1, double lon1, double lat2, double lon2)
{
    double p1 = DEG2RAD(lat1), p2 = DEG2RAD(lat2), dl = DEG2RAD(lon2 - lon1);
    double y = sin(dl) * cos(p2);
    double x = cos(p1) * sin(p2) - sin(p1) * cos(p2) * cos(dl);
    double b = RAD2DEG(atan2(y, x));
    return fmod(b + 360.0, 360.0);
}

static void jstr(const cJSON *o, const char *key, char *dst, size_t len)
{
    dst[0] = 0;
    const cJSON *it = cJSON_GetObjectItemCaseSensitive(o, key);
    if (!cJSON_IsString(it) || !it->valuestring) return;
    strlcpy(dst, it->valuestring, len);
    /* trim trailing spaces (adsb callsigns are space padded) */
    size_t n = strlen(dst);
    while (n && dst[n - 1] == ' ') dst[--n] = 0;
}

static bool jnum(const cJSON *o, const char *key, double *out)
{
    const cJSON *it = cJSON_GetObjectItemCaseSensitive(o, key);
    if (!cJSON_IsNumber(it)) return false;
    *out = it->valuedouble;
    return true;
}

static double jnum_or(const cJSON *o, const char *key, double def)
{
    double v;
    return jnum(o, key, &v) ? v : def;
}

static double jarr_num(const cJSON *arr, int i, double def)
{
    const cJSON *it = cJSON_GetArrayItem(arr, i);
    return cJSON_IsNumber(it) ? it->valuedouble : def;
}

static const char *jarr_str(const cJSON *arr, int i)
{
    const cJSON *it = cJSON_GetArrayItem(arr, i);
    return cJSON_IsString(it) ? it->valuestring : "";
}

/* "2026-12-06T07:25" -> "07:25" */
static void time_part(const char *iso, char *dst, size_t len)
{
    const char *t = strchr(iso, 'T');
    strlcpy(dst, t ? t + 1 : iso, len);
}

/* ------------------------------------------------------------------ aircraft */

static int cmp_dist(const void *a, const void *b)
{
    float da = ((const aircraft_t *)a)->dist_nm, db = ((const aircraft_t *)b)->dist_nm;
    return (da > db) - (da < db);
}

/* wait so adsb.fi requests are at least ADSB_GAP_US apart (services task only) */
static void adsb_gate(void)
{
    int64_t wait = s_adsb_last_us + ADSB_GAP_US - esp_timer_get_time();
    if (wait > 0) vTaskDelay(pdMS_TO_TICKS(wait / 1000 + 1));
    s_adsb_last_us = esp_timer_get_time();
}

/* one aircraft object of an adsb.fi response; false if it has no position */
static bool parse_aircraft(const cJSON *it, const settings_t *cfg, aircraft_t *a)
{
    double lat, lon;
    if (!jnum(it, "lat", &lat) || !jnum(it, "lon", &lon)) return false;
    memset(a, 0, sizeof(*a));
    a->lat = lat;
    a->lon = lon;
    jstr(it, "hex", a->hex, sizeof(a->hex));
    jstr(it, "flight", a->flight, sizeof(a->flight));
    jstr(it, "r", a->reg, sizeof(a->reg));
    jstr(it, "t", a->type, sizeof(a->type));
    jstr(it, "desc", a->desc, sizeof(a->desc));
    jstr(it, "ownOp", a->owner, sizeof(a->owner));
    jstr(it, "squawk", a->squawk, sizeof(a->squawk));
    jstr(it, "category", a->category, sizeof(a->category));
    jstr(it, "emergency", a->emergency, sizeof(a->emergency));

    const cJSON *alt = cJSON_GetObjectItemCaseSensitive(it, "alt_baro");
    if (cJSON_IsString(alt) && alt->valuestring && strcmp(alt->valuestring, "ground") == 0) {
        a->on_ground = true;
        a->has_alt = true;
        a->alt_ft = 0;
    } else if (cJSON_IsNumber(alt)) {
        a->has_alt = true;
        a->alt_ft = (int32_t)alt->valuedouble;
    } else {
        double g;
        if (jnum(it, "alt_geom", &g)) { a->has_alt = true; a->alt_ft = (int32_t)g; }
    }
    double v;
    if (jnum(it, "gs", &v)) { a->has_gs = true; a->gs_kt = (float)v; }
    if (jnum(it, "track", &v) || jnum(it, "true_heading", &v) || jnum(it, "mag_heading", &v)) {
        a->has_track = true;
        a->track = (float)v;
    }
    if (jnum(it, "baro_rate", &v) || jnum(it, "geom_rate", &v)) {
        a->has_vrate = true;
        a->vrate_fpm = (int32_t)v;
    }
    a->seen_pos = (float)jnum_or(it, "seen_pos", jnum_or(it, "seen", 0));
    a->military = ((int)jnum_or(it, "dbFlags", 0) & 1) != 0;
    a->dist_nm = (float)geo_distance_nm(cfg->lat, cfg->lon, lat, lon);
    a->bearing = (float)geo_bearing(cfg->lat, cfg->lon, lat, lon);
    return true;
}

static const cJSON *aircraft_array(const cJSON *root)
{
    const cJSON *arr = cJSON_GetObjectItemCaseSensitive(root, "ac");
    if (!cJSON_IsArray(arr)) arr = cJSON_GetObjectItemCaseSensitive(root, "aircraft");
    return arr;
}

/* GET an adsb.fi v2 endpoint and parse it into out (up to max); returns the count or -1 */
static int fetch_list(http_session_t *sess, http_buf_t *buf, const settings_t *cfg, const char *path,
                      aircraft_t *out, int max)
{
    char url[128];
    snprintf(url, sizeof(url), "https://opendata.adsb.fi/api/v2/%s", path);
    int status;
    adsb_gate();
    if (http_get(sess, url, buf, &status) != ESP_OK) {
        ESP_LOGW(TAG, "%s: HTTP %d", path, status);
        return -1;
    }
    cJSON *root = cJSON_ParseWithLength(buf->data, buf->len);
    if (!root) return -1;
    int n = 0;
    const cJSON *it;
    cJSON_ArrayForEach(it, aircraft_array(root)) {
        if (n >= max) break;
        if (parse_aircraft(it, cfg, &out[n])) n++;
    }
    cJSON_Delete(root);
    return n;
}

static void fetch_aircraft(http_session_t *sess, http_buf_t *buf, const settings_t *cfg)
{
    char url[160];
    snprintf(url, sizeof(url), "https://opendata.adsb.fi/api/v3/lat/%.4f/lon/%.4f/dist/%u",
             cfg->lat, cfg->lon, cfg->radius_nm);
    int status;
    adsb_gate();
    esp_err_t err = http_get(sess, url, buf, &status);
    if (err != ESP_OK) {
        lock();
        s_ac_ok = false;
        if (status == 429) snprintf(s_ac_status, sizeof(s_ac_status), "adsb.fi rate limited");
        else if (status) snprintf(s_ac_status, sizeof(s_ac_status), "adsb.fi HTTP %d", status);
        else snprintf(s_ac_status, sizeof(s_ac_status), "adsb.fi unreachable");
        s_ac_version++;
        unlock();
        return;
    }

    cJSON *root = cJSON_ParseWithLength(buf->data, buf->len);
    if (!root) {
        lock();
        s_ac_ok = false;
        snprintf(s_ac_status, sizeof(s_ac_status), "adsb.fi: bad JSON");
        s_ac_version++;
        unlock();
        return;
    }
    const cJSON *arr = aircraft_array(root);
    int n = cJSON_IsArray(arr) ? cJSON_GetArraySize(arr) : 0;
    if (n > AIRCRAFT_PARSE_MAX) n = AIRCRAFT_PARSE_MAX;
    /* one spare entry for the tracked aircraft */
    aircraft_t *tmp = heap_caps_calloc(n + 1, sizeof(aircraft_t), MALLOC_CAP_SPIRAM);
    int cnt = 0;
    if (tmp) {
        const cJSON *it;
        cJSON_ArrayForEach(it, arr) {
            if (cnt >= n) break;
            if (parse_aircraft(it, cfg, &tmp[cnt])) cnt++;
        }
        if (cnt > AIRCRAFT_MAX) qsort(tmp, cnt, sizeof(aircraft_t), cmp_dist);
    }
    cJSON_Delete(root);
    if (tmp) daystats_add(tmp, cnt);   /* only aircraft inside the radius, before the tracked one is added */

    int used = cnt > AIRCRAFT_MAX ? AIRCRAFT_MAX : cnt;
    if (tmp) {
        /* keep the tracked (selected) aircraft even when it is outside the radius or cut off */
        char trk[8];
        lock();
        strlcpy(trk, s_track_hex, sizeof(trk));
        unlock();
        if (trk[0]) {
            int f = -1;
            for (int i = 0; i < cnt && f < 0; i++) {
                if (strcmp(tmp[i].hex, trk) == 0) f = i;
            }
            aircraft_t extra;
            bool have = false;
            if (f >= used) {
                extra = tmp[f];
                have = true;
            } else if (f < 0) {
                char path[24];
                snprintf(path, sizeof(path), "hex/%s", trk);
                have = fetch_list(sess, buf, cfg, path, &extra, 1) == 1;
            }
            if (have) tmp[used < AIRCRAFT_MAX ? used++ : AIRCRAFT_MAX - 1] = extra;
        }
    }

    lock();
    s_ac_total = cnt;
    s_ac_count = used;
    if (tmp) memcpy(s_ac, tmp, s_ac_count * sizeof(aircraft_t));
    s_ac_fetched_us = esp_timer_get_time();
    s_ac_ok = tmp != NULL;
    if (tmp) snprintf(s_ac_status, sizeof(s_ac_status), "%d aircraft", cnt);
    else snprintf(s_ac_status, sizeof(s_ac_status), "out of memory");
    s_ac_version++;
    unlock();
    heap_caps_free(tmp);
    ESP_LOGI(TAG, "aircraft: %d (%u bytes)", cnt, (unsigned)buf->len);
}

void services_track_set(const char *hex)
{
    lock();
    bool changed = strcmp(s_track_hex, hex ? hex : "") != 0;
    strlcpy(s_track_hex, hex ? hex : "", sizeof(s_track_hex));
    unlock();
    /* fetch right away so a far-away aircraft shows up without waiting a whole interval */
    if (changed && hex && hex[0]) services_aircraft_refresh_now();
}

/* ------------------------------------------------------------------ emergencies */

emerg_kind_t aircraft_emergency(const aircraft_t *a)
{
    const char *sq = a->squawk, *em = a->emergency;
    if (!strcmp(sq, "7500") || !strcmp(em, "unlawful")) return EMERG_HIJACK;
    if (!strcmp(em, "downed")) return EMERG_DOWNED;
    if (!strcmp(sq, "7700") || !strcmp(em, "general")) return EMERG_GENERAL;
    if (!strcmp(sq, "7600") || !strcmp(em, "nordo")) return EMERG_RADIO;
    if (!strcmp(em, "minfuel")) return EMERG_FUEL;
    if (!strcmp(em, "lifeguard")) return EMERG_MEDICAL;
    if (em[0] && strcmp(em, "none") != 0) return EMERG_OTHER;
    return EMERG_NONE;
}

static int cmp_emerg(const void *pa, const void *pb)
{
    const aircraft_t *a = pa, *b = pb;
    int ka = aircraft_emergency(a), kb = aircraft_emergency(b);
    if (ka != kb) return ka - kb;
    return (a->dist_nm > b->dist_nm) - (a->dist_nm < b->dist_nm);
}

static bool em_has(const aircraft_t *list, int n, const char *hex)
{
    for (int i = 0; i < n; i++) {
        if (strcmp(list[i].hex, hex) == 0) return true;
    }
    return false;
}

/* Squawk 7500/7700/7600 worldwide, plus aircraft near home that set the ADS-B emergency field
 * with a normal squawk (e.g. minimum fuel, lifeguard) */
static void fetch_emergencies(http_session_t *sess, http_buf_t *buf, const settings_t *cfg)
{
    static const char *const squawks[] = { "7500", "7700", "7600" };
    aircraft_t *list = heap_caps_calloc(EMERG_MAX, sizeof(aircraft_t), MALLOC_CAP_SPIRAM);
    aircraft_t *part = heap_caps_calloc(EMERG_MAX, sizeof(aircraft_t), MALLOC_CAP_SPIRAM);
    if (!list || !part) {
        heap_caps_free(list);
        heap_caps_free(part);
        return;
    }
    int n = 0, failed = 0;
    for (size_t q = 0; q < sizeof(squawks) / sizeof(squawks[0]); q++) {
        char path[16];
        snprintf(path, sizeof(path), "sqk/%s", squawks[q]);
        int k = fetch_list(sess, buf, cfg, path, part, EMERG_MAX);
        if (k < 0) {
            failed++;
            continue;
        }
        for (int i = 0; i < k && n < EMERG_MAX; i++) {
            if (!em_has(list, n, part[i].hex)) list[n++] = part[i];
        }
    }
    lock();
    for (int i = 0; i < s_ac_count && n < EMERG_MAX; i++) {
        if (aircraft_emergency(&s_ac[i]) != EMERG_NONE && !em_has(list, n, s_ac[i].hex)) list[n++] = s_ac[i];
    }
    unlock();
    qsort(list, n, sizeof(aircraft_t), cmp_emerg);

    lock();
    memcpy(s_em, list, n * sizeof(aircraft_t));
    s_em_count = n;
    s_em_fetched_us = esp_timer_get_time();
    s_em_ok = failed == 0;
    if (failed == 3) snprintf(s_em_status, sizeof(s_em_status), "adsb.fi unreachable");
    else if (failed) snprintf(s_em_status, sizeof(s_em_status), "Some checks failed");
    else s_em_status[0] = 0;
    s_em_version++;
    unlock();
    heap_caps_free(list);
    heap_caps_free(part);
    ESP_LOGI(TAG, "emergencies: %d", n);
}

uint32_t services_emerg_version(void) { return s_em_version; }

void services_emerg_snapshot(emerg_snapshot_t *out)
{
    lock();
    memcpy(out->list, s_em, s_em_count * sizeof(aircraft_t));
    out->count = s_em_count;
    out->fetched_us = s_em_fetched_us;
    out->ok = s_em_ok;
    out->version = s_em_version;
    strlcpy(out->status, s_em_status, sizeof(out->status));
    unlock();
}

static void fetch_emerg_demo(http_session_t *sess, http_buf_t *buf, const settings_t *cfg)
{
    static const char *const sq[] = { "7700", "7600", "7500", "1000" };
    aircraft_t *list = heap_caps_calloc(EMERG_MAX, sizeof(aircraft_t), MALLOC_CAP_SPIRAM);
    if (!list) return;
    int n = fetch_list(sess, buf, cfg, "mil", list, EMERG_MAX);
    if (n > 4) n = 4;
    for (int i = 0; i < n; i++) {
        strlcpy(list[i].squawk, sq[i], sizeof(list[i].squawk));
        strlcpy(list[i].emergency, i == 3 ? "lifeguard" : "none", sizeof(list[i].emergency));
    }
    if (n < 0) n = 0;
    qsort(list, n, sizeof(aircraft_t), cmp_emerg);
    lock();
    memcpy(s_em, list, n * sizeof(aircraft_t));
    s_em_count = n;
    s_em_fetched_us = esp_timer_get_time();
    s_em_ok = true;
    strlcpy(s_em_status, "DEMO data", sizeof(s_em_status));
    s_em_version++;
    unlock();
    heap_caps_free(list);
}

void services_emerg_debug_demo(void)
{
    s_em_demo = true;
    wake();
}

void services_emerg_refresh_now(void)
{
    s_em_force = true;
    wake();
}

uint32_t services_aircraft_version(void) { return s_ac_version; }

void services_aircraft_snapshot(aircraft_snapshot_t *out)
{
    lock();
    memcpy(out->list, s_ac, s_ac_count * sizeof(aircraft_t));
    out->count = s_ac_count;
    out->total = s_ac_total;
    out->fetched_us = s_ac_fetched_us;
    out->ok = s_ac_ok;
    out->version = s_ac_version;
    strlcpy(out->status, s_ac_status, sizeof(out->status));
    unlock();
}

void services_aircraft_refresh_now(void)
{
    s_ac_force = true;
    wake();
}

/* ------------------------------------------------------------------ clock time zone */

#define TZ_NVS_NS  "skytrace"
#define TZ_NVS_KEY "tzoff"

/* Set the clock's time zone from a UTC offset (seconds). The offset comes from Open-Meteo for the
 * home location and is saved, so the clock is right straight after boot. */
static void tz_apply(int off, bool save)
{
    static int s_cur = 0x7FFFFFFF;
    if (off == s_cur) return;
    s_cur = off;
    /* POSIX TZ: the zone name must be at least 3 letters (a shorter one is rejected and the
     * C library falls back to UTC) and the sign is inverted */
    int a = off < 0 ? -off : off;
    char tz[24];
    snprintf(tz, sizeof(tz), "LOC%c%02d:%02d", off >= 0 ? '-' : '+', a / 3600, (a % 3600) / 60);
    setenv("TZ", tz, 1);
    tzset();
    if (save) {
        nvs_handle_t h;
        if (nvs_open(TZ_NVS_NS, NVS_READWRITE, &h) == ESP_OK) {
            nvs_set_i32(h, TZ_NVS_KEY, off);
            nvs_commit(h);
            nvs_close(h);
        }
    }
}

static void tz_restore(void)
{
    nvs_handle_t h;
    int32_t off;
    if (nvs_open(TZ_NVS_NS, NVS_READONLY, &h) != ESP_OK) return;
    if (nvs_get_i32(h, TZ_NVS_KEY, &off) == ESP_OK) tz_apply(off, false);
    nvs_close(h);
}

/* ------------------------------------------------------------------ weather */

static void fetch_weather(http_buf_t *buf, const settings_t *cfg)
{
    const char *tu = cfg->units == UNITS_IMPERIAL ? "fahrenheit" : "celsius";
    const char *wu = cfg->units == UNITS_IMPERIAL ? "mph" : cfg->units == UNITS_AVIATION ? "kn" : "kmh";
    const char *pu = cfg->units == UNITS_IMPERIAL ? "inch" : "mm";
    char *url = malloc(768);
    if (!url) return;
    snprintf(url, 768,
             "https://api.open-meteo.com/v1/forecast?latitude=%.4f&longitude=%.4f"
             "&current=temperature_2m,relative_humidity_2m,apparent_temperature,is_day,precipitation,"
             "weather_code,cloud_cover,pressure_msl,wind_speed_10m,wind_direction_10m,wind_gusts_10m"
             "&hourly=temperature_2m,precipitation_probability,weather_code"
             "&daily=weather_code,temperature_2m_max,temperature_2m_min,precipitation_probability_max,sunrise,sunset"
             "&timezone=auto&forecast_days=%d&forecast_hours=%d"
             "&temperature_unit=%s&wind_speed_unit=%s&precipitation_unit=%s",
             cfg->lat, cfg->lon, WX_DAYS, WX_HOURS, tu, wu, pu);

    http_session_t sess = { 0 };
    int status;
    esp_err_t err = http_get(&sess, url, buf, &status);
    http_session_close(&sess);
    free(url);
    if (err != ESP_OK) return;

    cJSON *root = cJSON_ParseWithLength(buf->data, buf->len);
    if (!root) return;

    weather_t *w = heap_caps_calloc(1, sizeof(weather_t), MALLOC_CAP_SPIRAM);
    if (!w) { cJSON_Delete(root); return; }

    w->utc_offset_s = (int)jnum_or(root, "utc_offset_seconds", 0);
    jstr(root, "timezone_abbreviation", w->tz_abbr, sizeof(w->tz_abbr));

    const cJSON *cu = cJSON_GetObjectItemCaseSensitive(root, "current_units");
    jstr(cu, "temperature_2m", w->unit_temp, sizeof(w->unit_temp));
    jstr(cu, "wind_speed_10m", w->unit_wind, sizeof(w->unit_wind));
    jstr(cu, "precipitation", w->unit_precip, sizeof(w->unit_precip));

    const cJSON *c = cJSON_GetObjectItemCaseSensitive(root, "current");
    if (cJSON_IsObject(c)) {
        char t[20];
        jstr(c, "time", t, sizeof(t));
        time_part(t, w->updated, sizeof(w->updated));
        w->temp = jnum_or(c, "temperature_2m", NAN);
        w->feels = jnum_or(c, "apparent_temperature", NAN);
        w->humidity = jnum_or(c, "relative_humidity_2m", NAN);
        w->precip = jnum_or(c, "precipitation", NAN);
        w->cloud = jnum_or(c, "cloud_cover", NAN);
        w->pressure = jnum_or(c, "pressure_msl", NAN);
        w->wind = jnum_or(c, "wind_speed_10m", NAN);
        w->wind_dir = jnum_or(c, "wind_direction_10m", NAN);
        w->gusts = jnum_or(c, "wind_gusts_10m", NAN);
        w->code = (int)jnum_or(c, "weather_code", 0);
        w->is_day = jnum_or(c, "is_day", 1) != 0;
        w->valid = true;
    }

    const cJSON *d = cJSON_GetObjectItemCaseSensitive(root, "daily");
    if (cJSON_IsObject(d)) {
        const cJSON *dt = cJSON_GetObjectItemCaseSensitive(d, "time");
        const cJSON *dc = cJSON_GetObjectItemCaseSensitive(d, "weather_code");
        const cJSON *dmax = cJSON_GetObjectItemCaseSensitive(d, "temperature_2m_max");
        const cJSON *dmin = cJSON_GetObjectItemCaseSensitive(d, "temperature_2m_min");
        const cJSON *dp = cJSON_GetObjectItemCaseSensitive(d, "precipitation_probability_max");
        const cJSON *sr = cJSON_GetObjectItemCaseSensitive(d, "sunrise");
        const cJSON *ss = cJSON_GetObjectItemCaseSensitive(d, "sunset");
        int n = cJSON_GetArraySize(dt);
        if (n > WX_DAYS) n = WX_DAYS;
        for (int i = 0; i < n; i++) {
            strlcpy(w->daily[i].date, jarr_str(dt, i), sizeof(w->daily[i].date));
            w->daily[i].code = (int)jarr_num(dc, i, 0);
            w->daily[i].tmax = jarr_num(dmax, i, NAN);
            w->daily[i].tmin = jarr_num(dmin, i, NAN);
            w->daily[i].pprob = (int)jarr_num(dp, i, -1);
            time_part(jarr_str(sr, i), w->daily[i].sunrise, sizeof(w->daily[i].sunrise));
            time_part(jarr_str(ss, i), w->daily[i].sunset, sizeof(w->daily[i].sunset));
        }
        w->n_days = n;
    }

    const cJSON *h = cJSON_GetObjectItemCaseSensitive(root, "hourly");
    if (cJSON_IsObject(h)) {
        const cJSON *ht = cJSON_GetObjectItemCaseSensitive(h, "time");
        const cJSON *htemp = cJSON_GetObjectItemCaseSensitive(h, "temperature_2m");
        const cJSON *hp = cJSON_GetObjectItemCaseSensitive(h, "precipitation_probability");
        const cJSON *hc = cJSON_GetObjectItemCaseSensitive(h, "weather_code");
        int n = cJSON_GetArraySize(ht);
        if (n > WX_HOURS) n = WX_HOURS;
        for (int i = 0; i < n; i++) {
            const char *ts = strchr(jarr_str(ht, i), 'T');
            w->hourly[i].hour = ts ? atoi(ts + 1) : i;
            w->hourly[i].temp = jarr_num(htemp, i, NAN);
            w->hourly[i].pprob = (int)jarr_num(hp, i, 0);
            w->hourly[i].code = (int)jarr_num(hc, i, 0);
        }
        w->n_hours = n;
    }
    cJSON_Delete(root);

    if (w->valid) {
        w->fetched_us = esp_timer_get_time();
        tz_apply(w->utc_offset_s, true);

        lock();
        s_wx = *w;
        s_wx_version++;
        unlock();
        ESP_LOGI(TAG, "weather: %.1f%s code %d", w->temp, w->unit_temp, w->code);
    }
    heap_caps_free(w);
}

uint32_t services_weather_version(void) { return s_wx_version; }

void services_weather_get(weather_t *out)
{
    lock();
    *out = s_wx;
    unlock();
}

void services_weather_refresh_now(void)
{
    s_wx_force = true;
    wake();
}

/* ------------------------------------------------------------------ route */

static void airport_fields(const cJSON *ap, char *code, size_t code_len, char *city, size_t city_len)
{
    jstr(ap, "iata_code", code, code_len);
    if (!code[0]) jstr(ap, "icao_code", code, code_len);
    jstr(ap, "municipality", city, city_len);
    if (!city[0]) jstr(ap, "name", city, city_len);
}

static void fetch_route(http_buf_t *buf, const char *callsign)
{
    route_t r = { 0 };
    strlcpy(r.callsign, callsign, sizeof(r.callsign));
    r.done = true;

    char enc[32], url[96];
    url_encode(callsign, enc, sizeof(enc));
    snprintf(url, sizeof(url), "https://api.adsbdb.com/v0/callsign/%s", enc);
    http_session_t sess = { 0 };
    int status;
    if (http_get(&sess, url, buf, &status) == ESP_OK) {
        cJSON *root = cJSON_ParseWithLength(buf->data, buf->len);
        const cJSON *resp = cJSON_GetObjectItemCaseSensitive(root, "response");
        const cJSON *fr = cJSON_GetObjectItemCaseSensitive(resp, "flightroute");
        if (cJSON_IsObject(fr)) {
            const cJSON *al = cJSON_GetObjectItemCaseSensitive(fr, "airline");
            jstr(al, "name", r.airline, sizeof(r.airline));
            airport_fields(cJSON_GetObjectItemCaseSensitive(fr, "origin"), r.from_code, sizeof(r.from_code),
                           r.from_city, sizeof(r.from_city));
            airport_fields(cJSON_GetObjectItemCaseSensitive(fr, "destination"), r.to_code, sizeof(r.to_code),
                           r.to_city, sizeof(r.to_city));
            r.found = r.from_code[0] && r.to_code[0];
        }
        cJSON_Delete(root);
    }
    http_session_close(&sess);

    lock();
    /* only publish if this is still what the UI wants */
    if (strcmp(s_route_req, callsign) == 0) {
        s_route = r;
        s_route_version++;
    }
    unlock();
}

void services_route_request(const char *callsign)
{
    lock();
    if (strcmp(s_route_req, callsign) != 0 || !s_route.done) {
        strlcpy(s_route_req, callsign, sizeof(s_route_req));
        memset(&s_route, 0, sizeof(s_route));
        strlcpy(s_route.callsign, callsign, sizeof(s_route.callsign));
        s_route_pending = callsign[0] != 0;
        s_route_version++;
    }
    unlock();
    wake();
}

uint32_t services_route_version(void) { return s_route_version; }

void services_route_get(route_t *out)
{
    lock();
    *out = s_route;
    unlock();
}

/* ------------------------------------------------------------------ photo */

static bool photo_wanted(const char *hex)
{
    lock();
    bool same = strcmp(s_photo_req, hex) == 0;
    unlock();
    return same;
}

/* RGB888 (w x h) -> RGB565 (PHOTO_W wide, height to keep the aspect, at most PHOTO_MAX_H), bilinear */
static uint16_t *photo_scale(const uint8_t *src, int w, int h, int *ow, int *oh)
{
    int dw = PHOTO_W, dh = h * PHOTO_W / w;
    if (dh > PHOTO_MAX_H) {
        dh = PHOTO_MAX_H;
        dw = w * PHOTO_MAX_H / h;
    }
    uint16_t *dst = heap_caps_malloc(dw * dh * 2, MALLOC_CAP_SPIRAM);
    if (!dst) return NULL;
    for (int y = 0; y < dh; y++) {
        float fy = (y + 0.5f) * h / dh - 0.5f;
        if (fy < 0) fy = 0;
        int y0 = (int)fy, y1 = y0 + 1 < h ? y0 + 1 : y0;
        float ty = fy - y0;
        for (int x = 0; x < dw; x++) {
            float fx = (x + 0.5f) * w / dw - 0.5f;
            if (fx < 0) fx = 0;
            int x0 = (int)fx, x1 = x0 + 1 < w ? x0 + 1 : x0;
            float tx = fx - x0;
            const uint8_t *a = &src[(y0 * w + x0) * 3], *b = &src[(y0 * w + x1) * 3];
            const uint8_t *c = &src[(y1 * w + x0) * 3], *d = &src[(y1 * w + x1) * 3];
            int rgb[3];
            for (int k = 0; k < 3; k++) {
                float top = a[k] + (b[k] - a[k]) * tx, bot = c[k] + (d[k] - c[k]) * tx;
                rgb[k] = (int)(top + (bot - top) * ty + 0.5f);
            }
            dst[y * dw + x] = (uint16_t)(((rgb[0] & 0xF8) << 8) | ((rgb[1] & 0xFC) << 3) | (rgb[2] >> 3));
        }
    }
    *ow = dw;
    *oh = dh;
    return dst;
}

static void fetch_photo(http_buf_t *buf, const char *hex)
{
    photo_t p = { 0 };
    strlcpy(p.hex, hex, sizeof(p.hex));
    p.done = true;

    char url[160], img_url[160] = "";
    snprintf(url, sizeof(url), "https://airport-data.com/api/ac_thumb.json?m=%s&n=1", hex);
    http_session_t sess = { 0 };
    int status;
    if (http_get(&sess, url, buf, &status) == ESP_OK) {
        cJSON *root = cJSON_ParseWithLength(buf->data, buf->len);
        const cJSON *first = cJSON_GetArrayItem(cJSON_GetObjectItemCaseSensitive(root, "data"), 0);
        jstr(first, "image", img_url, sizeof(img_url));
        jstr(first, "photographer", p.credit, sizeof(p.credit));
        cJSON_Delete(root);
    }
    if (img_url[0] && photo_wanted(hex) && http_get(&sess, img_url, buf, &status) == ESP_OK) {
        esp_jpeg_image_cfg_t cfg = {
            .indata = (uint8_t *)buf->data,
            .indata_size = buf->len,
            .out_format = JPEG_IMAGE_FORMAT_RGB888,
            .out_scale = JPEG_IMAGE_SCALE_0,
        };
        esp_jpeg_image_output_t info;
        if (esp_jpeg_get_image_info(&cfg, &info) == ESP_OK && info.width >= 16 && info.height >= 16 &&
            info.width <= 1024 && info.height <= 1024) {
            size_t sz = (size_t)info.width * info.height * 3;
            uint8_t *rgb = heap_caps_malloc(sz, MALLOC_CAP_SPIRAM);
            cfg.outbuf = rgb;
            cfg.outbuf_size = sz;
            if (rgb && esp_jpeg_decode(&cfg, &info) == ESP_OK) {
                p.px = photo_scale(rgb, info.width, info.height, &p.w, &p.h);
                p.found = p.px != NULL;
            } else {
                ESP_LOGW(TAG, "photo %s: can't decode", hex);   /* e.g. progressive JPEG */
            }
            heap_caps_free(rgb);
        }
    }
    http_session_close(&sess);
    if (!p.found) p.credit[0] = 0;

    lock();
    if (strcmp(s_photo_req, hex) == 0) {
        heap_caps_free(s_photo.px);   /* never taken */
        s_photo = p;
        s_photo_version++;
        p.px = NULL;
    }
    unlock();
    heap_caps_free(p.px);             /* no longer wanted */
    ESP_LOGI(TAG, "photo %s: %s", hex, p.found ? "found" : "none");
}

void services_photo_request(const char *hex)
{
    lock();
    if (strcmp(s_photo_req, hex) != 0) {
        strlcpy(s_photo_req, hex, sizeof(s_photo_req));
        heap_caps_free(s_photo.px);
        memset(&s_photo, 0, sizeof(s_photo));
        strlcpy(s_photo.hex, hex, sizeof(s_photo.hex));
        s_photo_pending = hex[0] != 0;
        s_photo_version++;
    }
    unlock();
    wake();
}

uint32_t services_photo_version(void) { return s_photo_version; }

void services_photo_take(photo_t *out)
{
    lock();
    *out = s_photo;
    s_photo.px = NULL;
    unlock();
}

/* ------------------------------------------------------------------ geocode */

static void fetch_geocode(http_buf_t *buf, const char *query)
{
    char enc[160], url[256];
    url_encode(query, enc, sizeof(enc));
    snprintf(url, sizeof(url), "https://geocoding-api.open-meteo.com/v1/search?name=%s&count=%d&language=en&format=json",
             enc, GEO_MAX);
    geo_result_t res[GEO_MAX];
    int n = 0;
    char status[64] = "";
    http_session_t sess = { 0 };
    int code;
    if (http_get(&sess, url, buf, &code) == ESP_OK) {
        cJSON *root = cJSON_ParseWithLength(buf->data, buf->len);
        const cJSON *arr = cJSON_GetObjectItemCaseSensitive(root, "results");
        const cJSON *it;
        cJSON_ArrayForEach(it, arr) {
            if (n >= GEO_MAX) break;
            double lat, lon;
            if (!jnum(it, "latitude", &lat) || !jnum(it, "longitude", &lon)) continue;
            geo_result_t *g = &res[n++];
            jstr(it, "name", g->name, sizeof(g->name));
            char a1[32], country[32];
            jstr(it, "admin1", a1, sizeof(a1));
            jstr(it, "country", country, sizeof(country));
            snprintf(g->detail, sizeof(g->detail), "%s%s%s", a1, (a1[0] && country[0]) ? ", " : "", country);
            g->lat = lat;
            g->lon = lon;
        }
        cJSON_Delete(root);
        if (!n) strlcpy(status, "No places found", sizeof(status));
    } else {
        strlcpy(status, "Search failed (network)", sizeof(status));
        n = -1;
    }
    http_session_close(&sess);

    lock();
    s_geo_count = n;
    if (n > 0) memcpy(s_geo, res, n * sizeof(geo_result_t));
    strlcpy(s_geo_status, status, sizeof(s_geo_status));
    s_geo_version++;
    unlock();
}

void services_geocode_request(const char *query)
{
    lock();
    strlcpy(s_geo_req, query, sizeof(s_geo_req));
    s_geo_pending = true;
    unlock();
    wake();
}

uint32_t services_geocode_version(void) { return s_geo_version; }

int services_geocode_get(geo_result_t *out, int max, char *status, int status_len)
{
    lock();
    int n = s_geo_count;
    if (n > max) n = max;
    if (n > 0) memcpy(out, s_geo, n * sizeof(geo_result_t));
    if (status) strlcpy(status, s_geo_status, status_len);
    unlock();
    return n;
}

/* ------------------------------------------------------------------ task */

static void services_task(void *arg)
{
    http_buf_t buf;
    http_buf_init(&buf, 4 * 1024 * 1024);
    http_session_t ac_sess = { 0 };

    settings_t cfg;
    settings_get(&cfg);
    uint32_t cfg_ver = settings_version();
    int64_t next_ac = 0, next_wx = 0, next_em = 0;
    bool was_connected = false;

    for (;;) {
        ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(250));

        if (settings_version() != cfg_ver) {
            settings_t n;
            settings_get(&n);
            cfg_ver = settings_version();
            bool loc_changed = n.lat != cfg.lat || n.lon != cfg.lon;
            if (loc_changed || n.radius_nm != cfg.radius_nm) next_ac = 0;
            if (loc_changed) next_em = 0;   /* distances from home */
            if (loc_changed || n.units != cfg.units) next_wx = 0;
            if (n.refresh_s != cfg.refresh_s) next_ac = 0;
            cfg = n;
        }

        bool connected = wifi_mgr_connected();
        if (!connected) {
            if (was_connected) {
                http_session_close(&ac_sess);
                lock();
                snprintf(s_ac_status, sizeof(s_ac_status), "Wi-Fi disconnected");
                s_ac_version++;
                unlock();
            }
            was_connected = false;
            continue;
        }
        if (!was_connected) {
            was_connected = true;
            next_ac = next_wx = 0;
            next_em = esp_timer_get_time() + 3000000;   /* after the first aircraft fetch */
        }

        if (s_route_pending) {
            char cs[10];
            lock();
            strlcpy(cs, s_route_req, sizeof(cs));
            s_route_pending = false;
            unlock();
            if (cs[0]) fetch_route(&buf, cs);
        }
        if (s_photo_pending) {
            char hex[8];
            lock();
            strlcpy(hex, s_photo_req, sizeof(hex));
            s_photo_pending = false;
            unlock();
            if (hex[0]) fetch_photo(&buf, hex);
        }
        if (s_geo_pending) {
            char q[64];
            lock();
            strlcpy(q, s_geo_req, sizeof(q));
            s_geo_pending = false;
            unlock();
            fetch_geocode(&buf, q);
        }

        int64_t now = esp_timer_get_time();
        if (s_ac_force || now >= next_ac) {
            s_ac_force = false;
            fetch_aircraft(&ac_sess, &buf, &cfg);
            next_ac = esp_timer_get_time() + (int64_t)cfg.refresh_s * 1000000;
        }
        now = esp_timer_get_time();
        if (s_em_demo) {
            s_em_demo = false;
            fetch_emerg_demo(&ac_sess, &buf, &cfg);
            next_em = esp_timer_get_time() + EMERG_PERIOD_US;
        } else if (s_em_force || now >= next_em) {
            s_em_force = false;
            fetch_emergencies(&ac_sess, &buf, &cfg);
            next_em = esp_timer_get_time() + EMERG_PERIOD_US;
        }
        now = esp_timer_get_time();
        if (s_wx_force || now >= next_wx) {
            s_wx_force = false;
            uint32_t before = s_wx_version;
            fetch_weather(&buf, &cfg);
            next_wx = esp_timer_get_time() + (s_wx_version != before ? WEATHER_PERIOD_US : WEATHER_RETRY_US);
        }

        /* release the big buffer if a large response grew it */
        if (buf.cap > 512 * 1024) http_buf_free(&buf);
    }
}

void services_start(void)
{
    static cJSON_Hooks hooks = { .malloc_fn = psram_malloc, .free_fn = free };
    cJSON_InitHooks(&hooks);

    tz_restore();
    daystats_init();
    s_mtx = xSemaphoreCreateMutex();
    s_ac = heap_caps_calloc(AIRCRAFT_MAX, sizeof(aircraft_t), MALLOC_CAP_SPIRAM);
    s_em = heap_caps_calloc(EMERG_MAX, sizeof(aircraft_t), MALLOC_CAP_SPIRAM);
    assert(s_ac && s_em);
    xTaskCreatePinnedToCore(services_task, "services", 10 * 1024, NULL, 3, &s_task, 0);
}
