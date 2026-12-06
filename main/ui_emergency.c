/*
 * Alerts page: every aircraft currently declaring an emergency.
 *  - squawk 7500 / 7700 / 7600 worldwide (adsb.fi squawk queries, every 30 s)
 *  - plus aircraft near home with the ADS-B emergency field set (minimum fuel, lifeguard, ...)
 * Tap a card or its button to open the radar centred on that aircraft and follow it.
 */
#include "ui.h"
#include "ui_theme.h"
#include "board.h"
#include "services.h"
#include "settings.h"
#include "units.h"
#include "wifi_mgr.h"

#include <stdio.h>
#include <string.h>
#include "esp_timer.h"
#include "esp_heap_caps.h"

#define PAGE_W   (UI_W - UI_TABBAR_W)
#define HEAD_H   50

static emerg_snapshot_t s_snap;
static lv_obj_t *s_page, *s_list, *s_empty, *s_status;
static char s_prev[EMERG_MAX][8];   /* hexes in the previous update, to spot new emergencies */
static int s_prev_n;

static const struct {
    const char *word;     /* badge text when the squawk isn't the matching 7x00 code */
    const char *squawk;
    const char *label;
    uint32_t color;
} KIND[] = {
    [EMERG_NONE]    = { "",      "",     "",                              C_MUTED },
    [EMERG_HIJACK]  = { "UNLAW", "7500", "Unlawful interference", 0xD946EF },
    [EMERG_DOWNED]  = { "DOWN",  "",     "Aircraft downed",               C_ERR },
    [EMERG_GENERAL] = { "EMER",  "7700", "General emergency",             C_ERR },
    [EMERG_RADIO]   = { "NORDO", "7600", "Radio failure",                 C_WARN },
    [EMERG_FUEL]    = { "FUEL",  "",     "Minimum fuel",                  C_WARN },
    [EMERG_MEDICAL] = { "MED",   "",     "Medical / lifeguard",           C_ACCENT },
    [EMERG_OTHER]   = { "EMER",  "",     "Emergency",                     C_ERR },
};

/* serious enough for the tab counter and a pop-up (not lifeguard / unknown) */
static bool is_serious(emerg_kind_t k)
{
    return k != EMERG_NONE && k <= EMERG_FUEL;
}

static const char *ac_name(const aircraft_t *a)
{
    if (a->flight[0]) return a->flight;
    if (a->reg[0]) return a->reg;
    return a->hex;
}

static lv_obj_t *lbl(lv_obj_t *p, const lv_font_t *f, uint32_t color)
{
    lv_obj_t *l = lv_label_create(p);
    lv_obj_set_style_text_font(l, f, 0);
    lv_obj_set_style_text_color(l, HEX(color), 0);
    lv_label_set_text(l, "");
    return l;
}

static void track_cb(lv_event_t *e)
{
    int i = (int)(intptr_t)lv_event_get_user_data(e);
    if (i < s_snap.count) ui_radar_track(&s_snap.list[i], s_snap.fetched_us);
}

static void refresh_cb(lv_event_t *e)
{
    services_emerg_refresh_now();
    lv_label_set_text(s_status, "Checking...");
}

static void add_card(int i, const settings_t *cfg)
{
    const aircraft_t *a = &s_snap.list[i];
    emerg_kind_t k = aircraft_emergency(a);
    uint32_t col = KIND[k].color;
    char b[48], d[24];

    lv_obj_t *c = ui_card(s_list);
    lv_obj_set_size(c, lv_pct(100), 62);
    lv_obj_set_style_border_color(c, HEX(col), 0);
    lv_obj_set_style_border_opa(c, LV_OPA_40, 0);
    lv_obj_set_clickable(c, true);
    lv_obj_set_style_bg_color(c, HEX(C_RAISED), LV_STATE_PRESSED);
    lv_obj_add_event_cb(c, track_cb, LV_EVENT_CLICKED, (void *)(intptr_t)i);

    /* code badge */
    lv_obj_t *bd = lv_obj_create(c);
    lv_obj_remove_style_all(bd);
    lv_obj_set_size(bd, 64, 44);
    lv_obj_set_pos(bd, 8, 8);
    lv_obj_set_style_radius(bd, 8, 0);
    lv_obj_set_style_bg_color(bd, HEX(col), 0);
    lv_obj_set_style_bg_opa(bd, LV_OPA_20, 0);
    lv_obj_set_style_border_color(bd, HEX(col), 0);
    lv_obj_set_style_border_opa(bd, LV_OPA_60, 0);
    lv_obj_set_style_border_width(bd, 1, 0);
    lv_obj_set_event_bubble(bd, true);
    bool sq = KIND[k].squawk[0] && strcmp(a->squawk, KIND[k].squawk) == 0;
    lv_obj_t *code = lbl(bd, sq ? &lv_font_montserrat_16 : &lv_font_montserrat_14, col);
    lv_label_set_text(code, sq ? a->squawk : KIND[k].word);
    lv_obj_center(code);

    /* who and why */
    lv_obj_t *name = lbl(c, &lv_font_montserrat_16, C_TEXT);
    lv_label_set_text(name, ac_name(a));
    lv_obj_set_pos(name, 84, 5);
    lv_obj_t *why = lbl(c, &lv_font_montserrat_12, col);
    lv_label_set_text(why, KIND[k].label);
    lv_obj_set_pos(why, 84, 25);
    lv_obj_set_size(why, 152, 15);      /* fixed height: one line, then "..." */
    lv_label_set_long_mode(why, LV_LABEL_LONG_MODE_DOTS);
    lv_obj_t *what = lbl(c, &lv_font_montserrat_12, C_DIM);
    snprintf(b, sizeof(b), "%s%s%s", a->reg, (a->reg[0] && a->type[0]) ? "  |  " : "", a->type);
    lv_label_set_text(what, b[0] ? b : a->hex);
    lv_obj_set_pos(what, 84, 41);
    lv_obj_set_size(what, 152, 15);
    lv_label_set_long_mode(what, LV_LABEL_LONG_MODE_DOTS);

    /* altitude, speed, distance from home */
    lv_obj_t *alt = lbl(c, &lv_font_montserrat_14, C_TEXT);
    if (a->has_alt) fmt_altitude(b, sizeof(b), cfg->units, a->alt_ft, a->on_ground);
    else strcpy(b, "-");
    lv_label_set_text(alt, b);
    lv_obj_t *spd = lbl(c, &lv_font_montserrat_12, C_MUTED);
    if (a->has_gs) fmt_speed(b, sizeof(b), cfg->units, a->gs_kt);
    else strcpy(b, "-");
    lv_label_set_text(spd, b);
    lv_obj_t *dist = lbl(c, &lv_font_montserrat_12, C_MUTED);
    fmt_distance(d, sizeof(d), cfg->units, a->dist_nm);
    lv_label_set_text_fmt(dist, "%s %s", d, compass16(a->bearing));
    lv_obj_t *col_r[] = { alt, spd, dist };
    static const int32_t ys[] = { 5, 25, 41 };
    for (int r = 0; r < 3; r++) {
        lv_obj_set_size(col_r[r], 104, r ? 15 : 18);
        lv_obj_set_style_text_align(col_r[r], LV_TEXT_ALIGN_RIGHT, 0);
        lv_label_set_long_mode(col_r[r], LV_LABEL_LONG_MODE_DOTS);
        lv_obj_align(col_r[r], LV_ALIGN_TOP_RIGHT, -60, ys[r]);
    }

    /* track button */
    lv_obj_t *tb = lv_button_create(c);
    lv_obj_set_size(tb, 44, 44);
    lv_obj_align(tb, LV_ALIGN_RIGHT_MID, -8, 0);
    lv_obj_set_style_pad_all(tb, 0, 0);
    ui_btn_primary(tb);
    lv_obj_t *tl = lv_label_create(tb);
    lv_label_set_text(tl, LV_SYMBOL_GPS);
    lv_obj_center(tl);
    lv_obj_add_event_cb(tb, track_cb, LV_EVENT_CLICKED, (void *)(intptr_t)i);
}

/* pop-up for emergencies that weren't in the previous update */
static void announce_new(void)
{
    int first = -1, n_new = 0;
    for (int i = 0; i < s_snap.count; i++) {
        const aircraft_t *a = &s_snap.list[i];
        if (!is_serious(aircraft_emergency(a))) continue;
        bool seen = false;
        for (int j = 0; j < s_prev_n && !seen; j++) seen = strcmp(s_prev[j], a->hex) == 0;
        if (!seen) {
            if (first < 0) first = i;
            n_new++;
        }
    }
    s_prev_n = s_snap.count;
    for (int i = 0; i < s_snap.count; i++) strlcpy(s_prev[i], s_snap.list[i].hex, sizeof(s_prev[i]));
    if (first < 0) return;

    const aircraft_t *a = &s_snap.list[first];
    char t[96];
    int len = snprintf(t, sizeof(t), LV_SYMBOL_WARNING "  %s: %s", ac_name(a), KIND[aircraft_emergency(a)].label);
    if (n_new > 1 && len > 0 && len < (int)sizeof(t)) snprintf(t + len, sizeof(t) - len, "  (+%d more)", n_new - 1);
    ui_toast(t);
}

static void rebuild(void)
{
    services_emerg_snapshot(&s_snap);
    settings_t cfg;
    settings_get(&cfg);

    lv_obj_clean(s_list);
    int serious = 0;
    for (int i = 0; i < s_snap.count; i++) {
        add_card(i, &cfg);
        if (is_serious(aircraft_emergency(&s_snap.list[i]))) serious++;
    }
    lv_obj_set_hidden(s_empty, s_snap.count > 0 || !s_snap.fetched_us);
    ui_set_alert_badge(serious);
    announce_new();
}

static void status_refresh(void)
{
    if (!s_snap.fetched_us) {
        lv_label_set_text(s_status, wifi_mgr_connected() ? "Checking..." : "Waiting for Wi-Fi...");
        return;
    }
    int age = (int)((esp_timer_get_time() - s_snap.fetched_us) / 1000000);
    if (s_snap.status[0]) lv_label_set_text_fmt(s_status, "#F59E0B %s#   #5B6878 |#   %ds ago", s_snap.status, age);
    else lv_label_set_text_fmt(s_status, "%d active   #5B6878 |#   %ds ago", s_snap.count, age);
}

static void timer_cb(lv_timer_t *t)
{
    if (services_emerg_version() != s_snap.version) rebuild();
    if (lv_obj_is_visible(s_page)) status_refresh();
}

void ui_emergency_create(lv_obj_t *page)
{
    s_page = page;
    s_snap.list = heap_caps_calloc(EMERG_MAX, sizeof(aircraft_t), MALLOC_CAP_SPIRAM);
    lv_obj_set_scrollable(page, false);
    lv_obj_set_style_bg_color(page, HEX(C_BG), 0);
    lv_obj_set_style_bg_opa(page, LV_OPA_COVER, 0);

    /* header */
    lv_obj_t *title = lbl(page, &lv_font_montserrat_20, C_TEXT);
    lv_label_set_recolor(title, true);
    lv_label_set_text(title, "#EF4444 " LV_SYMBOL_WARNING "#  Emergencies");
    lv_obj_set_pos(title, 14, 13);
    s_status = lbl(page, &lv_font_montserrat_12, C_MUTED);
    lv_label_set_recolor(s_status, true);
    lv_obj_align(s_status, LV_ALIGN_TOP_RIGHT, -54, 19);
    lv_obj_t *rb = lv_button_create(page);
    lv_obj_set_size(rb, 36, 36);
    lv_obj_set_style_pad_all(rb, 0, 0);
    lv_obj_align(rb, LV_ALIGN_TOP_RIGHT, -10, 8);
    lv_obj_t *rl = lv_label_create(rb);
    lv_label_set_text(rl, LV_SYMBOL_REFRESH);
    lv_obj_center(rl);
    lv_obj_add_event_cb(rb, refresh_cb, LV_EVENT_CLICKED, NULL);

    /* list */
    s_list = lv_obj_create(page);
    lv_obj_remove_style_all(s_list);
    lv_obj_set_pos(s_list, 0, HEAD_H);
    lv_obj_set_size(s_list, PAGE_W, UI_H - HEAD_H);
    lv_obj_set_flex_flow(s_list, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_hor(s_list, 10, 0);
    lv_obj_set_style_pad_bottom(s_list, 10, 0);
    lv_obj_set_style_pad_row(s_list, 8, 0);
    lv_obj_set_scroll_dir(s_list, LV_DIR_VER);
    lv_obj_set_scrollbar_mode(s_list, LV_SCROLLBAR_MODE_ACTIVE);

    /* "all clear" */
    s_empty = lv_obj_create(page);
    lv_obj_remove_style_all(s_empty);
    lv_obj_set_pos(s_empty, 0, HEAD_H);
    lv_obj_set_size(s_empty, PAGE_W, UI_H - HEAD_H - 20);
    lv_obj_set_flex_flow(s_empty, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(s_empty, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_row(s_empty, 10, 0);
    lv_obj_set_clickable(s_empty, false);
    lv_obj_t *ok = lbl(s_empty, &lv_font_montserrat_28, C_OK);
    lv_label_set_text(ok, LV_SYMBOL_OK);
    lv_obj_set_size(ok, 64, 64);
    lv_obj_set_style_radius(ok, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_bg_color(ok, HEX(C_OK), 0);
    lv_obj_set_style_bg_opa(ok, LV_OPA_20, 0);
    lv_obj_set_style_text_align(ok, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_pad_top(ok, 17, 0);
    lv_obj_t *t1 = lbl(s_empty, &lv_font_montserrat_16, C_TEXT);
    lv_label_set_text(t1, "No active emergencies");
    lv_obj_t *t2 = lbl(s_empty, &lv_font_montserrat_12, C_MUTED);
    lv_label_set_text(t2, "Squawks 7500, 7600 and 7700 are checked\nworldwide every 30 seconds.");
    lv_obj_set_style_text_align(t2, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_hidden(s_empty, true);

    status_refresh();
    lv_timer_create(timer_cb, 1000, NULL);
}

void ui_emergency_debug_track_first(void)
{
    if (s_snap.count > 0) ui_radar_track(&s_snap.list[0], s_snap.fetched_us);
}
