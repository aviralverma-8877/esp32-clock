// ============================================================================
//  faces.h — clock-face styles (digital + analog), selected by index.
//  BTN1 short-press cycles through all of them in order.
// ============================================================================
#pragma once
#include <time.h>

namespace cal { struct Snapshot; }

struct ClockState {
  bool timeValid;       // false until GPS/NTP has set the clock
  bool use24h;
  bool showSeconds;     // digital faces
  bool showSecondHand;  // analog faces
  bool night;           // dim colours (22:00-07:00, only when time is valid)
  time_t now;           // same instant as the `lt` passed to render()
  const cal::Snapshot* cal;   // calendar events (calendar screen)
};

namespace faces {

int         count();
const char* name(int i);
bool        isAnalog(int i);

// Forget everything cached about the last frame. Call after the screen has
// been cleared (face switch, option toggle, returning from a message screen).
void reset();

// Draw face `i` for local time `lt`. Only repaints what changed since the
// last call, so it is cheap to call several times a second.
void render(int i, const struct tm& lt, const ClockState& st);

// The clock + calendar screen (BOOT button), outside the BTN1 face cycle.
void renderCalendar(const struct tm& lt, const ClockState& st);

}  // namespace faces
