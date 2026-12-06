#include "ui.h"
#include "board.h"
#include "wifi_mgr.h"
#include "settings.h"
#include "wx_icon.h"
#include "ui_theme.h"
#include "ota.h"
#include "units.h"

#include "esp_app_desc.h"

#include <time.h>
#include <stdio.h>

static lv_obj_t *s_tv;
static lv_obj_t *s_kb;
static lv_obj_t *s_kb_scroller;
static lv_obj_t *s_clock, *s_date, *s_wifi;
static lv_obj_t *s_alert_badge;
static lv_obj_t *s_ota_ov, *s_ota_title, *s_ota_sub, *s_ota_bar, *s_ota_pct;

/* ------------------------------------------------------------------ keyboard */

void ui_keyboard_hide(void)
{
    if (!s_kb) return;
    lv_obj_t *ta = lv_keyboard_get_textarea(s_kb);
    if (ta) lv_obj_remove_state(ta, LV_STATE_FOCUSED);
    lv_keyboard_set_textarea(s_kb, NULL);
    lv_obj_set_hidden(s_kb, true);
    if (s_kb_scroller) {
        lv_obj_set_style_pad_bottom(s_kb_scroller, 8, 0);
        s_kb_scroller = NULL;
    }
}

static void ta_event_cb(lv_event_t *e)
{
    lv_obj_t *ta = lv_event_get_target_obj(e);
    lv_event_code_t code = lv_event_get_code(e);
    if (code == LV_EVENT_FOCUSED || code == LV_EVENT_CLICKED) {
        lv_keyboard_mode_t mode = (lv_keyboard_mode_t)(intptr_t)lv_obj_get_user_data(ta);
        lv_keyboard_set_mode(s_kb, mode);
        lv_keyboard_set_textarea(s_kb, ta);
        lv_obj_set_hidden(s_kb, false);
        lv_obj_t *sc = (lv_obj_t *)lv_event_get_user_data(e);
        if (sc) {
            s_kb_scroller = sc;
            lv_obj_set_style_pad_bottom(sc, lv_obj_get_height(s_kb) + 8, 0);
            lv_obj_update_layout(sc);
            lv_obj_scroll_to_view_recursive(ta, LV_ANIM_ON);
        }
    } else if (code == LV_EVENT_DEFOCUSED || code == LV_EVENT_READY || code == LV_EVENT_CANCEL) {
        if (lv_keyboard_get_textarea(s_kb) == ta) ui_keyboard_hide();
    }
}

void ui_keyboard_attach(lv_obj_t *ta, lv_keyboard_mode_t mode, lv_obj_t *scroller)
{
    lv_obj_set_user_data(ta, (void *)(intptr_t)mode);
    lv_obj_add_event_cb(ta, ta_event_cb, LV_EVENT_ALL, scroller);
}

static void kb_event_cb(lv_event_t *e)
{
    lv_event_code_t code = lv_event_get_code(e);
    if (code == LV_EVENT_CANCEL) ui_keyboard_hide();
}

/* ------------------------------------------------------------------ toast */

void ui_toast(const char *msg)
{
    lv_obj_t *t = lv_label_create(lv_layer_top());
    lv_label_set_text(t, msg);
    lv_obj_set_style_bg_color(t, HEX(C_RAISED), 0);
    lv_obj_set_style_bg_opa(t, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(t, HEX(C_ACCENT), 0);
    lv_obj_set_style_border_opa(t, LV_OPA_40, 0);
    lv_obj_set_style_border_width(t, 1, 0);
    lv_obj_set_style_text_color(t, HEX(C_TEXT), 0);
    lv_obj_set_style_pad_hor(t, 16, 0);
    lv_obj_set_style_pad_ver(t, 9, 0);
    lv_obj_set_style_radius(t, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_shadow_width(t, 24, 0);
    lv_obj_set_style_shadow_color(t, lv_color_black(), 0);
    lv_obj_set_style_shadow_opa(t, LV_OPA_60, 0);
    lv_obj_align(t, LV_ALIGN_TOP_MID, UI_TABBAR_W / 2, 10);
    lv_obj_delete_delayed(t, 2500);
}

/* ------------------------------------------------------------------ status column */

static void status_timer_cb(lv_timer_t *t)
{
    if (wifi_mgr_time_valid()) {
        time_t now = time(NULL);
        struct tm tm;
        localtime_r(&now, &tm);
        lv_label_set_text_fmt(s_clock, "%02d:%02d", tm.tm_hour, tm.tm_min);
        static const char *const wd[] = { "Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat" };
        lv_label_set_text_fmt(s_date, "%s %d", wd[tm.tm_wday], tm.tm_mday);
    } else {
        lv_label_set_text(s_clock, "--:--");
        lv_label_set_text(s_date, "");
    }
    uint32_t col;
    switch (wifi_mgr_state()) {
    case WIFI_STATE_CONNECTED: col = C_OK; break;
    case WIFI_STATE_CONNECTING: col = C_WARN; break;
    default: col = C_ERR; break;
    }
    lv_obj_set_style_text_color(s_wifi, lv_color_hex(col), 0);
}

/* ------------------------------------------------------------------ firmware update overlay */

static void ota_overlay_create(void)
{
    s_ota_ov = lv_obj_create(lv_layer_top());
    lv_obj_remove_style_all(s_ota_ov);
    lv_obj_set_size(s_ota_ov, UI_W, UI_H);
    lv_obj_set_style_bg_color(s_ota_ov, lv_color_black(), 0);
    lv_obj_set_style_bg_opa(s_ota_ov, LV_OPA_70, 0);
    lv_obj_set_clickable(s_ota_ov, true);          /* block touches while updating */
    lv_obj_set_hidden(s_ota_ov, true);

    lv_obj_t *c = ui_card(s_ota_ov);
    lv_obj_set_size(c, 300, LV_SIZE_CONTENT);
    lv_obj_center(c);
    lv_obj_set_style_bg_color(c, HEX(C_RAISED), 0);
    lv_obj_set_style_radius(c, 16, 0);
    lv_obj_set_style_pad_all(c, 20, 0);
    lv_obj_set_style_pad_row(c, 10, 0);
    lv_obj_set_flex_flow(c, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(c, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);

    s_ota_title = lv_label_create(c);
    lv_obj_set_style_text_font(s_ota_title, &ui_font_20, 0);
    lv_obj_set_style_text_color(s_ota_title, HEX(C_TEXT), 0);
    s_ota_sub = lv_label_create(c);
    lv_obj_set_style_text_color(s_ota_sub, HEX(C_MUTED), 0);
    lv_obj_set_style_text_align(s_ota_sub, LV_TEXT_ALIGN_CENTER, 0);
    s_ota_bar = lv_bar_create(c);
    lv_obj_set_size(s_ota_bar, lv_pct(100), 10);
    lv_bar_set_range(s_ota_bar, 0, 100);
    lv_obj_set_style_bg_color(s_ota_bar, HEX(C_BORDER), 0);
    lv_obj_set_style_bg_color(s_ota_bar, HEX(C_ACCENT_D), LV_PART_INDICATOR);
    lv_obj_set_style_bg_grad_color(s_ota_bar, HEX(C_ACCENT), LV_PART_INDICATOR);
    lv_obj_set_style_bg_grad_dir(s_ota_bar, LV_GRAD_DIR_HOR, LV_PART_INDICATOR);
    s_ota_pct = lv_label_create(c);
    lv_obj_set_style_text_color(s_ota_pct, HEX(C_ACCENT), 0);
}

/* asked after the automatic check (power-on and daily) finds a newer release */
static lv_obj_t *s_upd_mb;

static void update_mb_deleted(lv_event_t *e)
{
    s_upd_mb = NULL;
}

static void update_install_cb(lv_event_t *e)
{
    ota_github_check(true);   /* re-checks, then downloads; the overlay shows the progress */
    lv_msgbox_close(s_upd_mb);
}

static void update_later_cb(lv_event_t *e)
{
    lv_msgbox_close(s_upd_mb);
}

void ui_update_prompt(void)
{
    if (s_upd_mb) return;
    ota_status_t *st = lv_malloc(sizeof(*st));
    if (!st) return;
    ota_get_status(st);
    if (st->gh_state != OTA_GH_AVAILABLE) {
        lv_free(st);
        return;
    }
    s_upd_mb = lv_msgbox_create(NULL);
    lv_obj_add_event_cb(s_upd_mb, update_mb_deleted, LV_EVENT_DELETE, NULL);
    lv_obj_set_width(s_upd_mb, 380);
    lv_msgbox_add_title(s_upd_mb, LV_SYMBOL_DOWNLOAD "  Update available");
    lv_obj_t *content = lv_msgbox_get_content(s_upd_mb);
    lv_obj_set_flex_flow(content, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_row(content, 6, 0);
    lv_obj_t *l = lv_label_create(content);
    lv_obj_set_width(l, lv_pct(100));
    lv_label_set_text_fmt(l, "SkyTrace %s is available (you have %s). The device restarts when it's installed.",
                          st->gh_version, esp_app_get_description()->version);
    if (st->gh_notes[0]) {
        lv_obj_t *h = lv_label_create(content);
        lv_label_set_text(h, "What's new");
        lv_obj_set_style_text_color(h, HEX(C_ACCENT), 0);
        lv_obj_t *box = lv_obj_create(content);
        lv_obj_set_size(box, lv_pct(100), LV_SIZE_CONTENT);
        lv_obj_set_style_max_height(box, 110, 0);
        lv_obj_set_style_bg_color(box, HEX(C_INPUT), 0);
        lv_obj_set_style_border_width(box, 0, 0);
        lv_obj_set_style_radius(box, 8, 0);
        lv_obj_set_style_pad_all(box, 8, 0);
        lv_obj_t *n = lv_label_create(box);
        lv_obj_set_width(n, lv_pct(100));
        lv_obj_set_style_text_font(n, &ui_font_12, 0);
        lv_obj_set_style_text_color(n, HEX(C_MUTED), 0);
        lv_label_set_text(n, st->gh_notes);
    }
    lv_free(st);
    lv_obj_t *b = lv_msgbox_add_footer_button(s_upd_mb, "Later");
    lv_obj_add_event_cb(b, update_later_cb, LV_EVENT_CLICKED, NULL);
    b = lv_msgbox_add_footer_button(s_upd_mb, LV_SYMBOL_DOWNLOAD " Install");
    ui_btn_primary(b);
    lv_obj_add_event_cb(b, update_install_cb, LV_EVENT_CLICKED, NULL);
}

/* ------------------------------------------------------------------ watchlist alert */

static lv_obj_t *s_watch_ban;
static aircraft_t s_watch_ac;
static int64_t s_watch_us;

static void watch_ban_deleted(lv_event_t *e)
{
    s_watch_ban = NULL;
}

static void watch_ban_clicked(lv_event_t *e)
{
    lv_obj_delete_async(s_watch_ban);
    ui_radar_track(&s_watch_ac, s_watch_us);
}

void ui_watch_alert(const aircraft_t *a, int64_t fetched_us, const char *why)
{
    settings_t cfg;
    settings_get(&cfg);
    if (s_watch_ban) lv_obj_delete(s_watch_ban);
    s_watch_ac = *a;
    s_watch_us = fetched_us;

    lv_obj_t *c = ui_card(lv_layer_top());
    s_watch_ban = c;
    lv_obj_set_size(c, 340, LV_SIZE_CONTENT);
    lv_obj_align(c, LV_ALIGN_TOP_MID, UI_TABBAR_W / 2, 8);
    lv_obj_set_style_bg_color(c, HEX(C_RAISED), 0);
    lv_obj_set_style_border_color(c, HEX(C_AMBER), 0);
    lv_obj_set_style_border_opa(c, LV_OPA_60, 0);
    lv_obj_set_style_radius(c, 14, 0);
    lv_obj_set_style_pad_all(c, 10, 0);
    lv_obj_set_style_pad_column(c, 10, 0);
    lv_obj_set_style_shadow_width(c, 24, 0);
    lv_obj_set_style_shadow_color(c, lv_color_black(), 0);
    lv_obj_set_style_shadow_opa(c, LV_OPA_60, 0);
    lv_obj_set_flex_flow(c, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(c, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_clickable(c, true);
    lv_obj_add_event_cb(c, watch_ban_clicked, LV_EVENT_CLICKED, NULL);
    lv_obj_add_event_cb(c, watch_ban_deleted, LV_EVENT_DELETE, NULL);

    lv_obj_t *ic = lv_label_create(c);
    lv_label_set_text(ic, LV_SYMBOL_EYE_OPEN);
    lv_obj_set_style_text_font(ic, &ui_font_20, 0);
    lv_obj_set_style_text_color(ic, HEX(C_AMBER), 0);

    lv_obj_t *col = lv_obj_create(c);
    lv_obj_remove_style_all(col);
    lv_obj_set_flex_grow(col, 1);
    lv_obj_set_height(col, LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(col, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_event_bubble(col, true);
    lv_obj_t *t = lv_label_create(col);
    lv_obj_set_style_text_font(t, &ui_font_12, 0);
    lv_obj_set_style_text_color(t, HEX(C_AMBER), 0);
    lv_label_set_text_fmt(t, "Watchlist: %s", why);
    lv_obj_t *b = lv_label_create(col);
    lv_obj_set_width(b, lv_pct(100));
    lv_label_set_long_mode(b, LV_LABEL_LONG_MODE_DOTS);
    char dist[24];
    fmt_distance(dist, sizeof(dist), cfg.units, a->dist_nm);
    const char *name = a->flight[0] ? a->flight : a->reg[0] ? a->reg : a->hex;
    lv_label_set_text_fmt(b, "%s  %s%s%s  %s", name, a->type, a->owner[0] ? "  " : "", a->owner, dist);

    lv_obj_t *go = lv_label_create(c);
    lv_label_set_text(go, LV_SYMBOL_RIGHT);
    lv_obj_set_style_text_color(go, HEX(C_MUTED), 0);
    lv_obj_delete_delayed(c, 12000);
}

static void ota_timer_cb(lv_timer_t *t)
{
    static int err_seq;
    static ota_status_t st;   /* large (release notes): not on the stack */
    ota_get_status(&st);
    if (st.error_seq != err_seq) {
        err_seq = st.error_seq;
        char m[96];
        snprintf(m, sizeof(m), LV_SYMBOL_WARNING "  Update failed: %s", st.error);
        ui_toast(m);
    }
    static int gh_seq;
    if (st.gh_seq != gh_seq) {
        gh_seq = st.gh_seq;
        if (st.gh_state == OTA_GH_AVAILABLE && st.gh_auto) ui_update_prompt();
    }
    bool show = st.state == OTA_RECEIVING || st.state == OTA_DONE;
    if (show) {
        ui_keyboard_hide();
        if (st.state == OTA_DONE) {
            lv_label_set_text(s_ota_title, LV_SYMBOL_OK "  Update installed");
            lv_label_set_text(s_ota_sub, "Restarting...");
        } else {
            lv_label_set_text(s_ota_title, LV_SYMBOL_DOWNLOAD "  Updating firmware");
            lv_label_set_text_fmt(s_ota_sub, "%s%s\nDon't turn the device off.",
                                  st.new_version[0] ? "Installing version " : "Downloading...",
                                  st.new_version);
        }
        lv_bar_set_value(s_ota_bar, st.percent, LV_ANIM_OFF);
        lv_label_set_text_fmt(s_ota_pct, "%d %%", st.percent);
        lv_obj_move_foreground(s_ota_ov);
    }
    if (lv_obj_is_hidden(s_ota_ov) == show) lv_obj_set_hidden(s_ota_ov, !show);
}

void ui_set_alert_badge(int n)
{
    if (!s_alert_badge) return;
    if (n > 0) lv_label_set_text_fmt(s_alert_badge, "%d", n);
    lv_obj_set_hidden(s_alert_badge, n <= 0);
}

void ui_debug_scroll(int dy)
{
    lv_obj_t *page = lv_obj_get_child(lv_tabview_get_content(s_tv), lv_tabview_get_tab_active(s_tv));
    if (page) lv_obj_scroll_by_bounded(page, 0, -dy, LV_ANIM_OFF);
}

void ui_show_tab(int idx)
{
    ui_clock_hide();
    lv_tabview_set_active(s_tv, idx, LV_ANIM_OFF);
}

static void tab_changed_cb(lv_event_t *e)
{
    ui_keyboard_hide();
}

static void style_tab_button(lv_obj_t *btn, lv_obj_t *icon)
{
    lv_obj_set_flex_flow(btn, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(btn, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_row(btn, 3, 0);
    lv_obj_set_style_pad_hor(btn, 0, 0);
    lv_obj_set_style_radius(btn, 12, 0);
    lv_obj_set_style_bg_opa(btn, LV_OPA_TRANSP, 0);
    lv_obj_set_style_text_color(btn, HEX(C_MUTED), 0);
    lv_obj_set_style_border_width(btn, 0, 0);
    lv_obj_set_style_border_width(btn, 0, LV_STATE_CHECKED);
    lv_obj_set_style_bg_color(btn, HEX(C_ACCENT), LV_STATE_CHECKED);
    lv_obj_set_style_bg_opa(btn, LV_OPA_20, LV_STATE_CHECKED);
    lv_obj_set_style_text_color(btn, HEX(C_ACCENT), LV_STATE_CHECKED);
    lv_obj_set_style_bg_color(btn, lv_color_white(), LV_STATE_PRESSED);
    lv_obj_set_style_bg_opa(btn, LV_OPA_10, LV_STATE_PRESSED);
    lv_obj_move_to_index(icon, 0);
    lv_obj_t *lbl = lv_obj_get_child(btn, 1);
    if (lbl) lv_obj_set_style_text_font(lbl, &ui_font_12, 0);
}

static lv_obj_t *symbol_icon(lv_obj_t *parent, const char *sym)
{
    lv_obj_t *l = lv_label_create(parent);
    lv_label_set_text(l, sym);
    lv_obj_set_style_text_font(l, &ui_font_20, 0);
    return l;
}

void ui_init(void)
{
    ui_theme_init();

    lv_obj_t *scr = lv_screen_active();
    lv_theme_apply(scr);
    lv_obj_set_style_bg_color(scr, HEX(C_BG), 0);
    lv_obj_set_style_text_color(scr, HEX(C_TEXT), 0);

    s_tv = lv_tabview_create(scr);
    lv_tabview_set_tab_bar_position(s_tv, LV_DIR_LEFT);
    lv_tabview_set_tab_bar_size(s_tv, UI_TABBAR_W);
    lv_obj_set_size(s_tv, UI_W, UI_H);
    lv_obj_set_style_bg_color(s_tv, HEX(C_BG), 0);

    lv_obj_t *content = lv_tabview_get_content(s_tv);
    lv_obj_set_scrollable(content, false);   /* no swiping between tabs (map needs drag) */

    lv_obj_t *bar = lv_tabview_get_tab_bar(s_tv);
    lv_obj_set_style_bg_color(bar, HEX(C_SIDEBAR), 0);
    lv_obj_set_style_border_side(bar, LV_BORDER_SIDE_RIGHT, 0);
    lv_obj_set_style_border_color(bar, HEX(C_BORDER), 0);
    lv_obj_set_style_border_width(bar, 1, 0);
    lv_obj_set_style_pad_top(bar, 6, 0);
    lv_obj_set_style_pad_left(bar, 4, 0);
    lv_obj_set_style_pad_right(bar, 5, 0);
    lv_obj_set_style_pad_row(bar, 4, 0);
    lv_obj_set_style_pad_bottom(bar, 66, 0);                /* room for the clock below the buttons */

    lv_obj_t *t_radar = lv_tabview_add_tab(s_tv, "Radar");
    lv_obj_t *t_em = lv_tabview_add_tab(s_tv, "Alerts");
    lv_obj_t *t_wx = lv_tabview_add_tab(s_tv, "Weather");
    lv_obj_t *t_stats = lv_tabview_add_tab(s_tv, "Stats");
    lv_obj_t *t_set = lv_tabview_add_tab(s_tv, "Settings");

    lv_obj_t *b_radar = lv_obj_get_child(bar, TAB_RADAR);
    lv_obj_t *b_em = lv_obj_get_child(bar, TAB_EMERG);
    lv_obj_t *b_wx = lv_obj_get_child(bar, TAB_WEATHER);
    lv_obj_t *b_stats = lv_obj_get_child(bar, TAB_STATS);
    lv_obj_t *b_set = lv_obj_get_child(bar, TAB_SETTINGS);
    style_tab_button(b_radar, symbol_icon(b_radar, LV_SYMBOL_GPS));
    style_tab_button(b_em, symbol_icon(b_em, LV_SYMBOL_WARNING));
    lv_obj_t *wi = wx_icon_create(b_wx, 26);
    wx_icon_set(wi, 2, true);
    style_tab_button(b_wx, wi);
    style_tab_button(b_stats, symbol_icon(b_stats, LV_SYMBOL_LIST));
    style_tab_button(b_set, symbol_icon(b_set, LV_SYMBOL_SETTINGS));

    /* emergency counter on the Alerts tab */
    s_alert_badge = lv_label_create(b_em);
    lv_obj_set_ignore_layout(s_alert_badge, true);
    lv_obj_set_style_text_font(s_alert_badge, &ui_font_12, 0);
    lv_obj_set_style_text_color(s_alert_badge, lv_color_white(), 0);
    lv_obj_set_style_bg_color(s_alert_badge, HEX(C_ERR), 0);
    lv_obj_set_style_bg_opa(s_alert_badge, LV_OPA_COVER, 0);
    lv_obj_set_style_radius(s_alert_badge, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_pad_hor(s_alert_badge, 5, 0);
    lv_obj_set_style_min_width(s_alert_badge, 18, 0);
    lv_obj_set_style_text_align(s_alert_badge, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_align(s_alert_badge, LV_ALIGN_TOP_RIGHT, -4, 3);
    lv_obj_set_hidden(s_alert_badge, true);

    for (int i = 0; i < TAB_COUNT; i++) {
        lv_obj_t *page = lv_obj_get_child(content, i);
        lv_obj_set_style_pad_all(page, 0, 0);
    }
    lv_obj_add_event_cb(s_tv, tab_changed_cb, LV_EVENT_VALUE_CHANGED, NULL);

    /* status column under the tab buttons */
    lv_obj_t *st = lv_obj_create(lv_layer_top());
    lv_obj_remove_style_all(st);
    lv_obj_set_size(st, UI_TABBAR_W, 62);
    lv_obj_align(st, LV_ALIGN_BOTTOM_LEFT, 0, -2);
    lv_obj_set_flex_flow(st, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_flex_align(st, LV_FLEX_ALIGN_END, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_row(st, 2, 0);
    lv_obj_set_clickable(st, false);
    lv_obj_set_scrollable(st, false);
    s_wifi = lv_label_create(st);
    lv_label_set_text(s_wifi, LV_SYMBOL_WIFI);
    s_clock = lv_label_create(st);
    lv_obj_set_style_text_font(s_clock, &ui_font_16, 0);
    lv_obj_set_style_text_color(s_clock, HEX(C_TEXT), 0);
    s_date = lv_label_create(st);
    lv_obj_set_style_text_font(s_date, &ui_font_12, 0);
    lv_obj_set_style_text_color(s_date, HEX(C_MUTED), 0);

    /* pages */
    ui_radar_create(t_radar);
    ui_emergency_create(t_em);
    ui_weather_create(t_wx);
    ui_stats_create(t_stats);
    ui_settings_create(t_set);

    /* shared keyboard, above everything */
    s_kb = lv_keyboard_create(lv_layer_top());
    lv_obj_set_size(s_kb, UI_W, UI_H / 2 + 10);
    lv_obj_align(s_kb, LV_ALIGN_BOTTOM_MID, 0, 0);
    lv_obj_set_hidden(s_kb, true);
    lv_obj_add_event_cb(s_kb, kb_event_cb, LV_EVENT_ALL, NULL);

    ui_clock_init();
    ota_overlay_create();
    lv_timer_create(ota_timer_cb, 250, NULL);

    lv_timer_t *t = lv_timer_create(status_timer_cb, 1000, NULL);
    lv_timer_ready(t);

    /* first boot: no Wi-Fi configured yet -> open settings */
    settings_t cfg;
    settings_get(&cfg);
    if (!cfg.ssid[0]) ui_show_tab(TAB_SETTINGS);
}
