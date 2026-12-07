#pragma once
#include <stdbool.h>
#include <stdint.h>

/* Initialise LCD, touch, backlight and LVGL, then start the LVGL task. */
void display_init(void);

/* LVGL is not thread safe: wrap every LVGL call made outside the LVGL task. */
bool lvgl_lock(int timeout_ms);
void lvgl_unlock(void);

/* Copy the current landscape frame (UI_W x UI_H RGB565). Call with the LVGL lock held. */
void display_snapshot(uint16_t *dst);

/* 0..100 % */
void display_set_brightness(uint8_t percent);
/* Rotate the landscape UI by 180 degrees */
void display_set_flip(bool flip);
/* Dim the backlight after this many seconds without touch (0 = never) */
void display_set_dim_timeout(uint32_t seconds);

/* debug: log frame and LVGL timing since the last call */
void display_perf_report(void);
