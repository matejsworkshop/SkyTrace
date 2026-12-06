idf_component_register(
    SRCS
        "main.c"
        "lv_mem_psram.c"
        "display.c"
        "settings.c"
        "wifi_mgr.c"
        "http_util.c"
        "services.c"
        "tiles.c"
        "units.c"
        "ui.c"
        "ui_theme.c"
        "ui_radar.c"
        "ui_emergency.c"
        "ui_weather.c"
        "ui_settings.c"
        "wx_icon.c"
        "debug_console.c"
        "ota.c"
    INCLUDE_DIRS "."
    WHOLE_ARCHIVE
    REQUIRES
        esp_lcd esp_driver_i2c esp_driver_ledc esp_driver_spi esp_driver_gpio
        esp_wifi esp_netif esp_event nvs_flash esp_http_client esp-tls mbedtls
        esp_timer esp_psram esp_app_format esp_driver_usb_serial_jtag
        esp_http_server app_update esp_https_ota
)

# snprintf into fixed UI buffers truncates on purpose
target_compile_options(${COMPONENT_LIB} PRIVATE -Wno-format-truncation)
