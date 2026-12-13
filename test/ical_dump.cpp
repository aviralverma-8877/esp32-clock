// Host tool: parse an .ics file like the clock does and print what it keeps.
//   g++ -std=gnu++11 -Isrc test/ical_dump.cpp src/ical.cpp -o ical_dump
//   ./ical_dump calendar.ics [days=7] [utc_offset_minutes=330]
#include "ical.h"
#include <stdio.h>
#include <stdlib.h>
#include <time.h>

static int g_off = 330;
static int64_t civil(int y, int m, int d) {
  y -= m <= 2;
  const int64_t era = (y >= 0 ? y : y - 399) / 400, yoe = y - era * 400;
  const int64_t doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
  return era * 146097 + yoe * 365 + yoe / 4 - yoe / 100 + doy - 719468;
}
static int64_t local(int y, int mo, int d, int h, int mi, int s) {
  return civil(y, mo, d) * 86400 + h * 3600 + mi * 60 + s - g_off * 60;
}
int main(int argc, char** argv) {
  if (argc < 2) { fprintf(stderr, "usage: %s file.ics [days] [utc_offset_min]\n", argv[0]); return 2; }
  const int days = argc > 2 ? atoi(argv[2]) : 7;
  if (argc > 3) g_off = atoi(argv[3]);
  FILE* f = fopen(argv[1], "rb");
  if (!f) { perror(argv[1]); return 1; }
  const int64_t now = (int64_t)time(nullptr);
  ical::Parser p(now, now + days * 86400LL, local);
  char buf[1460]; size_t n;
  while ((n = fread(buf, 1, sizeof(buf), f)) > 0) p.feed(buf, n);
  fclose(f);
  ical::Event ev[8];
  const int k = p.finish(ev, 8);
  const ical::Stats& st = p.stats();
  printf("%u KB, %u events, %u skipped (rrule), kept %d\n", st.bytes / 1024, st.events, st.skippedRule, k);
  for (int i = 0; i < k; i++) {
    time_t s = (time_t)(ev[i].start + g_off * 60); struct tm* t = gmtime(&s);
    printf("  %04d-%02d-%02d %02d:%02d  %-7s %4d min  %s\n", t->tm_year + 1900, t->tm_mon + 1, t->tm_mday,
           t->tm_hour, t->tm_min, ev[i].allDay ? "all-day" : "", (int)((ev[i].end - ev[i].start) / 60), ev[i].summary);
  }
}
