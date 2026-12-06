#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>

typedef enum {
    UNITS_METRIC = 0,   /* m, km/h, km, °C   */
    UNITS_IMPERIAL,     /* ft, mph, mi, °F   */
    UNITS_AVIATION,     /* ft, kt, nm, °C    */
} units_t;

typedef struct {
    char ssid[33];
    char pass[65];
    double lat;
    double lon;
    char loc_name[48];
    uint16_t radius_nm;     /* adsb.fi search radius, 1..250 */
    uint16_t refresh_s;     /* aircraft refresh interval */
    uint8_t units;          /* units_t */
    uint8_t brightness;     /* 5..100 */
    uint8_t reserved;       /* was the map style; kept so stored settings stay compatible */
    uint8_t zoom;           /* default map zoom */
    uint16_t dim_s;         /* auto-dim after N seconds idle, 0 = off */
    bool flip;
    bool labels;
    bool hide_ground;
    /* added in 1.3: older stored settings keep everything above and get defaults below */
    uint16_t clock_s;       /* clock screen after N seconds without touch, 0 = off */
    char watch[96];         /* watchlist: types, airlines, callsigns, registrations or MIL, comma separated */
} settings_t;

/* size of the settings as stored by 1.2 and older */
#define SETTINGS_V1_SIZE offsetof(settings_t, clock_s)

void settings_init(void);
/* Thread-safe copy of the current settings */
void settings_get(settings_t *out);
/* Replace and persist the settings; bumps the change counter */
void settings_set(const settings_t *in);
/* Increments every time settings change (cheap change detection for other tasks) */
uint32_t settings_version(void);
void settings_factory_reset(void);
