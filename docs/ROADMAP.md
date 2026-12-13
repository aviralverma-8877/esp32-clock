# Smart Desk Clock — Plan & Roadmap

A desk clock on the existing **"ESP32 RJ9 Adapter"** board that keeps accurate
time and (from Phase 2) mirrors **Android phone notifications**. **Bluetooth
(BLE) is the primary phone link; Wi‑Fi is used only for features that need it.**

---

## 1. Hardware (this build)

| Part | Role |
|---|---|
| ESP32‑WROOM‑32‑N4 (ESP32‑D0WD‑V3) | BLE + Wi‑Fi, dual‑core, 4 MB flash, no PSRAM |
| ST7789 3.2" 240×320 SPI, touch (XPT2046) + microSD | Display (run **landscape** 320×240) |
| ATK‑NEO‑6M GPS | UTC time + location; **UART RX‑only on GPIO32** |
| 2 buttons (GPIO39/36), 1 user LED (GPIO2) | Input + status |
| USB‑C + CH340G | Power + flashing |
| GY‑87, MAX3232/RJ9 | **Not used** (future / unused) |

Pin map transcribed from the schematic — see [`src/pins.h`](../src/pins.h).
Display driver config mirrors the `immich-esp-client` project for the same board
(ST7789, BGR colour order) — see `platformio.ini` build flags.

### Hardware notes / limits
- **No battery‑backed RTC (no DS3231).** Timekeeping = GPS → ESP32 internal RTC
  holdover; after a power cut the clock re‑syncs from GPS in seconds.
- **No PPS** (GPS RX‑only) → time accuracy ~±0.5 s (invisible on a clock).
- **TFT backlight is hardwired on** (not on a GPIO) → night "dimming" is
  software‑drawn, not true backlight PWM.
- **No buzzer/speaker** → alerts are visual (screen + LED) unless a buzzer is
  added to a spare GPIO later.

---

## 2. Timekeeping design

- **Sources, in priority:** BLE phone time (Phase 2) → **GPS (NEO‑6M)** →
  **WiFi/NTP** → ESP32 internal RTC (holdover). GPS is tried first (~45 s grace),
  then WiFi/NTP; both set UTC, the crystal (~±20 ppm) carries time between syncs.
- **WiFi is used only to fetch the time, then the radio is turned off.** A daily
  background NTP refresh briefly powers it back on.
- **WiFi provisioning:** when no time + no saved creds, an on-screen **QR** +
  captive portal collects the home WiFi; creds are saved to NVS. Hold **BTN2**
  to reopen setup anytime; any button skips it, and it closes by itself if GPS
  delivers the time first.
- **Timezone is automatic over WiFi** (geo-IP offset lookup, saved to flash);
  the fixed `TZ_POSIX` (`IST-5:30`) is only the pre-sync default. BLE phone TZ
  comes in Phase 2.

---

## 3. Current status — Phase 1 ✅ (done)

Standalone GPS clock, no phone required:
- GPS time → internal RTC, auto re‑sync, boot "syncing" UX.
- **12 faces** (`src/faces_*.cpp`), composed off‑screen (flicker‑free):
  digital Block / Seven segment / Flip / Nixie / Binary / Words, analog
  Classic / Roman / Numbers / Railway / Minimal / 24 hour. Face + options
  persist in NVS.
- Small **GPS signal‑bar icon**, top‑right (amber blink = searching, green +
  sat count = fix).
- **Buttons:** BTN1 short = next face style · BTN1 long = seconds /
  second‑hand toggle · BTN2 short = 12‑hour (AM/PM) ⇄ 24‑hour · BTN2 long =
  WiFi setup.
- GPS diagnostic tool: [`src/diag/gps_probe.cpp`](../src/diag/gps_probe.cpp)
  (`pio run -e gps-probe -t upload`).

---

## 4. Roadmap

### Phase 2 — BLE + Android notifications (next)
The first interactive feature; two codebases.

**Firmware (ESP32):**
- Bring up **BLE (NimBLE)**; define a **custom versioned GATT service**:
  characteristics for notification push (app, title, body), time/timezone set,
  and a control/ack channel.
- Notification UI: banner overlay + a scrollable list screen; dismiss via
  button/touch; LED (and buzzer, if added) alert.
- Connection manager so BLE coexists with the clock faces and the analog
  sprite (watch DRAM — no PSRAM on this module).
- Accept **time + timezone from the phone** → automatic TZ.

**Android companion app:**
- `NotificationListenerService` → forward notifications to the ESP32 over BLE.
- Pairing/bonding, per‑app allow/block list, send time/timezone.
- Cross‑platform‑friendly (Flutter) or native Kotlin — decision pending.

**Milestone order:** (1) firmware GATT service testable from a generic BLE app
(e.g. nRF Connect) → (2) Android app forwarding real notifications.

### Phase 3 — polish & persistence
- Touch UI (XPT2046 on GPIO13/14 already wired), settings screen.
- Alarms/timers (needs a buzzer for audio), night auto‑dim schedule.
- **OTA updates** over Wi‑Fi.

### Phase 4+ — stretch (from the original brief)
- ✅ Calendar via Google's secret iCal URL (BOOT‑button calendar screen,
  reminders). Later: via the companion app (no URL needed).
- Background / photo sync to the microSD (Wi‑Fi; BLE too slow for images).
- Weather (phone‑pushed or Wi‑Fi API by GPS location), sunrise/sunset.
- Media "now playing" + find‑my‑phone, DND sync.
- Sensors (GY‑87: temp/pressure, tap gestures) — **future board build**.

---

## 5. Open decisions
1. **Android app stack:** Flutter (cross‑platform later) vs native Kotlin.
2. **Add a buzzer** (spare GPIO) for audible alerts/alarms? Recommended.

---

## 6. Build & flash

```bash
pio run -e esp32dev            # build clock
pio run -e esp32dev -t upload  # flash
pio device monitor            # serial @115200
pio run -e gps-probe -t upload # flash the GPS diagnostic instead
```

Timezone: edit `TZ_POSIX` in [`src/config.h`](../src/config.h) (default `IST-5:30`).
