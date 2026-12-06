/*
 * Settings page: Wi-Fi, location (search or lat/lon), radar, display and system.
 * Every change is saved to NVS immediately.
 */
#include "ui.h"
#include "board.h"
#include "display.h"
#include "services.h"
#include "settings.h"
#include "wifi_mgr.h"
#include "units.h"
#include "ui_theme.h"
#include "ota.h"
#include "esp_ota_ops.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "esp_app_desc.h"
#include "esp_heap_caps.h"
#include "esp_system.h"
#include "esp_timer.h"

static lv_obj_t *s_page;
static lv_obj_t *s_wifi_status, *s_ssid, *s_pass, *s_scan_btn_lbl, *s_scan_list;
static lv_obj_t *s_search, *s_geo_list, *s_lat, *s_lon, *s_loc_lbl;
static lv_obj_t *s_radius_lbl, *s_radius, *s_zoom_lbl, *s_bright_lbl;
static lv_obj_t *s_sys_info, *s_ota_btn_lbl, *s_ota_info;
static lv_obj_t *s_gh_btn, *s_gh_btn_lbl, *s_gh_info;
static uint32_t s_scan_ver, s_geo_ver;
static bool s_scan_wait, s_geo_wait;
static wifi_ap_t s_aps[WIFI_SCAN_MAX];
static geo_result_t s_geo[GEO_MAX];

static const uint16_t s_refresh_opts[] = { 5, 10, 15, 30, 60 };
static const uint16_t s_dim_opts[] = { 0, 60, 300, 900, 1800 };

/* ------------------------------------------------------------------ helpers */

static void cfg_edit(void (*fn)(settings_t *c, intptr_t v), intptr_t v)
{
    settings_t c;
    settings_get(&c);
    fn(&c, v);
    settings_set(&c);
}

static lv_obj_t *section(const char *title, const char *icon)
{
    lv_obj_t *c = ui_card(s_page);
    lv_obj_set_width(c, lv_pct(100));
    lv_obj_set_height(c, LV_SIZE_CONTENT);
    lv_obj_set_style_pad_all(c, 12, 0);
    lv_obj_set_style_pad_row(c, 10, 0);
    lv_obj_set_flex_flow(c, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_event_bubble(c, true);

    lv_obj_t *h = lv_obj_create(c);
    lv_obj_remove_style_all(h);
    lv_obj_set_size(h, lv_pct(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(h, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(h, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(h, 10, 0);
    lv_obj_set_style_pad_bottom(h, 2, 0);
    lv_obj_set_event_bubble(h, true);
    lv_obj_t *badge = lv_label_create(h);
    lv_label_set_text(badge, icon);
    lv_obj_set_size(badge, 28, 28);
    lv_obj_set_style_radius(badge, 8, 0);
    lv_obj_set_style_bg_color(badge, HEX(C_ACCENT), 0);
    lv_obj_set_style_bg_opa(badge, LV_OPA_20, 0);
    lv_obj_set_style_text_color(badge, HEX(C_ACCENT), 0);
    lv_obj_set_style_text_align(badge, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_pad_top(badge, 7, 0);
    lv_obj_t *t = lv_label_create(h);
    lv_label_set_text(t, title);
    lv_obj_set_style_text_font(t, &lv_font_montserrat_16, 0);
    lv_obj_set_style_text_color(t, HEX(C_TEXT), 0);
    return c;
}

static lv_obj_t *row(lv_obj_t *parent)
{
    lv_obj_t *r = lv_obj_create(parent);
    lv_obj_remove_style_all(r);
    lv_obj_set_size(r, lv_pct(100), LV_SIZE_CONTENT);
    lv_obj_set_flex_flow(r, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(r, LV_FLEX_ALIGN_SPACE_BETWEEN, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_column(r, 8, 0);
    lv_obj_set_scrollable(r, false);
    return r;
}

static lv_obj_t *kv_row(lv_obj_t *parent, const char *text, lv_obj_t **label_out)
{
    lv_obj_t *r = row(parent);
    lv_obj_t *l = lv_label_create(r);
    lv_label_set_text(l, text);
    lv_obj_set_style_text_color(l, HEX(C_TEXT), 0);
    if (label_out) *label_out = l;
    return r;
}

/* "Key ........ value" row; returns the value label (accent coloured) */
static lv_obj_t *value_row(lv_obj_t *parent, const char *key)
{
    lv_obj_t *r = kv_row(parent, key, NULL);
    lv_obj_t *v = lv_label_create(r);
    lv_obj_set_style_text_color(v, HEX(C_ACCENT), 0);
    lv_label_set_text(v, "");
    return v;
}

static lv_obj_t *button(lv_obj_t *parent, const char *text, lv_event_cb_t cb, void *ud)
{
    lv_obj_t *b = lv_button_create(parent);
    lv_obj_set_height(b, 38);
    lv_obj_t *l = lv_label_create(b);
    lv_label_set_text(l, text);
    lv_obj_center(l);
    lv_obj_add_event_cb(b, cb, LV_EVENT_CLICKED, ud);
    return b;
}

static lv_obj_t *textarea(lv_obj_t *parent, const char *placeholder, lv_keyboard_mode_t mode, int max_len)
{
    lv_obj_t *ta = lv_textarea_create(parent);
    lv_textarea_set_one_line(ta, true);
    lv_textarea_set_placeholder_text(ta, placeholder);
    lv_textarea_set_max_length(ta, max_len);
    lv_obj_set_flex_grow(ta, 1);
    ui_keyboard_attach(ta, mode, s_page);
    return ta;
}

static lv_obj_t *dropdown(lv_obj_t *parent, const char *opts, int sel, lv_event_cb_t cb)
{
    lv_obj_t *d = lv_dropdown_create(parent);
    lv_dropdown_set_options(d, opts);
    lv_dropdown_set_selected(d, sel);
    lv_obj_set_width(d, 170);
    lv_obj_add_event_cb(d, cb, LV_EVENT_VALUE_CHANGED, NULL);
    return d;
}

static lv_obj_t *toggle(lv_obj_t *parent, bool on, lv_event_cb_t cb)
{
    lv_obj_t *s = lv_switch_create(parent);
    if (on) lv_obj_add_state(s, LV_STATE_CHECKED);
    lv_obj_add_event_cb(s, cb, LV_EVENT_VALUE_CHANGED, NULL);
    return s;
}

static lv_obj_t *slider(lv_obj_t *parent, int min, int max, int val, lv_event_cb_t cb)
{
    lv_obj_t *s = lv_slider_create(parent);
    lv_slider_set_range(s, min, max);
    lv_slider_set_value(s, val, LV_ANIM_OFF);
    lv_obj_set_width(s, lv_pct(100));
    lv_obj_set_height(s, 6);
    lv_obj_set_style_pad_all(s, 7, LV_PART_KNOB);
    lv_obj_set_style_margin_hor(s, 10, 0);
    lv_obj_set_style_margin_ver(s, 4, 0);
    lv_obj_set_ext_click_area(s, 12);
    lv_obj_add_event_cb(s, cb, LV_EVENT_VALUE_CHANGED, NULL);
    lv_obj_add_event_cb(s, cb, LV_EVENT_RELEASED, NULL);
    return s;
}

/* simple scrollable list (lv_list is deprecated in LVGL 9.6) */
static lv_obj_t *list_create(lv_obj_t *parent, int32_t h)
{
    lv_obj_t *l = lv_obj_create(parent);
    lv_obj_set_size(l, lv_pct(100), h);
    lv_obj_set_flex_flow(l, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_all(l, 5, 0);
    lv_obj_set_style_pad_row(l, 5, 0);
    lv_obj_set_style_bg_color(l, HEX(C_INPUT), 0);
    lv_obj_set_style_border_color(l, HEX(C_BORDER), 0);
    lv_obj_set_style_border_width(l, 1, 0);
    lv_obj_set_style_radius(l, 10, 0);
    lv_obj_set_scroll_dir(l, LV_DIR_VER);
    return l;
}

static void list_add_text(lv_obj_t *list, const char *text)
{
    lv_obj_t *l = lv_label_create(list);
    lv_label_set_text(l, text);
    lv_obj_set_style_text_color(l, HEX(C_MUTED), 0);
    lv_obj_set_style_pad_all(l, 6, 0);
}

static lv_obj_t *list_add_button(lv_obj_t *list, const char *icon, const char *text)
{
    lv_obj_t *b = lv_button_create(list);
    lv_obj_set_width(b, lv_pct(100));
    lv_obj_set_height(b, LV_SIZE_CONTENT);
    lv_obj_set_style_radius(b, 8, 0);
    lv_obj_set_style_pad_ver(b, 9, 0);
    lv_obj_set_style_pad_hor(b, 10, 0);
    lv_obj_t *l = lv_label_create(b);
    lv_label_set_text_fmt(l, "%s  %s", icon, text);
    lv_obj_set_width(l, lv_pct(100));
    lv_label_set_long_mode(l, LV_LABEL_LONG_MODE_DOTS);
    return b;
}

/* ------------------------------------------------------------------ Wi-Fi */

static void wifi_status_refresh(void)
{
    char ip[16], ssid[33];
    int rssi;
    wifi_mgr_info(ip, sizeof(ip), &rssi, ssid, sizeof(ssid));
    switch (wifi_mgr_state()) {
    case WIFI_STATE_CONNECTED:
        lv_label_set_text_fmt(s_wifi_status, "#22C55E Connected# to %s   #5B6878 |#   %s   #5B6878 |#   %d dBm", ssid, ip, rssi);
        break;
    case WIFI_STATE_CONNECTING:
        lv_label_set_text(s_wifi_status, "#F59E0B Connecting...#");
        break;
    case WIFI_STATE_FAILED:
        lv_label_set_text(s_wifi_status, "#EF4444 Connection failed# - check SSID / password");
        break;
    default:
        lv_label_set_text(s_wifi_status, "#EF4444 Not configured# - scan or type your network");
        break;
    }
}

static void ap_click_cb(lv_event_t *e)
{
    int i = (int)(intptr_t)lv_event_get_user_data(e);
    lv_textarea_set_text(s_ssid, s_aps[i].ssid);
    lv_obj_set_hidden(s_scan_list, true);
    if (s_aps[i].secure) {
        lv_textarea_set_text(s_pass, "");
        lv_obj_send_event(s_pass, LV_EVENT_FOCUSED, NULL);
        lv_obj_add_state(s_pass, LV_STATE_FOCUSED);
    }
}

static void scan_results(void)
{
    int n = wifi_mgr_scan_results(s_aps, WIFI_SCAN_MAX, &s_scan_ver);
    lv_obj_clean(s_scan_list);
    if (n == 0) {
        list_add_text(s_scan_list, "No networks found");
    }
    for (int i = 0; i < n; i++) {
        char t[96];
        snprintf(t, sizeof(t), "%s  (%d dBm)%s", s_aps[i].ssid, s_aps[i].rssi, s_aps[i].secure ? "" : "  open");
        lv_obj_t *b = list_add_button(s_scan_list, LV_SYMBOL_WIFI, t);
        lv_obj_add_event_cb(b, ap_click_cb, LV_EVENT_CLICKED, (void *)(intptr_t)i);
    }
    lv_obj_set_hidden(s_scan_list, false);
    lv_label_set_text(s_scan_btn_lbl, LV_SYMBOL_REFRESH " Scan");
}

static void scan_cb(lv_event_t *e)
{
    if (wifi_mgr_scan_start()) {
        s_scan_wait = true;
        lv_label_set_text(s_scan_btn_lbl, "Scanning...");
    } else {
        ui_toast("Scan failed, try again");
    }
}

static void eye_cb(lv_event_t *e)
{
    lv_textarea_set_password_mode(s_pass, !lv_textarea_get_password_mode(s_pass));
}

static void connect_cb(lv_event_t *e)
{
    const char *ssid = lv_textarea_get_text(s_ssid);
    const char *pass = lv_textarea_get_text(s_pass);
    if (!ssid[0]) {
        ui_toast("Enter a network name");
        return;
    }
    settings_t c;
    settings_get(&c);
    strlcpy(c.ssid, ssid, sizeof(c.ssid));
    strlcpy(c.pass, pass, sizeof(c.pass));
    settings_set(&c);
    ui_keyboard_hide();
    wifi_mgr_connect(c.ssid, c.pass);
    ui_toast("Connecting...");
}

/* ------------------------------------------------------------------ location */

static void loc_label_refresh(void)
{
    settings_t c;
    settings_get(&c);
    lv_label_set_text_fmt(s_loc_lbl, "%s%s#8B9BAC %.4f, %.4f#", c.loc_name, c.loc_name[0] ? "   " : "", c.lat, c.lon);
}

static void set_location(double lat, double lon, const char *name)
{
    settings_t c;
    settings_get(&c);
    c.lat = lat;
    c.lon = lon;
    strlcpy(c.loc_name, name ? name : "", sizeof(c.loc_name));
    settings_set(&c);
    char b[24];
    snprintf(b, sizeof(b), "%.5f", lat);
    lv_textarea_set_text(s_lat, b);
    snprintf(b, sizeof(b), "%.5f", lon);
    lv_textarea_set_text(s_lon, b);
    loc_label_refresh();
}

static void geo_click_cb(lv_event_t *e)
{
    int i = (int)(intptr_t)lv_event_get_user_data(e);
    set_location(s_geo[i].lat, s_geo[i].lon, s_geo[i].name);
    lv_obj_set_hidden(s_geo_list, true);
    char t[80];
    snprintf(t, sizeof(t), "Home set to %s", s_geo[i].name);
    ui_toast(t);
}

static void geo_results(void)
{
    char status[64];
    int n = services_geocode_get(s_geo, GEO_MAX, status, sizeof(status));
    lv_obj_clean(s_geo_list);
    if (n <= 0) list_add_text(s_geo_list, status);
    for (int i = 0; i < n; i++) {
        char t[120];
        snprintf(t, sizeof(t), "%s\n%s", s_geo[i].name, s_geo[i].detail);
        lv_obj_t *b = list_add_button(s_geo_list, LV_SYMBOL_GPS, t);
        lv_obj_add_event_cb(b, geo_click_cb, LV_EVENT_CLICKED, (void *)(intptr_t)i);
    }
    lv_obj_set_hidden(s_geo_list, false);
}

static void search_cb(lv_event_t *e)
{
    const char *q = lv_textarea_get_text(s_search);
    if (strlen(q) < 2) {
        ui_toast("Type a place name first");
        return;
    }
    if (!wifi_mgr_connected()) {
        ui_toast("Wi-Fi not connected");
        return;
    }
    ui_keyboard_hide();
    s_geo_wait = true;
    s_geo_ver = services_geocode_version();
    services_geocode_request(q);
    lv_obj_clean(s_geo_list);
    list_add_text(s_geo_list, "Searching...");
    lv_obj_set_hidden(s_geo_list, false);
}

static void search_ready_cb(lv_event_t *e)
{
    if (lv_event_get_code(e) == LV_EVENT_READY) search_cb(e);
}

static void map_center_cb(lv_event_t *e)
{
    double lat, lon;
    ui_radar_get_center(&lat, &lon);
    char b[24];
    snprintf(b, sizeof(b), "%.5f", lat);
    lv_textarea_set_text(s_lat, b);
    snprintf(b, sizeof(b), "%.5f", lon);
    lv_textarea_set_text(s_lon, b);
    ui_toast("Press Save to use the map center as home");
}

static void save_loc_cb(lv_event_t *e)
{
    char *end1, *end2;
    double lat = strtod(lv_textarea_get_text(s_lat), &end1);
    double lon = strtod(lv_textarea_get_text(s_lon), &end2);
    if (end1 == lv_textarea_get_text(s_lat) || end2 == lv_textarea_get_text(s_lon) ||
        lat < -85 || lat > 85 || lon < -180 || lon > 180) {
        ui_toast("Invalid coordinates (lat -85..85, lon -180..180)");
        return;
    }
    ui_keyboard_hide();
    set_location(lat, lon, "");
    ui_toast("Home location saved");
}

/* ------------------------------------------------------------------ radar / display */

static void radius_label(int nm)
{
    settings_t c;
    settings_get(&c);
    char d[24];
    fmt_distance(d, sizeof(d), c.units, (float)nm);
    lv_label_set_text(s_radius_lbl, d);
}

/* the radius slider counts in 5 nm steps: slider value 1..50 = 5..250 nm */
#define RADIUS_STEP 5

static void set_radius(settings_t *c, intptr_t v) { c->radius_nm = (uint16_t)v; }
static void radius_cb(lv_event_t *e)
{
    int v = lv_slider_get_value(lv_event_get_target_obj(e)) * RADIUS_STEP;
    radius_label(v);
    if (lv_event_get_code(e) == LV_EVENT_RELEASED) cfg_edit(set_radius, v);
}

static void set_zoom(settings_t *c, intptr_t v) { c->zoom = (uint8_t)v; }
static void zoom_cb(lv_event_t *e)
{
    int v = lv_slider_get_value(lv_event_get_target_obj(e));
    lv_label_set_text_fmt(s_zoom_lbl, "%d", v);
    if (lv_event_get_code(e) == LV_EVENT_RELEASED) cfg_edit(set_zoom, v);
}

static void set_refresh(settings_t *c, intptr_t v) { c->refresh_s = s_refresh_opts[v]; }
static void refresh_cb(lv_event_t *e)
{
    cfg_edit(set_refresh, lv_dropdown_get_selected(lv_event_get_target_obj(e)));
}

static void set_labels(settings_t *c, intptr_t v) { c->labels = v; }
static void labels_cb(lv_event_t *e)
{
    cfg_edit(set_labels, lv_obj_has_state(lv_event_get_target_obj(e), LV_STATE_CHECKED));
}

static void set_ground(settings_t *c, intptr_t v) { c->hide_ground = v; }
static void ground_cb(lv_event_t *e)
{
    cfg_edit(set_ground, lv_obj_has_state(lv_event_get_target_obj(e), LV_STATE_CHECKED));
}

static void set_units(settings_t *c, intptr_t v) { c->units = (uint8_t)v; }
static void units_cb(lv_event_t *e)
{
    cfg_edit(set_units, lv_dropdown_get_selected(lv_event_get_target_obj(e)));
    radius_label(lv_slider_get_value(s_radius) * RADIUS_STEP);
}

static void set_bright(settings_t *c, intptr_t v) { c->brightness = (uint8_t)v; }
static void bright_cb(lv_event_t *e)
{
    int v = lv_slider_get_value(lv_event_get_target_obj(e));
    lv_label_set_text_fmt(s_bright_lbl, "%d %%", v);
    display_set_brightness(v);
    if (lv_event_get_code(e) == LV_EVENT_RELEASED) cfg_edit(set_bright, v);
}

static void set_dim(settings_t *c, intptr_t v) { c->dim_s = s_dim_opts[v]; }
static void dim_cb(lv_event_t *e)
{
    int i = lv_dropdown_get_selected(lv_event_get_target_obj(e));
    cfg_edit(set_dim, i);
    display_set_dim_timeout(s_dim_opts[i]);
}

static void set_flip(settings_t *c, intptr_t v) { c->flip = v; }
static void flip_cb(lv_event_t *e)
{
    bool on = lv_obj_has_state(lv_event_get_target_obj(e), LV_STATE_CHECKED);
    cfg_edit(set_flip, on);
    display_set_flip(on);
}

/* ------------------------------------------------------------------ system */

static void restart_cb(lv_event_t *e)
{
    esp_restart();
}

static void reset_confirm_cb(lv_event_t *e)
{
    settings_factory_reset();
    esp_restart();
}

static void reset_cb(lv_event_t *e)
{
    lv_obj_t *mb = lv_msgbox_create(NULL);
    lv_msgbox_add_title(mb, "Factory reset");
    lv_msgbox_add_text(mb, "Erase Wi-Fi credentials and all settings, then restart?");
    lv_msgbox_add_close_button(mb);
    lv_obj_t *b = lv_msgbox_add_footer_button(mb, "Erase & restart");
    ui_btn_danger(b);
    lv_obj_add_event_cb(b, reset_confirm_cb, LV_EVENT_CLICKED, NULL);
}

static void sys_refresh(void)
{
    const esp_app_desc_t *app = esp_app_get_description();
    char ip[16];
    wifi_mgr_info(ip, sizeof(ip), NULL, NULL, 0);
    uint32_t up = (uint32_t)(esp_timer_get_time() / 1000000);
    lv_label_set_text_fmt(s_sys_info,
                          "SkyTrace %s  (%s, IDF %s)\n"
                          "IP: %s\n"
                          "Free RAM: %u KB internal, %u KB PSRAM\n"
                          "Uptime: %lu h %02lu m\n"
                          "Data: adsb.fi, open-meteo.com, adsbdb.com\n"
                          "Map: OpenStreetMap contributors",
                          app->version, esp_ota_get_running_partition()->label, app->idf_ver, ip[0] ? ip : "-",
                          (unsigned)(heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024),
                          (unsigned)(heap_caps_get_free_size(MALLOC_CAP_SPIRAM) / 1024),
                          (unsigned long)(up / 3600), (unsigned long)((up / 60) % 60));
}

/* ------------------------------------------------------------------ firmware update */

static void ota_refresh(void)
{
    ota_status_t st;
    ota_get_status(&st);
    bool on = st.state != OTA_OFF;
    lv_label_set_text(s_ota_btn_lbl, on ? LV_SYMBOL_STOP "  Stop" : LV_SYMBOL_UPLOAD "  Enable");
    lv_obj_set_hidden(s_ota_info, !on);
    if (!on) return;
    char ip[16];
    wifi_mgr_info(ip, sizeof(ip), NULL, NULL, 0);
    lv_label_set_text_fmt(s_ota_info,
                          "On a device on the same Wi-Fi, open\n"
                          "#38BDF8 http://%s#\n"
                          "upload build/SkyTrace.bin and enter the code\n"
                          "#FBBF24 %.3s %.3s#\n"
                          "Update mode closes in %d:%02d.",
                          ip[0] ? ip : "(not connected)", st.code, st.code + 3,
                          st.secs_left / 60, st.secs_left % 60);
}

static void gh_refresh(void)
{
    if (!s_gh_info) return;
    ota_status_t st;
    ota_get_status(&st);
    const char *cur = esp_app_get_description()->version;
    bool busy = st.state == OTA_RECEIVING || st.state == OTA_DONE;
    switch (st.gh_state) {
    case OTA_GH_DISABLED:
        lv_label_set_text(s_gh_info, "Off: set the repository in menuconfig (SkyTrace).");
        break;
    case OTA_GH_IDLE:
        lv_label_set_text_fmt(s_gh_info, "%s, version %s", ota_github_repo(), cur);
        break;
    case OTA_GH_CHECKING:
        lv_label_set_text(s_gh_info, "Checking GitHub...");
        break;
    case OTA_GH_UP_TO_DATE:
        lv_label_set_text_fmt(s_gh_info, "#22C55E " LV_SYMBOL_OK "# Up to date (%s; latest release %s)", cur, st.gh_version);
        break;
    case OTA_GH_AVAILABLE:
        lv_label_set_text_fmt(s_gh_info, "#FBBF24 Version %s is available# (you have %s)", st.gh_version, cur);
        break;
    case OTA_GH_ERROR:
        lv_label_set_text_fmt(s_gh_info, "#EF4444 %s#", st.gh_msg);
        break;
    }
    bool avail = st.gh_state == OTA_GH_AVAILABLE;
    if (avail) lv_label_set_text_fmt(s_gh_btn_lbl, LV_SYMBOL_DOWNLOAD "  Install %s", st.gh_version);
    else lv_label_set_text(s_gh_btn_lbl, LV_SYMBOL_REFRESH "  Check");
    lv_obj_set_style_bg_color(s_gh_btn, HEX(avail ? C_ACCENT_D : C_RAISED), 0);
    lv_obj_set_state(s_gh_btn, LV_STATE_DISABLED,
                     st.gh_state == OTA_GH_DISABLED || st.gh_state == OTA_GH_CHECKING || busy);
}

static void gh_cb(lv_event_t *e)
{
    if (!wifi_mgr_connected()) {
        ui_toast("Connect to Wi-Fi first");
        return;
    }
    ota_status_t st;
    ota_get_status(&st);
    ota_github_check(st.gh_state == OTA_GH_AVAILABLE);   /* install re-checks first */
    gh_refresh();
}

static void ota_cb(lv_event_t *e)
{
    ota_status_t st;
    ota_get_status(&st);
    if (st.state == OTA_OFF) {
        if (!wifi_mgr_connected()) {
            ui_toast("Connect to Wi-Fi first");
            return;
        }
        if (!ota_start()) ui_toast("Could not start the update server");
    } else {
        ota_stop();
    }
    ota_refresh();
}

/* ------------------------------------------------------------------ timers */

static void timer_cb(lv_timer_t *t)
{
    static uint32_t tick;
    if (s_scan_wait && !wifi_mgr_scanning()) {
        s_scan_wait = false;
        scan_results();
    }
    if (s_geo_wait && services_geocode_version() != s_geo_ver) {
        s_geo_wait = false;
        geo_results();
    }
    if (++tick % 4 == 0 && lv_obj_is_visible(s_page)) {
        wifi_status_refresh();
        sys_refresh();
        ota_refresh();
        gh_refresh();
    }
}

/* ------------------------------------------------------------------ build */

void ui_settings_create(lv_obj_t *page)
{
    s_page = page;
    settings_t c;
    settings_get(&c);

    lv_obj_set_flex_flow(page, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_all(page, 10, 0);
    lv_obj_set_style_pad_row(page, 10, 0);
    lv_obj_set_style_bg_color(page, HEX(C_BG), 0);
    lv_obj_set_style_bg_opa(page, LV_OPA_COVER, 0);
    lv_obj_set_scroll_dir(page, LV_DIR_VER);

    /* Wi-Fi */
    lv_obj_t *sec = section("Wi-Fi", LV_SYMBOL_WIFI);
    s_wifi_status = lv_label_create(sec);
    lv_label_set_recolor(s_wifi_status, true);
    lv_obj_set_style_text_color(s_wifi_status, HEX(C_MUTED), 0);
    lv_obj_set_width(s_wifi_status, lv_pct(100));
    lv_label_set_long_mode(s_wifi_status, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_t *r = row(sec);
    s_ssid = textarea(r, "Network name (SSID)", LV_KEYBOARD_MODE_TEXT_LOWER, 32);
    lv_textarea_set_text(s_ssid, c.ssid);
    lv_obj_t *sb = button(r, "", scan_cb, NULL);
    s_scan_btn_lbl = lv_obj_get_child(sb, 0);
    lv_label_set_text(s_scan_btn_lbl, LV_SYMBOL_REFRESH " Scan");
    s_scan_list = list_create(sec, 150);
    lv_obj_set_hidden(s_scan_list, true);
    r = row(sec);
    s_pass = textarea(r, "Password", LV_KEYBOARD_MODE_TEXT_LOWER, 64);
    lv_textarea_set_password_mode(s_pass, true);
    lv_textarea_set_text(s_pass, c.pass);
    button(r, LV_SYMBOL_EYE_OPEN, eye_cb, NULL);
    lv_obj_t *cb = button(sec, LV_SYMBOL_OK "  Connect & save", connect_cb, NULL);
    lv_obj_set_width(cb, lv_pct(100));
    ui_btn_primary(cb);
    wifi_status_refresh();

    /* Location */
    sec = section("Home location", LV_SYMBOL_HOME);
    s_loc_lbl = lv_label_create(sec);
    lv_obj_set_style_text_color(s_loc_lbl, HEX(C_TEXT), 0);
    lv_label_set_recolor(s_loc_lbl, true);
    loc_label_refresh();
    r = row(sec);
    s_search = textarea(r, "Search city / airport", LV_KEYBOARD_MODE_TEXT_LOWER, 60);
    lv_obj_add_event_cb(s_search, search_ready_cb, LV_EVENT_READY, NULL);
    ui_btn_primary(button(r, LV_SYMBOL_GPS "  Find", search_cb, NULL));
    s_geo_list = list_create(sec, 160);
    lv_obj_set_hidden(s_geo_list, true);
    r = row(sec);
    lv_obj_t *l = lv_label_create(r);
    lv_obj_set_style_text_color(l, HEX(C_MUTED), 0);
    lv_label_set_text(l, "Lat");
    s_lat = textarea(r, "48.1486", LV_KEYBOARD_MODE_NUMBER, 12);
    lv_textarea_set_accepted_chars(s_lat, "0123456789.-");
    l = lv_label_create(r);
    lv_obj_set_style_text_color(l, HEX(C_MUTED), 0);
    lv_label_set_text(l, "Lon");
    s_lon = textarea(r, "17.1077", LV_KEYBOARD_MODE_NUMBER, 12);
    lv_textarea_set_accepted_chars(s_lon, "0123456789.-");
    char b[24];
    snprintf(b, sizeof(b), "%.5f", c.lat);
    lv_textarea_set_text(s_lat, b);
    snprintf(b, sizeof(b), "%.5f", c.lon);
    lv_textarea_set_text(s_lon, b);
    r = row(sec);
    lv_obj_set_flex_grow(button(r, LV_SYMBOL_GPS " Use map center", map_center_cb, NULL), 1);
    lv_obj_t *sv = button(r, LV_SYMBOL_SAVE "  Save", save_loc_cb, NULL);
    lv_obj_set_flex_grow(sv, 1);
    ui_btn_primary(sv);

    /* Radar */
    sec = section("Radar", LV_SYMBOL_EYE_OPEN);
    s_radius_lbl = value_row(sec, "Search radius");
    int rs = (c.radius_nm + RADIUS_STEP / 2) / RADIUS_STEP;   /* nearest step for older saved values */
    s_radius = slider(sec, 5 / RADIUS_STEP, 250 / RADIUS_STEP, rs, radius_cb);
    radius_label(rs * RADIUS_STEP);
    s_zoom_lbl = value_row(sec, "Default map zoom");
    lv_label_set_text_fmt(s_zoom_lbl, "%d", c.zoom);
    slider(sec, 3, 14, c.zoom, zoom_cb);
    int ri = 1;
    for (int i = 0; i < 5; i++) if (s_refresh_opts[i] == c.refresh_s) ri = i;
    dropdown(kv_row(sec, "Update every", NULL), "5 seconds\n10 seconds\n15 seconds\n30 seconds\n60 seconds", ri, refresh_cb);
    toggle(kv_row(sec, "Show callsign labels", NULL), c.labels, labels_cb);
    toggle(kv_row(sec, "Hide aircraft on ground", NULL), c.hide_ground, ground_cb);

    /* Display */
    sec = section("Display & units", LV_SYMBOL_IMAGE);
    s_bright_lbl = value_row(sec, "Brightness");
    lv_label_set_text_fmt(s_bright_lbl, "%d %%", c.brightness);
    slider(sec, 5, 100, c.brightness, bright_cb);
    dropdown(kv_row(sec, "Units", NULL), "Metric (m, km/h)\nImperial (ft, mph)\nAviation (ft, kt)", c.units, units_cb);
    int di = 0;
    for (int i = 0; i < 5; i++) if (s_dim_opts[i] == c.dim_s) di = i;
    dropdown(kv_row(sec, "Dim when idle", NULL), "Never\nAfter 1 min\nAfter 5 min\nAfter 15 min\nAfter 30 min", di, dim_cb);
    toggle(kv_row(sec, "Rotate screen 180" "\xC2\xB0", NULL), c.flip, flip_cb);

    /* System */
    sec = section("System", LV_SYMBOL_SETTINGS);
    s_sys_info = lv_label_create(sec);
    lv_obj_set_style_text_font(s_sys_info, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_color(s_sys_info, HEX(C_MUTED), 0);
    lv_obj_set_style_text_line_space(s_sys_info, 3, 0);
    sys_refresh();
    r = kv_row(sec, "Updates from GitHub", NULL);
    s_gh_btn = button(r, "", gh_cb, NULL);
    s_gh_btn_lbl = lv_obj_get_child(s_gh_btn, 0);
    s_gh_info = lv_label_create(sec);
    lv_label_set_recolor(s_gh_info, true);
    lv_obj_set_width(s_gh_info, lv_pct(100));
    lv_label_set_long_mode(s_gh_info, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_style_text_font(s_gh_info, &lv_font_montserrat_12, 0);
    lv_obj_set_style_text_color(s_gh_info, HEX(C_MUTED), 0);
    lv_obj_set_style_margin_top(s_gh_info, -4, 0);
    gh_refresh();
    r = kv_row(sec, "Upload from this network", NULL);
    lv_obj_t *ob = button(r, "", ota_cb, NULL);
    s_ota_btn_lbl = lv_obj_get_child(ob, 0);
    s_ota_info = lv_label_create(sec);
    lv_label_set_recolor(s_ota_info, true);
    lv_obj_set_width(s_ota_info, lv_pct(100));
    lv_label_set_long_mode(s_ota_info, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_style_text_color(s_ota_info, HEX(C_MUTED), 0);
    lv_obj_set_style_text_line_space(s_ota_info, 3, 0);
    lv_obj_set_style_bg_color(s_ota_info, HEX(C_INPUT), 0);
    lv_obj_set_style_bg_opa(s_ota_info, LV_OPA_COVER, 0);
    lv_obj_set_style_border_color(s_ota_info, HEX(C_ACCENT), 0);
    lv_obj_set_style_border_opa(s_ota_info, LV_OPA_40, 0);
    lv_obj_set_style_border_width(s_ota_info, 1, 0);
    lv_obj_set_style_radius(s_ota_info, 10, 0);
    lv_obj_set_style_pad_all(s_ota_info, 10, 0);
    ota_refresh();
    r = row(sec);
    lv_obj_set_flex_grow(button(r, LV_SYMBOL_REFRESH " Restart", restart_cb, NULL), 1);
    lv_obj_t *rb = button(r, LV_SYMBOL_TRASH " Factory reset", reset_cb, NULL);
    lv_obj_set_flex_grow(rb, 1);
    ui_btn_danger(rb);

    lv_timer_create(timer_cb, 250, NULL);
}

void ui_settings_debug_scroll(int dy)
{
    lv_obj_scroll_by_bounded(s_page, 0, -dy, LV_ANIM_OFF);
}
