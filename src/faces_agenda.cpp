// ============================================================================
//  faces_agenda.cpp — clock + calendar screen (BOOT button): clock + date on
//  top, next calendar events listed below (Google Calendar via calendar.h).
//
//    14:30            SUN 13 DEC          <- time (7-segment font) + date
//    ------------------------------------
//    NOW    to 15:00   Standup            <- running event (cyan)
//    TODAY  16:00      Dentist
//    TMRW   ALL DAY    Holiday
//    TUE    09:30      Review with Sam
//
//  Each row / text item is repainted only when its content changes.
// ============================================================================
#include "faces_internal.h"
#include "calendar.h"

namespace faces {
namespace {

constexpr int LIST_Y0 = 66, LIST_Y1 = 238;           // event list area
constexpr int LABEL_X = 6, TEXT_X = 84, TEXT_W = 320 - TEXT_X - 6;
constexpr int LABEL_H = 34, ROW_GAP = 6, MAX_LINES = 3;
constexpr int LINE_CAP = ical::SUMMARY_LEN + 4;

String   pvClock, pvAmPm, pvDate, pvStatus;
uint32_t pvList = 0;
uint32_t pvMsg = 0;
bool     drawn = false, pvMsgMode = false;

uint32_t hashOf(const char* s, uint32_t h = 2166136261u) {
  for (; *s; s++) { h ^= (uint8_t)*s; h *= 16777619u; }
  return h;
}

// Shorten `s` with "..." until it fits `maxW` px in `font`.
void fitText(char* s, size_t cap, int maxW, uint8_t font) {
  if (tft.textWidth(s, font) <= maxW) return;
  size_t n = strlen(s);
  char tmp[64];
  while (n > 0) {
    s[--n] = 0;
    while (n > 0 && s[n - 1] == ' ') s[--n] = 0;
    snprintf(tmp, sizeof(tmp), "%s...", s);
    if (tft.textWidth(tmp, font) <= maxW) break;
  }
  strncpy(s, tmp, cap - 1); s[cap - 1] = 0;
}

time_t localMidnight(time_t t) {
  struct tm l; localtime_r(&t, &l);
  l.tm_hour = l.tm_min = l.tm_sec = 0; l.tm_isdst = -1;
  return mktime(&l);
}

void fmtTime(char* out, size_t n, time_t t, bool use24h) {
  struct tm l; localtime_r(&t, &l);
  if (use24h) { snprintf(out, n, "%02d:%02d", l.tm_hour, l.tm_min); return; }
  int h = l.tm_hour % 12; if (!h) h = 12;
  snprintf(out, n, "%d:%02d %s", h, l.tm_min, l.tm_hour >= 12 ? "PM" : "AM");
}

void text(const char* s, int x, int y, uint8_t font, uint16_t fg, int pad, uint8_t datum = TL_DATUM) {
  tft.setTextSize(1);
  tft.setTextDatum(datum);
  tft.setTextPadding(pad);
  tft.setTextColor(fg, COL_BG);
  tft.drawString(*s ? s : " ", x, y, font);
  tft.setTextPadding(0);
  tft.setTextDatum(TL_DATUM);
}

void header(const struct tm& lt, const ClockState& st) {
  char clk[8] = "--:--", ampm[3] = "", date[20] = "";
  if (st.timeValid) {
    int h = lt.tm_hour;
    if (!st.use24h) { strcpy(ampm, h >= 12 ? "PM" : "AM"); h %= 12; if (!h) h = 12; }
    snprintf(clk, sizeof(clk), st.use24h ? "%02d:%02d" : "%d:%02d", h, lt.tm_min);
    snprintf(date, sizeof(date), "%s %d %s", DOW[lt.tm_wday], lt.tm_mday, MON[lt.tm_mon]);
  }
  // Layout (x): clock 6..146 (widest "12:59" in font 7 is 140 px), AM/PM
  // 148..174 at the top (beside the status line, above the date), date
  // right-aligned at 316 and up to ~148 px wide (y 32..58), so none overlap.
  const String night = st.night ? "n" : "d";
  if (pvClock != String(clk) + night) {
    pvClock = String(clk) + night;
    text(clk, 6, 8, 7, st.night ? COL_TIME_DIM : COL_TIME, 140);
  }
  if (pvAmPm != ampm) {
    pvAmPm = ampm;
    text(ampm, 148, 8, 2, COL_MUTED, 26);
  }
  if (pvDate != String(date) + night) {
    pvDate = String(date) + night;
    text(date, 316, 32, 4, st.night ? dim565(COL_WARN) : COL_WARN, 150, TR_DATUM);
  }
  // download status, small, left of the GPS icon: 16 chars x 6 px = 178..274
  const cal::Snapshot& c = *st.cal;
  String s = c.configured ? String(c.status) : String("");
  const bool err = s.length() && !s.startsWith("Updated");
  if (pvStatus != s) {
    pvStatus = s;
    char b[17]; strncpy(b, s.c_str(), sizeof(b) - 1); b[sizeof(b) - 1] = 0;
    text(b, 178, 10, 1, err ? COL_WARN : COL_MUTED, 98);
  }
}

void message(const char* l1, const char* l2, const char* l3) {
  const uint32_t key = hashOf(l3, hashOf(l2, hashOf(l1)));
  if (pvMsgMode && key == pvMsg) return;
  tft.fillRect(0, LIST_Y0, 320, LIST_Y1 - LIST_Y0, COL_BG);
  pvMsgMode = true; pvMsg = key; pvList = 0;
  text(l1, 160, LIST_Y0 + 30, 4, COL_DATE, 0, TC_DATUM);
  text(l2, 160, LIST_Y0 + 72, 2, COL_MUTED, 0, TC_DATUM);
  text(l3, 160, LIST_Y0 + 92, 2, COL_MUTED, 0, TC_DATUM);
}

// Word-wrap `s` into at most MAX_LINES lines of TEXT_W px in font 2.
// Anything that still doesn't fit ends the last line with "...".
int wrap(const char* s, char lines[MAX_LINES][LINE_CAP]) {
  int n = 0;
  const char* p = s;
  char buf[LINE_CAP];
  while (*p && n < MAX_LINES) {
    while (*p == ' ') p++;
    const int len = strlen(p);
    int best = 0, brk = 0;
    for (int k = 1; k <= len; k++) {
      memcpy(buf, p, k); buf[k] = 0;
      if (tft.textWidth(buf, 2) > TEXT_W) break;
      best = k;
      if (p[k] == ' ' || p[k] == 0) brk = k;
    }
    const int take = best == len ? len : (brk ? brk : (best ? best : 1));
    memcpy(lines[n], p, take); lines[n][take] = 0;
    n++; p += take;
  }
  while (*p == ' ') p++;
  if (*p && n) {                                   // didn't fit in MAX_LINES
    char& last = lines[n - 1][0];
    char tmp[LINE_CAP + 4];
    snprintf(tmp, sizeof(tmp), "%s %s", &last, p);  // re-fit the remainder with "..."
    fitText(tmp, sizeof(tmp), TEXT_W, 2);
    strncpy(lines[n - 1], tmp, LINE_CAP - 1); lines[n - 1][LINE_CAP - 1] = 0;
  }
  return n;
}

}  // namespace

void resetAgenda() {
  pvClock = pvAmPm = pvDate = pvStatus = "\x01";
  pvList = 0; pvMsg = 0; pvMsgMode = false; drawn = false;
}

void renderAgenda(const struct tm& lt, const ClockState& st) {
  if (!drawn) { drawn = true; tft.drawFastHLine(6, 60, 308, 0x2945); }
  header(lt, st);
  const cal::Snapshot& c = *st.cal;

  if (!c.configured) { message("No calendar yet", "Hold BTN2 and paste your Google", "Calendar's secret iCal address"); return; }
  // (BOOT returns to the clock face)
  if (!c.loaded)     { message("Loading calendar...", c.status, ""); return; }
  if (!st.timeValid) { message("Waiting for the time...", "", ""); return; }

  // Upcoming or running events, in order, with their labels.
  struct Row { char day[8], when[16]; const char* sum; uint16_t labelCol, sumCol; };
  Row rows[CAL_MAX_EVENTS];
  int n = 0;
  const time_t today = localMidnight(st.now);
  uint32_t key = 2166136261u ^ (st.night ? 7 : 0) ^ (st.use24h ? 11 : 0);
  for (int i = 0; i < c.n; i++) {
    const ical::Event& e = c.ev[i];
    const bool over = e.end > e.start ? e.end <= st.now : e.start < st.now;
    if (over) continue;
    Row& r = rows[n++];
    r.labelCol = COL_MUTED; r.sumCol = 0xC618;
    r.day[0] = r.when[0] = 0;
    r.sum = e.summary[0] ? e.summary : "(no title)";
    if (e.start <= st.now) {                       // running now
      strcpy(r.day, "NOW");
      if (e.allDay) strcpy(r.when, "ALL DAY");
      else { char t[12]; fmtTime(t, sizeof(t), (time_t)e.end, st.use24h); snprintf(r.when, sizeof(r.when), "to %s", t); }
      r.labelCol = r.sumCol = COL_TIME;
    } else {
      const long dd = (long)((localMidnight((time_t)e.start) - today + 43200) / 86400);
      if (dd == 0)      { strcpy(r.day, "TODAY"); r.labelCol = COL_WARN; r.sumCol = COL_DATE; }
      else if (dd == 1) strcpy(r.day, "TMRW");
      else { struct tm l; time_t s0 = (time_t)e.start; localtime_r(&s0, &l); strcpy(r.day, DOW[l.tm_wday]); }
      if (e.allDay) strcpy(r.when, "ALL DAY");
      else fmtTime(r.when, sizeof(r.when), (time_t)e.start, st.use24h);
    }
    if (st.night) { r.labelCol = dim565(r.labelCol); r.sumCol = dim565(r.sumCol); }
    key = hashOf(r.sum, hashOf(r.when, hashOf(r.day, key))) ^ (r.labelCol * 31u + r.sumCol);
  }
  if (n == 0) { message("Nothing planned", "No events in the next 7 days", ""); return; }
  if (!pvMsgMode && key == pvList) return;         // nothing changed
  pvList = key; pvMsgMode = false;

  // Lay out: a title that fits one line uses font 4; longer titles wrap over
  // up to 3 lines of font 2. Rows take the height they need; stop when full.
  tft.fillRect(0, LIST_Y0, 320, LIST_Y1 - LIST_Y0, COL_BG);
  int y = LIST_Y0 + 2;
  for (int i = 0; i < n; i++) {
    const Row& r = rows[i];
    char lines[MAX_LINES][LINE_CAP];
    int nl = 0; uint8_t font = 4; int lineH = 26;
    if (tft.textWidth(r.sum, 4) <= TEXT_W) { strncpy(lines[0], r.sum, LINE_CAP - 1); lines[0][LINE_CAP - 1] = 0; nl = 1; }
    else { nl = wrap(r.sum, lines); font = 2; lineH = 16; }
    const int h = max(LABEL_H, nl * lineH + 2);
    if (i > 0 && y + h > LIST_Y1) break;           // no room for this one
    text(r.day, LABEL_X, y, 2, r.labelCol, 0);
    text(r.when, LABEL_X, y + 16, 2, COL_MUTED, 0);
    const int ty = font == 4 ? y + 4 : y + 1;
    for (int k = 0; k < nl; k++) text(lines[k], TEXT_X, ty + k * lineH, font, r.sumCol, 0);
    y += h + ROW_GAP;
    if (i + 1 < n && y - ROW_GAP / 2 < LIST_Y1) tft.drawFastHLine(TEXT_X, y - ROW_GAP / 2 - 1, TEXT_W, 0x18E3);
  }
}

}  // namespace faces
