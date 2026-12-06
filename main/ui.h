#pragma once
#include <stdbool.h>
#include "lvgl.h"
#include "services.h"

#define UI_TABBAR_W 64

enum { TAB_RADAR = 0, TAB_EMERG, TAB_WEATHER, TAB_SETTINGS, TAB_COUNT };

/* Build the whole UI. Call with the LVGL lock held. */
void ui_init(void);
void ui_show_tab(int idx);
/* Short message at the top of the screen */
void ui_toast(const char *msg);
/* Attach the shared on-screen keyboard to a text area.
 * scroller: the scrollable container to pad so the field stays visible above the keyboard */
void ui_keyboard_attach(lv_obj_t *ta, lv_keyboard_mode_t mode, lv_obj_t *scroller);
void ui_keyboard_hide(void);
/* Red counter on the Alerts tab (0 hides it) */
void ui_set_alert_badge(int n);

/* pages */
void ui_radar_create(lv_obj_t *parent);
void ui_emergency_create(lv_obj_t *parent);
void ui_weather_create(lv_obj_t *parent);
void ui_settings_create(lv_obj_t *parent);

/* map center (used by the settings page "Use map center") */
void ui_radar_get_center(double *lat, double *lon);
/* Open the radar centred on this aircraft, selected and followed (fetched_us: when its data was fetched) */
void ui_radar_track(const aircraft_t *a, int64_t fetched_us);
/* debug: select the nearest aircraft (true) or close the panel (false) */
void ui_radar_debug_select(bool nearest);
/* debug: scroll the settings page by dy pixels (positive = down) */
void ui_settings_debug_scroll(int dy);
/* debug: track the first aircraft on the Alerts page */
void ui_emergency_debug_track_first(void);
