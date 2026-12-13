// ============================================================================
//  Host unit tests for src/ical.cpp (no hardware needed).
//
//  Build + run with PlatformIO's bundled MinGW (Windows):
//    G=~/.platformio/packages/toolchain-gccmingw32/bin/g++
//    $G -std=gnu++11 -O1 -Isrc test/ical_host_test.cpp src/ical.cpp -o ical_test
//    ./ical_test
//  (any g++/clang++ works the same on macOS/Linux)
// ============================================================================
#include "ical.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <algorithm>
#include <string>

using ical::Event;

static int failures = 0, checks = 0;
#define CHECK(cond) do { checks++; if (!(cond)) { failures++; \
  printf("  FAIL %s:%d  %s\n", __FILE__, __LINE__, #cond); } } while (0)

// --- helpers ---------------------------------------------------------------
static int64_t days(int y, int m, int d) {
  y -= m <= 2;
  const int64_t era = (y >= 0 ? y : y - 399) / 400;
  const int64_t yoe = y - era * 400;
  const int64_t doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
  return era * 146097 + yoe * 365 + yoe / 4 - yoe / 100 + doy - 719468;
}
static int64_t utc(int y, int m, int d, int h = 0, int mi = 0) {
  return days(y, m, d) * 86400 + h * 3600 + mi * 60;
}
// The "clock's zone" for floating times: India, UTC+5:30, no DST.
static int64_t ist(int y, int m, int d, int h, int mi, int s) {
  return utc(y, m, d, h, mi) + s - 19800;
}

static const int64_t NOW = utc(2026, 12, 14, 0, 0);   // Monday 00:00 UTC
static const int64_t WEEK = NOW + 7 * 86400;

static std::string wrap(const std::string& body) {
  return "BEGIN:VCALENDAR\r\nVERSION:2.0\r\nPRODID:-//test//EN\r\n" + body + "END:VCALENDAR\r\n";
}
static std::string ev(const std::string& props) { return "BEGIN:VEVENT\r\n" + props + "END:VEVENT\r\n"; }

static int parse(const std::string& ics, Event* out, int max = 8, int64_t now = NOW,
                 int64_t end = WEEK, ical::Stats* st = nullptr, size_t chunk = 0) {
  ical::Parser p(now, end, ist);
  if (!chunk) p.feed(ics.data(), ics.size());
  else for (size_t i = 0; i < ics.size(); i += chunk) p.feed(ics.data() + i, std::min(chunk, ics.size() - i));
  int n = p.finish(out, max);
  if (st) *st = p.stats();
  return n;
}

static const char* NY_TZ =
  "BEGIN:VTIMEZONE\r\nTZID:America/New_York\r\n"
  "BEGIN:DAYLIGHT\r\nTZOFFSETFROM:-0500\r\nTZOFFSETTO:-0400\r\nTZNAME:EDT\r\n"
  "DTSTART:19700308T020000\r\nRRULE:FREQ=YEARLY;BYMONTH=3;BYDAY=2SU\r\nEND:DAYLIGHT\r\n"
  "BEGIN:STANDARD\r\nTZOFFSETFROM:-0400\r\nTZOFFSETTO:-0500\r\nTZNAME:EST\r\n"
  "DTSTART:19701101T020000\r\nRRULE:FREQ=YEARLY;BYMONTH=11;BYDAY=1SU\r\nEND:STANDARD\r\n"
  "END:VTIMEZONE\r\n";
static const char* KOLKATA_TZ =
  "BEGIN:VTIMEZONE\r\nTZID:Asia/Kolkata\r\nX-LIC-LOCATION:Asia/Kolkata\r\n"
  "BEGIN:STANDARD\r\nTZOFFSETFROM:+0530\r\nTZOFFSETTO:+0530\r\nTZNAME:IST\r\n"
  "DTSTART:19700101T000000\r\nEND:STANDARD\r\nEND:VTIMEZONE\r\n";

// --- tests -----------------------------------------------------------------
static void t_simple() {
  puts("simple / past / ongoing");
  Event e[8];
  int n = parse(wrap(
      ev("UID:a\r\nDTSTART:20261215T090000Z\r\nDTEND:20261215T100000Z\r\nSUMMARY:Dentist\r\n") +
      ev("UID:b\r\nDTSTART:20261210T090000Z\r\nDTEND:20261210T100000Z\r\nSUMMARY:Past\r\n") +
      ev("UID:c\r\nDTSTART:20261213T230000Z\r\nDTEND:20261214T010000Z\r\nSUMMARY:Ongoing\r\n") +
      ev("UID:d\r\nDTSTART:20261230T090000Z\r\nSUMMARY:Too far\r\n")), e);
  CHECK(n == 2);
  CHECK(!strcmp(e[0].summary, "Ongoing"));
  CHECK(!strcmp(e[1].summary, "Dentist"));
  CHECK(e[1].start == utc(2026, 12, 15, 9) && e[1].end == utc(2026, 12, 15, 10));
  CHECK(!e[1].allDay);
}

static void t_allday() {
  puts("all-day (floating date in clock zone)");
  Event e[8];
  int n = parse(wrap(ev("UID:x\r\nDTSTART;VALUE=DATE:20261216\r\nDTEND;VALUE=DATE:20261218\r\nSUMMARY:Trip\r\n")), e);
  CHECK(n == 1);
  CHECK(e[0].allDay);
  CHECK(e[0].start == ist(2026, 12, 16, 0, 0, 0));
  CHECK(e[0].end == e[0].start + 2 * 86400);
}

static void t_text() {
  puts("folding, escapes, UTF-8, VALARM summary ignored");
  Event e[8];
  int n = parse(wrap(
      "BEGIN:VEVENT\r\nUID:f\r\nDTSTART:20261215T090000Z\r\n"
      "DESCRIPTION:a very long description that goes on and on and on and on and on\r\n"
      " and continues on a folded line with SUMMARY:fake inside\r\n"
      "SUMMARY:Team\\, sync\\; Caf\xC3\xA9 with\r\n \xE2\x98\x95 coffee\r\n"
      "BEGIN:VALARM\r\nACTION:EMAIL\r\nSUMMARY:Alarm text\r\nTRIGGER:-PT10M\r\nEND:VALARM\r\n"
      "END:VEVENT\r\n"), e);
  CHECK(n == 1);
  CHECK(!strcmp(e[0].summary, "Team, sync; Caf? with? coffee"));
  if (n) printf("    summary = \"%s\"\n", e[0].summary);
}

static void t_zones() {
  puts("TZID with VTIMEZONE (fixed + DST), unknown TZID");
  Event e[8];
  const int64_t yearEnd = NOW + 300LL * 86400;
  int n = parse(wrap(std::string(NY_TZ) + KOLKATA_TZ +
      ev("UID:1\r\nDTSTART;TZID=Asia/Kolkata:20261215T100000\r\nSUMMARY:IST\r\n") +
      ev("UID:2\r\nDTSTART;TZID=America/New_York:20261215T090000\r\nSUMMARY:EST\r\n") +
      ev("UID:3\r\nDTSTART;TZID=America/New_York:20270715T090000\r\nSUMMARY:EDT\r\n") +
      ev("UID:4\r\nDTSTART;TZID=Mars/Olympus:20261216T100000\r\nSUMMARY:Unknown\r\n")),
      e, 8, NOW, yearEnd);
  CHECK(n == 4);
  CHECK(e[0].start == utc(2026, 12, 15, 4, 30));     // IST
  CHECK(e[1].start == utc(2026, 12, 15, 14, 0));     // EST = UTC-5
  CHECK(e[2].start == ist(2026, 12, 16, 10, 0, 0));  // unknown zone -> clock zone
  CHECK(e[3].start == utc(2027, 7, 15, 13, 0));      // EDT = UTC-4
}

static void t_weekly() {
  puts("weekly BYDAY series started in 2020");
  Event e[8];
  int n = parse(wrap(ev(
      "UID:w\r\nDTSTART:20200106T033000Z\r\nDTEND:20200106T040000Z\r\n"
      "RRULE:FREQ=WEEKLY;BYDAY=MO,WE,FR\r\nSUMMARY:Standup\r\n")), e);
  CHECK(n == 3);
  CHECK(e[0].start == utc(2026, 12, 14, 3, 30));
  CHECK(e[1].start == utc(2026, 12, 16, 3, 30));
  CHECK(e[2].start == utc(2026, 12, 18, 3, 30));
  CHECK(e[0].end - e[0].start == 1800);
}

static void t_weekly_interval_tz() {
  puts("biweekly in a DST zone keeps local time");
  Event e[8];
  // Every 2 weeks Tuesday 09:00 New York, from 2026-06-02 (EDT). Dec = EST.
  int n = parse(wrap(std::string(NY_TZ) + ev(
      "UID:bw\r\nDTSTART;TZID=America/New_York:20260602T090000\r\n"
      "RRULE:FREQ=WEEKLY;INTERVAL=2\r\nSUMMARY:1:1\r\n")), e, 8, NOW, NOW + 21 * 86400);
  // 2026-06-02 + 14d*k: Dec 1, Dec 15, Dec 29, Jan 12 -> window Dec 14..Jan 4
  CHECK(n == 2);
  CHECK(e[0].start == utc(2026, 12, 15, 14, 0));
  CHECK(e[1].start == utc(2026, 12, 29, 14, 0));
}

static void t_monthly() {
  puts("monthly 2nd Tuesday, last Friday, BYMONTHDAY=31");
  Event e[8];
  const int64_t from = utc(2026, 12, 1), to = utc(2027, 2, 1);
  int n = parse(wrap(ev(
      "UID:m\r\nDTSTART:20250114T100000Z\r\nRRULE:FREQ=MONTHLY;BYDAY=2TU\r\nSUMMARY:2TU\r\n")),
      e, 8, from, to);
  CHECK(n == 2);
  CHECK(e[0].start == utc(2026, 12, 8, 10));
  CHECK(e[1].start == utc(2027, 1, 12, 10));
  n = parse(wrap(ev(
      "UID:lf\r\nDTSTART:20250131T100000Z\r\nRRULE:FREQ=MONTHLY;BYDAY=-1FR\r\nSUMMARY:-1FR\r\n")),
      e, 8, from, to);
  CHECK(n == 2);
  CHECK(e[0].start == utc(2026, 12, 25, 10));
  CHECK(e[1].start == utc(2027, 1, 29, 10));
  n = parse(wrap(ev(
      "UID:31\r\nDTSTART:20250131T100000Z\r\nRRULE:FREQ=MONTHLY\r\nSUMMARY:31st\r\n")),
      e, 8, utc(2027, 1, 1), utc(2027, 4, 1));
  CHECK(n == 2);                                    // Jan 31, Mar 31 (no Feb 31)
  CHECK(e[0].start == utc(2027, 1, 31, 10) && e[1].start == utc(2027, 3, 31, 10));
}

static void t_yearly() {
  puts("yearly all-day birthday");
  Event e[8];
  int n = parse(wrap(ev(
      "UID:y\r\nDTSTART;VALUE=DATE:19901216\r\nDTEND;VALUE=DATE:19901217\r\n"
      "RRULE:FREQ=YEARLY\r\nSUMMARY:Birthday\r\n")), e);
  CHECK(n == 1);
  CHECK(e[0].allDay && e[0].start == ist(2026, 12, 16, 0, 0, 0));
}

static void t_count_until_exdate() {
  puts("COUNT, UNTIL, EXDATE");
  Event e[8];
  int n = parse(wrap(ev(
      "UID:c\r\nDTSTART:20261212T080000Z\r\nRRULE:FREQ=DAILY;COUNT=5\r\nSUMMARY:Count\r\n")), e);
  CHECK(n == 3);                                    // 12,13 past; 14,15,16 left
  CHECK(e[2].start == utc(2026, 12, 16, 8));
  n = parse(wrap(ev(
      "UID:u\r\nDTSTART:20261201T080000Z\r\nRRULE:FREQ=DAILY;UNTIL=20261215T235959Z\r\nSUMMARY:Until\r\n")), e);
  CHECK(n == 2);
  n = parse(wrap(ev(
      "UID:x\r\nDTSTART:20261201T080000Z\r\nRRULE:FREQ=DAILY\r\n"
      "EXDATE:20261215T080000Z,20261217T080000Z\r\nSUMMARY:Ex\r\n")), e);
  CHECK(n == 5);                                    // 14,16,18,19,20
  CHECK(e[1].start == utc(2026, 12, 16, 8));
  n = parse(wrap(std::string(KOLKATA_TZ) + ev(
      "UID:xz\r\nDTSTART;TZID=Asia/Kolkata:20261201T093000\r\nRRULE:FREQ=DAILY;COUNT=40\r\n"
      "EXDATE;TZID=Asia/Kolkata:20261214T093000\r\nSUMMARY:ExTz\r\n")), e);
  CHECK(n == 6);                                    // 15..20 (14 excluded)
  CHECK(e[0].start == utc(2026, 12, 15, 4, 0));
}

static void t_overrides() {
  puts("RECURRENCE-ID: moved (before master) and cancelled instances");
  Event e[8];
  int n = parse(wrap(
      ev("UID:s\r\nRECURRENCE-ID:20261216T100000Z\r\nDTSTART:20261217T120000Z\r\n"
         "DTEND:20261217T130000Z\r\nSUMMARY:Sync (moved)\r\n") +
      ev("UID:s\r\nDTSTART:20261202T100000Z\r\nDTEND:20261202T110000Z\r\n"
         "RRULE:FREQ=WEEKLY;BYDAY=MO,WE\r\nSUMMARY:Sync\r\n") +
      ev("UID:s\r\nRECURRENCE-ID:20261214T100000Z\r\nDTSTART:20261214T100000Z\r\n"
         "STATUS:CANCELLED\r\nSUMMARY:Sync\r\n") +
      ev("UID:z\r\nDTSTART:20261215T100000Z\r\nSTATUS:CANCELLED\r\nSUMMARY:Gone\r\n")), e);
  // Mon 14 cancelled, Wed 16 moved to Thu 17, Mon 21 not in window (WEEK ends 21 00:00)
  CHECK(n == 1);
  CHECK(!strcmp(e[0].summary, "Sync (moved)") && e[0].start == utc(2026, 12, 17, 12));
}

static void t_unsupported() {
  puts("unsupported RRULE counted, others still parsed");
  Event e[8]; ical::Stats st;
  int n = parse(wrap(
      ev("UID:b\r\nDTSTART:20260101T100000Z\r\nRRULE:FREQ=MONTHLY;BYDAY=MO,TU;BYSETPOS=-1\r\nSUMMARY:SetPos\r\n") +
      ev("UID:h\r\nDTSTART:20260101T100000Z\r\nRRULE:FREQ=HOURLY\r\nSUMMARY:Hourly\r\n") +
      ev("UID:ok\r\nDTSTART:20261215T100000Z\r\nSUMMARY:Fine\r\n")), e, 8, NOW, WEEK, &st);
  CHECK(n == 1 && st.skippedRule == 2 && st.events == 3);
  CHECK(st.complete);
  std::string cut = wrap(ev("UID:ok\r\nDTSTART:20261215T100000Z\r\n"));
  cut.resize(cut.size() - 8);                      // drop "VCALENDAR\r\n" tail
  parse(cut, e, 8, NOW, WEEK, &st);
  CHECK(!st.complete);
}

static void t_cap_and_sort() {
  puts("keeps the earliest N, sorted");
  Event e[8];
  std::string body;
  for (int i = 20; i >= 1; i--) {
    char b[160];
    snprintf(b, sizeof(b), "UID:%d\r\nDTSTART:20261214T%02d0000Z\r\nSUMMARY:E%02d\r\n", i, i, i);
    body += ev(b);
  }
  int n = parse(wrap(body), e, 8);
  CHECK(n == 8);
  CHECK(!strcmp(e[0].summary, "E01") && !strcmp(e[7].summary, "E08"));
  for (int i = 1; i < n; i++) CHECK(e[i - 1].start <= e[i].start);
}

static void t_big_stream() {
  puts("multi-MB history, chunked feeding == one feed");
  std::string body = std::string(KOLKATA_TZ);
  std::string desc(600, 'x');
  for (int i = 0; i < 6000; i++) {
    char b[200];
    snprintf(b, sizeof(b), "UID:old%d@google.com\r\nDTSTART;TZID=Asia/Kolkata:2019%02d%02dT100000\r\n",
             i, i % 12 + 1, i % 28 + 1);
    std::string folded;                              // 600-char description folded at 75
    for (size_t k = 0; k < desc.size(); k += 74) folded += (k ? "\r\n " : "") + desc.substr(k, 74);
    body += ev(std::string(b) + "DESCRIPTION:" + folded + "\r\nSUMMARY:Old meeting\r\n");
  }
  body += ev("UID:new\r\nDTSTART;TZID=Asia/Kolkata:20261215T183000\r\nSUMMARY:The one\r\n");
  body += ev("UID:rec\r\nDTSTART;TZID=Asia/Kolkata:20180101T090000\r\nRRULE:FREQ=DAILY\r\nSUMMARY:Daily\r\n");
  const std::string ics = wrap(body);
  printf("    %u KB\n", (unsigned)(ics.size() / 1024));

  Event a[8], b[8]; ical::Stats st;
  const int na = parse(ics, a, 8, NOW, WEEK, &st);
  CHECK(st.events == 6002);
  CHECK(na == 8);
  bool found = false;
  for (int i = 0; i < na; i++) found |= !strcmp(a[i].summary, "The one") && a[i].start == utc(2026, 12, 15, 13, 0);
  CHECK(found);
  for (size_t chunk : {1, 7, 64, 333, 1460}) {
    const int nb = parse(ics, b, 8, NOW, WEEK, nullptr, chunk);
    bool same = nb == na;
    for (int i = 0; same && i < na; i++)
      same = a[i].start == b[i].start && a[i].end == b[i].end && !strcmp(a[i].summary, b[i].summary);
    CHECK(same);
  }
}

static void t_garbage() {
  puts("garbage / truncated input doesn't crash");
  Event e[8];
  std::string junk;
  srand(1);
  for (int i = 0; i < 200000; i++) junk += (char)(rand() % 256);
  parse(junk, e);
  parse(wrap(ev("UID:t\r\nDTSTART:2026\r\nRRULE:FREQ=WEEKLY;BYDAY=XX,,;COUNT=\r\nSUMMARY:\r\n")), e);
  parse("BEGIN:VCALENDAR\r\nBEGIN:VEVENT\r\nDTSTART:20261215T100000Z\r\nSUMMARY:cut", e);
  CHECK(true);
}

int main() {
  t_simple(); t_allday(); t_text(); t_zones(); t_weekly(); t_weekly_interval_tz();
  t_monthly(); t_yearly(); t_count_until_exdate(); t_overrides(); t_unsupported();
  t_cap_and_sort(); t_big_stream(); t_garbage();
  printf("\n%d checks, %d failed\n", checks, failures);
  return failures ? 1 : 0;
}
