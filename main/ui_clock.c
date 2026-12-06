/*
 * Idle clock screen: after Settings > Display > Clock screen without a touch, a full-screen clock with
 * the date, the current weather and the nearest aircraft. A tap goes back to where you were.
 */
#include "ui.h"
#include "board.h"
#include "settings.h"
#include "services.h"
#include "wifi_mgr.h"
#include "units.h"
#include "wx_icon.h"
#include "ui_theme.h"
#include "ota.h"

#include <math.h>
#include <stdio.h>
#include <time.h>

static lv_obj_t *s_scr, *s_time, *s_date, *s_wx_icon, *s_wx_temp, *s_wx_desc, *s_near, *s_near_sub;

void ui_clock_hide(void)
{
    if (s_scr) lv_obj_set_hidden(s_scr, true);
}

static void clicked_cb(lv_event_t *e)
{
    ui_clock_hide();
}

static void refresh(void)
{
    if (wifi_mgr_time_valid()) {
        time_t now = time(NULL);
        struct tm tm;
        localtime_r(&now, &tm);
        static const char *const wd[] = { "Sunday", "Monday", "Tuesday", "Wednesday", "Thursday", "Friday", "Saturday" };
        static const char *const mo[] = { "January", "February", "March", "April", "May", "June", "July",
                                          "August", "September", "October", "November", "December" };
        lv_label_set_text_fmt(s_time, "%02d:%02d", tm.tm_hour, tm.tm_min);
        lv_label_set_text_fmt(s_date, "%s, %d %s", wd[tm.tm_wday], tm.tm_mday, mo[tm.tm_mon]);
    } else {
        lv_label_set_text(s_time, "--:--");
        lv_label_set_text(s_date, "Waiting for the time...");
    }

    static weather_t w;
    services_weather_get(&w);
    lv_obj_set_hidden(s_wx_icon, !w.valid);
    if (w.valid) {
        wx_icon_set(s_wx_icon, w.code, w.is_day);
        lv_label_set_text_fmt(s_wx_temp, "%.0f%s", w.temp, w.unit_temp);
        if (w.n_days) {
            lv_label_set_text_fmt(s_wx_desc, "%s\n#8B9BAC H %.0f\xC2\xB0  L %.0f\xC2\xB0#", wx_description(w.code),
                                  w.daily[0].tmax, w.daily[0].tmin);
        } else {
            lv_label_set_text(s_wx_desc, wx_description(w.code));
        }
    } else {
        lv_label_set_text(s_wx_temp, "");
        lv_label_set_text(s_wx_desc, "");
    }

    settings_t cfg;
    settings_get(&cfg);
    aircraft_t a;
    int n = 0;
    if (ui_radar_nearest(&a, &n)) {
        char d[24], alt[24];
        fmt_distance(d, sizeof(d), cfg.units, a.dist_nm);
        if (a.has_alt) fmt_altitude(alt, sizeof(alt), cfg.units, a.alt_ft, false);
        else alt[0] = 0;
        lv_label_set_text_fmt(s_near, LV_SYMBOL_GPS "  Nearest:  #E6EDF3 %s#  %s", a.flight[0] ? a.flight : a.reg[0] ? a.reg : a.hex,
                              a.type);
        lv_label_set_text_fmt(s_near_sub, "%s %s  |  %s  |  %d flying in range", d, compass16(a.bearing), alt, n);
    } else {
        lv_label_set_text(s_near, LV_SYMBOL_GPS "  No aircraft in range");
        lv_label_set_text(s_near_sub, "");
    }
}

static void timer_cb(lv_timer_t *t)
{
    settings_t cfg;
    settings_get(&cfg);
    bool shown = !lv_obj_is_hidden(s_scr);
    if (!shown) {
        if (!cfg.clock_s) return;
        if (lv_display_get_inactive_time(NULL) < cfg.clock_s * 1000u) return;
        ota_status_t *st = lv_malloc(sizeof(*st));
        bool updating = false;
        if (st) {
            ota_get_status(st);
            updating = st->state != OTA_IDLE;
            lv_free(st);
        }
        if (updating) return;
        ui_keyboard_hide();
        refresh();
        lv_obj_set_hidden(s_scr, false);
        lv_obj_move_foreground(s_scr);
        return;
    }
    refresh();
}

void ui_clock_debug_show(void)
{
    refresh();
    lv_obj_set_hidden(s_scr, false);
    lv_obj_move_foreground(s_scr);
}

static lv_obj_t *label(lv_obj_t *parent, const lv_font_t *font, uint32_t color)
{
    lv_obj_t *l = lv_label_create(parent);
    lv_obj_set_style_text_font(l, font, 0);
    lv_obj_set_style_text_color(l, HEX(color), 0);
    lv_label_set_text(l, "");
    return l;
}

void ui_clock_init(void)
{
    s_scr = lv_obj_create(lv_layer_top());
    lv_obj_remove_style_all(s_scr);
    lv_obj_set_size(s_scr, UI_W, UI_H);
    lv_obj_set_style_bg_color(s_scr, HEX(0x05080C), 0);
    lv_obj_set_style_bg_opa(s_scr, LV_OPA_COVER, 0);
    lv_obj_set_style_pad_top(s_scr, 26, 0);
    lv_obj_set_style_pad_bottom(s_scr, 14, 0);
    lv_obj_set_flex_flow(s_scr, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(s_scr, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_scrollable(s_scr, false);
    lv_obj_set_clickable(s_scr, true);
    lv_obj_add_event_cb(s_scr, clicked_cb, LV_EVENT_CLICKED, NULL);

    s_date = label(s_scr, &ui_font_20, C_MUTED);
    s_time = label(s_scr, ui_font_clock, C_TEXT);
    lv_obj_set_style_text_letter_space(s_time, 2, 0);

    lv_obj_t *wx = lv_obj_create(s_scr);
    lv_obj_remove_style_all(wx);
    lv_obj_set_size(wx, LV_SIZE_CONTENT, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(wx, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(wx, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(wx, 12, 0);
    lv_obj_set_style_margin_top(wx, 4, 0);
    lv_obj_set_event_bubble(wx, true);
    s_wx_icon = wx_icon_create(wx, 44);
    s_wx_temp = label(wx, &ui_font_28, C_TEXT);
    s_wx_desc = label(wx, &ui_font_14, C_TEXT);
    lv_label_set_recolor(s_wx_desc, true);

    lv_obj_t *grow = lv_obj_create(s_scr);
    lv_obj_remove_style_all(grow);
    lv_obj_set_flex_grow(grow, 1);
    lv_obj_set_width(grow, 1);

    lv_obj_t *card = ui_card(s_scr);
    lv_obj_set_size(card, UI_W - 48, LV_SIZE_CONTENT);
    lv_obj_set_style_pad_hor(card, 16, 0);
    lv_obj_set_style_pad_ver(card, 10, 0);
    lv_obj_set_style_pad_row(card, 2, 0);
    lv_obj_set_style_radius(card, 14, 0);
    lv_obj_set_flex_flow(card, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_event_bubble(card, true);
    s_near = label(card, &ui_font_16, C_ACCENT);
    lv_label_set_recolor(s_near, true);
    s_near_sub = label(card, &ui_font_14, C_MUTED);

    lv_obj_set_hidden(s_scr, true);
    lv_timer_create(timer_cb, 1000, NULL);
}
