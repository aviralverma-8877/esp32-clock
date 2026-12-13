// ============================================================================
//  calendar.h — Google Calendar via its secret iCal address.
//
//  A background task (core 0) downloads the .ics over HTTPS every
//  CAL_REFRESH_MS, stream-parses it (ical.h) and publishes the next few
//  events. WiFi is on only for the download. The UI reads a copy with
//  cal::snapshot(); cal::version() changes whenever that copy would differ.
// ============================================================================
#pragma once
#include <stdint.h>
#include <time.h>
#include "config.h"
#include "ical.h"

namespace cal {

struct Snapshot {
  ical::Event ev[CAL_MAX_EVENTS];
  int  n = 0;
  bool configured = false;   // a calendar URL is saved
  bool loaded = false;       // at least one download succeeded
  char status[40] = "";      // "Updated 14:05", "HTTP 404", "WiFi failed", ...
  uint32_t attempts = 0;     // finished download attempts (lets USB setup wait for a new result)
  uint32_t version = 0;
};

void     begin();            // start the background task (after net::begin)
uint32_t version();          // bumps when events or status change
void     snapshot(Snapshot& out);
void     refreshNow();       // download as soon as possible (e.g. URL changed)

// Index of the first event that is running at `now` or starts later, or -1.
// Skips all-day events when `timedOnly`.
int nextEvent(const Snapshot& s, time_t now, bool timedOnly);

}  // namespace cal
