---
name: board-verify
description: Flash the clock firmware to the connected board (CH340 on COM18) and verify behaviour over the serial log, using the serial shortcuts that mirror the buttons. Use to confirm a change on real hardware. Only one process may hold the serial port.
---

# Board verify

**Only one agent/process may use COM18 at a time.** Stop any background serial
logger before flashing. Do not run this from parallel agents.

```bash
PIO=~/.platformio/penv/Scripts/pio.exe
PY=~/.platformio/penv/Scripts/python.exe
$PIO run -e esp32dev -t upload --upload-port COM18 2>&1 | grep -E "error|SUCCESS|FAILED" | tail -2
```

`pio upload` writes only the app: NVS (WiFi, calendar URL, face choice) survives.
Writing `docs/firmware/smart-desk-clock.bin` at 0x0 with esptool WIPES NVS.

## Serial driver (pyserial is in the PlatformIO venv)

```python
import serial, time
s = serial.Serial('COM18', 115200, timeout=0.1)
s.setDTR(False); s.setRTS(True); time.sleep(0.1); s.setRTS(False)   # reset the board
log = b''
def wait(t):
    global log
    end = time.time() + t
    while time.time() < end: log += s.read(4096)
wait(35)            # boot + first calendar download (~5 s delay + ~5-11 s fetch)
s.write(b'f'); wait(2)
print(log.decode('utf-8', 'replace'))
```

Write scripts to `$TEMP`, run with `$PY script.py`.

## Serial shortcuts (same code paths as the buttons)
| key | action |
|---|---|
| `f` | next clock face (BTN1 short) |
| `s` | seconds / second hand toggle (BTN1 long) |
| `h` | 12/24 h (BTN2 short) |
| `w` | open WiFi + calendar setup portal (BTN2 long) |
| `n` | rescan WiFi while the portal is up |
| `a` | clock + calendar screen toggle (BOOT) |
| `r` | download the calendar now |

## Log lines to look for
- `[BOOT] ...`, `[SYNC] UTC ...` (GPS), `[UI] face N: name`, `[UI] calendar screen`
- `[cal] <KB> KB, <n> events, <k> kept ... heap <free>` then `[cal] Updated HH:MM, WiFi OFF`
- `[net] scan done: N networks`, `[net] portal up/down`, `[net] sync OK`
- Failure signs: `Guru Meditation`, `rst:0x` after boot (watchdog/panic resets),
  `Download failed/stalled/incomplete`, heap dropping across repeated `r`.

The screen itself can't be seen from here: say so, and ask the user to look
when the change is visual.
