#pragma once
/*
 * UI fonts: LVGL's built-in Montserrat (fast, includes the LV_SYMBOL_* icons) with the full
 * Montserrat TrueType font as fallback, so text like "Wrocław", "Plzeň" or "Москва" renders too.
 * Use &ui_font_NN wherever a font is needed (not &lv_font_montserrat_NN).
 */
#include "lvgl.h"

extern lv_font_t ui_font_12, ui_font_14, ui_font_16, ui_font_20, ui_font_28, ui_font_40;
/* big digits for the idle clock screen (TrueType only) */
extern const lv_font_t *ui_font_clock;

/* Call once before the UI is built (with the LVGL lock held) */
void ui_fonts_init(void);
