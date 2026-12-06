/*
 * Weather page (open-meteo.com): current conditions, next 24 h and a 6 day forecast.
 */
#include "ui.h"
#include "board.h"
#include "services.h"
#include "settings.h"
#include "units.h"
#include "wx_icon.h"
#include "ui_theme.h"

#include <math.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include "esp_heap_caps.h"

#define HOURLY_N 8          /* one every 3 hours */
#define CELL_N   8

static weather_t *s_wx;
static uint32_t s_ver;
static lv_obj_t *s_root, *s_wait;
static lv_obj_t *s_cur, *s_icon, *s_temp, *s_desc, *s_feels, *s_upd, *s_loc;
static lv_obj_t *s_cell_val[CELL_N];
static lv_obj_t *s_h_time[HOURLY_N], *s_h_icon[HOURLY_N], *s_h_temp[HOURLY_N];
static lv_obj_t *s_d_name[WX_DAYS], *s_d_icon[WX_DAYS], *s_d_temp[WX_DAYS], *s_d_pp[WX_DAYS];

#define DEG "\xC2\xB0"

static lv_obj_t *lbl(lv_obj_t *p, const lv_font_t *f, uint32_t color)
{
    lv_obj_t *l = lv_label_create(p);
    lv_obj_set_style_text_font(l, f, 0);
    lv_obj_set_style_text_color(l, lv_color_hex(color), 0);
    lv_label_set_text(l, "");
    return l;
}

static lv_obj_t *card(lv_obj_t *p, int32_t x, int32_t y, int32_t w, int32_t h)
{
    lv_obj_t *c = ui_card(p);
    lv_obj_set_pos(c, x, y);
    lv_obj_set_size(c, w, h);
    lv_obj_set_style_radius(c, 10, 0);
    lv_obj_set_event_bubble(c, true);
    return c;
}

static const char *weekday(const char *date, int idx)
{
    static const char *const wd[] = { "Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat" };
    if (idx == 0) return "Today";
    struct tm tm = { 0 };
    if (sscanf(date, "%d-%d-%d", &tm.tm_year, &tm.tm_mon, &tm.tm_mday) != 3) return "?";
    tm.tm_year -= 1900;
    tm.tm_mon -= 1;
    tm.tm_hour = 12;
    mktime(&tm);
    return wd[tm.tm_wday % 7];
}

static void fmt_num(char *b, size_t n, float v, const char *fmt)
{
    if (isnan(v)) snprintf(b, n, "-");
    else snprintf(b, n, fmt, v);
}

static void refresh(void)
{
    services_weather_get(s_wx);
    weather_t *w = s_wx;
    settings_t cfg;
    settings_get(&cfg);

    if (!w->valid) {
        lv_obj_set_hidden(s_wait, false);
        return;
    }
    lv_obj_set_hidden(s_wait, true);

    char b[48], u[8];
    wx_icon_set(s_icon, w->code, w->is_day);
    fmt_num(b, sizeof(b), w->temp, "%.0f" DEG);
    lv_label_set_text(s_temp, b);
    lv_label_set_text(s_desc, wx_description(w->code));
    fmt_num(b, sizeof(b), w->feels, "Feels like %.0f" DEG);
    lv_label_set_text(s_feels, b);
    lv_label_set_text_fmt(s_upd, LV_SYMBOL_REFRESH " %s", w->updated);
    if (cfg.loc_name[0]) lv_label_set_text_fmt(s_loc, "#38BDF8 " LV_SYMBOL_HOME "#  %s", cfg.loc_name);
    else lv_label_set_text_fmt(s_loc, "#38BDF8 " LV_SYMBOL_HOME "#  %.2f, %.2f", cfg.lat, cfg.lon);
    /* sky-tinted gradient: blue by day, indigo at night */
    lv_obj_set_style_bg_grad_color(s_cur, HEX(C_CARD), 0);
    lv_obj_set_style_bg_color(s_cur, HEX(w->is_day ? 0x1E4976 : 0x2E2A5E), 0);

    /* detail cells: Humidity, Wind, Gusts, Pressure, Clouds, Precip, Sunrise, Sunset */
    fmt_num(b, sizeof(b), w->humidity, "%.0f %%");
    lv_label_set_text(s_cell_val[0], b);
    if (isnan(w->wind)) strcpy(b, "-");
    else snprintf(b, sizeof(b), "%.0f %s %s", w->wind, w->unit_wind, compass16(w->wind_dir));
    lv_label_set_text(s_cell_val[1], b);
    if (isnan(w->gusts)) strcpy(b, "-");
    else snprintf(b, sizeof(b), "%.0f %s", w->gusts, w->unit_wind);
    lv_label_set_text(s_cell_val[2], b);
    if (cfg.units == UNITS_IMPERIAL) fmt_num(b, sizeof(b), w->pressure * 0.02953f, "%.2f inHg");
    else fmt_num(b, sizeof(b), w->pressure, "%.0f hPa");
    lv_label_set_text(s_cell_val[3], b);
    fmt_num(b, sizeof(b), w->cloud, "%.0f %%");
    lv_label_set_text(s_cell_val[4], b);
    strlcpy(u, w->unit_precip, sizeof(u));
    if (isnan(w->precip)) strcpy(b, "-");
    else snprintf(b, sizeof(b), cfg.units == UNITS_IMPERIAL ? "%.2f %s" : "%.1f %s", w->precip, u);
    lv_label_set_text(s_cell_val[5], b);
    lv_label_set_text(s_cell_val[6], w->n_days ? w->daily[0].sunrise : "-");
    lv_label_set_text(s_cell_val[7], w->n_days ? w->daily[0].sunset : "-");

    for (int i = 0; i < HOURLY_N; i++) {
        int h = i * 3;
        if (h >= w->n_hours) {
            lv_label_set_text(s_h_time[i], "");
            lv_label_set_text(s_h_temp[i], "");
            continue;
        }
        lv_label_set_text_fmt(s_h_time[i], i == 0 ? "Now" : "%02d:00", w->hourly[h].hour);
        bool day = w->hourly[h].hour >= 7 && w->hourly[h].hour < 19;
        wx_icon_set(s_h_icon[i], w->hourly[h].code, day);
        fmt_num(b, sizeof(b), w->hourly[h].temp, "%.0f" DEG);
        lv_label_set_text(s_h_temp[i], b);
    }

    for (int i = 0; i < WX_DAYS; i++) {
        if (i >= w->n_days) {
            lv_label_set_text(s_d_name[i], "");
            lv_label_set_text(s_d_temp[i], "");
            lv_label_set_text(s_d_pp[i], "");
            continue;
        }
        lv_label_set_text(s_d_name[i], weekday(w->daily[i].date, i));
        wx_icon_set(s_d_icon[i], w->daily[i].code, true);
        if (isnan(w->daily[i].tmax)) lv_label_set_text(s_d_temp[i], "-");
        else lv_label_set_text_fmt(s_d_temp[i], "%.0f" DEG "  #8B9BAC %.0f" DEG "#", w->daily[i].tmax, w->daily[i].tmin);
        if (w->daily[i].pprob >= 0) lv_label_set_text_fmt(s_d_pp[i], LV_SYMBOL_TINT " %d%%", w->daily[i].pprob);
        else lv_label_set_text(s_d_pp[i], "");
    }
}

static void timer_cb(lv_timer_t *t)
{
    if (services_weather_version() != s_ver) {
        s_ver = services_weather_version();
        refresh();
    }
}

static void icon_click_cb(lv_event_t *e)
{
    services_weather_refresh_now();
    ui_toast("Refreshing weather...");
}

void ui_weather_create(lv_obj_t *page)
{
    s_wx = heap_caps_calloc(1, sizeof(weather_t), MALLOC_CAP_SPIRAM);
    lv_obj_set_scrollable(page, false);
    s_root = page;
    lv_obj_set_style_bg_color(page, HEX(C_BG), 0);
    lv_obj_set_style_bg_opa(page, LV_OPA_COVER, 0);

    const int32_t W = UI_W - UI_TABBAR_W;   /* 416 */

    /* current conditions */
    lv_obj_t *cur = card(page, 8, 8, 186, 152);
    s_cur = cur;
    lv_obj_set_style_bg_grad_dir(cur, LV_GRAD_DIR_VER, 0);
    lv_obj_set_style_bg_color(cur, HEX(0x1E4976), 0);
    lv_obj_set_style_bg_grad_color(cur, HEX(C_CARD), 0);
    lv_obj_set_clickable(cur, true);
    lv_obj_set_event_bubble(cur, false);
    lv_obj_add_event_cb(cur, icon_click_cb, LV_EVENT_CLICKED, NULL);
    s_icon = wx_icon_create(cur, 64);
    lv_obj_set_pos(s_icon, 6, 6);
    s_temp = lbl(cur, &lv_font_montserrat_40, C_TEXT);
    lv_obj_set_pos(s_temp, 78, 14);
    s_desc = lbl(cur, &lv_font_montserrat_16, C_TEXT);
    lv_obj_set_pos(s_desc, 12, 82);
    lv_obj_set_width(s_desc, 166);
    lv_label_set_long_mode(s_desc, LV_LABEL_LONG_MODE_DOTS);
    s_feels = lbl(cur, &lv_font_montserrat_12, C_MUTED);
    lv_obj_set_pos(s_feels, 12, 105);
    s_upd = lbl(cur, &lv_font_montserrat_12, C_DIM);
    lv_obj_align(s_upd, LV_ALIGN_TOP_RIGHT, -10, 105);
    s_loc = lbl(cur, &lv_font_montserrat_12, C_TEXT);
    lv_label_set_recolor(s_loc, true);
    lv_obj_set_pos(s_loc, 12, 128);
    lv_obj_set_width(s_loc, 166);
    lv_label_set_long_mode(s_loc, LV_LABEL_LONG_MODE_DOTS);

    /* detail grid 2 x 4 */
    static const char *const keys[CELL_N] = { "Humidity", "Wind", "Gusts", "Pressure", "Clouds", "Precip.",
                                              "Sunrise", "Sunset" };
    const int32_t gx = 202, gw = (W - gx - 8 - 6) / 2, gh = 35;
    for (int i = 0; i < CELL_N; i++) {
        int col = i % 2, row = i / 2;
        lv_obj_t *c = card(page, gx + col * (gw + 6), 8 + row * (gh + 4), gw, gh);
        lv_obj_t *k = lbl(c, &lv_font_montserrat_12, C_DIM);
        lv_label_set_text(k, keys[i]);
        lv_obj_set_pos(k, 9, 2);
        s_cell_val[i] = lbl(c, &lv_font_montserrat_14, C_TEXT);
        lv_obj_set_pos(s_cell_val[i], 9, 16);
    }

    /* next 24 h */
    lv_obj_t *hr = card(page, 8, 166, W - 16, 62);
    const int32_t hw = (W - 16) / HOURLY_N;
    lv_obj_t *now = lv_obj_create(hr);
    lv_obj_remove_style_all(now);
    lv_obj_set_size(now, hw - 4, 54);
    lv_obj_set_pos(now, 3, 3);
    lv_obj_set_style_radius(now, 8, 0);
    lv_obj_set_style_bg_color(now, HEX(C_ACCENT), 0);
    lv_obj_set_style_bg_opa(now, LV_OPA_10, 0);
    lv_obj_set_style_border_color(now, HEX(C_ACCENT), 0);
    lv_obj_set_style_border_opa(now, LV_OPA_30, 0);
    lv_obj_set_style_border_width(now, 1, 0);
    lv_obj_set_event_bubble(now, true);
    for (int i = 0; i < HOURLY_N; i++) {
        int32_t x = i * hw;
        s_h_time[i] = lbl(hr, &lv_font_montserrat_12, i == 0 ? C_ACCENT : C_MUTED);
        lv_obj_set_width(s_h_time[i], hw);
        lv_obj_set_style_text_align(s_h_time[i], LV_TEXT_ALIGN_CENTER, 0);
        lv_obj_set_pos(s_h_time[i], x, 4);
        s_h_icon[i] = wx_icon_create(hr, 22);
        lv_obj_set_pos(s_h_icon[i], x + (hw - 22) / 2, 18);
        s_h_temp[i] = lbl(hr, &lv_font_montserrat_14, C_TEXT);
        lv_obj_set_width(s_h_temp[i], hw);
        lv_obj_set_style_text_align(s_h_temp[i], LV_TEXT_ALIGN_CENTER, 0);
        lv_obj_set_pos(s_h_temp[i], x, 39);
    }

    /* daily */
    const int32_t dw = (W - 16 - (WX_DAYS - 1) * 5) / WX_DAYS;
    for (int i = 0; i < WX_DAYS; i++) {
        lv_obj_t *c = card(page, 8 + i * (dw + 5), 234, dw, 78);
        if (i == 0) {
            lv_obj_set_style_border_color(c, HEX(C_ACCENT), 0);
            lv_obj_set_style_border_opa(c, LV_OPA_40, 0);
        }
        s_d_name[i] = lbl(c, &lv_font_montserrat_12, i == 0 ? C_ACCENT : C_MUTED);
        lv_obj_align(s_d_name[i], LV_ALIGN_TOP_MID, 0, 3);
        s_d_icon[i] = wx_icon_create(c, 30);
        lv_obj_align(s_d_icon[i], LV_ALIGN_TOP_MID, 0, 17);
        s_d_temp[i] = lbl(c, &lv_font_montserrat_12, C_TEXT);
        lv_label_set_recolor(s_d_temp[i], true);
        lv_obj_align(s_d_temp[i], LV_ALIGN_TOP_MID, 0, 46);
        s_d_pp[i] = lbl(c, &lv_font_montserrat_12, 0x60A5FA);
        lv_obj_align(s_d_pp[i], LV_ALIGN_TOP_MID, 0, 61);
    }

    s_wait = lv_label_create(page);
    lv_label_set_text(s_wait, LV_SYMBOL_REFRESH "  Waiting for weather data...");
    lv_obj_set_style_bg_color(s_wait, HEX(C_BG), 0);
    lv_obj_set_style_text_color(s_wait, HEX(C_MUTED), 0);
    lv_obj_set_style_bg_opa(s_wait, LV_OPA_COVER, 0);
    lv_obj_set_size(s_wait, W, UI_H);
    lv_obj_set_style_text_align(s_wait, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_pad_top(s_wait, UI_H / 2 - 10, 0);

    lv_timer_create(timer_cb, 500, NULL);
}
