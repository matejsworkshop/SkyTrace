# SkyTrace

A live flight radar for the **Guition JC3248W535** (ESP32-S3, 3.5" 480×320 capacitive touch), built with **ESP-IDF 6.1** and **LVGL 9.6**.

| Page | What it shows |
|---|---|
| **Radar** | OpenStreetMap tiles with live aircraft from the [adsb.fi](https://adsb.fi) open data API. Drag to pan, **+ / −** to zoom, **⌂** to recenter. Tap an aircraft for details: callsign, registration, type, operator, route, altitude, speed, track, vertical speed, squawk and distance. **Follow** keeps the map centred on it. Planes are coloured by altitude (orange is low, magenta is high, red is an emergency squawk). Range rings are drawn around your home location. Positions are extrapolated between API updates. The selected aircraft stays tracked even after it leaves the search radius. |
| **Alerts** | Every aircraft declaring an emergency, worldwide: squawk 7500 (unlawful interference), 7700 (general emergency) and 7600 (radio failure), checked every 30 s, plus aircraft near home that set the ADS-B emergency field (minimum fuel, lifeguard, ...). Each card shows the reason, callsign, registration, type, altitude, speed and distance from home. Tap a card to open it on the radar, centred and followed, wherever it is. The tab shows a red counter and a pop-up announces new emergencies (lifeguard flights are listed but not counted). |
| **Weather** | Current conditions, the next 24 h and a 6-day forecast from [Open-Meteo](https://open-meteo.com). Tap the current-conditions card to refresh. |
| **Settings** | Wi-Fi scan and connect, home location (search a place by name or type the lat/lon, or use the map centre), search radius, update interval, labels, hiding aircraft on the ground, default zoom, brightness, units (metric, imperial, aviation), dim when idle, rotate 180°, system info, restart and factory reset. |

Settings are saved to NVS as soon as you change them. On first boot the Settings page opens so you can set up Wi-Fi.

## Build and flash

You need ESP-IDF v6.1 (v5.4 or later should also work).

```powershell
. C:\Espressif\tools\Microsoft.v6.1.1.PowerShell_profile.ps1
idf.py set-target esp32s3      # only needed once
idf.py build flash monitor
```

The component manager downloads the dependencies (`lvgl/lvgl` 9.6, `espressif/esp_lcd_axs15231b`, `espressif/cjson`) on the first build.

### Updates from GitHub releases

The device can update itself from the latest release of a public GitHub repository.

One-time setup:
1. Put the project in a public GitHub repository. `sdkconfig` is in `.gitignore`, so builds use `sdkconfig.defaults`.
2. Set the repository in `sdkconfig.defaults` (and run `idf.py menuconfig` > SkyTrace, or edit `sdkconfig`, for your local builds):
   ```
   CONFIG_SKYTRACE_GITHUB_REPO="your-name/SkyTrace"
   ```
3. Flash that build once (over USB or Wi-Fi).

Releasing a version:
```
git tag v1.2.0
git push origin v1.2.0
```
`.github/workflows/release.yml` builds the firmware with ESP-IDF v6.1.1, sets the version from the tag and attaches `SkyTrace.bin` to a new release.

On the device:
- It checks for a newer release 20 seconds after connecting to Wi-Fi and then once a day. When it finds one, it shows a pop-up.
- **Settings > System > Updates from GitHub** shows the result. **Check** checks now, and **Install x.y.z** downloads and installs the newer version.
- Downloads use HTTPS with certificate verification. Before anything is installed, the device checks that the image is a SkyTrace build for this chip and verifies its checksum. Rollback protection works as described below.
- Versions are compared as numbers (`1.10.0` is newer than `1.9.0`). The device never installs an older version. To go back to an older version, publish it as a new, higher version.
- GitHub allows 60 API requests per hour per IP address without a login, which is far more than the device uses.

### Updating over Wi-Fi

Once the board has been flashed over USB with this partition layout, you can install later builds over Wi-Fi:

1. Build without flashing: `idf.py build`.
2. On the device, go to **Settings > System > Firmware update** and tap **Enable**. The screen shows the device address and a 6-digit code. Update mode closes after 10 minutes.
3. Open the address in a browser on the same network, choose `build/SkyTrace.bin`, enter the code and upload. Or from the command line:
   ```
   curl -H "X-OTA-Code: 123456" --data-binary @build/SkyTrace.bin http://192.168.1.191/update
   ```
4. The device shows the progress, checks the image and restarts into it.

How it works:
- The new firmware goes into the other app slot (`ota_0` / `ota_1`). The running slot is shown in Settings > System.
- The device rejects uploads without the right code, and update mode turns off after 5 wrong codes. It also rejects files that aren't a SkyTrace build for this chip, and images that fail the checksum.
- **Rollback:** a new firmware is confirmed only when it connects to Wi-Fi. If it crashes or restarts before that, the bootloader goes back to the previous version.
- Change `PROJECT_VER` in the top-level `CMakeLists.txt` when you release a version. It is shown in Settings and on the update page.
- Changing `partitions.csv` or the bootloader configuration needs a USB flash again.

## Project layout

| File | Purpose |
|---|---|
| `main/board.h` | Pin map and touch orientation switches |
| `main/display.c` | AXS15231B QSPI panel, touch, backlight and the LVGL port (software rotation and full-frame push) |
| `main/lv_mem_psram.c` | LVGL allocator that keeps all LVGL memory in PSRAM |
| `main/wifi_mgr.c` | Wi-Fi station, scan, reconnect and SNTP |
| `main/http_util.c` | HTTPS GET into PSRAM (certificate bundle verification, keep-alive) |
| `main/services.c` | Background task for adsb.fi, Open-Meteo, adsbdb route lookup and Open-Meteo geocoding |
| `main/tiles.c` | OSM tile downloader, PNG decoder (LVGL's lodepng) and LRU cache (30 tiles in PSRAM) |
| `main/ui*.c`, `main/wx_icon.c` | The four pages (`ui_emergency.c` is Alerts), the shared keyboard and status column, and the weather icons (drawn from LVGL primitives, no image assets) |
| `main/ui_theme.c` | Colour palette and the theme layered on LVGL's dark theme (buttons, inputs, sliders, switches, keyboard) |
| `main/ota.c` | Firmware updates: GitHub releases, upload page, image checks and rollback confirmation |
| `.github/workflows/release.yml` | Builds and publishes a release when a `v*` tag is pushed |
| `main/debug_console.c`, `tools/screenshot.py` | Serial debug console on the USB port, used for screenshots and remote navigation |

## Notes

- **Display driver.** The panel uses a small QSPI driver in `display.c`, not Espressif's `esp_lcd_axs15231b` panel driver, which shows nothing on this board. It follows the protocol of Arduino_GFX's JC3248W535 setup: the "type1" startup sequence, SPI mode 0 at 32 MHz, and each frame written as *one* continuous transfer with chip-select held low. That transfer sets the column and row window, sends RAMWR, then streams the pixels (opcode 0x32, address 0x3C00 on the first chunk, raw data after that). LVGL renders in DIRECT mode into a 480×320 PSRAM frame buffer, and each refresh is rotated and byte-swapped into two 32-line DMA buffers while the previous one is being sent. The `esp_lcd_axs15231b` component is still used for touch.
- **Touch mirrored?** Board revisions differ. If taps land in the wrong place, change `TOUCH_MIRROR_X` or `TOUCH_MIRROR_Y` in `main/board.h`. To turn the whole picture around, use *Rotate screen 180°* in Settings.
- **APIs.** None of them need an API key. adsb.fi allows 1 request per second. All adsb.fi requests (area, tracked aircraft and the three emergency squawk queries) go through one queue that keeps them at least 1.1 s apart. The radius is capped at 250 nm by the API, and the 200 closest aircraft are shown.
- **Map tiles.** Tiles come from `tile.openstreetmap.org`. The [OSM tile usage policy](https://operations.osmfoundation.org/policies/tiles/) allows light personal use like this, which is why tiles are cached in RAM and the attribution stays on screen. Don't change this to bulk-download tiles.
- **Routes.** Routes come from [adsbdb.com](https://www.adsbdb.com) and are community data, so some flights show "Route unknown".
- **Screenshots.** With the board on USB, `python tools/screenshot.py COM7 shot.png 1N` switches to the Radar page, selects the nearest aircraft and saves the screen as a PNG. Other console keys: `2`/`3`/`4` for Alerts/Weather/Settings, `X` to close the aircraft panel, `D`/`U` to scroll the settings page, `E` to fill the Alerts page with demo data (real military aircraft marked as emergencies until the next check), `K` to track the first aircraft on it, `O` to turn on firmware update mode and `G` to check GitHub releases and install a newer one. Use the Python from the ESP-IDF environment, which includes pyserial. Close any serial monitor first.
- **Map tiles and LVGL's lodepng.** LVGL 9 changed its bundled lodepng so that `lodepng_decode32()` returns an `lv_draw_buf_t *`, not a plain pixel array. `tiles.c` reads the pixels from it and frees it with `lv_draw_buf_destroy()`.
