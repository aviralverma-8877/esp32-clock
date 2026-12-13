// ============================================================================
//  ical.h — streaming iCalendar (RFC 5545) parser for small devices.
//
//  Feed it a calendar file in chunks of any size; it keeps only the events
//  that overlap a time window and never buffers the file. Built for Google
//  Calendar's "secret address in iCal format", which holds the calendar's
//  whole history and can be several MB.
//
//  Supported: VEVENT with DTSTART/DTEND/DURATION (UTC, TZID, floating, all-day
//  dates), SUMMARY, UID, STATUS:CANCELLED, EXDATE, RECURRENCE-ID overrides,
//  RRULE with FREQ=DAILY/WEEKLY/MONTHLY/YEARLY, INTERVAL, COUNT, UNTIL, BYDAY
//  (incl. 2TU / -1FR), BYMONTHDAY, BYMONTH; VTIMEZONE with one yearly
//  STANDARD/DAYLIGHT rule pair. Events using other RRULE parts are skipped
//  and counted in stats().skippedRule.
//
//  No Arduino dependencies, so it can be unit-tested on a PC.
// ============================================================================
#pragma once
#include <stddef.h>
#include <stdint.h>

namespace ical {

constexpr int SUMMARY_LEN = 96;

struct Event {
  int64_t  start;     // UTC seconds since 1970
  int64_t  end;       // UTC, exclusive (== start for zero-length events)
  bool     allDay;
  uint32_t uid;       // hash of the event's UID
  char     summary[SUMMARY_LEN];   // ASCII; non-ASCII characters become '?'
};

struct Stats {
  uint32_t bytes = 0;        // bytes fed
  uint32_t events = 0;       // VEVENTs seen
  uint32_t skippedRule = 0;  // recurring events dropped (unsupported RRULE)
  uint32_t kept = 0;         // events returned by finish()
  bool complete = false;     // saw END:VCALENDAR (the file wasn't cut off)
};

// Converts a floating local wall-clock time (no TZID, or a TZID the file did
// not define) to UTC seconds. On the clock this is mktime() in its own zone.
typedef int64_t (*LocalToUtc)(int year, int month, int day, int hour, int min, int sec);

class Parser {
 public:
  // Keep events that are still running at `now` and start before `windowEnd`.
  Parser(int64_t now, int64_t windowEnd, LocalToUtc localToUtc);
  ~Parser();
  Parser(const Parser&) = delete;
  Parser& operator=(const Parser&) = delete;

  void feed(const char* data, size_t n);
  // Finish parsing; copies up to maxOut events, sorted by start. Returns count.
  int finish(Event* out, int maxOut);
  const Stats& stats() const;

  struct Impl;
 private:
  Impl* d_;
};

}  // namespace ical
