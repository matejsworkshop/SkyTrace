#pragma once
/*
 * Background data services (run on their own task, never touch LVGL):
 *  - aircraft from adsb.fi open data API
 *  - emergencies worldwide (adsb.fi squawk 7500 / 7600 / 7700 queries)
 *  - weather from open-meteo.com
 *  - flight route lookup (adsbdb.com) for the selected aircraft
 *  - place search (open-meteo geocoding) for the settings page
 * The UI polls the *_version() counters and copies snapshots out under the service lock.
 */
#include <stdbool.h>
#include <stdint.h>
#include <time.h>

/* ------------------------------------------------------------------ aircraft */
#define AIRCRAFT_MAX 200

typedef struct {
    char hex[8];
    char flight[10];
    char reg[12];
    char type[8];
    char desc[40];
    char owner[40];
    char squawk[6];
    char category[4];
    char emergency[12];
    double lat, lon;
    int32_t alt_ft;
    int32_t vrate_fpm;
    float gs_kt;
    float track;
    float seen_pos;      /* seconds since the position was received (at fetch time) */
    float dist_nm;       /* from home */
    float bearing;       /* from home */
    bool on_ground;
    bool has_alt, has_gs, has_track, has_vrate;
    bool military;
} aircraft_t;

typedef struct {
    aircraft_t *list;    /* AIRCRAFT_MAX entries, PSRAM */
    int count;
    int total;           /* total in range before limiting */
    int64_t fetched_us;  /* esp_timer time of the fetch */
    uint32_t version;
    bool ok;
    char status[64];
} aircraft_snapshot_t;

/* ------------------------------------------------------------------ emergencies */
#define EMERG_MAX 32

/* most serious first (the list is sorted in this order) */
typedef enum {
    EMERG_NONE = 0,
    EMERG_HIJACK,      /* squawk 7500 / unlawful interference */
    EMERG_DOWNED,      /* aircraft downed */
    EMERG_GENERAL,     /* squawk 7700 / general emergency */
    EMERG_RADIO,       /* squawk 7600 / no communications */
    EMERG_FUEL,        /* minimum fuel */
    EMERG_MEDICAL,     /* lifeguard / medical priority */
    EMERG_OTHER,
} emerg_kind_t;

typedef struct {
    aircraft_t *list;    /* EMERG_MAX entries, PSRAM */
    int count;
    int64_t fetched_us;  /* esp_timer time of the last check, 0 = never */
    uint32_t version;
    bool ok;
    char status[48];
} emerg_snapshot_t;

/* What kind of emergency an aircraft is declaring (squawk code or ADS-B emergency field) */
emerg_kind_t aircraft_emergency(const aircraft_t *a);

/* ------------------------------------------------------------------ weather */
#define WX_DAYS 6
#define WX_HOURS 24

typedef struct {
    bool valid;
    int64_t fetched_us;
    char updated[8];       /* local HH:MM of the observation */
    float temp, feels, humidity, precip, cloud, pressure, wind, wind_dir, gusts;
    int code;
    bool is_day;
    int utc_offset_s;
    char tz_abbr[12];
    char unit_temp[6], unit_wind[8], unit_precip[6];
    struct {
        char date[11];     /* YYYY-MM-DD */
        int code;
        float tmax, tmin;
        int pprob;
        char sunrise[6], sunset[6];
    } daily[WX_DAYS];
    int n_days;
    struct {
        int hour;
        float temp;
        int pprob;
        int code;
    } hourly[WX_HOURS];
    int n_hours;
} weather_t;

/* ------------------------------------------------------------------ route */
typedef struct {
    char callsign[10];
    bool found;
    bool done;
    char airline[40];
    char from_code[8], from_city[32];
    char to_code[8], to_city[32];
} route_t;

/* ------------------------------------------------------------------ photo */
#define PHOTO_W 176          /* photos are scaled to this width */
#define PHOTO_MAX_H 132

typedef struct {
    char hex[8];
    bool done;           /* lookup finished */
    bool found;
    int w, h;
    uint16_t *px;        /* RGB565, PSRAM; owned by whoever took it (free with heap_caps_free) */
    char credit[48];     /* photographer */
} photo_t;

/* ------------------------------------------------------------------ geocode */
#define GEO_MAX 6
typedef struct {
    char name[48];
    char detail[64];
    double lat, lon;
} geo_result_t;

void services_start(void);

/* All getters copy under a lock; return the current version counter. */
uint32_t services_aircraft_version(void);
void services_aircraft_snapshot(aircraft_snapshot_t *out);   /* out->list must hold AIRCRAFT_MAX */
void services_aircraft_refresh_now(void);
/* Keep this aircraft (ICAO hex) in the aircraft list even outside the search radius; "" = none.
 * Used for the selected aircraft, so it can be followed anywhere. */
void services_track_set(const char *hex);

uint32_t services_emerg_version(void);
void services_emerg_snapshot(emerg_snapshot_t *out);         /* out->list must hold EMERG_MAX */
void services_emerg_refresh_now(void);
/* debug console only: fill the list with real military aircraft marked as emergencies
 * (until the next real check), to test the Alerts page when nothing is happening */
void services_emerg_debug_demo(void);

uint32_t services_weather_version(void);
void services_weather_get(weather_t *out);
void services_weather_refresh_now(void);

void services_route_request(const char *callsign);
uint32_t services_route_version(void);
void services_route_get(route_t *out);

/* Aircraft photo (airport-data.com) for an ICAO hex; "" cancels */
void services_photo_request(const char *hex);
uint32_t services_photo_version(void);
/* Copy the latest result; the pixels move to the caller (out->px), later calls get px = NULL */
void services_photo_take(photo_t *out);

void services_geocode_request(const char *query);
uint32_t services_geocode_version(void);
/* returns count, -1 on error; status gets a message */
int services_geocode_get(geo_result_t *out, int max, char *status, int status_len);

/* Great-circle helpers */
double geo_distance_nm(double lat1, double lon1, double lat2, double lon2);
double geo_bearing(double lat1, double lon1, double lat2, double lon2);
