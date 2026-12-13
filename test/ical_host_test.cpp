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

// ===========================================================================
//  Edge-case probes (added by the test engineer). Weekdays below were worked
//  out from NOW = Mon 2026-12-14 and cross-checked with Python's datetime.
// ===========================================================================
static const char* SYD_TZ =
  "BEGIN:VTIMEZONE\r\nTZID:Australia/Sydney\r\n"
  "BEGIN:STANDARD\r\nTZOFFSETFROM:+1100\r\nTZOFFSETTO:+1000\r\nTZNAME:AEST\r\n"
  "DTSTART:19700405T030000\r\nRRULE:FREQ=YEARLY;BYMONTH=4;BYDAY=1SU\r\nEND:STANDARD\r\n"
  "BEGIN:DAYLIGHT\r\nTZOFFSETFROM:+1000\r\nTZOFFSETTO:+1100\r\nTZNAME:AEDT\r\n"
  "DTSTART:19701004T020000\r\nRRULE:FREQ=YEARLY;BYMONTH=10;BYDAY=1SU\r\nEND:DAYLIGHT\r\n"
  "END:VTIMEZONE\r\n";

static void t_weekly_interval_byday_newyear() {
  puts("biweekly MO,FR across the year boundary");
  Event e[8];
  // From Mon 2026-11-30, every 2nd week: weeks of Nov 30, Dec 14, Dec 28, Jan 11.
  // MO/FR -> Nov 30, Dec 4, Dec 14, Dec 18, Dec 28, Jan 1 (Fri), Jan 11, Jan 15.
  // Window Dec 14 .. Jan 11 00:00 -> Dec 14, 18, 28, Jan 1.
  int n = parse(wrap(ev(
      "UID:bwf\r\nDTSTART:20261130T090000Z\r\nRRULE:FREQ=WEEKLY;INTERVAL=2;BYDAY=MO,FR\r\nSUMMARY:BW\r\n")),
      e, 8, NOW, NOW + 28 * 86400);
  CHECK(n == 4);
  CHECK(e[0].start == utc(2026, 12, 14, 9) && e[1].start == utc(2026, 12, 18, 9));
  CHECK(e[2].start == utc(2026, 12, 28, 9) && e[3].start == utc(2027, 1, 1, 9));
}

static void t_wkst_sunday() {
  puts("WKST=SU changes biweekly grouping (RFC 5545 example)");
  Event e[8];
  // RFC 5545 3.8.5.3 examples, DTSTART Tue 1997-08-05 09:00:
  //   INTERVAL=2;COUNT=4;BYDAY=TU,SU;WKST=MO -> Aug 5, 10, 19, 24
  //   INTERVAL=2;COUNT=4;BYDAY=TU,SU;WKST=SU -> Aug 5, 17, 19, 31
  const int64_t from = utc(1997, 8, 1), to = utc(1997, 10, 1);
  int n = parse(wrap(ev("UID:wm\r\nDTSTART:19970805T090000Z\r\n"
      "RRULE:FREQ=WEEKLY;INTERVAL=2;COUNT=4;BYDAY=TU,SU;WKST=MO\r\nSUMMARY:M\r\n")), e, 8, from, to);
  CHECK(n == 4);
  CHECK(n == 4 && e[0].start == utc(1997, 8, 5, 9) && e[1].start == utc(1997, 8, 10, 9) &&
        e[2].start == utc(1997, 8, 19, 9) && e[3].start == utc(1997, 8, 24, 9));
  n = parse(wrap(ev("UID:ws\r\nDTSTART:19970805T090000Z\r\n"
      "RRULE:FREQ=WEEKLY;INTERVAL=2;COUNT=4;BYDAY=TU,SU;WKST=SU\r\nSUMMARY:S\r\n")), e, 8, from, to);
  CHECK(n == 4);
  CHECK(n == 4 && e[0].start == utc(1997, 8, 5, 9) && e[1].start == utc(1997, 8, 17, 9) &&
        e[2].start == utc(1997, 8, 19, 9) && e[3].start == utc(1997, 8, 31, 9));
  if (n == 4 && e[1].start != utc(1997, 8, 17, 9))
    printf("    WKST=SU got Aug %d, %d, %d, %d (want 5, 17, 19, 31)\n", (int)((e[0].start - from) / 86400) + 1,
           (int)((e[1].start - from) / 86400) + 1, (int)((e[2].start - from) / 86400) + 1, (int)((e[3].start - from) / 86400) + 1);
}

static void t_monthly_last_day() {
  puts("MONTHLY BYMONTHDAY=-1");
  Event e[8];
  // last day of Dec 2026, Jan 2027, Feb 2027 (not a leap year -> 28)
  int n = parse(wrap(ev("UID:ld\r\nDTSTART:20260131T100000Z\r\nRRULE:FREQ=MONTHLY;BYMONTHDAY=-1\r\nSUMMARY:EOM\r\n")),
                e, 8, utc(2026, 12, 1), utc(2027, 3, 1));
  CHECK(n == 3);
  CHECK(e[0].start == utc(2026, 12, 31, 10) && e[1].start == utc(2027, 1, 31, 10) &&
        e[2].start == utc(2027, 2, 28, 10));
}

static void t_yearly_thanksgiving_feb29() {
  puts("YEARLY BYMONTH=11;BYDAY=4TH, Feb 29 yearly");
  Event e[8];
  // Nov 1 2026 = Sun -> Thursdays 5,12,19,26; Nov 1 2027 = Mon -> 4,11,18,25.
  int n = parse(wrap(ev("UID:tg\r\nDTSTART;VALUE=DATE:20201126\r\nRRULE:FREQ=YEARLY;BYMONTH=11;BYDAY=4TH\r\n"
                        "SUMMARY:Thanksgiving\r\n")), e, 8, utc(2026, 11, 1), utc(2027, 12, 1));
  CHECK(n == 2);
  CHECK(n == 2 && e[0].start == ist(2026, 11, 26, 0, 0, 0) && e[1].start == ist(2027, 11, 25, 0, 0, 0));
  // RFC 5545: invalid dates (Feb 29 in a common year) are ignored, not moved.
  const std::string leap = wrap(ev("UID:l\r\nDTSTART;VALUE=DATE:20240229\r\nRRULE:FREQ=YEARLY\r\nSUMMARY:Leap\r\n"));
  n = parse(leap, e, 8, utc(2027, 2, 20), utc(2027, 3, 10));
  CHECK(n == 0);
  n = parse(leap, e, 8, utc(2028, 2, 20), utc(2028, 3, 10));
  CHECK(n == 1 && e[0].start == ist(2028, 2, 29, 0, 0, 0));
}

static void t_count_byday() {
  puts("COUNT with BYDAY (weekly and monthly)");
  Event e[8];
  // From Thu Dec 10: TU,TH -> Dec 10, 15, 17, 22 (Tue Dec 8 is before DTSTART and
  // must not count). Window Dec 14..21 -> 15, 17.
  int n = parse(wrap(ev("UID:cb\r\nDTSTART:20261210T090000Z\r\nRRULE:FREQ=WEEKLY;COUNT=4;BYDAY=TU,TH\r\nSUMMARY:CB\r\n")), e);
  CHECK(n == 2);
  CHECK(n == 2 && e[0].start == utc(2026, 12, 15, 9) && e[1].start == utc(2026, 12, 17, 9));
  // 2TU from Oct 13 2026: Oct 13, Nov 10, Dec 8 (COUNT=3) -> Jan 12 2027 excluded.
  n = parse(wrap(ev("UID:cm\r\nDTSTART:20261013T100000Z\r\nRRULE:FREQ=MONTHLY;COUNT=3;BYDAY=2TU\r\nSUMMARY:CM\r\n")),
            e, 8, utc(2026, 12, 1), utc(2027, 2, 1));
  CHECK(n == 1 && e[0].start == utc(2026, 12, 8, 10));
}

static void t_until_variants() {
  puts("UNTIL as DATE, UNTIL in local time with TZID");
  Event e[8];
  // UNTIL date is inclusive: Dec 14, 15, 16
  int n = parse(wrap(ev("UID:ud\r\nDTSTART:20261201T080000Z\r\nRRULE:FREQ=DAILY;UNTIL=20261216\r\nSUMMARY:UD\r\n")), e);
  CHECK(n == 3 && e[2].start == utc(2026, 12, 16, 8));
  // NY 09:00 (EST, 14:00 UTC); UNTIL 20261216T090000 local == the Dec 16 instance -> included.
  n = parse(wrap(std::string(NY_TZ) + ev(
      "UID:ul\r\nDTSTART;TZID=America/New_York:20261201T090000\r\n"
      "RRULE:FREQ=DAILY;UNTIL=20261216T090000\r\nSUMMARY:UL\r\n")), e);
  CHECK(n == 3 && e[2].start == utc(2026, 12, 16, 14));
}

static void t_future_series() {
  puts("series whose DTSTART is after the window");
  Event e[8]; ical::Stats st;
  int n = parse(wrap(
      ev("UID:f1\r\nDTSTART:20270601T090000Z\r\nRRULE:FREQ=DAILY\r\nSUMMARY:D\r\n") +
      ev("UID:f2\r\nDTSTART:20270601T090000Z\r\nRRULE:FREQ=WEEKLY;BYDAY=MO,TU\r\nSUMMARY:W\r\n") +
      ev("UID:f3\r\nDTSTART:20270601T090000Z\r\nRRULE:FREQ=MONTHLY;BYDAY=1TU\r\nSUMMARY:M\r\n") +
      ev("UID:f4\r\nDTSTART:20270601T090000Z\r\nRRULE:FREQ=YEARLY\r\nSUMMARY:Y\r\n")),
      e, 8, NOW, WEEK, &st);
  CHECK(n == 0 && st.skippedRule == 0);
}

static void t_dst_in_window() {
  puts("NY DST switches inside the window keep 09:00 local");
  Event e[8];
  // 2nd Sun of Mar 2027 = Mar 14; 1st Sun of Nov 2027 = Nov 7.
  const std::string ics = wrap(std::string(NY_TZ) + ev(
      "UID:dd\r\nDTSTART;TZID=America/New_York:20261201T090000\r\nRRULE:FREQ=DAILY\r\nSUMMARY:D\r\n"));
  int n = parse(ics, e, 8, utc(2027, 3, 13), utc(2027, 3, 16));
  CHECK(n == 3);
  CHECK(n == 3 && e[0].start == utc(2027, 3, 13, 14) && e[1].start == utc(2027, 3, 14, 13) &&
        e[2].start == utc(2027, 3, 15, 13));
  n = parse(ics, e, 8, utc(2027, 11, 6), utc(2027, 11, 8));
  CHECK(n == 2 && e[0].start == utc(2027, 11, 6, 13) && e[1].start == utc(2027, 11, 7, 14));
}

static void t_dst_gap_overlap() {
  puts("events in the DST gap / overlap hour (RFC 5545 3.3.5)");
  Event e[8];
  // RFC: nonexistent 02:30 on spring-forward day uses the offset before the gap
  // (-05:00) -> 07:30 UTC. Ambiguous 01:30 on fall-back day = first one (EDT) -> 05:30 UTC.
  int n = parse(wrap(std::string(NY_TZ) +
      ev("UID:g\r\nDTSTART;TZID=America/New_York:20270314T023000\r\nSUMMARY:Gap\r\n")),
      e, 8, utc(2027, 3, 14), utc(2027, 3, 15));
  CHECK(n == 1);
  CHECK(n == 1 && e[0].start == utc(2027, 3, 14, 7, 30));
  if (n) printf("    gap 02:30 -> %d min after 00:00 UTC (want 450)\n",
                (int)((e[0].start - utc(2027, 3, 14)) / 60));
  n = parse(wrap(std::string(NY_TZ) +
      ev("UID:o\r\nDTSTART;TZID=America/New_York:20271107T013000\r\nSUMMARY:Overlap\r\n")),
      e, 8, utc(2027, 11, 7), utc(2027, 11, 8));
  CHECK(n == 1 && e[0].start == utc(2027, 11, 7, 5, 30));
}

static void t_southern_and_quoted_tz() {
  puts("Australia/Sydney (DST Oct->Apr), quoted TZID");
  Event e[8];
  const int64_t end = NOW + 300LL * 86400;
  // Dec = AEDT (+11): 09:00 -> 22:00 UTC the day before. Jul = AEST (+10) -> 23:00.
  int n = parse(wrap(std::string(SYD_TZ) + NY_TZ +
      ev("UID:s1\r\nDTSTART;TZID=Australia/Sydney:20261215T090000\r\nSUMMARY:Summer\r\n") +
      ev("UID:s2\r\nDTSTART;TZID=Australia/Sydney:20270715T090000\r\nSUMMARY:Winter\r\n") +
      ev("UID:q\r\nDTSTART;TZID=\"America/New_York\":20261216T090000\r\nSUMMARY:Quoted\r\n")),
      e, 8, NOW, end);
  CHECK(n == 3);
  CHECK(n == 3 && e[0].start == utc(2026, 12, 14, 22));
  CHECK(n == 3 && e[1].start == utc(2026, 12, 16, 14) && !strcmp(e[1].summary, "Quoted"));
  CHECK(n == 3 && e[2].start == utc(2027, 7, 14, 23));
  // Sydney: Apr 4 2027 (1st Sun) back to +10, Oct 3 2027 (1st Sun) to +11.
  const std::string d = wrap(std::string(SYD_TZ) + ev(
      "UID:sd\r\nDTSTART;TZID=Australia/Sydney:20261201T090000\r\nRRULE:FREQ=DAILY\r\nSUMMARY:SD\r\n"));
  n = parse(d, e, 8, utc(2027, 4, 2, 12), utc(2027, 4, 4, 12));   // Apr 3 and Apr 4 instances
  CHECK(n == 2 && e[0].start == utc(2027, 4, 2, 22) && e[1].start == utc(2027, 4, 3, 23));
  n = parse(d, e, 8, utc(2027, 10, 1, 12), utc(2027, 10, 3, 12)); // Oct 2 and Oct 3 instances
  CHECK(n == 2 && e[0].start == utc(2027, 10, 1, 23) && e[1].start == utc(2027, 10, 2, 22));
}

static void t_exdate_more() {
  puts("multiple EXDATE lines, VALUE=DATE exdates on all-day series");
  Event e[8];
  int n = parse(wrap(ev(
      "UID:me\r\nDTSTART:20261201T080000Z\r\nRRULE:FREQ=DAILY\r\n"
      "EXDATE:20261214T080000Z\r\nEXDATE:20261216T080000Z\r\nEXDATE:20261218T080000Z,20261219T080000Z\r\n"
      "SUMMARY:ME\r\n")), e);
  CHECK(n == 3);                                    // 15, 17, 20
  CHECK(n == 3 && e[0].start == utc(2026, 12, 15, 8) && e[2].start == utc(2026, 12, 20, 8));
  // All-day days start 18:30 UTC the day before (clock zone +5:30). Dec 14 is
  // running at NOW; Dec 21 starts Dec 20 18:30 < WEEK. Minus 15 and 17:
  // 14, 16, 18, 19, 20, 21.
  n = parse(wrap(ev(
      "UID:ad\r\nDTSTART;VALUE=DATE:20261201\r\nDTEND;VALUE=DATE:20261202\r\nRRULE:FREQ=DAILY\r\n"
      "EXDATE;VALUE=DATE:20261215,20261217\r\nSUMMARY:AD\r\n")), e);
  CHECK(n == 6);
  CHECK(n == 6 && e[0].start == ist(2026, 12, 14, 0, 0, 0) && e[1].start == ist(2026, 12, 16, 0, 0, 0));
}

static void t_exdate_many() {
  puts("long-running weekly series with > 12 past EXDATEs");
  Event e[8];
  // Weekly Monday standup since 2025-01-06; 20 past holidays skipped (one EXDATE
  // line each, as Google writes them), plus this week's Monday Dec 14.
  // Expected: Dec 14 is excluded -> nothing in the window (next Mon Dec 21 = WEEK).
  std::string props = "UID:wk\r\nDTSTART:20250106T100000Z\r\nRRULE:FREQ=WEEKLY;BYDAY=MO\r\n";
  for (int i = 0; i < 20; i++) {
    char b[64];
    const int64_t d = days(2025, 1, 6) + 7 * i;     // Mondays from Jan 6 2025
    int64_t z = d + 719468, era = z / 146097, doe = z - era * 146097;
    int64_t yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    int64_t doy = doe - (365 * yoe + yoe / 4 - yoe / 100), mp = (5 * doy + 2) / 153;
    int dd = (int)(doy - (153 * mp + 2) / 5 + 1), mm = (int)(mp < 10 ? mp + 3 : mp - 9);
    int yy = (int)(yoe + era * 400 + (mm <= 2));
    snprintf(b, sizeof(b), "EXDATE:%04d%02d%02dT100000Z\r\n", yy, mm, dd);
    props += b;
  }
  props += "EXDATE:20261214T100000Z\r\nSUMMARY:Standup\r\n";
  int n = parse(wrap(ev(props)), e);
  CHECK(n == 0);
  if (n) printf("    excluded Monday still shown: n=%d (EXDATE cap)\n", n);
  // Same thing with one long EXDATE line (> 320 bytes) holding all values.
  std::string line = "EXDATE:";
  for (int i = 0; i < 20; i++) line += "20250106T100000Z,";
  line += "20261214T100000Z\r\n";
  CHECK(line.size() > 320);
  n = parse(wrap(ev("UID:wk2\r\nDTSTART:20250106T100000Z\r\nRRULE:FREQ=WEEKLY;BYDAY=MO\r\n" + line +
                    "SUMMARY:Standup\r\n")), e);
  CHECK(n == 0);
}

static void t_overrides_more() {
  puts("RECURRENCE-ID: moved into / out of window, no master, many past overrides");
  Event e[8];
  // Daily 10:00 from Nov 1. Nov 20 instance moved into the window (Dec 15 12:00);
  // Dec 16 instance moved out of the window (Jan 10). Window: 14,15,(16 gone),17..20 + moved.
  int n = parse(wrap(
      ev("UID:d\r\nDTSTART:20261101T100000Z\r\nRRULE:FREQ=DAILY\r\nSUMMARY:Daily\r\n") +
      ev("UID:d\r\nRECURRENCE-ID:20261120T100000Z\r\nDTSTART:20261215T120000Z\r\nSUMMARY:In\r\n") +
      ev("UID:d\r\nRECURRENCE-ID:20261216T100000Z\r\nDTSTART:20270110T100000Z\r\nSUMMARY:Out\r\n")),
      e, 12);
  CHECK(n == 7);                                    // 14,15,15(In),17,18,19,20
  bool in = false, has16 = false;
  for (int i = 0; i < n; i++) {
    in |= !strcmp(e[i].summary, "In") && e[i].start == utc(2026, 12, 15, 12);
    has16 |= e[i].start == utc(2026, 12, 16, 10);
  }
  CHECK(in && !has16);
  // override whose master isn't in the file
  n = parse(wrap(ev("UID:orph\r\nRECURRENCE-ID:20261201T100000Z\r\nDTSTART:20261217T100000Z\r\nSUMMARY:Orphan\r\n")), e);
  CHECK(n == 1 && e[0].start == utc(2026, 12, 17, 10));
  // Weekly Wed meeting since 2024 with 40 past moved instances (Google writes one
  // VEVENT per override). This week's Wed Dec 16 is moved to Thu Dec 17: the
  // original Dec 16 must be hidden -> exactly one event.
  std::string body = ev("UID:wed\r\nDTSTART:20240103T100000Z\r\nRRULE:FREQ=WEEKLY;BYDAY=WE\r\nSUMMARY:Wed\r\n");
  for (int i = 0; i < 40; i++) {                    // Wednesdays from Jan 3 2024, moved +1h
    char b[200];
    const int64_t t = utc(2024, 1, 3, 10) + (int64_t)i * 7 * 86400;
    const int64_t dd = t / 86400;
    int64_t z = dd + 719468, era = z / 146097, doe = z - era * 146097;
    int64_t yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    int64_t doy = doe - (365 * yoe + yoe / 4 - yoe / 100), mp = (5 * doy + 2) / 153;
    int d2 = (int)(doy - (153 * mp + 2) / 5 + 1), m2 = (int)(mp < 10 ? mp + 3 : mp - 9);
    int y2 = (int)(yoe + era * 400 + (m2 <= 2));
    snprintf(b, sizeof(b), "UID:wed\r\nRECURRENCE-ID:%04d%02d%02dT100000Z\r\nDTSTART:%04d%02d%02dT110000Z\r\nSUMMARY:Wed moved\r\n",
             y2, m2, d2, y2, m2, d2);
    body += ev(b);
  }
  body += ev("UID:wed\r\nRECURRENCE-ID:20261216T100000Z\r\nDTSTART:20261217T100000Z\r\nSUMMARY:Wed (Thu)\r\n");
  n = parse(wrap(body), e);
  CHECK(n == 1);
  if (n != 1) printf("    n=%d: original Dec 16 not hidden (override table full)\n", n);
}

static void t_durations() {
  puts("DURATION, negative/zero, multi-day running at now");
  Event e[8];
  int n = parse(wrap(
      ev("UID:d1\r\nDTSTART:20261215T090000Z\r\nDURATION:PT1H30M\r\nSUMMARY:D1\r\n") +
      ev("UID:d2\r\nDTSTART:20261215T100000Z\r\nDURATION:-PT1H\r\nSUMMARY:Neg\r\n") +
      ev("UID:d3\r\nDTSTART:20261215T110000Z\r\nDURATION:PT0S\r\nSUMMARY:Zero\r\n") +
      ev("UID:d4\r\nDTSTART:20261212T100000Z\r\nDURATION:P3D\r\nSUMMARY:Conf\r\n") +
      ev("UID:d5\r\nDTSTART:20261212T100000Z\r\nDURATION:P1DT2H\r\nSUMMARY:Over\r\n")), e);
  // d5 ends Dec 13 12:00 -> over. Sorted: Conf (Dec 12), D1, Neg, Zero.
  CHECK(n == 4);
  CHECK(n == 4 && !strcmp(e[0].summary, "Conf") && e[0].end == utc(2026, 12, 15, 10));
  CHECK(n == 4 && e[1].end - e[1].start == 5400);
  CHECK(n == 4 && e[2].end == e[2].start && e[3].end == e[3].start);
  // Weekly Fri 18:00 + P3D (ends Mon 18:00): Fri Dec 11 instance is running at NOW.
  n = parse(wrap(ev("UID:wk\r\nDTSTART:20261106T180000Z\r\nDURATION:P3D\r\nRRULE:FREQ=WEEKLY\r\nSUMMARY:Wknd\r\n")), e);
  CHECK(n == 2);
  CHECK(n == 2 && e[0].start == utc(2026, 12, 11, 18) && e[1].start == utc(2026, 12, 18, 18));
}

static void t_line_endings_case() {
  puts("LF-only, CR-only, lowercase names, 1-byte chunks");
  Event e[8];
  const std::string crlf = wrap(
      ev("UID:a\r\nDTSTART:20261215T090000Z\r\nSUMMARY:Folded\r\n  title\r\n") +
      ev("UID:b\r\nDTSTART:20261216T090000Z\r\nRRULE:FREQ=DAILY;COUNT=2\r\nSUMMARY:R\r\n"));
  std::string lf, cr;
  for (char c : crlf) { if (c != '\r') lf += c; if (c != '\n') cr += c; }
  for (size_t chunk : {(size_t)0, (size_t)1}) {
    int n = parse(lf, e, 8, NOW, WEEK, nullptr, chunk);
    CHECK(n == 3 && !strcmp(e[0].summary, "Folded title"));
  }
  int n = parse(cr, e);
  CHECK(n == 3);                                    // old-Mac CR-only line endings
  // lowercase property names / params (RFC 5545 3.1: names are case-insensitive)
  n = parse(wrap(std::string(NY_TZ) + ev(
      "uid:l\r\ndtstart;tzid=America/New_York:20261215T090000\r\nDuration:PT1H\r\nsummary:Low\r\n")), e);
  CHECK(n == 1 && e[0].start == utc(2026, 12, 15, 14) && e[0].end - e[0].start == 3600 &&
        !strcmp(e[0].summary, "Low"));
  // lowercase component names and enumerated values
  n = parse("begin:vcalendar\r\nbegin:vevent\r\nuid:x\r\ndtstart:20261215T090000Z\r\n"
            "rrule:freq=daily;count=2\r\nsummary:all lower\r\nend:vevent\r\nend:vcalendar\r\n", e);
  CHECK(n == 2);
}

static void t_long_lines() {
  puts("very long SUMMARY / unknown lines don't break the next property");
  Event e[8];
  const std::string longSum(1000, 'S'), longDesc(5000, 'd');
  int n = parse(wrap(ev("UID:ls\r\nSUMMARY:" + longSum + "\r\nX-GOOGLE-LONG-PROPERTY-NAME:" + longDesc +
                        "\r\nDTSTART:20261215T090000Z\r\n")), e);
  CHECK(n == 1);
  CHECK(n == 1 && strlen(e[0].summary) == ical::SUMMARY_LEN - 1 && e[0].summary[0] == 'S');
}

static void t_structure() {
  puts("BEGIN without END, nested unknown components, VTODO ignored");
  Event e[8]; ical::Stats st;
  int n = parse(wrap(
      ev("UID:n\r\nSUMMARY:Right\r\nBEGIN:X-FOO\r\nBEGIN:X-BAR\r\nSUMMARY:Wrong\r\nDTSTART:20261220T090000Z\r\n"
         "END:X-BAR\r\nEND:X-FOO\r\nDTSTART:20261215T090000Z\r\n") +
      "BEGIN:VTODO\r\nUID:t\r\nDTSTART:20261216T090000Z\r\nSUMMARY:Todo\r\nBEGIN:VALARM\r\n"
      "TRIGGER:-PT5M\r\nEND:VALARM\r\nEND:VTODO\r\n"), e, 8, NOW, WEEK, &st);
  CHECK(n == 1 && !strcmp(e[0].summary, "Right") && e[0].start == utc(2026, 12, 15, 9));
  CHECK(st.complete);
  // A VEVENT missing its END:VEVENT must not swallow the rest of the calendar.
  n = parse(wrap("BEGIN:VEVENT\r\nUID:bad\r\nDTSTART:20261215T080000Z\r\nSUMMARY:Broken\r\n" +
                 ev("UID:ok1\r\nDTSTART:20261216T090000Z\r\nSUMMARY:After1\r\n") +
                 ev("UID:ok2\r\nDTSTART:20261217T090000Z\r\nSUMMARY:After2\r\n")), e, 8, NOW, WEEK, &st);
  bool a2 = false;
  for (int i = 0; i < n; i++) a2 |= !strcmp(e[i].summary, "After2");
  CHECK(a2);
  CHECK(st.complete);
}

static void t_mutation_fuzz() {
  puts("mutated / truncated valid feeds don't crash");
  const std::string base = wrap(std::string(NY_TZ) + SYD_TZ +
      ev("UID:a\r\nDTSTART;TZID=America/New_York:20261201T090000\r\nRRULE:FREQ=WEEKLY;INTERVAL=2;BYDAY=MO,FR;COUNT=30\r\n"
         "EXDATE;TZID=America/New_York:20261214T090000\r\nSUMMARY:A\r\n") +
      ev("UID:a\r\nRECURRENCE-ID;TZID=America/New_York:20261218T090000\r\nDTSTART:20261219T100000Z\r\nDURATION:PT1H\r\nSUMMARY:B\r\n") +
      ev("UID:c\r\nDTSTART;VALUE=DATE:20200229\r\nRRULE:FREQ=YEARLY;BYMONTH=2;BYMONTHDAY=-1\r\nSUMMARY:C\r\n"));
  srand(7);
  Event e[8];
  for (int it = 0; it < 3000; it++) {
    std::string s = base;
    const int muts = 1 + rand() % 8;
    for (int k = 0; k < muts; k++) {
      const size_t pos = rand() % s.size();
      switch (rand() % 4) {
        case 0: s[pos] = (char)(rand() % 256); break;
        case 1: s.erase(pos, 1 + rand() % 20); break;
        case 2: s.insert(pos, 1, ":;,=\r\n \"-0123456789TZ"[rand() % 22]); break;
        default: s.resize(pos); break;
      }
      if (s.empty()) s = "X";
    }
    parse(s, e, 8, NOW, WEEK, nullptr, 1 + rand() % 50);
  }
  CHECK(true);
}

int main() {
  t_simple(); t_allday(); t_text(); t_zones(); t_weekly(); t_weekly_interval_tz();
  t_monthly(); t_yearly(); t_count_until_exdate(); t_overrides(); t_unsupported();
  t_cap_and_sort(); t_big_stream(); t_garbage();
  t_weekly_interval_byday_newyear(); t_wkst_sunday(); t_monthly_last_day();
  t_yearly_thanksgiving_feb29(); t_count_byday(); t_until_variants(); t_future_series();
  t_dst_in_window(); t_dst_gap_overlap(); t_southern_and_quoted_tz(); t_exdate_more();
  t_exdate_many(); t_overrides_more(); t_durations(); t_line_endings_case(); t_long_lines();
  t_structure(); t_mutation_fuzz();
  printf("\n%d checks, %d failed\n", checks, failures);
  return failures ? 1 : 0;
}
