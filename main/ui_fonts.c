#include "ui_fonts.h"

#include <stdio.h>

/* main/fonts/Montserrat-Medium.ttf, embedded by CMake (SIL Open Font License, see Montserrat-OFL.txt) */
extern const uint8_t ttf_start[] asm("_binary_Montserrat_Medium_ttf_start");
extern const uint8_t ttf_end[] asm("_binary_Montserrat_Medium_ttf_end");

#define CLOCK_PX 96

lv_font_t ui_font_12, ui_font_14, ui_font_16, ui_font_20, ui_font_28, ui_font_40;
const lv_font_t *ui_font_clock = &ui_font_40;

static lv_font_t *ttf(int px, int cache)
{
    lv_font_t *f = lv_tiny_ttf_create_data_ex(ttf_start, ttf_end - ttf_start, px, LV_FONT_KERNING_NORMAL, cache);
    if (!f) printf("ui_fonts: TrueType font %d px failed\n", px);
    return f;
}

/* a writable copy of the built-in font that falls back to the TrueType font of the same size */
static void make(lv_font_t *dst, const lv_font_t *builtin, int px)
{
    *dst = *builtin;
    dst->fallback = ttf(px, 64);
}

void ui_fonts_init(void)
{
    make(&ui_font_12, &lv_font_montserrat_12, 12);
    make(&ui_font_14, &lv_font_montserrat_14, 14);
    make(&ui_font_16, &lv_font_montserrat_16, 16);
    make(&ui_font_20, &lv_font_montserrat_20, 20);
    make(&ui_font_28, &lv_font_montserrat_28, 28);
    make(&ui_font_40, &lv_font_montserrat_40, 40);
    lv_font_t *clock = ttf(CLOCK_PX, 16);
    if (clock) ui_font_clock = clock;
}
