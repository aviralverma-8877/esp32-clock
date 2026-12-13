// ============================================================================
//  ical.cpp — streaming iCalendar parser (see ical.h).
//
//  Times are handled in two domains:
//    "wall" seconds  — a local calendar date/time packed as days*86400+tod,
//                      used for recurrence maths (DST-correct);
//    UTC seconds     — after converting with the event's zone.
// ============================================================================
#include "ical.h"

#include <ctype.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

namespace ical {
namespace {

constexpr int LINE_MAX_LEN = 320;   // longest kept logical line (rest truncated)
constexpr int NAME_MAX_LEN = 16;    // property names longer than this are ignored
constexpr int MAX_ZONES = 4;
constexpr int MAX_EXDATE = 12;
constexpr int MAX_CANDS = 24;       // more than we output, so overrides can't starve it
constexpr int MAX_OVR = 32;
constexpr int ITER_CAP = 4000;      // recurrence periods walked per event
constexpr int64_t DAY = 86400;
// EXDATEs / RECURRENCE-IDs earlier than now - PAST_PAD can't hide anything we
// keep (no instance that long is still running), so they aren't stored: a
// years-old series can have hundreds of them and the tables are small.
constexpr int64_t PAST_PAD = 32 * DAY;
constexpr int64_t FAR_FUTURE = INT64_C(0x7FFFFFFFFFFF);

// ---------------------------------------------------------------- dates ---
int64_t floorDiv(int64_t a, int64_t b) { int64_t q = a / b; return (a % b && ((a < 0) != (b < 0))) ? q - 1 : q; }

// Days since 1970-01-01 for a proleptic Gregorian date (H. Hinnant).
int64_t daysFromCivil(int y, int m, int d) {
  y -= m <= 2;
  const int64_t era = (y >= 0 ? y : y - 399) / 400;
  const int64_t yoe = y - era * 400;
  const int64_t doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
  const int64_t doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
  return era * 146097 + doe - 719468;
}
void civilFromDays(int64_t z, int& y, int& m, int& d) {
  z += 719468;
  const int64_t era = (z >= 0 ? z : z - 146096) / 146097;
  const int64_t doe = z - era * 146097;
  const int64_t yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
  const int64_t doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
  const int64_t mp = (5 * doy + 2) / 153;
  d = (int)(doy - (153 * mp + 2) / 5 + 1);
  m = (int)(mp < 10 ? mp + 3 : mp - 9);
  y = (int)(yoe + era * 400 + (m <= 2));
}
int weekday(int64_t days) { return (int)(((days + 4) % 7 + 7) % 7); }   // 0 = Sunday
bool leap(int y) { return (y % 4 == 0 && y % 100 != 0) || y % 400 == 0; }
int daysInMonth(int y, int m) {
  static const int dm[12] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
  return m == 2 && leap(y) ? 29 : dm[m - 1];
}
// Day of month of the nth weekday (nth 1..5, or -1..-5 from the end); 0 if none.
int nthWeekday(int y, int m, int nth, int wd) {
  const int dim = daysInMonth(y, m);
  if (nth > 0) {
    const int first = weekday(daysFromCivil(y, m, 1));
    const int d = 1 + (wd - first + 7) % 7 + (nth - 1) * 7;
    return d <= dim ? d : 0;
  }
  const int last = weekday(daysFromCivil(y, m, dim));
  const int d = dim - (last - wd + 7) % 7 + (nth + 1) * 7;
  return d >= 1 ? d : 0;
}

int wdCode(const char* s) {   // "SU".."SA" (any case) -> 0..6, -1 if unknown
  static const char* const k[7] = {"SU", "MO", "TU", "WE", "TH", "FR", "SA"};
  const char a = (char)toupper((unsigned char)s[0]), b = a ? (char)toupper((unsigned char)s[1]) : 0;
  for (int i = 0; i < 7; i++) if (a == k[i][0] && b == k[i][1]) return i;
  return -1;
}

bool digits(const char* s, int n, int& out) {
  out = 0;
  for (int i = 0; i < n; i++) {
    if (!isdigit((unsigned char)s[i])) return false;
    out = out * 10 + (s[i] - '0');
  }
  return true;
}

uint32_t fnv1a(const char* s) {
  uint32_t h = 2166136261u;
  for (; *s; s++) { h ^= (uint8_t)*s; h *= 16777619u; }
  return h;
}

// ---------------------------------------------------------------- types ---
struct DT {                 // a parsed DATE or DATE-TIME
  int64_t wall = 0;         // wall seconds (or UTC seconds when utc)
  int8_t  zone = -1;        // VTIMEZONE index, -1 = floating / clock's zone
  bool    utc = false, date = false, valid = false;
};

struct ZoneRule { int month = 0, nth = 0, wday = 0, sec = 0; bool valid = false; };
struct Zone {
  char id[32] = "";
  int stdOff = 0, dstOff = 0;
  bool hasStd = false, hasDst = false;
  ZoneRule toStd, toDst;
};

struct Rule {
  char freq = 0;            // 'D' 'W' 'M' 'Y'
  int interval = 1, count = 0, byMonth = 0;
  int wkst = 1;             // week start, 0 = Sunday (RFC default Monday)
  DT until;
  int nBy = 0; int8_t byWd[7] = {0}, byNth[7] = {0};
  int nMd = 0; int8_t byMd[8] = {0};
  bool bad = false;
};

struct Cand {
  int64_t start, end; uint32_t uid; bool allDay, override; char summary[SUMMARY_LEN];
};
struct Ovr { uint32_t uid; int64_t start; };

enum Comp { C_NONE, C_EVENT, C_TZ, C_TZSTD, C_TZDST };

}  // namespace

// ============================================================================
struct Parser::Impl {
  int64_t now, windowEnd;
  LocalToUtc localToUtc;
  Stats stats;

  // line assembly
  char line[LINE_MAX_LEN];
  int  len = 0;
  bool skip = false, nameDone = false, pendingEol = false, lastCR = false;

  // component state
  Comp comp = C_NONE;
  int  nest = 0;            // depth inside sub-components we ignore (VALARM...)

  Zone zones[MAX_ZONES]; int nZones = 0;
  Zone zt;                  // VTIMEZONE being parsed
  struct { int off = 0; ZoneRule rule; int sec = 0; bool hasRule = false; } tzc;

  struct {
    DT start, end, recurId;
    bool hasEnd, hasDur, hasRule, hasRecur, cancelled;
    int64_t dur;
    Rule rule;
    int nEx; int64_t ex[MAX_EXDATE];
    uint32_t uid;
    char summary[SUMMARY_LEN];
  } cur;

  Cand cands[MAX_CANDS]; int nCands = 0;
  Ovr  ovr[MAX_OVR];     int nOvr = 0;

  Impl(int64_t n, int64_t w, LocalToUtc f) : now(n), windowEnd(w), localToUtc(f) {}

  // ------------------------------------------------------------ bytes ----
  static bool interesting(const char* n) {
    static const char* const k[] = {"BEGIN", "END", "DTSTART", "DTEND", "DURATION",
                                    "SUMMARY", "RRULE", "EXDATE", "RECURRENCE-ID",
                                    "UID", "STATUS", "TZID", "TZOFFSETTO"};
    for (const char* s : k) if (!strcmp(n, s)) return true;
    return false;
  }

  void byte(char c) {
    // CRLF, LF and CR-only (old Mac) all end a line
    if (c == '\n' && lastCR) { lastCR = false; return; }   // LF of a CRLF
    lastCR = c == '\r';
    if (pendingEol) {
      pendingEol = false;
      if (c == ' ' || c == '\t') return;    // folded line: drop the fold marker
      endLine();
    }
    if (c == '\n' || c == '\r') { pendingEol = true; return; }
    if (skip) return;
    if (!nameDone) {
      if (c == ';' || c == ':') {
        nameDone = true;
        line[len] = 0;
        if (!interesting(line)) { skip = true; return; }
      } else if (len >= NAME_MAX_LEN) {
        skip = true; return;
      } else {
        c = (char)toupper((unsigned char)c);
      }
    }
    if (len < LINE_MAX_LEN - 1 || flushList()) line[len++] = c;
  }

  // A full buffer holding an EXDATE line (Google can write hundreds of values
  // on one line): hand the complete values over now and keep the header plus
  // the unfinished value, so nothing is lost to truncation. False if it can't.
  bool flushList() {
    if (strncmp(line, "EXDATE", 6) || (line[6] != ';' && line[6] != ':')) return false;
    line[len] = 0;
    char* colon = nullptr; bool q = false;
    for (char* p = line; *p; p++) {
      if (*p == '"') q = !q;
      else if (*p == ':' && !q) { colon = p; break; }
    }
    if (!colon) return false;
    char* comma = strrchr(colon, ',');
    if (!comma) return false;
    const int head = (int)(colon + 1 - line);
    const int keep = len - (int)(comma + 1 - line);
    *comma = 0; len = (int)(comma - line);
    processLine();                        // only writes '\0's up to the comma
    *colon = ':';
    memmove(line + head, comma + 1, keep);
    len = head + keep;
    return len < LINE_MAX_LEN - 1;
  }

  void endLine() {
    if (!skip && nameDone && len) { line[len] = 0; processLine(); }
    len = 0; skip = false; nameDone = false;
  }

  // ------------------------------------------------------- conversion ----
  int findZone(const char* id) const {
    for (int i = 0; i < nZones; i++) if (!strcmp(zones[i].id, id)) return i;
    return -1;
  }

  static int64_t transition(int y, const ZoneRule& r) {
    const int d = nthWeekday(y, r.month, r.nth, r.wday);
    return daysFromCivil(y, r.month, d ? d : 1) * DAY + r.sec;
  }

  int zoneOffset(const Zone& z, int64_t wall) const {
    if (!(z.hasStd && z.hasDst && z.toStd.valid && z.toDst.valid))
      return z.hasStd ? z.stdOff : z.dstOff;
    int y, m, d; civilFromDays(floorDiv(wall, DAY), y, m, d);
    // RFC 5545 3.3.5: a time in the spring-forward gap uses the offset from
    // before the gap, so the switch happens `gap` later in wall time.
    const int64_t dst = transition(y, z.toDst) + (z.dstOff > z.stdOff ? z.dstOff - z.stdOff : 0);
    const int64_t std = transition(y, z.toStd) + (z.stdOff > z.dstOff ? z.stdOff - z.dstOff : 0);
    const bool inDst = dst < std ? (wall >= dst && wall < std) : !(wall >= std && wall < dst);
    return inDst ? z.dstOff : z.stdOff;
  }

  // UTC seconds for wall time `wall` interpreted like `kind` (utc/zone/floating).
  int64_t toUtc(const DT& kind, int64_t wall) const {
    if (kind.utc) return wall;
    if (kind.zone >= 0) return wall - zoneOffset(zones[kind.zone], wall);
    int y, m, d; const int64_t days = floorDiv(wall, DAY); civilFromDays(days, y, m, d);
    const int tod = (int)(wall - days * DAY);
    return localToUtc(y, m, d, tod / 3600, tod / 60 % 60, tod % 60);
  }
  int64_t toUtc(const DT& t) const { return toUtc(t, t.wall); }

  // --------------------------------------------------------- values -----
  // Returns the value of parameter `key` (e.g. TZID) from ";A=1;B=2", or false.
  static bool param(const char* params, const char* key, char* out, size_t n) {
    const size_t kl = strlen(key);
    for (const char* p = params; (p = strchr(p, ';')) != nullptr;) {
      p++;
      if (strncasecmp(p, key, kl) == 0 && p[kl] == '=') {
        const char* v = p + kl + 1;
        bool q = *v == '"'; if (q) v++;
        size_t i = 0;
        while (*v && i + 1 < n && (q ? *v != '"' : *v != ';')) out[i++] = *v++;
        out[i] = 0;
        return true;
      }
    }
    return false;
  }

  DT parseDT(const char* v, const char* params) const {
    DT r;
    int y, mo, d, h = 0, mi = 0, s = 0;
    if (!digits(v, 4, y) || !digits(v + 4, 2, mo) || !digits(v + 6, 2, d)) return r;
    if (mo < 1 || mo > 12 || d < 1 || d > 31) return r;
    char val[12];
    r.date = param(params, "VALUE", val, sizeof(val)) && !strcasecmp(val, "DATE");
    if (v[8] == 'T' || v[8] == 't') {
      if (!digits(v + 9, 2, h) || !digits(v + 11, 2, mi) || !digits(v + 13, 2, s)) return r;
      r.utc = v[15] == 'Z' || v[15] == 'z';
      r.date = false;
    } else {
      r.date = true;
    }
    char tz[32];
    if (!r.utc && param(params, "TZID", tz, sizeof(tz))) r.zone = (int8_t)findZone(tz);
    r.wall = daysFromCivil(y, mo, d) * DAY + h * 3600 + mi * 60 + s;
    r.valid = true;
    return r;
  }

  static bool parseDuration(const char* v, int64_t& out) {
    int sign = 1;
    if (*v == '+' || *v == '-') { if (*v == '-') sign = -1; v++; }
    if (*v++ != 'P') return false;
    int64_t total = 0, num = 0; bool any = false;
    for (; *v; v++) {
      if (isdigit((unsigned char)*v)) { num = num * 10 + (*v - '0'); any = true; continue; }
      switch (*v) {
        case 'W': total += num * 7 * DAY; break;
        case 'D': total += num * DAY; break;
        case 'H': total += num * 3600; break;
        case 'M': total += num * 60; break;
        case 'S': total += num; break;
        case 'T': break;
        default: return false;
      }
      num = 0;
    }
    out = sign * total;
    return any;
  }

  // "-1SU" / "2TU" / "MO" -> nth, weekday
  static bool parseByDay(const char* s, int& nth, int& wd) {
    int sign = 1; nth = 0;
    if (*s == '+' || *s == '-') { if (*s == '-') sign = -1; s++; }
    while (isdigit((unsigned char)*s)) nth = nth * 10 + (*s++ - '0');
    nth *= sign;
    wd = wdCode(s);
    return wd >= 0 && nth >= -5 && nth <= 5;
  }

  void parseRule(char* v, Rule& r) const {
    r = Rule();
    for (char* part = v; part && *part;) {
      char* semi = strchr(part, ';');
      if (semi) *semi = 0;
      char* next = semi ? semi + 1 : nullptr;
      char* eq = strchr(part, '=');
      if (!eq) { part = next; continue; }
      *eq = 0; const char* key = part; char* val = eq + 1;
      part = next;
      if (!strcasecmp(key, "FREQ")) {
        if      (!strcasecmp(val, "DAILY"))   r.freq = 'D';
        else if (!strcasecmp(val, "WEEKLY"))  r.freq = 'W';
        else if (!strcasecmp(val, "MONTHLY")) r.freq = 'M';
        else if (!strcasecmp(val, "YEARLY"))  r.freq = 'Y';
        else r.bad = true;
      } else if (!strcasecmp(key, "INTERVAL")) {
        r.interval = atoi(val); if (r.interval < 1) r.interval = 1;
      } else if (!strcasecmp(key, "COUNT")) {
        r.count = atoi(val); if (r.count < 1) r.bad = true;
      } else if (!strcasecmp(key, "UNTIL")) {
        r.until = parseDT(val, "");
      } else if (!strcasecmp(key, "BYDAY")) {
        for (char* t = val; t && *t;) {
          char* comma = strchr(t, ','); if (comma) *comma = 0;
          int nth, wd;
          if (r.nBy < 7 && parseByDay(t, nth, wd)) { r.byWd[r.nBy] = wd; r.byNth[r.nBy++] = nth; }
          else r.bad = true;
          t = comma ? comma + 1 : nullptr;
        }
      } else if (!strcasecmp(key, "BYMONTHDAY")) {
        for (char* t = val; t && *t;) {
          char* comma = strchr(t, ','); if (comma) *comma = 0;
          const int md = atoi(t);
          if (r.nMd < 8 && md != 0 && md >= -31 && md <= 31) r.byMd[r.nMd++] = md;
          else r.bad = true;
          t = comma ? comma + 1 : nullptr;
        }
      } else if (!strcasecmp(key, "BYMONTH")) {
        if (strchr(val, ',')) r.bad = true;           // one month only
        r.byMonth = atoi(val);
        if (r.byMonth < 1 || r.byMonth > 12) r.bad = true;
      } else if (!strcasecmp(key, "WKST")) {
        r.wkst = wdCode(val);
        if (r.wkst < 0 || val[2]) r.bad = true;
      } else {
        r.bad = true;                                  // BYSETPOS, BYHOUR, ...
      }
    }
    if (!r.freq) r.bad = true;
    if (r.freq == 'Y' && r.nBy && !r.byMonth) r.bad = true;   // "20th Monday of year"
    if (r.freq == 'W' || r.freq == 'D')
      for (int i = 0; i < r.nBy; i++) if (r.byNth[i]) r.bad = true;
  }

  static void copySummary(char* dst, const char* v) {
    int o = 0;
    for (const unsigned char* p = (const unsigned char*)v; *p && o < SUMMARY_LEN - 1; p++) {
      unsigned char c = *p;
      if (c == '\\' && p[1]) {
        c = *++p;
        if (c == 'n' || c == 'N') c = ' ';
      } else if (c >= 0x80) {                // UTF-8: one '?' per character
        if ((c & 0xC0) == 0x80) continue;    // continuation byte
        c = '?';
      }
      if (c < 0x20) c = ' ';
      dst[o++] = (char)c;
    }
    while (o > 0 && dst[o - 1] == ' ') o--;
    dst[o] = 0;
  }

  // --------------------------------------------------------- lines ------
  void processLine() {
    // split NAME[;params]:value — the first ':' outside quotes
    char* colon = nullptr; bool q = false;
    for (char* p = line; *p; p++) {
      if (*p == '"') q = !q;
      else if (*p == ':' && !q) { colon = p; break; }
    }
    if (!colon) return;
    *colon = 0;
    char* value = colon + 1;
    char* params = strchr(line, ';');
    char empty[1] = "";
    char nameBuf[NAME_MAX_LEN + 1];
    {
      const size_t nl = params ? (size_t)(params - line) : strlen(line);
      memcpy(nameBuf, line, nl); nameBuf[nl] = 0;
    }
    if (!params) params = empty;
    const char* name = nameBuf;

    if (!strcmp(name, "BEGIN")) { begin(value); return; }
    if (!strcmp(name, "END"))   { end(value);   return; }
    if (nest) return;

    switch (comp) {
      case C_TZ:
        if (!strcmp(name, "TZID")) { strncpy(zt.id, value, sizeof(zt.id) - 1); zt.id[sizeof(zt.id) - 1] = 0; }
        break;
      case C_TZSTD:
      case C_TZDST:
        if (!strcmp(name, "TZOFFSETTO")) {
          // +HHMM[SS] / -HHMM
          const int sign = value[0] == '-' ? -1 : 1;
          int hh = 0, mm = 0;
          if (digits(value + 1, 2, hh) && digits(value + 3, 2, mm)) tzc.off = sign * (hh * 3600 + mm * 60);
        } else if (!strcmp(name, "DTSTART")) {
          DT t = parseDT(value, "");
          if (t.valid) tzc.sec = (int)(t.wall - floorDiv(t.wall, DAY) * DAY);
        } else if (!strcmp(name, "RRULE")) {
          Rule r; parseRule(value, r);
          if (r.freq == 'Y' && r.byMonth && r.nBy == 1 && r.byNth[0]) {
            tzc.rule.month = r.byMonth; tzc.rule.nth = r.byNth[0]; tzc.rule.wday = r.byWd[0];
            tzc.hasRule = true;
          }
        }
        break;
      case C_EVENT:
        eventProp(name, params, value);
        break;
      default:
        break;
    }
  }

  void begin(const char* v) {
    if (comp == C_EVENT && !strcasecmp(v, "VEVENT")) {
      // the previous VEVENT never ended: drop it rather than swallow the rest
      nest = 0;
      cur = decltype(cur)();
      return;
    }
    if (nest || comp == C_EVENT || comp == C_TZSTD || comp == C_TZDST) { nest++; return; }
    if (comp == C_TZ) {
      if (!strcasecmp(v, "STANDARD") || !strcasecmp(v, "DAYLIGHT")) {
        comp = toupper((unsigned char)v[0]) == 'S' ? C_TZSTD : C_TZDST;
        tzc = decltype(tzc)();
      } else {
        nest++;
      }
      return;
    }
    if (!strcasecmp(v, "VEVENT")) {
      comp = C_EVENT;
      cur = decltype(cur)();
    } else if (!strcasecmp(v, "VTIMEZONE")) {
      comp = C_TZ;
      zt = Zone();
    }
  }

  void end(const char* v) {
    if (!strcasecmp(v, "VCALENDAR")) {       // even after an unterminated component
      stats.complete = true; comp = C_NONE; nest = 0;
      return;
    }
    if (nest) { nest--; return; }
    if (comp == C_EVENT && !strcasecmp(v, "VEVENT")) {
      finishEvent(); comp = C_NONE;
    } else if ((comp == C_TZSTD || comp == C_TZDST) && (!strcasecmp(v, "STANDARD") || !strcasecmp(v, "DAYLIGHT"))) {
      const bool isStd = comp == C_TZSTD;
      bool& has = isStd ? zt.hasStd : zt.hasDst;
      ZoneRule& rule = isStd ? zt.toStd : zt.toDst;
      if (!has || tzc.hasRule || !rule.valid) {          // prefer blocks with a rule
        (isStd ? zt.stdOff : zt.dstOff) = tzc.off;
        rule = tzc.rule; rule.sec = tzc.sec; rule.valid = tzc.hasRule;
        has = true;
      }
      comp = C_TZ;
    } else if (comp == C_TZ && !strcasecmp(v, "VTIMEZONE")) {
      if (nZones < MAX_ZONES && zt.id[0] && findZone(zt.id) < 0) zones[nZones++] = zt;
      comp = C_NONE;
    }
  }

  void eventProp(const char* name, const char* params, char* value) {
    if (!strcmp(name, "DTSTART")) {
      cur.start = parseDT(value, params);
    } else if (!strcmp(name, "DTEND")) {
      cur.end = parseDT(value, params); cur.hasEnd = cur.end.valid;
    } else if (!strcmp(name, "DURATION")) {
      cur.hasDur = parseDuration(value, cur.dur);
    } else if (!strcmp(name, "SUMMARY")) {
      copySummary(cur.summary, value);
    } else if (!strcmp(name, "UID")) {
      cur.uid = fnv1a(value);
    } else if (!strcmp(name, "STATUS")) {
      cur.cancelled = !strcasecmp(value, "CANCELLED");
    } else if (!strcmp(name, "RRULE")) {
      parseRule(value, cur.rule); cur.hasRule = true;
    } else if (!strcmp(name, "RECURRENCE-ID")) {
      cur.recurId = parseDT(value, params); cur.hasRecur = cur.recurId.valid;
    } else if (!strcmp(name, "EXDATE")) {
      for (char* t = value; t && *t;) {
        char* comma = strchr(t, ','); if (comma) *comma = 0;
        DT x = parseDT(t, params);
        if (x.valid && cur.nEx < MAX_EXDATE) {
          const int64_t u = toUtc(x);
          if (u >= now - PAST_PAD && u < windowEnd) cur.ex[cur.nEx++] = u;   // see PAST_PAD
        }
        t = comma ? comma + 1 : nullptr;
      }
    }
  }

  // --------------------------------------------------------- events -----
  void addCand(int64_t start, int64_t end, bool allDay, bool isOverride) {
    if (end > start ? end <= now : start < now) return;   // already over
    if (start >= windowEnd) return;
    if (nCands == MAX_CANDS && start >= cands[MAX_CANDS - 1].start) return;
    int i = nCands < MAX_CANDS ? nCands++ : MAX_CANDS - 1;
    while (i > 0 && cands[i - 1].start > start) { cands[i] = cands[i - 1]; i--; }
    Cand& c = cands[i];
    c.start = start; c.end = end; c.uid = cur.uid; c.allDay = allDay; c.override = isOverride;
    memcpy(c.summary, cur.summary, SUMMARY_LEN);
  }

  void addOverride(uint32_t uid, int64_t start) {
    // only originals that could be a kept instance matter (see PAST_PAD)
    if (start < now - PAST_PAD || start >= windowEnd) return;
    if (nOvr < MAX_OVR) ovr[nOvr++] = {uid, start};
  }

  bool excluded(int64_t utc) const {
    for (int i = 0; i < cur.nEx; i++) if (cur.ex[i] == utc) return true;
    return false;
  }

  void finishEvent() {
    stats.events++;
    if (!cur.start.valid) return;
    const bool allDay = cur.start.date;
    const int64_t s = toUtc(cur.start);
    int64_t dur;
    if (cur.hasEnd)      dur = allDay ? cur.end.wall - cur.start.wall : toUtc(cur.end) - s;
    else if (cur.hasDur) dur = cur.dur;
    else                 dur = allDay ? DAY : 0;
    if (dur < 0) dur = 0;

    if (cur.hasRecur) {                          // a moved / cancelled instance
      addOverride(cur.uid, toUtc(cur.recurId));
      if (!cur.cancelled) addCand(s, s + dur, allDay, true);
      return;
    }
    if (cur.cancelled) return;
    if (!cur.hasRule) { addCand(s, s + dur, allDay, false); return; }
    if (cur.rule.bad) { stats.skippedRule++; return; }
    if (!expand(dur, allDay)) stats.skippedRule++;
  }

  // Sorted, unique days of month for a MONTHLY/YEARLY period.
  int monthDays(int y, int m, int defDay, int* out) const {
    const Rule& r = cur.rule;
    const int dim = daysInMonth(y, m);
    bool mark[32] = {false};
    if (r.nBy) {
      for (int i = 0; i < r.nBy; i++) {
        if (r.byNth[i]) { const int d = nthWeekday(y, m, r.byNth[i], r.byWd[i]); if (d) mark[d] = true; }
        else for (int d = 1; d <= dim; d++) if (weekday(daysFromCivil(y, m, d)) == r.byWd[i]) mark[d] = true;
      }
      if (r.nMd) {                               // BYDAY + BYMONTHDAY = intersection
        bool md[32] = {false};
        for (int i = 0; i < r.nMd; i++) { const int d = r.byMd[i] > 0 ? r.byMd[i] : dim + 1 + r.byMd[i]; if (d >= 1 && d <= dim) md[d] = true; }
        for (int d = 1; d <= dim; d++) mark[d] = mark[d] && md[d];
      }
    } else if (r.nMd) {
      for (int i = 0; i < r.nMd; i++) { const int d = r.byMd[i] > 0 ? r.byMd[i] : dim + 1 + r.byMd[i]; if (d >= 1 && d <= dim) mark[d] = true; }
    } else if (defDay <= dim) {
      mark[defDay] = true;
    }
    int n = 0;
    for (int d = 1; d <= dim; d++) if (mark[d]) out[n++] = d;
    return n;
  }

  // Expand the current recurring event into the window. False if it hit the cap.
  bool expand(int64_t dur, bool allDay) {
    const Rule& r = cur.rule;
    const DT& k = cur.start;
    const int64_t d0 = floorDiv(k.wall, DAY);
    const int64_t tod = k.wall - d0 * DAY;
    int y0, m0, dd0; civilFromDays(d0, y0, m0, dd0);
    // window in wall days, padded for zone offsets and the event's duration
    const int64_t winStart = floorDiv(now - dur, DAY) - 2;
    const int64_t winEnd = floorDiv(windowEnd, DAY) + 2;
    int64_t until = FAR_FUTURE;
    if (r.until.valid) {
      until = r.until.date ? toUtc(k, r.until.wall + DAY) - 1
                           : (r.until.utc ? r.until.wall : toUtc(k, r.until.wall));
    }
    int emitted = 0;
    bool stop = false;

    // returns false when the series is finished (or past the window)
    auto occ = [&](int64_t day) -> bool {
      if (day < d0) return true;
      if (r.count && emitted >= r.count) return false;
      const int64_t wall = day * DAY + tod;
      if (wall < k.wall) return true;
      const int64_t u = toUtc(k, wall);
      if (u > until) return false;
      emitted++;
      if (day > winEnd) return false;
      if (day >= winStart && !excluded(u)) addCand(u, u + dur, allDay, false);
      return true;
    };

    int iter = 0;
    switch (r.freq) {
      case 'D': {
        int64_t i = 0;
        if (!r.count && winStart > d0) i = (winStart - d0) / r.interval;
        for (; iter < ITER_CAP && !stop; i++, iter++) {
          const int64_t day = d0 + i * r.interval;
          if (r.nBy) {
            bool ok = false;
            for (int b = 0; b < r.nBy; b++) ok |= r.byWd[b] == weekday(day);
            if (!ok) { if (day > winEnd) stop = true; continue; }
          }
          stop = !occ(day);
        }
        break;
      }
      case 'W': {
        int idx[7], n = 0;                       // day offsets from WKST, sorted
        bool m7[7] = {false};
        if (r.nBy) for (int b = 0; b < r.nBy; b++) m7[(r.byWd[b] - r.wkst + 7) % 7] = true;
        else m7[(weekday(d0) - r.wkst + 7) % 7] = true;
        for (int i = 0; i < 7; i++) if (m7[i]) idx[n++] = i;
        const int64_t ws0 = d0 - (weekday(d0) - r.wkst + 7) % 7;
        int64_t i = 0;
        if (!r.count && winStart > ws0) i = (winStart - ws0) / (7 * r.interval);
        for (; iter < ITER_CAP && !stop; i++, iter++) {
          const int64_t ws = ws0 + i * 7 * r.interval;
          for (int j = 0; j < n && !stop; j++) stop = !occ(ws + idx[j]);
        }
        break;
      }
      case 'M':
      case 'Y': {
        const bool yearly = r.freq == 'Y';
        const int step = yearly ? 12 * r.interval : r.interval;
        const int month = yearly ? (r.byMonth ? r.byMonth : m0) : 0;
        int64_t base = (int64_t)y0 * 12 + (yearly ? month - 1 : m0 - 1);
        int64_t i = 0;
        if (!r.count) {
          int wy, wm, wd; civilFromDays(winStart, wy, wm, wd);
          const int64_t target = (int64_t)wy * 12 + wm - 1;
          if (target > base) i = (target - base) / step;
        }
        for (; iter < ITER_CAP && !stop; i++, iter++) {
          const int64_t mi = base + i * step;
          const int y = (int)floorDiv(mi, 12), m = (int)(mi - floorDiv(mi, 12) * 12) + 1;
          if (daysFromCivil(y, m, 1) > winEnd) break;
          int days[31];
          const int n = monthDays(y, m, dd0, days);
          for (int j = 0; j < n && !stop; j++) stop = !occ(daysFromCivil(y, m, days[j]));
        }
        break;
      }
      default:
        return false;
    }
    return iter < ITER_CAP || stop;
  }

  int finish(Event* out, int maxOut) {
    if (pendingEol || len) { pendingEol = false; endLine(); }
    int n = 0;
    for (int i = 0; i < nCands && n < maxOut; i++) {
      const Cand& c = cands[i];
      bool hidden = false;
      if (!c.override)
        for (int j = 0; j < nOvr; j++) if (ovr[j].uid == c.uid && ovr[j].start == c.start) hidden = true;
      if (hidden) continue;
      Event& e = out[n++];
      e.start = c.start; e.end = c.end; e.allDay = c.allDay; e.uid = c.uid;
      memcpy(e.summary, c.summary, SUMMARY_LEN);
    }
    stats.kept = n;
    return n;
  }
};

// ============================================================================
Parser::Parser(int64_t now, int64_t windowEnd, LocalToUtc f) : d_(new Impl(now, windowEnd, f)) {}
Parser::~Parser() { delete d_; }
void Parser::feed(const char* data, size_t n) {
  d_->stats.bytes += n;
  for (size_t i = 0; i < n; i++) d_->byte(data[i]);
}
int Parser::finish(Event* out, int maxOut) { return d_->finish(out, maxOut); }
const Stats& Parser::stats() const { return d_->stats; }

}  // namespace ical
