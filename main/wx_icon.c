#include "wx_icon.h"

typedef enum { WX_CLEAR, WX_PARTLY, WX_CLOUDY, WX_FOG, WX_DRIZZLE, WX_RAIN, WX_SHOWERS, WX_SNOW, WX_THUNDER } wx_kind_t;

#define C_SUN    lv_color_hex(0xFFC107)
#define C_MOON   lv_color_hex(0xE0E6EA)
#define C_CLOUD  lv_color_hex(0xE3E8EC)
#define C_CLOUD2 lv_color_hex(0x9AA8B2)
#define C_DARK   lv_color_hex(0x7D8A94)
#define C_RAIN   lv_color_hex(0x4FC3F7)
#define C_SNOW   lv_color_hex(0xFFFFFF)

static wx_kind_t kind_of(int c)
{
    if (c == 0) return WX_CLEAR;
    if (c == 1 || c == 2) return WX_PARTLY;
    if (c == 3) return WX_CLOUDY;
    if (c == 45 || c == 48) return WX_FOG;
    if (c >= 51 && c <= 57) return WX_DRIZZLE;
    if ((c >= 61 && c <= 67)) return WX_RAIN;
    if (c >= 71 && c <= 77) return WX_SNOW;
    if (c >= 80 && c <= 82) return WX_SHOWERS;
    if (c == 85 || c == 86) return WX_SNOW;
    if (c >= 95) return WX_THUNDER;
    return WX_CLOUDY;
}

const char *wx_description(int c)
{
    switch (c) {
    case 0: return "Clear sky";
    case 1: return "Mainly clear";
    case 2: return "Partly cloudy";
    case 3: return "Overcast";
    case 45: return "Fog";
    case 48: return "Rime fog";
    case 51: return "Light drizzle";
    case 53: return "Drizzle";
    case 55: return "Dense drizzle";
    case 56: case 57: return "Freezing drizzle";
    case 61: return "Light rain";
    case 63: return "Rain";
    case 65: return "Heavy rain";
    case 66: case 67: return "Freezing rain";
    case 71: return "Light snow";
    case 73: return "Snow";
    case 75: return "Heavy snow";
    case 77: return "Snow grains";
    case 80: return "Light showers";
    case 81: return "Showers";
    case 82: return "Violent showers";
    case 85: case 86: return "Snow showers";
    case 95: return "Thunderstorm";
    case 96: case 99: return "Thunderstorm, hail";
    default: return "Unknown";
    }
}

static lv_obj_t *blob(lv_obj_t *p, int32_t x, int32_t y, int32_t w, int32_t h, lv_color_t c, int32_t radius)
{
    lv_obj_t *o = lv_obj_create(p);
    lv_obj_remove_style_all(o);
    lv_obj_set_pos(o, x, y);
    lv_obj_set_size(o, w, h);
    lv_obj_set_style_bg_color(o, c, 0);
    lv_obj_set_style_bg_opa(o, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(o, radius, 0);
    lv_obj_set_clickable(o, false);
    lv_obj_set_scrollable(o, false);
    return o;
}

static void sun(lv_obj_t *p, int32_t cx, int32_t cy, int32_t r)
{
    /* soft halo + disc */
    lv_obj_t *halo = blob(p, cx - r - r / 3, cy - r - r / 3, 2 * r + 2 * (r / 3), 2 * r + 2 * (r / 3), C_SUN, LV_RADIUS_CIRCLE);
    lv_obj_set_style_bg_opa(halo, LV_OPA_30, 0);
    blob(p, cx - r, cy - r, 2 * r, 2 * r, C_SUN, LV_RADIUS_CIRCLE);
}

static void moon(lv_obj_t *p, int32_t cx, int32_t cy, int32_t r)
{
    /* crescent: a circle drawn only with its left border */
    lv_obj_t *o = lv_obj_create(p);
    lv_obj_remove_style_all(o);
    lv_obj_set_pos(o, cx - r, cy - r);
    lv_obj_set_size(o, 2 * r, 2 * r);
    lv_obj_set_style_radius(o, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_border_color(o, C_MOON, 0);
    lv_obj_set_style_border_opa(o, LV_OPA_COVER, 0);
    lv_obj_set_style_border_width(o, r * 6 / 10, 0);
    lv_obj_set_style_border_side(o, LV_BORDER_SIDE_LEFT | LV_BORDER_SIDE_BOTTOM, 0);
    lv_obj_set_clickable(o, false);
    lv_obj_set_scrollable(o, false);
}

static void sun_or_moon(lv_obj_t *p, bool day, int32_t cx, int32_t cy, int32_t r)
{
    if (day) sun(p, cx, cy, r);
    else moon(p, cx, cy, r);
}

/* cloud with width w whose top-left is (x,y); height is about 0.62*w */
static void cloud(lv_obj_t *p, int32_t x, int32_t y, int32_t w, lv_color_t c)
{
    int32_t base_h = w * 32 / 100;
    blob(p, x, y + w * 30 / 100, w, base_h, c, LV_RADIUS_CIRCLE);
    int32_t d1 = w * 44 / 100;
    blob(p, x + w * 10 / 100, y + w * 14 / 100, d1, d1, c, LV_RADIUS_CIRCLE);
    int32_t d2 = w * 56 / 100;
    blob(p, x + w * 34 / 100, y, d2, d2, c, LV_RADIUS_CIRCLE);
}

static void drops(lv_obj_t *p, int32_t s, int32_t y, int n, int32_t len)
{
    int32_t dw = s / 22 < 2 ? 2 : s / 22;
    for (int i = 0; i < n; i++) {
        int32_t x = s * (28 + i * 22) / 100;
        blob(p, x, y + (i % 2) * len / 3, dw, len, C_RAIN, dw);
    }
}

static void flakes(lv_obj_t *p, int32_t s, int32_t y)
{
    int32_t d = s / 9 < 3 ? 3 : s / 9;
    for (int i = 0; i < 3; i++) {
        int32_t x = s * (26 + i * 22) / 100;
        blob(p, x, y + (i % 2) * d, d, d, C_SNOW, LV_RADIUS_CIRCLE);
    }
}

lv_obj_t *wx_icon_create(lv_obj_t *parent, int32_t size)
{
    lv_obj_t *o = lv_obj_create(parent);
    lv_obj_remove_style_all(o);
    lv_obj_set_size(o, size, size);
    lv_obj_set_clickable(o, false);
    lv_obj_set_scrollable(o, false);
    lv_obj_set_event_bubble(o, true);
    lv_obj_set_user_data(o, (void *)(intptr_t)-1);
    return o;
}

void wx_icon_set(lv_obj_t *icon, int code, bool is_day)
{
    intptr_t key = code * 2 + (is_day ? 1 : 0);
    if ((intptr_t)lv_obj_get_user_data(icon) == key) return;
    lv_obj_set_user_data(icon, (void *)key);
    lv_obj_clean(icon);

    int32_t s = lv_obj_get_style_width(icon, 0);
    switch (kind_of(code)) {
    case WX_CLEAR:
        sun_or_moon(icon, is_day, s / 2, s / 2, s * 28 / 100);
        break;
    case WX_PARTLY:
        sun_or_moon(icon, is_day, s * 62 / 100, s * 34 / 100, s * 22 / 100);
        cloud(icon, s * 6 / 100, s * 36 / 100, s * 74 / 100, C_CLOUD);
        break;
    case WX_CLOUDY:
        cloud(icon, s * 30 / 100, s * 14 / 100, s * 62 / 100, C_CLOUD2);
        cloud(icon, s * 6 / 100, s * 34 / 100, s * 74 / 100, C_CLOUD);
        break;
    case WX_FOG:
        cloud(icon, s * 16 / 100, s * 8 / 100, s * 66 / 100, C_CLOUD2);
        for (int i = 0; i < 3; i++) {
            blob(icon, s * (12 + i * 6) / 100, s * (58 + i * 12) / 100, s * (70 - i * 10) / 100,
                 s / 16 < 2 ? 2 : s / 16, C_CLOUD, LV_RADIUS_CIRCLE);
        }
        break;
    case WX_DRIZZLE:
        cloud(icon, s * 12 / 100, s * 8 / 100, s * 76 / 100, C_CLOUD);
        drops(icon, s, s * 64 / 100, 3, s / 8);
        break;
    case WX_RAIN:
        cloud(icon, s * 12 / 100, s * 6 / 100, s * 76 / 100, C_DARK);
        drops(icon, s, s * 62 / 100, 3, s / 4);
        break;
    case WX_SHOWERS:
        sun_or_moon(icon, is_day, s * 68 / 100, s * 22 / 100, s * 18 / 100);
        cloud(icon, s * 8 / 100, s * 14 / 100, s * 72 / 100, C_CLOUD);
        drops(icon, s, s * 66 / 100, 3, s / 5);
        break;
    case WX_SNOW:
        cloud(icon, s * 12 / 100, s * 6 / 100, s * 76 / 100, C_CLOUD);
        flakes(icon, s, s * 66 / 100);
        break;
    case WX_THUNDER: {
        cloud(icon, s * 12 / 100, s * 4 / 100, s * 76 / 100, C_DARK);
        lv_obj_t *l = lv_label_create(icon);
        lv_label_set_text(l, LV_SYMBOL_CHARGE);
        lv_obj_set_style_text_color(l, C_SUN, 0);
        lv_obj_set_style_text_font(l, s >= 64 ? &lv_font_montserrat_28 : s >= 36 ? &lv_font_montserrat_16 : &lv_font_montserrat_12, 0);
        lv_obj_align(l, LV_ALIGN_BOTTOM_MID, 0, 0);
        break;
    }
    }
}
