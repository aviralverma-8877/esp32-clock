---
name: firmware-build
description: Build the ESP32 clock firmware with PlatformIO and check for errors, new warnings in src/, and flash/RAM headroom. Use after any change under src/ or platformio.ini.
---

# Firmware build

```bash
PIO=~/.platformio/penv/Scripts/pio.exe
$PIO run -e esp32dev 2>&1 | grep -E "error|warning: |RAM:|Flash:|SUCCESS|FAILED" | grep -v "\.pio/"
```

- Must end with `SUCCESS`. Any `warning:` from `src/` is a regression: fix it.
- Flash budget: app partition is 1.25 MB. Baseline ~83 %. Report the new %.
  Above ~95 % switch to `board_build.partitions = min_spiffs.csv` (ask first).
- RAM shown is static only; the board has ~130 KB free heap during a TLS
  download (logged as `heap` in `[cal]` lines). No PSRAM.
- `pio run -e release` rebuilds the web-flasher image in `docs/firmware/` and
  stamps `docs/manifest.json` — only do that when asked to release.
- Environment notes: Windows, Git Bash. Use absolute paths. Toolchain is
  espressif32@6.7.0 (Arduino-ESP32 2.0.x, ESP-IDF 4.4, 32-bit `time_t`).
