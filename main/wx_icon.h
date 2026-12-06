#pragma once
#include <stdbool.h>
#include "lvgl.h"

/* Simple vector-ish weather icons built from LVGL primitives (no image assets needed) */
lv_obj_t *wx_icon_create(lv_obj_t *parent, int32_t size);
void wx_icon_set(lv_obj_t *icon, int wmo_code, bool is_day);
const char *wx_description(int wmo_code);
