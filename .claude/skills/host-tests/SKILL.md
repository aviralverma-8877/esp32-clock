---
name: host-tests
description: Build and run the PC-side unit tests for the iCalendar parser (src/ical.cpp) and the ical_dump tool. Use after touching src/ical.*, when adding parser tests, or to check a real .ics file without the board.
---

# Host tests (no hardware)

The parser in `src/ical.cpp` has no Arduino dependencies and is tested on the PC
with PlatformIO's bundled MinGW g++ 5.1 (C++11; no `%zu`, no `std::make_unique`).

**The MinGW runtime DLLs must be on PATH or the .exe exits with code 127 and
prints nothing.** Always export PATH in the same shell command:

```bash
export PATH="$HOME/.platformio/packages/toolchain-gccmingw32/bin:$PATH"
OUT="$TEMP"   # never write binaries into the repo
g++ -std=gnu++11 -O1 -Wall -Wextra -Isrc test/ical_host_test.cpp src/ical.cpp -o "$OUT/ical_test.exe" \
  && "$OUT/ical_test.exe"
```

Expected last line: `N checks, 0 failed`. Exit code is non-zero on failure.

Dump what the clock would keep from a real calendar file:

```bash
g++ -std=gnu++11 -O1 -Isrc test/ical_dump.cpp src/ical.cpp -o "$OUT/ical_dump.exe" \
  && "$OUT/ical_dump.exe" path/to/file.ics 14 330   # days ahead, UTC offset (min)
```

## Writing tests
- Add a `static void t_name()` in `test/ical_host_test.cpp`, call it from `main()`.
- Use the helpers: `wrap()`, `ev()`, `parse(ics, out, max, now, end, &stats, chunk)`,
  `utc(y,m,d,h,mi)`, `ist(...)` (the floating "clock zone" is UTC+5:30).
- `NOW` is Mon 2026-12-14 00:00 UTC; `WEEK` = NOW + 7 days.
- Compute expected dates carefully (weekday of the 1st, 14-day cycles...) and
  say how in a comment. A failing test may be a wrong expectation: verify by
  hand before calling it a parser bug.
- Never put a real person's calendar URL or data in the repo.
