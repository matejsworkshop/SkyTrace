/*
 * Tiny serial debug console (development aid).
 *   T  - dump the first cached map tile (same format)
 *   S  - dump a screenshot (RLE + base64, lines prefixed "@S:"), decode with tools/screenshot.py
 *   1-5 - switch to Radar / Alerts / Weather / Stats / Settings
 *   N  - select the nearest aircraft on the radar
 *   K  - track the first aircraft on the Alerts page
 *   G  - check GitHub releases and install a newer one
 *   X  - close the aircraft panel
 *   M  - map drag benchmark (- / +: zoom out / in first), logs ms per frame
 *   P  - log drawing / display timing since the last P
 *   R  - show the update window with sample release notes
 *   C  - show the clock screen
 *   W  - put the nearest aircraft's type on the watchlist (test the pop-up); again to clear it
 *   F  - font test: show accented and Cyrillic text
 *   E  - demo: show military aircraft as fake emergencies on the Alerts page
 *   D/U - scroll the open page down / up
 */
#include "debug_console.h"
#include "display.h"
#include "board.h"
#include "ui.h"
#include "tiles.h"
#include "services.h"
#include "ota.h"
#include "settings.h"

#include <stdio.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "driver/usb_serial_jtag.h"
#include "esp_heap_caps.h"
#include "esp_log.h"


/* The board's USB-C port is the ESP32-S3's native USB Serial/JTAG (it also carries the log) */
static void usb_out(const char *s)
{
    size_t len = strlen(s), off = 0;
    while (off < len) {
        int w = usb_serial_jtag_write_bytes(s + off, len - off, pdMS_TO_TICKS(2000));
        if (w <= 0) break;
        off += w;
    }
}

static const char B64[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

static void b64_line(const uint8_t *in, size_t n, char *out)
{
    size_t o = 0;
    for (size_t i = 0; i < n; i += 3) {
        uint32_t v = in[i] << 16 | (i + 1 < n ? in[i + 1] << 8 : 0) | (i + 2 < n ? in[i + 2] : 0);
        out[o++] = B64[(v >> 18) & 63];
        out[o++] = B64[(v >> 12) & 63];
        out[o++] = i + 1 < n ? B64[(v >> 6) & 63] : '=';
        out[o++] = i + 2 < n ? B64[v & 63] : '=';
    }
    out[o] = 0;
}

/* send a w x h RGB565 buffer as RLE [run][lo][hi] + base64 lines */
static void send_image(const uint16_t *fb, int w, int h)
{
    size_t px = (size_t)w * h;
    uint8_t *rle = heap_caps_malloc(px * 3, MALLOC_CAP_SPIRAM);
    if (!rle) {
        usb_out("@SERR nomem\n");
        return;
    }
    size_t n = 0;
    for (size_t i = 0; i < px;) {
        uint16_t v = fb[i];
        size_t run = 1;
        while (i + run < px && run < 255 && fb[i + run] == v) run++;
        rle[n++] = (uint8_t)run;
        rle[n++] = v & 0xFF;
        rle[n++] = v >> 8;
        i += run;
    }
    esp_log_level_set("*", ESP_LOG_NONE);   /* keep log lines out of the image data */
    vTaskDelay(pdMS_TO_TICKS(50));
    char line[8 + 128];
    snprintf(line, sizeof(line), "\n@SBEGIN %d %d %u\n", w, h, (unsigned)n);
    usb_out(line);
    for (size_t i = 0; i < n; i += 90) {
        size_t k = n - i < 90 ? n - i : 90;
        memcpy(line, "@S:", 3);
        b64_line(rle + i, k, line + 3);
        strcat(line, "\n");
        usb_out(line);
    }
    usb_out("@SEND\n");
    vTaskDelay(pdMS_TO_TICKS(50));
    esp_log_level_set("*", ESP_LOG_INFO);
    heap_caps_free(rle);
}

static void screenshot(bool tile)
{
    uint16_t *fb = heap_caps_malloc(UI_W * UI_H * 2, MALLOC_CAP_SPIRAM);
    if (!fb) {
        usb_out("@SERR nomem\n");
        return;
    }
    if (tile) {
        if (tiles_debug_copy(fb)) send_image(fb, TILE_SIZE, TILE_SIZE);
        else usb_out("@SERR notile\n");
    } else if (lvgl_lock(2000)) {
        display_snapshot(fb);
        lvgl_unlock();
        send_image(fb, UI_W, UI_H);
    }
    heap_caps_free(fb);
}

static void console_task(void *arg)
{
    usb_serial_jtag_driver_config_t cfg = USB_SERIAL_JTAG_DRIVER_CONFIG_DEFAULT();
    cfg.tx_buffer_size = 8192;
    usb_serial_jtag_driver_install(&cfg);
    for (;;) {
        uint8_t c;
        if (usb_serial_jtag_read_bytes(&c, 1, portMAX_DELAY) != 1) continue;
        switch (c) {
        case 'S': screenshot(false); break;
        case 'T': screenshot(true); break;
        case '1': case '2': case '3': case '4': case '5':
            if (lvgl_lock(1000)) { ui_show_tab(c - '1'); lvgl_unlock(); }
            break;
        case 'N':
            if (lvgl_lock(1000)) { ui_radar_debug_select(true); lvgl_unlock(); }
            break;
        case 'D': case 'U':
            if (lvgl_lock(1000)) { ui_debug_scroll(c == 'D' ? 240 : -240); lvgl_unlock(); }
            break;
        case 'E':
            services_emerg_debug_demo();
            break;
        case 'K':
            if (lvgl_lock(1000)) { ui_emergency_debug_track_first(); lvgl_unlock(); }
            break;
        case 'G':
            ota_github_check(true);   /* check GitHub and install a newer release */
            break;
        case 'X':
            if (lvgl_lock(1000)) { ui_radar_debug_select(false); lvgl_unlock(); }
            break;
        case 'M': case '-': case '+':   /* map drag benchmark (- / + zoom first) */
            if (lvgl_lock(5000)) {
                int ms = ui_radar_debug_bench(c == '-' ? -1 : c == '+' ? 1 : 0);
                lvgl_unlock();
                ESP_LOGI("dbg", "map pan: %d ms per frame", ms);
            }
            break;
        case 'P':
            display_perf_report();
            break;
        case 'R':
            ota_debug_fake_release();
            break;
        case 'C':
            if (lvgl_lock(1000)) { ui_clock_debug_show(); lvgl_unlock(); }
            break;
        case 'W':   /* nearest aircraft's type on the watchlist, or clear it */
            if (lvgl_lock(1000)) {
                settings_t c;
                settings_get(&c);
                aircraft_t a;
                if (c.watch[0]) c.watch[0] = 0;   /* pressed again: clear it */
                else if (ui_radar_nearest(&a, NULL)) strlcpy(c.watch, a.type[0] ? a.type : a.hex, sizeof(c.watch));
                settings_set(&c);
                lvgl_unlock();
            }
            break;
        case 'F':   /* characters outside the built-in fonts */
            if (lvgl_lock(1000)) { ui_toast("Wrocław  Plzeň  Kraków  Ærø  Москва  " LV_SYMBOL_OK); lvgl_unlock(); }
            break;
        default: break;
        }
    }
}

void debug_console_start(void)
{
    xTaskCreatePinnedToCore(console_task, "dbgcon", 12 * 1024, NULL, 1, NULL, 0);   /* M redraws the screen here */
}
