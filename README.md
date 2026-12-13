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
  RTC holdover. GPS is tried first (free, no radio); if no time within ~45 s it
  falls back to WiFi/NTP. **WiFi is used only to fetch the time, then the radio
  is turned off** (timezone is fetched automatically, no manual TZ needed).
- **WiFi setup:** when there's no time and no saved WiFi, the clock shows a
  **QR code** — scan it to join the clock's `DeskClock-XXXX` hotspot, then pick
  your home WiFi on the page that opens. Credentials + timezone are saved to
  flash. No battery-backed RTC, so after a power cut it re-syncs from GPS or
  WiFi in seconds. If GPS gets the time while the setup screen is showing, the
  clock closes it by itself; any button press also skips it.
- **12 clock faces**, all drawn off-screen first so nothing flickers:
  - *Digital:* Block · Seven segment (LED with faint unlit segments) · Flip
    (split-flap cards) · Nixie (glowing tubes) · Binary (BCD) · Words (letter
    grid word clock)
  - *Analog:* Classic (date window) · Roman · Numbers · Railway (white dial, red
    lollipop seconds) · Minimal · 24 hour (one turn a day, night/day band)

  The chosen face and options are saved to flash. A small GPS signal-bar icon
  sits in the top-right corner (amber blink = searching, green bars + sat count
  = fix).
- **Setup from the web page:** on the
  [installer page](https://aviralverma-8877.github.io/esp32-clock/), *Set up
  WiFi and Google Calendar* sends the WiFi details and calendar address to the
  clock over USB (Web Serial, Chrome/Edge). It also explains where to copy the
  calendar's secret address. The phone setup page (hold **BTN2**) still works.
- **Google Calendar (optional):** paste your calendar's *secret address in
  iCal format* into the web page above or the WiFi setup page. The faces keep
  showing only the clock; then:
  - the **BOOT** button switches to a **clock + calendar** screen (upcoming
    events with full titles, wrapped over up to 3 lines) and back,
  - a full-screen **reminder** appears 10 min before and at the start of each
    event, with a fast-blinking LED (any button dismisses it).

  WiFi comes on for a few seconds every 15 min to download the calendar, then
  turns off. The address is stored only on the clock, but anyone who has it can
  read your calendar. Recurring events, exceptions and time zones are handled
  on the clock (`src/ical.cpp`); RRULEs using BYSETPOS/BYHOUR etc. are skipped.
- **Buttons:**
  - **BTN1** short = next face style (its name shows briefly at the bottom) ·
    long-press = seconds on/off (digital) / second hand on/off (analog)
  - **BTN2** short = toggle 12-hour (AM/PM) ⇄ 24-hour · long-press = open WiFi
    / calendar setup
  - **BOOT** = clock face ⇄ clock + calendar screen
  - Over USB serial: `f` = next face, `s` = seconds toggle, `h` = 12/24h,
    `a` = calendar screen, `w` = WiFi setup, `r` = refresh calendar.
    Lines starting with `@` are setup commands used by the web page
    (`@info`, `@scan`, `@set ssid=..&pass=..&cal=..`, `@forget`; values
    %-encoded, replies start with `@`).
- **LED (GPIO2):** slow blink while searching, short blink on each GPS sync.

Full plan and phased roadmap: [`docs/ROADMAP.md`](docs/ROADMAP.md).

## Roadmap

- **Phase 2:** BLE link to phone + Android companion app → notification mirror,
  time sync from phone.
- **Phase 3:** polish — touch UI (pins 13/14 ready), microSD (pin 33), OTA.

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

Parser tests run on the PC (no board needed), e.g. with PlatformIO's MinGW:

```bash
G=~/.platformio/packages/toolchain-gccmingw32/bin/g++
$G -std=gnu++11 -Isrc test/ical_host_test.cpp src/ical.cpp -o ical_test && ./ical_test
$G -std=gnu++11 -Isrc test/ical_dump.cpp src/ical.cpp -o ical_dump && ./ical_dump my.ics 14
```

Set your timezone in [`src/config.h`](src/config.h) (`TZ_POSIX`, default
`IST-5:30`; only used until WiFi learns the timezone). The serial port is
auto-detected; to pin one, set `upload_port` / `monitor_port` in
`platformio.ini`.
