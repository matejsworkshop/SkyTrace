#pragma once
/*
 * SkyTrace look: palette and shared styles.
 * ui_theme_init() installs a theme on top of LVGL's default dark theme that restyles
 * buttons, text fields, dropdowns, sliders, switches, message boxes and the keyboard.
 */
#include "lvgl.h"
#include "ui_fonts.h"

/* palette */
#define C_BG        0x0A0F15    /* screen */
#define C_SIDEBAR   0x0E141B    /* tab bar */
#define C_CARD      0x141C25    /* cards / sections */
#define C_RAISED    0x1C2631    /* secondary buttons, list items */
#define C_INPUT     0x0D1319    /* text fields */
#define C_BORDER    0x263240
#define C_TEXT      0xE6EDF3
#define C_MUTED     0x8B9BAC
#define C_DIM       0x5B6878
#define C_ACCENT    0x38BDF8    /* sky blue: highlights, icons */
#define C_ACCENT_D  0x0284C7    /* primary button fill */
#define C_AMBER     0xFBBF24
#define C_OK        0x22C55E
#define C_WARN      0xF59E0B
#define C_ERR       0xEF4444

#define HEX(c) lv_color_hex(c)

void ui_theme_init(void);

/* mark a button as the primary (filled accent) action */
void ui_btn_primary(lv_obj_t *btn);
/* mark a button as destructive (red) */
void ui_btn_danger(lv_obj_t *btn);
/* plain card container: rounded C_CARD with a hairline border, no scrolling, no padding */
lv_obj_t *ui_card(lv_obj_t *parent);
