/*
 * Display + touch + LVGL port for the Guition JC3248W535.
 *
 * The AXS15231B is driven over QSPI with a small dedicated driver that follows the protocol
 * known to work on this board (same as Arduino_GFX's JC3248W535 setup):
 *   - SPI mode 0, 32 MHz, chip select driven manually
 *   - register write: opcode 0x02, 24-bit address = cmd << 8, parameters on one line
 *   - pixels: CASET + RASET + RAMWR(0x2C) command, then with CS held low the first data
 *     transaction carries opcode 0x32 / address 0x003C00 and all following chunks are raw
 *     4-line data, so the whole frame is one continuous write.
 * LVGL renders in DIRECT mode into a full landscape frame buffer in PSRAM. On the last flush of
 * a refresh the frame is rotated to the panel's portrait orientation, byte-swapped to big-endian
 * RGB565 strip by strip into two internal DMA buffers (ping-pong) and streamed out.
 */
#include "display.h"
#include "board.h"

#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "esp_check.h"
#include "esp_timer.h"
#include "esp_heap_caps.h"
#include "driver/gpio.h"
#include "driver/spi_master.h"
#include "driver/i2c_master.h"
#include "driver/ledc.h"
#include "esp_lcd_panel_io.h"
#include "esp_lcd_axs15231b.h"
#include "esp_lcd_touch.h"
#include "lvgl.h"

static const char *TAG = "display";

#define LCD_SPI_HZ    (32 * 1000 * 1000)                    /* AXS15231B max per Arduino_GFX */
#define STRIP_LINES   32
#define STRIP_PIXELS  (LCD_NATIVE_W * STRIP_LINES)
#define STRIP_BYTES   (STRIP_PIXELS * 2)

typedef struct {
    uint8_t cmd;
    uint8_t len;
    uint16_t delay_ms;
    uint8_t data[32];
} lcd_init_cmd_t;

/* "320x480 type1" init sequence used by Arduino_GFX for the JC3248W535 */
static const lcd_init_cmd_t s_init_cmds[] = {
    {0xA0, 17, 0, {0xC0, 0x10, 0x00, 0x02, 0x00, 0x00, 0x04, 0x3F, 0x20, 0x05, 0x3F, 0x3F, 0x00, 0x00, 0x00, 0x00, 0x00}},
    {0xA2, 31, 0, {0x30, 0x3C, 0x24, 0x14, 0xD0, 0x20, 0xFF, 0xE0, 0x40, 0x19, 0x80, 0x80, 0x80, 0x20, 0xF9, 0x10, 0x02, 0xFF, 0xFF, 0xF0, 0x90, 0x01, 0x32, 0xA0, 0x91, 0xE0, 0x20, 0x7F, 0xFF, 0x00, 0x5A}},
    {0xD0, 30, 0, {0xE0, 0x40, 0x51, 0x24, 0x08, 0x05, 0x10, 0x01, 0x20, 0x15, 0xC2, 0x42, 0x22, 0x22, 0xAA, 0x03, 0x10, 0x12, 0x60, 0x14, 0x1E, 0x51, 0x15, 0x00, 0x8A, 0x20, 0x00, 0x03, 0x3A, 0x12}},
    {0xA3, 22, 0, {0xA0, 0x06, 0xAA, 0x00, 0x08, 0x02, 0x0A, 0x04, 0x04, 0x04, 0x04, 0x04, 0x04, 0x04, 0x04, 0x04, 0x04, 0x04, 0x04, 0x00, 0x55, 0x55}},
    {0xC1, 30, 0, {0x31, 0x04, 0x02, 0x02, 0x71, 0x05, 0x24, 0x55, 0x02, 0x00, 0x41, 0x00, 0x53, 0xFF, 0xFF, 0xFF, 0x4F, 0x52, 0x00, 0x4F, 0x52, 0x00, 0x45, 0x3B, 0x0B, 0x02, 0x0D, 0x00, 0xFF, 0x40}},
    {0xC3, 11, 0, {0x00, 0x00, 0x00, 0x50, 0x03, 0x00, 0x00, 0x00, 0x01, 0x80, 0x01}},
    {0xC4, 29, 0, {0x00, 0x24, 0x33, 0x80, 0x00, 0xEA, 0x64, 0x32, 0xC8, 0x64, 0xC8, 0x32, 0x90, 0x90, 0x11, 0x06, 0xDC, 0xFA, 0x00, 0x00, 0x80, 0xFE, 0x10, 0x10, 0x00, 0x0A, 0x0A, 0x44, 0x50}},
    {0xC5, 23, 0, {0x18, 0x00, 0x00, 0x03, 0xFE, 0x3A, 0x4A, 0x20, 0x30, 0x10, 0x88, 0xDE, 0x0D, 0x08, 0x0F, 0x0F, 0x01, 0x3A, 0x4A, 0x20, 0x10, 0x10, 0x00}},
    {0xC6, 20, 0, {0x05, 0x0A, 0x05, 0x0A, 0x00, 0xE0, 0x2E, 0x0B, 0x12, 0x22, 0x12, 0x22, 0x01, 0x03, 0x00, 0x3F, 0x6A, 0x18, 0xC8, 0x22}},
    {0xC7, 20, 0, {0x50, 0x32, 0x28, 0x00, 0xA2, 0x80, 0x8F, 0x00, 0x80, 0xFF, 0x07, 0x11, 0x9C, 0x67, 0xFF, 0x24, 0x0C, 0x0D, 0x0E, 0x0F}},
    {0xC9, 4, 0, {0x33, 0x44, 0x44, 0x01}},
    {0xCF, 27, 0, {0x2C, 0x1E, 0x88, 0x58, 0x13, 0x18, 0x56, 0x18, 0x1E, 0x68, 0x88, 0x00, 0x65, 0x09, 0x22, 0xC4, 0x0C, 0x77, 0x22, 0x44, 0xAA, 0x55, 0x08, 0x08, 0x12, 0xA0, 0x08}},
    {0xD5, 30, 0, {0x40, 0x8E, 0x8D, 0x01, 0x35, 0x04, 0x92, 0x74, 0x04, 0x92, 0x74, 0x04, 0x08, 0x6A, 0x04, 0x46, 0x03, 0x03, 0x03, 0x03, 0x82, 0x01, 0x03, 0x00, 0xE0, 0x51, 0xA1, 0x00, 0x00, 0x00}},
    {0xD6, 30, 0, {0x10, 0x32, 0x54, 0x76, 0x98, 0xBA, 0xDC, 0xFE, 0x93, 0x00, 0x01, 0x83, 0x07, 0x07, 0x00, 0x07, 0x07, 0x00, 0x03, 0x03, 0x03, 0x03, 0x03, 0x03, 0x00, 0x84, 0x00, 0x20, 0x01, 0x00}},
    {0xD7, 19, 0, {0x03, 0x01, 0x0B, 0x09, 0x0F, 0x0D, 0x1E, 0x1F, 0x18, 0x1D, 0x1F, 0x19, 0x40, 0x8E, 0x04, 0x00, 0x20, 0xA0, 0x1F}},
    {0xD8, 12, 0, {0x02, 0x00, 0x0A, 0x08, 0x0E, 0x0C, 0x1E, 0x1F, 0x18, 0x1D, 0x1F, 0x19}},
    {0xD9, 12, 0, {0x1F, 0x1F, 0x1F, 0x1F, 0x1F, 0x1F, 0x1F, 0x1F, 0x1F, 0x1F, 0x1F, 0x1F}},
    {0xDD, 12, 0, {0x1F, 0x1F, 0x1F, 0x1F, 0x1F, 0x1F, 0x1F, 0x1F, 0x1F, 0x1F, 0x1F, 0x1F}},
    {0xDF, 8, 0, {0x44, 0x73, 0x4B, 0x69, 0x00, 0x0A, 0x02, 0x90}},
    {0xE0, 17, 0, {0x3B, 0x28, 0x10, 0x16, 0x0C, 0x06, 0x11, 0x28, 0x5C, 0x21, 0x0D, 0x35, 0x13, 0x2C, 0x33, 0x28, 0x0D}},
    {0xE1, 17, 0, {0x37, 0x28, 0x10, 0x16, 0x0B, 0x06, 0x11, 0x28, 0x5C, 0x21, 0x0D, 0x35, 0x14, 0x2C, 0x33, 0x28, 0x0F}},
    {0xE2, 17, 0, {0x3B, 0x07, 0x12, 0x18, 0x0E, 0x0D, 0x17, 0x35, 0x44, 0x32, 0x0C, 0x14, 0x14, 0x36, 0x3A, 0x2F, 0x0D}},
    {0xE3, 17, 0, {0x37, 0x07, 0x12, 0x18, 0x0E, 0x0D, 0x17, 0x35, 0x44, 0x32, 0x0C, 0x14, 0x14, 0x36, 0x32, 0x2F, 0x0F}},
    {0xE4, 17, 0, {0x3B, 0x07, 0x12, 0x18, 0x0E, 0x0D, 0x17, 0x39, 0x44, 0x2E, 0x0C, 0x14, 0x14, 0x36, 0x3A, 0x2F, 0x0D}},
    {0xE5, 17, 0, {0x37, 0x07, 0x12, 0x18, 0x0E, 0x0D, 0x17, 0x39, 0x44, 0x2E, 0x0C, 0x14, 0x14, 0x36, 0x3A, 0x2F, 0x0F}},
    {0xA4, 16, 0, {0x85, 0x85, 0x95, 0x82, 0xAF, 0xAA, 0xAA, 0x80, 0x10, 0x30, 0x40, 0x40, 0x20, 0xFF, 0x60, 0x30}},
    {0xA4, 4, 0, {0x85, 0x85, 0x95, 0x85}},
    {0xBB, 8, 0, {0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00}},
    {0x11, 1, 200, {0x00}},
    {0x29, 1, 100, {0x00}},
    {0x2C, 4, 0, {0x00, 0x00, 0x00, 0x00}},
};

static spi_device_handle_t s_spi;
static esp_lcd_touch_handle_t s_touch;
static lv_display_t *s_disp;
static uint16_t *s_fb;                    /* LVGL landscape frame buffer (PSRAM) */
static uint16_t *s_tx;                    /* copy being sent to the panel, so LVGL can go on drawing */
static SemaphoreHandle_t s_tx_free;       /* given while no send is running */
static TaskHandle_t s_tx_task;
static bool s_tx_held;                    /* this frame's copy has started (s_tx_free taken) */
static uint16_t *s_strip[2];              /* DMA strip buffers (internal RAM) */
static spi_transaction_ext_t s_trans[2];
static SemaphoreHandle_t s_lvgl_mutex;
static volatile bool s_flip;
static volatile uint8_t s_brightness = 80;
static volatile uint32_t s_dim_timeout_s;
static bool s_dimmed;
static volatile bool s_bl_ready;          /* backlight stays off until the first frame is on the panel */

/* ------------------------------------------------------------------ backlight */

static void backlight_init(void)
{
    ledc_timer_config_t t = {
        .speed_mode = LEDC_LOW_SPEED_MODE,
        .duty_resolution = LEDC_TIMER_10_BIT,
        .timer_num = LEDC_TIMER_0,
        .freq_hz = 5000,
        .clk_cfg = LEDC_AUTO_CLK,
    };
    ESP_ERROR_CHECK(ledc_timer_config(&t));
    ledc_channel_config_t c = {
        .gpio_num = LCD_PIN_BL,
        .speed_mode = LEDC_LOW_SPEED_MODE,
        .channel = LEDC_CHANNEL_0,
        .timer_sel = LEDC_TIMER_0,
        .duty = 0,
    };
    ESP_ERROR_CHECK(ledc_channel_config(&c));
}

static void backlight_apply(uint8_t percent)
{
    if (percent > 100) percent = 100;
    uint32_t duty = (1023u * percent) / 100u;
    ledc_set_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0, duty);
    ledc_update_duty(LEDC_LOW_SPEED_MODE, LEDC_CHANNEL_0);
}

void display_set_brightness(uint8_t percent)
{
    if (percent < 5) percent = 5;
    s_brightness = percent;
    if (!s_dimmed && s_bl_ready) backlight_apply(percent);
}

void display_set_flip(bool flip)
{
    s_flip = flip;
    if (s_disp && lvgl_lock(1000)) {
        lv_obj_invalidate(lv_display_get_screen_active(s_disp));
        lvgl_unlock();
    }
}

void display_set_dim_timeout(uint32_t seconds)
{
    s_dim_timeout_s = seconds;
}

/* ------------------------------------------------------------------ LCD (QSPI) */

static inline void cs_low(void) { gpio_set_level(LCD_PIN_CS, 0); }
static inline void cs_high(void) { gpio_set_level(LCD_PIN_CS, 1); }

/* register write: opcode 0x02, cmd in address bits 15..8, parameters on a single line */
static void lcd_write_reg(uint8_t cmd, const uint8_t *data, size_t len)
{
    spi_transaction_t t = {
        .flags = SPI_TRANS_MULTILINE_CMD | SPI_TRANS_MULTILINE_ADDR,
        .cmd = 0x02,
        .addr = (uint32_t)cmd << 8,
        .length = len * 8,
    };
    if (len && len <= 4) {
        t.flags |= SPI_TRANS_USE_TXDATA;
        memcpy(t.tx_data, data, len);
    } else {
        t.tx_buffer = data;
    }
    cs_low();
    ESP_ERROR_CHECK(spi_device_polling_transmit(s_spi, &t));
    cs_high();
}

static void lcd_init(void)
{
    gpio_config_t io = { .pin_bit_mask = 1ULL << LCD_PIN_CS, .mode = GPIO_MODE_OUTPUT };
    ESP_ERROR_CHECK(gpio_config(&io));
    cs_high();

    spi_bus_config_t bus = {
        .data0_io_num = LCD_PIN_D0,
        .data1_io_num = LCD_PIN_D1,
        .sclk_io_num = LCD_PIN_SCK,
        .data2_io_num = LCD_PIN_D2,
        .data3_io_num = LCD_PIN_D3,
        .data4_io_num = -1, .data5_io_num = -1, .data6_io_num = -1, .data7_io_num = -1,
        .max_transfer_sz = STRIP_BYTES + 16,
        .flags = SPICOMMON_BUSFLAG_MASTER | SPICOMMON_BUSFLAG_QUAD,
    };
    ESP_ERROR_CHECK(spi_bus_initialize(LCD_HOST, &bus, SPI_DMA_CH_AUTO));

    spi_device_interface_config_t dev = {
        .command_bits = 8,
        .address_bits = 24,
        .mode = 0,
        .clock_speed_hz = LCD_SPI_HZ,
        .spics_io_num = -1,               /* CS is driven manually so it can span a whole frame */
        .flags = SPI_DEVICE_HALFDUPLEX,
        .queue_size = 2,
    };
    ESP_ERROR_CHECK(spi_bus_add_device(LCD_HOST, &dev, &s_spi));
    ESP_ERROR_CHECK(spi_device_acquire_bus(s_spi, portMAX_DELAY));

    lcd_write_reg(0x01, NULL, 0);         /* software reset */
    vTaskDelay(pdMS_TO_TICKS(200));
    for (size_t i = 0; i < sizeof(s_init_cmds) / sizeof(s_init_cmds[0]); i++) {
        lcd_write_reg(s_init_cmds[i].cmd, s_init_cmds[i].data, s_init_cmds[i].len);
        if (s_init_cmds[i].delay_ms) vTaskDelay(pdMS_TO_TICKS(s_init_cmds[i].delay_ms));
    }
    lcd_write_reg(0x20, NULL, 0);         /* INVOFF */
    lcd_write_reg(0x36, (const uint8_t[]){ 0x00 }, 1);   /* MADCTL: native portrait, RGB */
    ESP_LOGI(TAG, "AXS15231B initialised");
}

/* Rotate n physical rows starting at py0 from the landscape frame buffer, byte-swapped */
static void fill_strip(uint16_t *dst, int py0, int n)
{
    /* The frame buffer is read row by row (PSRAM is slow for strided reads); the scattered
     * writes go to the strip in internal RAM, which is cheap. */
    const uint16_t *fb = s_tx;
    if (!s_flip) {
        /* panel (px,py) <- ui (x = py, y = UI_H-1-px) */
        for (int y = 0; y < UI_H; y++) {
            const uint16_t *src = fb + y * UI_W + py0;
            uint16_t *d = dst + (UI_H - 1 - y);
            for (int j = 0; j < n; j++) {
                uint16_t c = src[j];
                d[j * LCD_NATIVE_W] = (uint16_t)((c >> 8) | (c << 8));
            }
        }
    } else {
        /* panel (px,py) <- ui (x = UI_W-1-py, y = px) */
        for (int y = 0; y < UI_H; y++) {
            const uint16_t *src = fb + y * UI_W + (UI_W - 1 - py0);
            uint16_t *d = dst + y;
            for (int j = 0; j < n; j++) {
                uint16_t c = src[-j];
                d[j * LCD_NATIVE_W] = (uint16_t)((c >> 8) | (c << 8));
            }
        }
    }
}

static void send_frame(void)
{
    const uint16_t xe = LCD_NATIVE_W - 1, ye = LCD_NATIVE_H - 1;
    lcd_write_reg(0x2A, (const uint8_t[]){ 0, 0, xe >> 8, xe & 0xFF }, 4);   /* CASET */
    lcd_write_reg(0x2B, (const uint8_t[]){ 0, 0, ye >> 8, ye & 0xFF }, 4);   /* RASET */
    lcd_write_reg(0x2C, NULL, 0);                                             /* RAMWR */

    cs_low();
    int inflight = 0;
    for (int y = 0, k = 0; y < LCD_NATIVE_H; y += STRIP_LINES, k++) {
        int idx = k & 1;
        if (inflight == 2) {                 /* wait for the transfer that used this buffer */
            spi_transaction_t *done;
            spi_device_get_trans_result(s_spi, &done, portMAX_DELAY);
            inflight--;
        }
        fill_strip(s_strip[idx], y, STRIP_LINES);
        spi_transaction_ext_t *t = &s_trans[idx];
        memset(t, 0, sizeof(*t));
        if (k == 0) {
            t->base.flags = SPI_TRANS_MODE_QIO;
            t->base.cmd = 0x32;
            t->base.addr = 0x003C00;
        } else {
            /* continuation: no command/address phase, CS still low */
            t->base.flags = SPI_TRANS_MODE_QIO | SPI_TRANS_VARIABLE_CMD | SPI_TRANS_VARIABLE_ADDR |
                            SPI_TRANS_VARIABLE_DUMMY;
            t->command_bits = 0;
            t->address_bits = 0;
            t->dummy_bits = 0;
        }
        t->base.tx_buffer = s_strip[idx];
        t->base.length = STRIP_BYTES * 8;
        ESP_ERROR_CHECK(spi_device_queue_trans(s_spi, &t->base, portMAX_DELAY));
        inflight++;
    }
    while (inflight--) {
        spi_transaction_t *done;
        spi_device_get_trans_result(s_spi, &done, portMAX_DELAY);
    }
    cs_high();
}

/* timing for the debug console (P) */
static struct {
    uint32_t frames, loops;
    int64_t send_us, send_max_us, loop_us, loop_max_us;
} s_perf;

void display_perf_report(void)
{
    if (!s_perf.frames) s_perf.frames = 1;
    if (!s_perf.loops) s_perf.loops = 1;
    ESP_LOGI(TAG, "perf: %lu frames, send avg %lld ms max %lld ms | lv_timer_handler avg %lld ms max %lld ms (%lu calls)",
             (unsigned long)s_perf.frames, s_perf.send_us / s_perf.frames / 1000, s_perf.send_max_us / 1000,
             s_perf.loop_us / s_perf.loops / 1000, s_perf.loop_max_us / 1000, (unsigned long)s_perf.loops);
    ESP_LOGI(TAG, "heap: internal free %u KB (lowest %u KB), largest block %u KB, PSRAM free %u KB",
             (unsigned)(heap_caps_get_free_size(MALLOC_CAP_INTERNAL) / 1024),
             (unsigned)(heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL) / 1024),
             (unsigned)(heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL) / 1024),
             (unsigned)(heap_caps_get_free_size(MALLOC_CAP_SPIRAM) / 1024));
    memset(&s_perf, 0, sizeof(s_perf));
}

/* Sending a frame takes about 24 ms (the QSPI link is the limit). Instead of making LVGL wait,
 * the changed areas are copied to s_tx and another task on the other core sends that. */
static void flush_cb(lv_display_t *disp, const lv_area_t *area, uint8_t *px_map)
{
    if (!s_tx_held) {
        xSemaphoreTake(s_tx_free, portMAX_DELAY);   /* the previous frame must be out first */
        s_tx_held = true;
    }
    int32_t x1 = LV_MAX(area->x1, 0), x2 = LV_MIN(area->x2, UI_W - 1);
    int32_t y1 = LV_MAX(area->y1, 0), y2 = LV_MIN(area->y2, UI_H - 1);
    if (x1 <= x2) {
        size_t bytes = (size_t)(x2 - x1 + 1) * sizeof(uint16_t);
        for (int32_t y = y1; y <= y2; y++) memcpy(&s_tx[y * UI_W + x1], &s_fb[y * UI_W + x1], bytes);
    }
    if (lv_display_flush_is_last(disp)) {
        s_tx_held = false;
        xTaskNotifyGive(s_tx_task);
    }
    lv_display_flush_ready(disp);
}

static void tx_task(void *arg)
{
    for (;;) {
        ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
        int64_t t0 = esp_timer_get_time();
        send_frame();
        int64_t dt = esp_timer_get_time() - t0;
        s_perf.frames++;
        s_perf.send_us += dt;
        if (dt > s_perf.send_max_us) s_perf.send_max_us = dt;
        if (!s_bl_ready) {
            s_bl_ready = true;
            backlight_apply(s_brightness);
        }
        xSemaphoreGive(s_tx_free);
    }
}

static void touch_init(void)
{
    i2c_master_bus_handle_t bus = NULL;
    const i2c_master_bus_config_t bus_cfg = {
        .i2c_port = TOUCH_I2C_PORT,
        .sda_io_num = TOUCH_PIN_SDA,
        .scl_io_num = TOUCH_PIN_SCL,
        .clk_source = I2C_CLK_SRC_DEFAULT,
        .glitch_ignore_cnt = 7,
        .flags.enable_internal_pullup = true,
    };
    ESP_ERROR_CHECK(i2c_new_master_bus(&bus_cfg, &bus));

    esp_lcd_panel_io_handle_t tio = NULL;
    esp_lcd_panel_io_i2c_config_t tio_cfg = ESP_LCD_TOUCH_IO_I2C_AXS15231B_CONFIG_EX(TOUCH_I2C_HZ);
    ESP_ERROR_CHECK(esp_lcd_new_panel_io_i2c(bus, &tio_cfg, &tio));

    esp_lcd_touch_config_t tcfg = {
        .x_max = LCD_NATIVE_W,
        .y_max = LCD_NATIVE_H,
        .rst_gpio_num = GPIO_NUM_NC,
        .int_gpio_num = GPIO_NUM_NC,
        .flags = { .swap_xy = 0, .mirror_x = TOUCH_MIRROR_X, .mirror_y = TOUCH_MIRROR_Y },
    };
    if (esp_lcd_touch_new_i2c_axs15231b(tio, &tcfg, &s_touch) != ESP_OK) {
        ESP_LOGE(TAG, "touch init failed");
        s_touch = NULL;
    }
}

static void touch_read_cb(lv_indev_t *indev, lv_indev_data_t *data)
{
    data->state = LV_INDEV_STATE_RELEASED;
    if (!s_touch) return;
    esp_lcd_touch_read_data(s_touch);
    esp_lcd_touch_point_data_t pt[1];
    uint8_t cnt = 0;
    if (esp_lcd_touch_get_data(s_touch, pt, &cnt, 1) != ESP_OK || cnt == 0) return;
    int tx = pt[0].x, ty = pt[0].y;
    if (tx >= LCD_NATIVE_W || ty >= LCD_NATIVE_H) return; /* ignore garbage frames */
    int x, y;
    if (!s_flip) {
        x = ty;
        y = UI_H - 1 - tx;
    } else {
        x = UI_W - 1 - ty;
        y = tx;
    }
    data->point.x = x;
    data->point.y = y;
    data->state = LV_INDEV_STATE_PRESSED;
}

static uint32_t tick_cb(void)
{
    return (uint32_t)(esp_timer_get_time() / 1000);
}

bool lvgl_lock(int timeout_ms)
{
    TickType_t t = timeout_ms < 0 ? portMAX_DELAY : pdMS_TO_TICKS(timeout_ms);
    return xSemaphoreTakeRecursive(s_lvgl_mutex, t) == pdTRUE;
}

void lvgl_unlock(void)
{
    xSemaphoreGiveRecursive(s_lvgl_mutex);
}

static void lvgl_task(void *arg)
{
    for (;;) {
        uint32_t wait = 5;
        if (lvgl_lock(-1)) {
            int64_t t0 = esp_timer_get_time();
            wait = lv_timer_handler();
            int64_t dt = esp_timer_get_time() - t0;
            s_perf.loops++;
            s_perf.loop_us += dt;
            if (dt > s_perf.loop_max_us) s_perf.loop_max_us = dt;
            /* auto-dim */
            uint32_t inactive = lv_display_get_inactive_time(s_disp);
            bool dim = s_dim_timeout_s && inactive > s_dim_timeout_s * 1000u;
            if (s_bl_ready && dim != s_dimmed) {
                s_dimmed = dim;
                backlight_apply(dim ? 3 : s_brightness);
            }
            lvgl_unlock();
        }
        if (wait < 5) wait = 5;
        if (wait > 30) wait = 30;
        vTaskDelay(pdMS_TO_TICKS(wait));
    }
}


void display_init(void)
{
    s_lvgl_mutex = xSemaphoreCreateRecursiveMutex();

    backlight_init();
    lcd_init();
    touch_init();

    for (int i = 0; i < 2; i++) {
        s_strip[i] = heap_caps_aligned_alloc(64, STRIP_BYTES, MALLOC_CAP_DMA | MALLOC_CAP_INTERNAL);
        assert(s_strip[i]);
    }
    size_t fb_size = UI_W * UI_H * sizeof(uint16_t);
    s_fb = heap_caps_aligned_alloc(64, fb_size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    assert(s_fb);
    memset(s_fb, 0, fb_size);
    s_tx = heap_caps_aligned_alloc(64, fb_size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    assert(s_tx);
    memset(s_tx, 0, fb_size);
    s_tx_free = xSemaphoreCreateBinary();
    xSemaphoreGive(s_tx_free);
    xTaskCreatePinnedToCore(tx_task, "lcd_tx", 4096, NULL, 5, &s_tx_task, 0);

    lv_init();
    lv_tick_set_cb(tick_cb);

    s_disp = lv_display_create(UI_W, UI_H);
    lv_display_set_color_format(s_disp, LV_COLOR_FORMAT_RGB565);
    lv_display_set_buffers(s_disp, s_fb, NULL, fb_size, LV_DISPLAY_RENDER_MODE_DIRECT);
    lv_display_set_flush_cb(s_disp, flush_cb);

    lv_indev_t *indev = lv_indev_create();
    lv_indev_set_type(indev, LV_INDEV_TYPE_POINTER);
    lv_indev_set_read_cb(indev, touch_read_cb);

    xTaskCreatePinnedToCore(lvgl_task, "lvgl", 12 * 1024, NULL, 4, NULL, 1);
    ESP_LOGI(TAG, "display ready (%dx%d landscape)", UI_W, UI_H);
}

void display_snapshot(uint16_t *dst)
{
    memcpy(dst, s_fb, UI_W * UI_H * sizeof(uint16_t));
}
