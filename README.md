# Smart Desk Clock (ESP32)

Firmware for a desk clock built on the **"ESP32 RJ9 Adapter"** board
(ESP32-WROOM-32 / D0WD-V3) with a 3.2" **ST7789 240×320 SPI** touch display
(run in **landscape**, 320×240) and an ATK-NEO-6M GPS. Goal: a desk clock that
keeps accurate time (GPS now, phone over BLE later) and shows Android phone
notifications.

The display is driven by **TFT_eSPI** with the ST7789 driver and BGR colour
order — config mirrors the `immich-esp-client` project for the same board
(see `platformio.ini` build flags and `applyPanel()` in `src/main.cpp`).

## Status — Phase 1 (done)

Standalone GPS clock. Reads NMEA from the NEO-6M, disciplines the ESP32
internal RTC, and shows time / date / weekday on the TFT. No phone needed.

- **Time sources:** GPS (NEO-6M, UTC) **and WiFi/NTP**, both → ESP32 internal
  RTC holdover. GPS is tried first (free, no radio); if no time within ~10 s it
  falls back to WiFi/NTP. **WiFi is used only to fetch the time, then the radio
  is turned off** (timezone is fetched automatically, no manual TZ needed).
- **WiFi setup:** when there's no time and no saved WiFi, the clock shows a
  **QR code** — scan it to join the clock's `DeskClock-XXXX` hotspot, then pick
  your home WiFi on the page that opens. Credentials + timezone are saved to
  flash. No battery-backed RTC, so after a power cut it re-syncs from GPS or
  WiFi in seconds.
- **Two clock faces:** full-screen **digital** and **analog** (hands rendered
  into an off-screen sprite, flicker-free). A small GPS signal-bar icon sits in
  the top-right corner (amber blink = searching, green bars + sat count = fix).
- **Buttons:**
  - **BTN1** short = switch face (digital ⇄ analog) · long-press = seconds
    on/off (digital) / second hand on/off (analog)
  - **BTN2** = toggle 12-hour (AM/PM) ⇄ 24-hour
- **LED (GPIO2):** slow blink while searching, short blink on each GPS sync.

Full plan and phased roadmap: [`docs/ROADMAP.md`](docs/ROADMAP.md).

## Roadmap

- **Phase 2:** BLE link to phone + Android companion app → notification mirror,
  time sync from phone.
- **Phase 3:** polish — touch UI (pins 13/14 ready), microSD (pin 33), optional
  Wi-Fi NTP/OTA.

## Hardware pin map

Transcribed from the project schematic — see [`src/pins.h`](src/pins.h).
GPS is **RX-only on GPIO32**; ST7789 TFT/touch/SD share VSPI (18/23/19).
TFT SPI pins + `TOUCH_CS` are set via TFT_eSPI build flags in `platformio.ini`.

## Flash from your browser (no toolchain)

Open **https://aviralverma-8877.github.io/esp32-clock/** in **Chrome or Edge**,
plug the board in over USB-C, and click **Connect → Install**. Rebuild the web
image with `pio run -e release` (outputs `docs/firmware/smart-desk-clock.bin`).

## Build & flash (PlatformIO)

```bash
pio run              # build
pio run -t upload    # flash over the on-board CH340G (USB-C)
pio device monitor   # serial @ 115200
```

Set your timezone in [`src/config.h`](src/config.h) (`TZ_POSIX`, default
`IST-5:30`). Upload/monitor port is pinned to `/dev/cu.usbserial-10` in
`platformio.ini` — change or comment out for auto-detect.
