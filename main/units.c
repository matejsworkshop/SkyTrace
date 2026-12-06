#include "units.h"
#include "settings.h"

#include <stdio.h>
#include <stdlib.h>
#include <math.h>

static void thousands(char *buf, size_t len, long v)
{
    long a = labs(v);
    if (a >= 1000) snprintf(buf, len, "%s%ld,%03ld", v < 0 ? "-" : "", a / 1000, a % 1000);
    else snprintf(buf, len, "%ld", v);
}

void fmt_altitude(char *buf, size_t len, uint8_t units, int32_t ft, bool on_ground)
{
    if (on_ground) {
        snprintf(buf, len, "Ground");
        return;
    }
    char n[16];
    if (units == UNITS_METRIC) {
        thousands(n, sizeof(n), lroundf(ft * 0.3048f));
        snprintf(buf, len, "%s m", n);
    } else {
        thousands(n, sizeof(n), ft);
        snprintf(buf, len, "%s ft", n);
    }
}

void fmt_speed(char *buf, size_t len, uint8_t units, float kt)
{
    switch (units) {
    case UNITS_METRIC: snprintf(buf, len, "%.0f km/h", kt * 1.852f); break;
    case UNITS_IMPERIAL: snprintf(buf, len, "%.0f mph", kt * 1.15078f); break;
    default: snprintf(buf, len, "%.0f kt", kt); break;
    }
}

const char *dist_unit(uint8_t units)
{
    return units == UNITS_METRIC ? "km" : units == UNITS_IMPERIAL ? "mi" : "nm";
}

double nm_to_unit(uint8_t units)
{
    return units == UNITS_METRIC ? 1.852 : units == UNITS_IMPERIAL ? 1.15078 : 1.0;
}

void fmt_distance(char *buf, size_t len, uint8_t units, float nm)
{
    double v = nm * nm_to_unit(units);
    snprintf(buf, len, v < 10 ? "%.1f %s" : "%.0f %s", v, dist_unit(units));
}

void fmt_vrate(char *buf, size_t len, uint8_t units, int32_t fpm)
{
    if (units == UNITS_METRIC) snprintf(buf, len, "%+.1f m/s", fpm * 0.00508f);
    else snprintf(buf, len, "%+ld fpm", (long)fpm);
}

const char *compass16(float deg)
{
    static const char *const names[16] = { "N", "NNE", "NE", "ENE", "E", "ESE", "SE", "SSE",
                                           "S", "SSW", "SW", "WSW", "W", "WNW", "NW", "NNW" };
    if (isnan(deg)) return "-";
    int i = (int)floorf(fmodf(deg + 11.25f + 360.0f, 360.0f) / 22.5f);
    return names[i & 15];
}
