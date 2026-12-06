# SkyTrace ✈️

**A live flight radar that sits on your desk.** SkyTrace turns a small, inexpensive touchscreen board into a radar showing the aircraft flying over you right now, with flight details, photos, routes, emergency alerts, daily statistics and the local weather.

It runs on the **Guition JC3248W535**, an ESP32-S3 board with a 3.5" touchscreen. It needs only Wi-Fi, with no accounts, subscriptions or API keys.

---

## What it can do

### 🛩️ Radar
- A live map of the aircraft around your home. Drag to move the map, use **+** / **−** to zoom, and **⌂** to jump back home.
- Planes are coloured by altitude: orange is low, magenta is high, and red means an emergency.
- **Tap a plane** to see a photo of that aircraft, its callsign, airline, aircraft type, registration, route (for example *VIE → LHR*), altitude, speed, heading and distance from you.
- The selected plane shows its **trail**: the path it has flown over the last 15 minutes or so.
- **Follow** keeps the map centred on the selected plane, even after it leaves your area.

### 👁️ Watchlist
- Tell SkyTrace what you'd like to see: aircraft types (*A388*, *B748*), airlines (*BAW*), a flight (*DLH4AB*), a registration (*OE-LAA*) or *MIL* for any military aircraft.
- When one comes into range, a pop-up tells you, and its label turns amber on the map. Tap the pop-up to follow it.

### ⚠️ Alerts
- Every aircraft in the world that is currently declaring an emergency: hijack (7500), general emergency (7700) and radio failure (7600). Planes near you that report low fuel or a medical emergency are listed too.
- A red counter on the tab and a pop-up tell you when a new emergency appears.
- Tap an alert to follow that plane on the radar, wherever it is.

### 🌤️ Weather
- Current conditions, the next 24 hours and a 6-day forecast for your location.

### 📊 Stats
- Today's numbers for your area: how many different aircraft, airlines and aircraft types flew by, how many were military, the highest, fastest and closest aircraft, the busiest hours and the most common airlines and types.
- Starts over at midnight and survives restarts.

### 🕒 Clock screen
- When nobody has touched the screen for a while (5 minutes by default), it shows a big clock with the date, the weather and the nearest aircraft. Tap anywhere to go back.

### ⚙️ Settings
- Wi-Fi, your home location (search for a place by name), how far to look for planes, the watchlist, map zoom, brightness, units (metric, imperial or aviation), screen dimming, the clock screen and screen rotation.
- Everything is saved automatically.

### 🔄 Automatic updates
- When you turn the device on, it checks for a newer version, shows what's new and asks whether you want to install it. It checks again once a day while it's running.

---

## Getting started

### 1. What you need
- A **Guition JC3248W535** board and a USB-C cable.
- A Windows, macOS or Linux computer (only for the first install).
- A 2.4 GHz Wi-Fi network. The ESP32 doesn't support 5 GHz.

### 2. Install the firmware (first time only)
1. Install **ESP-IDF v6.1**. The easiest way is the [ESP-IDF installer for Windows](https://dl.espressif.com/dl/esp-idf/) or the [VS Code ESP-IDF extension](https://marketplace.visualstudio.com/items?itemName=espressif.esp-idf-extension).
2. Download this project (the green **Code** button > **Download ZIP**, or `git clone`).
3. Connect the board, open the **ESP-IDF terminal** in the project folder and run:
   ```
   idf.py set-target esp32s3
   idf.py flash
   ```
   If several serial ports are available, add the port, for example `idf.py -p COM7 flash`.

The first build takes a few minutes because it downloads the libraries the project needs.

### 3. First start
1. The device opens **Settings**. Tap **Scan**, pick your Wi-Fi network, enter the password and tap **Connect & save**.
2. Under **Home location**, type your town or airport, tap **Find** and pick it from the list.
3. Go to **Radar**. Planes appear within a few seconds.

That's it. From now on you only need to plug it in.

---

## Updates

New versions are installed over Wi-Fi, so you don't need a computer.

- **At power-on**, the device checks for a newer version. If there is one, a window shows what's new and asks:
  - **Install** downloads the update, installs it and restarts, which takes about a minute. Don't unplug the device while the progress bar is shown.
  - **Later** closes the window. You can install the update any time from **Settings > System > Updates from GitHub**.
- **Check** in the same place checks right away.
- **If an update ever goes wrong** (for example, the power goes out or the new version doesn't start), the device automatically goes back to the version it had before.

---

## Troubleshooting

| Problem | What to do |
|---|---|
| The screen stays black | Unplug it and plug it back in. If it's still black, flash the firmware again (step 2). |
| Taps land in the wrong place | Your board revision may be mirrored. Change `TOUCH_MIRROR_X` or `TOUCH_MIRROR_Y` in `main/board.h`, then flash again. |
| The picture is upside down | **Settings > Display & units > Rotate screen 180°**. |
| No planes appear | Check the Wi-Fi icon in the bottom-left corner (green means connected). Make sure your home location is set and try a bigger **Search radius**. |
| A plane shows "Route unknown" | Routes come from a community database, and some flights aren't in it yet. |
| A plane has no photo | Photos come from a community database too. Rarer aircraft may not have one, and a few photos are in a format the device can't show. |
| The watchlist never pops up | Check the entries in **Settings > Watchlist**: types are ICAO codes such as *A388* (not "A380"), and airlines are the three letters at the start of the callsign (*BAW*, not "BA"). |
| The Stats page says it's waiting for the clock | Statistics start once the device knows the time, a few seconds after it connects to Wi-Fi. |
| The clock shows the wrong time | The time zone comes from the weather for your home location. Check the location, then tap the weather card on the **Weather** page to refresh. |
| Wrong Wi-Fi password, or you moved | **Settings > Wi-Fi**, or **Settings > System > Factory reset** to start over. |

---

## Where the data comes from

All of these services are free and need no account:

- **Aircraft:** [adsb.fi](https://adsb.fi), a community network of ADS-B receivers
- **Routes:** [adsbdb.com](https://www.adsbdb.com)
- **Aircraft photos:** [airport-data.com](https://www.airport-data.com); the photographer is credited under each photo
- **Weather and place search:** [Open-Meteo](https://open-meteo.com)
- **Map:** © [OpenStreetMap](https://www.openstreetmap.org/copyright) contributors

Please use them fairly. SkyTrace stays within their limits: one aircraft request per second, map tiles cached in memory, and the map attribution always on screen.

---

## For developers

### Building
```
. C:\Espressif\tools\Microsoft.v6.1.1.PowerShell_profile.ps1   # Windows: load ESP-IDF
idf.py build flash monitor
```
Dependencies (`lvgl/lvgl` 9.6, `espressif/esp_lcd_axs15231b`, `espressif/cjson`, `espressif/esp_jpeg`) are downloaded by the component manager.

### Publishing an update
Updates are GitHub releases of this repository. `CONFIG_SKYTRACE_GITHUB_REPO` in `sdkconfig.defaults` sets which repository devices check.

```
git add .
git commit -m "Describe the change"
git push
git tag v1.3.0
git push origin v1.3.0
```

When a tag is pushed, the [release workflow](.github/workflows/release.yml) builds the firmware, sets its version from the tag and publishes `SkyTrace.bin` as a release. The release notes are the commit messages since the previous tag (each subject, plus the `- ` lines of its message), and devices show them under **What's new**. Devices pick the release up the next time they start or within a day.

Things to know:
- The repository must be **public**, because devices download without logging in.
- Version numbers must go up. Devices never install an older version, so to undo a change, publish the old code under a new, higher version.
- Devices refuse firmware that isn't a SkyTrace build for this chip, verify the checksum, and roll back if the new version can't reach Wi-Fi.
- Changing `partitions.csv` or the bootloader settings needs a USB flash.

### Project layout
| File | Purpose |
|---|---|
| `main/board.h` | Pin map and touch orientation |
| `main/display.c` | AXS15231B QSPI display, touch, backlight, LVGL port |
| `main/wifi_mgr.c` | Wi-Fi connection, scanning and time sync |
| `main/services.c` | Background downloads: aircraft, emergencies, weather, routes, photos, place search |
| `main/daystats.c`, `main/airlines.c` | Daily statistics (saved to NVS) and names of common airlines |
| `main/watch.c` | Watchlist matching |
| `main/tiles.c` | Map tile download, PNG decoding and cache |
| `main/ui*.c`, `main/wx_icon.c` | The pages, the clock screen, the theme and the weather icons |
| `main/ui_fonts.c`, `main/fonts/` | Fonts: LVGL's Montserrat plus the full Montserrat TrueType font for accented and Cyrillic letters |
| `main/ota.c` | Updates from GitHub releases, rollback confirmation |
| `main/debug_console.c`, `tools/screenshot.py` | USB debug console for screenshots and remote control |
| `.github/workflows/release.yml` | Builds and publishes a release for each `v*` tag |

### Screenshots and remote control
With the board on USB and no serial monitor open, run:
```
python tools/screenshot.py COM7 shot.png 1N
```
This switches to the Radar page, selects and follows the nearest flying plane, and saves the screen. Use the Python from the ESP-IDF environment.

Keys:

| Key | Action |
|---|---|
| `1` to `5` | Radar, Alerts, Weather, Stats, Settings |
| `N` | Select and follow the nearest flying plane |
| `X` | Close the plane panel |
| `D` / `U` | Scroll the open page down / up |
| `E` | Fill Alerts with demo data |
| `K` | Track the first alert |
| `W` | Put the nearest plane's type on the watchlist; again to clear it |
| `C` | Show the clock screen |
| `R` | Show the update window with sample release notes |
| `F` | Show accented and Cyrillic test text |
| `G` | Check GitHub and install a newer release |

### Technical notes
- **Display.** The panel is driven by a small QSPI driver in `display.c` rather than Espressif's `esp_lcd_axs15231b`, which shows nothing on this board. The driver follows Arduino_GFX's JC3248W535 setup:
  - SPI mode 0 at 32 MHz.
  - Each frame goes out as one continuous transfer with chip-select held low.
  - LVGL renders into a 480×320 PSRAM frame buffer that is rotated into two DMA buffers.
  - The `esp_lcd_axs15231b` component is still used for touch.
- **LVGL's lodepng.** In LVGL 9, `lodepng_decode32()` returns an `lv_draw_buf_t *` rather than raw pixels. `tiles.c` reads the pixels from it and frees it with `lv_draw_buf_destroy()`.
- **Fonts.** LVGL's built-in Montserrat only has basic Latin letters. `ui_fonts.c` makes copies of the built-in fonts whose fallback is the full Montserrat TrueType font (rendered by LVGL's Tiny TTF), so names like *Wrocław* or *Москва* show correctly while normal text stays as fast as before. Use `&ui_font_NN`, not `&lv_font_montserrat_NN`. Montserrat is under the SIL Open Font License (`main/fonts/Montserrat-OFL.txt`).
- **Photos.** `airport-data.com` thumbnails are baseline JPEGs (about 150×100), decoded with `esp_jpeg` and scaled to the panel width. Progressive JPEGs aren't supported by the decoder and are skipped.
- **Statistics.** Each aircraft is counted once a day using a 2 KB Bloom filter, so after a few thousand aircraft a few percent may be missed. The day's numbers are saved every 15 minutes.
- **adsb.fi.** The radar uses the `v3/lat/…/lon/…/dist/…` endpoint. All requests share one queue that spaces them at least 1.1 s apart. The search radius is capped at 250 nm, and the 200 closest aircraft are shown.
