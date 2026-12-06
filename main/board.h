#pragma once
/*
 * Guition JC3248W535 (ESP32-S3-WROOM-1 N16R8, 3.5" 320x480 IPS, AXS15231B QSPI + capacitive touch)
 */

/* LCD (QSPI) */
#define LCD_HOST          SPI2_HOST
#define LCD_PIN_CS        45
#define LCD_PIN_SCK       47
#define LCD_PIN_D0        21
#define LCD_PIN_D1        48
#define LCD_PIN_D2        40
#define LCD_PIN_D3        39
#define LCD_PIN_RST       (-1)
#define LCD_PIN_BL        1
#define LCD_PCLK_HZ       (40 * 1000 * 1000)

/* Native panel resolution (portrait) */
#define LCD_NATIVE_W      320
#define LCD_NATIVE_H      480

/* The UI runs in landscape; the frame is rotated in software before it is sent */
#define UI_W              480
#define UI_H              320

/* Touch (I2C, same AXS15231B chip) */
#define TOUCH_I2C_PORT    0
#define TOUCH_PIN_SDA     4
#define TOUCH_PIN_SCL     8
#define TOUCH_I2C_HZ      400000

/* If touches land mirrored on your unit, flip these (applied to raw portrait coordinates) */
#define TOUCH_MIRROR_X    0
#define TOUCH_MIRROR_Y    0
