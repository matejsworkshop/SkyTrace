/*
 * Stats page: today's aircraft inside the search radius (stats.c): totals, records of the day,
 * aircraft per hour and the most common airlines and aircraft types.
 */
#include "ui.h"
#include "board.h"
#include "settings.h"
#include "daystats.h"
#include "units.h"
#include "ui_theme.h"

#include <stdio.h>
#include <string.h>

#define PAGE_W   (UI_W - UI_TABBAR_W)
#define INNER_W  (PAGE_W - 2 * 10)
#define CHART_H  64
#define BAR_GAP  3

enum { T_AIRCRAFT, T_AIRLINES, T_TYPES, T_MIL, T_COUNT };
enum { R_HIGH, R_FAST, R_CLOSE, R_COUNT };

static lv_obj_t *s_page, *s_sub, *s_body, *s_wait;
static lv_obj_t *s_tile[T_COUNT];
static lv_obj_t *s_rec[R_COUNT], *s_rec_sub[R_COUNT];
static lv_obj_t *s_bar[24], *s_peak;
static lv_obj_t *s_top_rows[2][STATS_TOP][3];   /* [airlines/types][row][code, name, count] */
static lv_obj_t *s_top_empty[2];
static uint32_t s_ver;
static bool s_was_visible;

static lv_obj_t *label(lv_obj_t *parent, const lv_font_t *font, uint32_t color, const char *txt)
{
    lv_obj_t *l = lv_label_create(parent);
    lv_obj_set_style_text_font(l, font, 0);
    lv_obj_set_style_text_color(l, HEX(color), 0);
    lv_label_set_text(l, txt);
    return l;
}

static lv_obj_t *card(lv_obj_t *parent, int32_t w)
{
    lv_obj_t *c = ui_card(parent);
    lv_obj_set_size(c, w, LV_SIZE_CONTENT);
    lv_obj_set_style_pad_all(c, 10, 0);
    lv_obj_set_style_pad_row(c, 6, 0);
    lv_obj_set_style_radius(c, 12, 0);
    lv_obj_set_flex_flow(c, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_event_bubble(c, true);
    return c;
}

static lv_obj_t *hrow(lv_obj_t *parent)
{
    lv_obj_t *r = lv_obj_create(parent);
    lv_obj_remove_style_all(r);
    lv_obj_set_size(r, lv_pct(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(r, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(r, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(r, 6, 0);
    lv_obj_set_scrollable(r, false);
    lv_obj_set_event_bubble(r, true);
    return r;
}

/* ------------------------------------------------------------------ refresh */

static void fmt_rec(const stats_rec_t *r, int kind, uint8_t units, lv_obj_t *val, lv_obj_t *sub)
{
    if (!r->set) {
        lv_label_set_text(val, "-");
        lv_label_set_text(sub, "");
        return;
    }
    char b[32];
    if (kind == R_HIGH) fmt_altitude(b, sizeof(b), units, r->value, false);
    else if (kind == R_FAST) fmt_speed(b, sizeof(b), units, (float)r->value);
    else fmt_distance(b, sizeof(b), units, r->value / 100.0f);
    lv_label_set_text(val, b);
    lv_label_set_text_fmt(sub, "%s%s%s", r->name, r->type[0] ? "  " : "", r->type);
}

static void top_fill(int which, const stats_count_t *items)
{
    int shown = 0;
    for (int i = 0; i < STATS_TOP; i++) {
        lv_obj_t **row = s_top_rows[which][i];
        lv_obj_t *parent = lv_obj_get_parent(row[0]);
        if (!items[i].n) {
            lv_obj_set_hidden(parent, true);
            continue;
        }
        shown++;
        lv_obj_set_hidden(parent, false);
        lv_label_set_text(row[0], items[i].code);
        lv_label_set_text(row[1], items[i].name);
        lv_label_set_text_fmt(row[2], "%u", items[i].n);
    }
    lv_obj_set_hidden(s_top_empty[which], shown > 0);
}

static void refresh(void)
{
    static stats_t st;
    daystats_get(&st);
    s_ver = st.version;
    lv_obj_set_hidden(s_wait, st.valid);
    lv_obj_set_hidden(s_body, !st.valid);
    if (!st.valid) return;

    settings_t cfg;
    settings_get(&cfg);
    char rad[24];
    fmt_distance(rad, sizeof(rad), cfg.units, cfg.radius_nm);
    lv_label_set_text_fmt(s_sub, "Within %s of home since midnight", rad);

    lv_label_set_text_fmt(s_tile[T_AIRCRAFT], "%u", st.unique);
    lv_label_set_text_fmt(s_tile[T_AIRLINES], "%d", st.n_airlines);
    lv_label_set_text_fmt(s_tile[T_TYPES], "%d", st.n_types);
    lv_label_set_text_fmt(s_tile[T_MIL], "%u", st.military);

    fmt_rec(&st.highest, R_HIGH, cfg.units, s_rec[R_HIGH], s_rec_sub[R_HIGH]);
    fmt_rec(&st.fastest, R_FAST, cfg.units, s_rec[R_FAST], s_rec_sub[R_FAST]);
    fmt_rec(&st.closest, R_CLOSE, cfg.units, s_rec[R_CLOSE], s_rec_sub[R_CLOSE]);

    int peak = 0, max = 0;
    for (int h = 0; h < 24; h++) {
        if (st.hours[h] > max) {
            max = st.hours[h];
            peak = h;
        }
    }
    for (int h = 0; h < 24; h++) {
        int32_t bh = max ? (int32_t)st.hours[h] * CHART_H / max : 0;
        if (st.hours[h] && bh < 3) bh = 3;
        lv_obj_set_height(s_bar[h], bh);
        lv_obj_set_style_bg_opa(s_bar[h], h == peak && max ? LV_OPA_COVER : LV_OPA_60, 0);
    }
    if (max) lv_label_set_text_fmt(s_peak, "Busiest  %02d:00 (%d)", peak, max);
    else lv_label_set_text(s_peak, "");

    top_fill(0, st.airlines);
    top_fill(1, st.types);
}

static void timer_cb(lv_timer_t *t)
{
    bool vis = lv_obj_is_visible(s_page);
    if (vis && (!s_was_visible || daystats_version() != s_ver)) refresh();
    s_was_visible = vis;
}

/* ------------------------------------------------------------------ build */

static void build_tiles(lv_obj_t *parent)
{
    static const char *const keys[T_COUNT] = { "Aircraft", "Airlines", "Types", "Military" };
    lv_obj_t *r = hrow(parent);
    for (int i = 0; i < T_COUNT; i++) {
        lv_obj_t *c = card(r, (INNER_W - 3 * 6) / 4);
        lv_obj_set_style_pad_row(c, 0, 0);
        s_tile[i] = label(c, &ui_font_28, i == T_AIRCRAFT ? C_ACCENT : C_TEXT, "0");
        label(c, &ui_font_12, C_DIM, keys[i]);
    }
}

static void build_records(lv_obj_t *parent)
{
    static const char *const keys[R_COUNT] = { "Highest", "Fastest", "Closest" };
    lv_obj_t *c = card(parent, INNER_W);
    label(c, &ui_font_14, C_MUTED, LV_SYMBOL_UP "  Records");
    for (int i = 0; i < R_COUNT; i++) {
        lv_obj_t *r = hrow(c);
        lv_obj_set_style_pad_column(r, 10, 0);
        lv_obj_t *k = label(r, &ui_font_14, C_DIM, keys[i]);
        lv_obj_set_width(k, 70);
        s_rec[i] = label(r, &ui_font_16, C_AMBER, "-");
        lv_obj_set_width(s_rec[i], 110);
        s_rec_sub[i] = label(r, &ui_font_14, C_TEXT, "");
        lv_obj_set_flex_grow(s_rec_sub[i], 1);
        lv_label_set_long_mode(s_rec_sub[i], LV_LABEL_LONG_MODE_DOTS);
    }
}

static void build_chart(lv_obj_t *parent)
{
    lv_obj_t *c = card(parent, INNER_W);
    lv_obj_t *h = hrow(c);
    lv_obj_set_flex_align(h, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    label(h, &ui_font_14, C_MUTED, LV_SYMBOL_BARS "  Aircraft per hour");
    s_peak = label(h, &ui_font_12, C_DIM, "");

    const int32_t bar_w = (INNER_W - 20 - 23 * BAR_GAP) / 24;
    lv_obj_t *bars = lv_obj_create(c);
    lv_obj_remove_style_all(bars);
    lv_obj_set_size(bars, lv_pct(100), CHART_H);
    lv_obj_set_flex_flow(bars, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(bars, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_END);
    lv_obj_set_style_pad_column(bars, BAR_GAP, 0);
    lv_obj_set_style_border_side(bars, LV_BORDER_SIDE_BOTTOM, 0);
    lv_obj_set_style_border_color(bars, HEX(C_BORDER), 0);
    lv_obj_set_style_border_width(bars, 1, 0);
    lv_obj_set_scrollable(bars, false);
    lv_obj_set_event_bubble(bars, true);
    for (int i = 0; i < 24; i++) {
        lv_obj_t *b = lv_obj_create(bars);
        lv_obj_remove_style_all(b);
        lv_obj_set_size(b, bar_w, 0);
        lv_obj_set_style_bg_color(b, HEX(C_ACCENT), 0);
        lv_obj_set_style_bg_opa(b, LV_OPA_60, 0);
        lv_obj_set_style_radius(b, 2, 0);
        lv_obj_set_event_bubble(b, true);
        s_bar[i] = b;
    }
    lv_obj_t *axis = lv_obj_create(c);
    lv_obj_remove_style_all(axis);
    lv_obj_set_size(axis, lv_pct(100), 14);
    lv_obj_set_event_bubble(axis, true);
    for (int hh = 0; hh <= 18; hh += 6) {
        lv_obj_t *l = label(axis, &ui_font_12, C_DIM, "");
        lv_label_set_text_fmt(l, "%02d", hh);
        lv_obj_set_pos(l, hh * (bar_w + BAR_GAP), 0);
    }
    lv_obj_set_style_margin_top(axis, -4, 0);
}

static void build_top(lv_obj_t *parent, int which, const char *title)
{
    lv_obj_t *c = card(parent, (INNER_W - 6) / 2);
    lv_obj_set_style_pad_row(c, 4, 0);
    label(c, &ui_font_14, C_MUTED, title);
    for (int i = 0; i < STATS_TOP; i++) {
        lv_obj_t *r = hrow(c);
        lv_obj_t **row = s_top_rows[which][i];
        row[0] = label(r, &ui_font_14, C_ACCENT, "");
        lv_obj_set_width(row[0], 42);
        row[1] = label(r, &ui_font_12, C_MUTED, "");
        lv_obj_set_flex_grow(row[1], 1);
        lv_obj_set_height(row[1], 15);
        lv_label_set_long_mode(row[1], LV_LABEL_LONG_MODE_DOTS);
        row[2] = label(r, &ui_font_14, C_TEXT, "");
        lv_obj_set_hidden(r, true);
    }
    s_top_empty[which] = label(c, &ui_font_12, C_DIM, "None yet");
}

void ui_stats_create(lv_obj_t *page)
{
    s_page = page;
    lv_obj_set_style_pad_all(page, 10, 0);
    lv_obj_set_style_pad_row(page, 8, 0);
    lv_obj_set_flex_flow(page, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_scroll_dir(page, LV_DIR_VER);

    lv_obj_t *h = hrow(page);
    lv_obj_set_style_pad_column(h, 10, 0);
    label(h, &ui_font_20, C_TEXT, "Today");
    s_sub = label(h, &ui_font_12, C_MUTED, "");

    s_wait = label(page, &ui_font_14, C_MUTED, LV_SYMBOL_REFRESH "  Waiting for the clock to be set (Wi-Fi)...");

    s_body = lv_obj_create(page);
    lv_obj_remove_style_all(s_body);
    lv_obj_set_size(s_body, lv_pct(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(s_body, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(s_body, 8, 0);
    lv_obj_set_scrollable(s_body, false);
    lv_obj_set_event_bubble(s_body, true);

    build_tiles(s_body);
    build_records(s_body);
    build_chart(s_body);
    lv_obj_t *tops = hrow(s_body);
    lv_obj_set_flex_align(tops, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_START);
    build_top(tops, 0, LV_SYMBOL_GPS "  Top airlines");
    build_top(tops, 1, LV_SYMBOL_LIST "  Top types");

    lv_obj_set_hidden(s_body, true);
    lv_timer_create(timer_cb, 1000, NULL);
}
