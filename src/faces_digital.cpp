// ============================================================================
//  faces_digital.cpp — digital clock faces.
//
//    Block          big monospace digits (the original face)
//    Seven segment  LED-style segments with faint "unlit" segments
//    Flip           split-flap cards, seconds as a progress bar
//    Nixie          glowing tubes with ghost cathodes and neon colon
//    Binary         BCD columns (8-4-2-1) of dots, decimal hint underneath
//    Words          letter-grid word clock, 5-minute steps + minute dots
//
//  Every face repaints only what changed (cached per-element keys), and
//  anything larger than a few characters is composed off-screen first.
//  Screen budget: y < TOAST_Y; the GPS icon owns x >= 280, y <= 22.
// ============================================================================
#include "faces_internal.h"

namespace faces {
namespace {

const char* const RESET_MARK = "\x01";   // never equal to a real string

// ---------------------------------------------------------------- shared --
int hour12(int h, bool& pm) { pm = h >= 12; h %= 12; return h ? h : 12; }

uint16_t nightCol(uint16_t c, const ClockState& st) { return st.night ? dim565(c) : c; }

// "SAT  13 DEC 2026" centred on one line in font 4, redrawn only on change.
String pvDateLine = RESET_MARK;
void drawDateLine(int y, const struct tm& lt, const ClockState& st, uint16_t col) {
  String s;
  if (st.timeValid) {
    char b[28];
    snprintf(b, sizeof(b), "%s  %02d %s %04d", DOW[lt.tm_wday], lt.tm_mday,
             MON[lt.tm_mon], lt.tm_year + 1900);
    s = b;
  }
  String key = s + (st.night ? "n" : "d");
  if (key == pvDateLine) return;
  pvDateLine = key;
  tft.setTextSize(1);
  tft.setTextDatum(TC_DATUM);
  tft.setTextPadding(300);
  tft.setTextColor(nightCol(col, st), COL_BG);
  tft.drawString(s.length() ? s : String(" "), tft.width() / 2, y, 4);
  tft.setTextPadding(0);
  tft.setTextDatum(TL_DATUM);
}

// Small label (AM/PM) in font 2, redrawn only on change (text or colour).
void drawTag(int x, int y, const char* s, String& prev, uint16_t col) {
  const String key = String(s) + '#' + String(col);
  if (prev == key) return;
  prev = key;
  tft.setTextSize(1);
  tft.setTextDatum(TL_DATUM);
  tft.setTextPadding(24);
  tft.setTextColor(col, COL_BG);
  tft.drawString(*s ? s : " ", x, y, 2);
  tft.setTextPadding(0);
}

// ----------------------------------------------------------------- Block --
String pvTime = RESET_MARK, pvAmPm = RESET_MARK, pvDow = RESET_MARK, pvDate = RESET_MARK;
bool pvBlockNight = false;   // drawMono only repaints changed chars: recolour all on change

// Dirty-cell monospace text (GLCD 6x8 font scaled); repaints changed chars.
void drawMono(int16_t x, int16_t y, uint8_t size, const String& s, String& prev,
              uint16_t fg, uint16_t bg) {
  const int16_t cw = 6 * size, ch = 8 * size;
  tft.setTextSize(size); tft.setTextWrap(false); tft.setTextFont(1);
  if (prev == RESET_MARK) prev = "";
  size_t n = s.length();
  for (size_t i = 0; i < n; i++) {
    if (i < prev.length() && prev[i] == s[i]) continue;
    int16_t cx = x + (int16_t)i * cw;
    tft.fillRect(cx, y, cw, ch, bg);
    tft.setCursor(cx, y); tft.setTextColor(fg, bg); tft.print(s[i]);
  }
  for (size_t i = n; i < prev.length(); i++)
    tft.fillRect(x + (int16_t)i * cw, y, cw, ch, bg);
  prev = s;
}

void renderBlock(const struct tm& lt, const ClockState& st) {
  const uint16_t tcol = st.night ? COL_TIME_DIM : COL_TIME;
  char buf[16]; String tstr, ampm = "";
  if (!st.timeValid) {
    tstr = st.showSeconds ? "--:--:--" : "--:--";
  } else {
    int h = lt.tm_hour; bool pm;
    if (!st.use24h) { h = hour12(h, pm); ampm = pm ? "PM" : "AM"; }
    if (st.showSeconds) snprintf(buf, sizeof(buf), "%02d:%02d:%02d", h, lt.tm_min, lt.tm_sec);
    else                snprintf(buf, sizeof(buf), "%02d:%02d", h, lt.tm_min);
    tstr = buf;
  }
  const uint8_t tsize = st.showSeconds ? 6 : 7;
  const int16_t ty = st.showSeconds ? 70 : 64;
  int16_t tw = tstr.length() * 6 * tsize, tx = (tft.width() - tw) / 2;
  if (st.night != pvBlockNight) { pvBlockNight = st.night; pvTime = RESET_MARK; }
  if (pvTime == RESET_MARK || tstr.length() != pvTime.length()) {  // geometry changed
    tft.fillRect(0, 56, tft.width(), 92, COL_BG);                     // time + AM/PM band
    pvTime = ""; pvAmPm = "";
  }
  drawMono(tx, ty, tsize, tstr, pvTime, tcol, COL_BG);

  // AM/PM on its own row under the right end of the time (never overlaps).
  if (ampm != pvAmPm) {
    const int apW = 24, apY = ty + 8 * tsize + 2;
    const int apX = tx + (int)tstr.length() * 6 * tsize - apW;
    tft.fillRect(apX - 2, apY - 2, apW + 8, 20, COL_BG);
    if (ampm.length()) {
      tft.setTextFont(1); tft.setTextSize(2); tft.setTextColor(COL_MUTED, COL_BG);
      tft.setCursor(apX, apY); tft.print(ampm);
    }
    pvAmPm = ampm;
  }

  String dow = st.timeValid ? DOW[lt.tm_wday] : "";
  String date; char db[20];
  if (st.timeValid) {
    snprintf(db, sizeof(db), "%02d %s %04d", lt.tm_mday, MON[lt.tm_mon], lt.tm_year + 1900);
    date = db;
  }
  drawMono((tft.width() - (int)dow.length() * 18) / 2, 150, 3, dow, pvDow, COL_WARN, COL_BG);
  drawMono((tft.width() - (int)date.length() * 18) / 2, 190, 3, date, pvDate, COL_DATE, COL_BG);
}

// --------------------------------------------------------- Seven segment --
//  Segment bits: a=0x01 b=0x02 c=0x04 d=0x08 e=0x10 f=0x20 g=0x40
const uint8_t SEG[12] = {0x3F, 0x06, 0x5B, 0x4F, 0x66, 0x6D, 0x7D, 0x07, 0x7F, 0x6F,
                         0x40 /* dash */, 0x00 /* blank */};
constexpr int DASH = 10, BLANK = 11;

// Hexagonal segment; (x, y) is the left tip / top tip, centre line through y / x.
void hseg(TFT_eSPI& g, int x, int y, int len, int t, uint16_t c) {
  const int h = t / 2;
  g.fillRect(x + h, y - h, len - 2 * h, t, c);
  g.fillTriangle(x, y, x + h, y - h, x + h, y - h + t - 1, c);
  g.fillTriangle(x + len - 1, y, x + len - 1 - h, y - h, x + len - 1 - h, y - h + t - 1, c);
}
void vseg(TFT_eSPI& g, int x, int y, int len, int t, uint16_t c) {
  const int h = t / 2;
  g.fillRect(x - h, y + h, t, len - 2 * h, c);
  g.fillTriangle(x, y, x - h, y + h, x - h + t - 1, y + h, c);
  g.fillTriangle(x, y + len - 1, x - h, y + len - 1 - h, x - h + t - 1, y + len - 1 - h, c);
}
void segDigit(TFT_eSPI& g, int ox, int oy, int w, int h, int t, int v, uint16_t on, uint16_t off) {
  const uint8_t m = SEG[v];
  const int gap = t >= 8 ? 2 : 1;
  const int xl = ox + t / 2, xr = ox + w - 1 - t / 2;
  const int yt = oy + t / 2, ym = oy + h / 2, yb = oy + h - 1 - t / 2;
  const int hl = xr - xl - 2 * gap, vu = ym - yt - 2 * gap, vl = yb - ym - 2 * gap;
  hseg(g, xl + gap, yt, hl, t, (m & 0x01) ? on : off);  // a
  vseg(g, xr, yt + gap, vu, t, (m & 0x02) ? on : off);  // b
  vseg(g, xr, ym + gap, vl, t, (m & 0x04) ? on : off);  // c
  hseg(g, xl + gap, yb, hl, t, (m & 0x08) ? on : off);  // d
  vseg(g, xl, ym + gap, vl, t, (m & 0x10) ? on : off);  // e
  vseg(g, xl, yt + gap, vu, t, (m & 0x20) ? on : off);  // f
  hseg(g, xl + gap, ym, hl, t, (m & 0x40) ? on : off);  // g
}

int pvSeg[7];            // 0-3 HH:MM digits, 4-5 seconds, 6 colon
String pvSegTag = RESET_MARK;

void renderSegment(const struct tm& lt, const ClockState& st) {
  const uint16_t on  = st.night ? 0x8000 : 0xF800;     // red LED
  const uint16_t off = st.night ? 0x0800 : 0x1800;     // unlit segment glow
  int d[6]; bool pm = false;
  if (!st.timeValid) {
    for (int& x : d) x = DASH;
  } else {
    int h = st.use24h ? lt.tm_hour : hour12(lt.tm_hour, pm);
    d[0] = h / 10; d[1] = h % 10;
    d[2] = lt.tm_min / 10; d[3] = lt.tm_min % 10;
    d[4] = lt.tm_sec / 10; d[5] = lt.tm_sec % 10;
    if (!st.use24h && d[0] == 0) d[0] = BLANK;          // " 9:41" like a real LED clock
  }
  const bool secs = st.showSeconds;
  const int W = 48, H = 96, T = 10, SW = 24, SH = 48, STK = 6, Y = 44;
  const int x0 = secs ? 7 : 39;
  const int xs[6] = {x0, x0 + 56, x0 + 138, x0 + 194, x0 + 252, x0 + 282};
  const int nightKey = st.night ? 100 : 0;

  for (int i = 0; i < (secs ? 6 : 4); i++) {
    const int k = d[i] + nightKey;
    if (k == pvSeg[i]) continue;
    pvSeg[i] = k;
    const bool big = i < 4;
    const int w = big ? W : SW, h = big ? H : SH, t = big ? T : STK;
    const int y = big ? Y : Y + H - SH;                 // seconds sit on the baseline
    const int v = d[i];
    compose(xs[i], y, w, h, COL_BG, [&](TFT_eSPI& g, int ox, int oy) {
      segDigit(g, ox, oy, w, h, t, v, on, off);
    });
  }

  // Colon blinks once a second (doubles as the seconds tick when they're hidden).
  const bool colonOn = st.timeValid && (lt.tm_sec % 2 == 0);
  const int ck = (colonOn ? 1 : 0) + nightKey;
  if (ck != pvSeg[6]) {
    pvSeg[6] = ck;
    const int cx = x0 + 112 + 5;
    const uint16_t c = colonOn ? on : off;
    tft.fillRect(cx, Y + 26, 9, 9, c);
    tft.fillRect(cx, Y + H - 35, 9, 9, c);
  }

  const char* tag = (!st.timeValid || st.use24h) ? "" : (pm ? "PM" : "AM");
  drawTag(secs ? x0 + 256 : x0 + 250, secs ? Y + 8 : Y + H - 16, tag, pvSegTag,
          nightCol(COL_MUTED, st));
  drawDateLine(172, lt, st, COL_DATE);
}

// ------------------------------------------------------------------ Flip --
int pvFlip[2];
int pvBar;

void flipCard(TFT_eSPI& g, int ox, int oy, int w, int h, const char* txt, const char* tag,
              uint16_t fg) {
  const uint16_t top = 0x2945, bot = 0x2104, hinge = 0x4208;
  const int r = 12;
  g.fillSmoothRoundRect(ox, oy, w, h, r, bot, COL_BG);       // lower flap (darker)
  g.fillSmoothRoundRect(ox, oy, w, h / 2, r, top, COL_BG);   // upper flap
  g.fillRect(ox, oy + h / 2 - r, w, r, top);                 // square off its bottom
  g.setTextSize(1);
  g.setTextDatum(MC_DATUM);
  g.setTextColor(fg);                                        // transparent background
  g.drawString(txt, ox + w / 2, oy + h / 2 + 2, 8);
  g.fillRect(ox, oy + h / 2 - 1, w, 3, COL_BG);              // the split between flaps
  g.fillRect(ox, oy + h / 2 - 8, 4, 16, hinge);
  g.fillRect(ox + w - 4, oy + h / 2 - 8, 4, 16, hinge);
  if (*tag) {
    g.setTextDatum(TL_DATUM);
    g.setTextColor(COL_MUTED);
    g.drawString(tag, ox + 10, oy + 8, 2);
  }
  g.setTextDatum(TL_DATUM);
}

void renderFlip(const struct tm& lt, const ClockState& st) {
  const int Y = 30, W = 144, H = 132, X[2] = {12, 164};
  const uint16_t fg = st.night ? 0x8410 : 0xEF7D;
  int v[2] = {-1, -1}; bool pm = false;
  if (st.timeValid) {
    v[0] = st.use24h ? lt.tm_hour : hour12(lt.tm_hour, pm);
    v[1] = lt.tm_min;
  }
  for (int i = 0; i < 2; i++) {
    const int k = v[i] + (st.night ? 1000 : 0) + (pm ? 2000 : 0) + (st.use24h ? 4000 : 0);
    if (k == pvFlip[i]) continue;
    pvFlip[i] = k;
    char t[4];
    if (v[i] < 0) strcpy(t, "--");
    else snprintf(t, sizeof(t), (i == 0 && !st.use24h) ? "%d" : "%02d", v[i]);
    const char* tag = (i == 0 && st.timeValid && !st.use24h) ? (pm ? "PM" : "AM") : "";
    compose(X[i], Y, W, H, COL_BG, [&](TFT_eSPI& g, int ox, int oy) {
      flipCard(g, ox, oy, W, H, t, tag, fg);
    });
  }

  // Seconds: a thin bar filling across under the cards.
  if (st.showSeconds && st.timeValid) {
    const int BX = 12, BY = 170, BW = 296, BH = 4;
    const int w = BW * (lt.tm_sec + 1) / 60;
    if (w != pvBar) {
      if (pvBar < 0 || w < pvBar) tft.fillRect(BX, BY, BW, BH, 0x2104);
      tft.fillRect(BX, BY, w, BH, st.night ? COL_TIME_DIM : COL_TIME);
      pvBar = w;
    }
  }
  drawDateLine(186, lt, st, COL_DATE);
}

// ----------------------------------------------------------------- Nixie --
int pvNix[5];            // 4 tubes + colon
String pvNixTag = RESET_MARK;

void nixieTube(TFT_eSPI& g, int ox, int oy, int w, int h, int digit, bool night) {
  const uint16_t glass = 0x0841, mesh = 0x10A2, edge = 0x4208, ghost = 0x2104;
  const uint16_t glow = night ? dim565(0x7940) : 0x7940;   // outer halo
  const uint16_t mid  = night ? dim565(0xDAC0) : 0xDAC0;   // warm orange
  const uint16_t core = night ? dim565(0xFDEB) : 0xFDEB;   // hot centre
  g.fillSmoothRoundRect(ox, oy, w, h, 14, glass, COL_BG);
  for (int x = ox + 6; x < ox + w - 4; x += 6) g.drawFastVLine(x, oy + 10, h - 20, mesh);
  for (int y = oy + 10; y < oy + h - 8; y += 6) g.drawFastHLine(ox + 4, y, w - 8, mesh);
  g.drawRoundRect(ox, oy, w, h, 14, edge);

  const int cx = ox + w / 2, cy = oy + h / 2 + 2;
  g.setTextSize(1);
  g.setTextDatum(MC_DATUM);
  g.setTextColor(ghost);
  g.drawString("8", cx, cy, 8);                               // unlit cathodes
  if (digit >= 0) {
    const char s[2] = {char('0' + digit), 0};
    g.setTextColor(glow);
    for (int dx = -2; dx <= 2; dx += 2)
      for (int dy = -2; dy <= 2; dy += 2)
        if (dx || dy) g.drawString(s, cx + dx, cy + dy, 8);
    g.setTextColor(mid);
    g.drawString(s, cx - 1, cy, 8); g.drawString(s, cx + 1, cy, 8);
    g.drawString(s, cx, cy - 1, 8); g.drawString(s, cx, cy + 1, 8);
    g.setTextColor(core);
    g.drawString(s, cx, cy, 8);
  }
  g.setTextDatum(TL_DATUM);
}

void renderNixie(const struct tm& lt, const ClockState& st) {
  const int Y = 28, W = 64, H = 124, X[4] = {8, 76, 180, 248};
  int d[4] = {-1, -1, -1, -1}; bool pm = false;
  if (st.timeValid) {
    int h = st.use24h ? lt.tm_hour : hour12(lt.tm_hour, pm);
    d[0] = h / 10; d[1] = h % 10; d[2] = lt.tm_min / 10; d[3] = lt.tm_min % 10;
    if (!st.use24h && d[0] == 0) d[0] = -1;                  // unlit leading tube
  }
  for (int i = 0; i < 4; i++) {
    const int k = d[i] + 1 + (st.night ? 100 : 0);
    if (k == pvNix[i]) continue;
    pvNix[i] = k;
    const int v = d[i];
    compose(X[i], Y, W, H, COL_BG, [&](TFT_eSPI& g, int ox, int oy) {
      nixieTube(g, ox, oy, W, H, v, st.night);
    });
  }

  // Neon colon: blinks with the seconds when they're enabled, else steady.
  const bool on = st.timeValid && (!st.showSeconds || lt.tm_sec % 2 == 0);
  const int ck = (on ? 1 : 0) + (st.night ? 100 : 0);
  if (ck != pvNix[4]) {
    pvNix[4] = ck;
    const uint16_t c = on ? nightCol(0xFC60, st) : 0x2104;
    tft.fillSmoothCircle(160, Y + 44, 6, c, COL_BG);
    tft.fillSmoothCircle(160, Y + 80, 6, c, COL_BG);
  }
  const char* tag = (!st.timeValid || st.use24h) ? "" : (pm ? "PM" : "AM");
  drawTag(150, Y + H - 16, tag, pvNixTag, nightCol(COL_MUTED, st));
  drawDateLine(170, lt, st, 0xFC60);
}

// ---------------------------------------------------------------- Binary --
int pvBin[6];
bool binLabels = false;

void renderBinary(const struct tm& lt, const ClockState& st) {
  const bool secs = st.showSeconds;
  const int n = secs ? 6 : 4, R = 12, DX = 34, GAP = 16, ROW0 = 38, DY = 32;
  const int span = (n - 1) * DX + (n / 2 - 1) * GAP;
  const int x0 = (tft.width() - span) / 2;
  const uint8_t bits[6] = {2, 4, 3, 4, 3, 4};     // H tens 0-2, M/S tens 0-5
  const uint16_t onC = st.night ? COL_TIME_DIM : COL_TIME;
  const uint16_t offFill = 0x10A2, offRing = 0x3186;
  const uint16_t muted = nightCol(COL_MUTED, st);

  int v[6] = {-1, -1, -1, -1, -1, -1};
  if (st.timeValid) {
    bool pm;
    int h = st.use24h ? lt.tm_hour : hour12(lt.tm_hour, pm);
    v[0] = h / 10; v[1] = h % 10; v[2] = lt.tm_min / 10; v[3] = lt.tm_min % 10;
    v[4] = lt.tm_sec / 10; v[5] = lt.tm_sec % 10;
  }

  if (!binLabels) {                                // row weights, drawn once
    binLabels = true;
    tft.setTextSize(1); tft.setTextDatum(MC_DATUM); tft.setTextColor(COL_MUTED, COL_BG);
    const char* w[4] = {"8", "4", "2", "1"};
    for (int r = 0; r < 4; r++) tft.drawString(w[r], x0 - 34, ROW0 + r * DY, 2);
    tft.setTextDatum(TL_DATUM);
  }

  for (int i = 0; i < n; i++) {
    const int k = v[i] + (st.night ? 100 : 0);
    if (k == pvBin[i]) continue;
    pvBin[i] = k;
    const int cx = x0 + i * DX + (i / 2) * GAP;
    const int val = v[i], nb = bits[i];
    compose(cx - R - 1, ROW0 - R - 1, 2 * R + 3, 3 * DY + 2 * R + 3, COL_BG,
            [&](TFT_eSPI& g, int ox, int oy) {
      for (int r = 0; r < 4; r++) {
        const int bit = 3 - r;                     // top row = 8
        if (bit >= nb) continue;                   // this digit never needs that bit
        const int xx = ox + R + 1, yy = oy + R + 1 + r * DY;
        if (val >= 0 && ((val >> bit) & 1)) {
          g.fillSmoothCircle(xx, yy, R, onC, COL_BG);
        } else {
          g.fillSmoothCircle(xx, yy, R, offFill, COL_BG);
          g.drawCircle(xx, yy, R, offRing);
        }
      }
    });
    tft.setTextSize(1); tft.setTextDatum(TC_DATUM); tft.setTextPadding(20);
    tft.setTextColor(muted, COL_BG);
    tft.drawString(val >= 0 ? String(val) : String("-"), cx, ROW0 + 3 * DY + R + 8, 2);
    tft.setTextPadding(0); tft.setTextDatum(TL_DATUM);
  }
  drawDateLine(184, lt, st, COL_DATE);
}

// ----------------------------------------------------------------- Words --
const char* const GRID[10] = {
  "ITLISASAMPM",
  "ACQUARTERDC",
  "TWENTYFIVEX",
  "HALFSTENFTO",
  "PASTERUNINE",
  "ONESIXTHREE",
  "FOURFIVETWO",
  "EIGHTELEVEN",
  "SEVENTWELVE",
  "TENSEOCLOCK",
};
struct Word { uint8_t r, c, n; };
const Word W_IT{0, 0, 2}, W_IS{0, 3, 2}, W_AM{0, 7, 2}, W_PM{0, 9, 2};
const Word W_A{1, 0, 1}, W_QUARTER{1, 2, 7}, W_TWENTY{2, 0, 6}, W_MFIVE{2, 6, 4};
const Word W_HALF{3, 0, 4}, W_MTEN{3, 5, 3}, W_TO{3, 9, 2}, W_PAST{4, 0, 4}, W_OCLOCK{9, 5, 6};
const Word HOURS[13] = {
  {0, 0, 0},
  {5, 0, 3},  {6, 8, 3},  {5, 6, 5},  {6, 0, 4},  {6, 4, 4},  {5, 3, 3},   // 1-6
  {8, 0, 5},  {7, 0, 5},  {4, 7, 4},  {9, 0, 3},  {7, 5, 6},  {8, 5, 6},   // 7-12
};

uint16_t pvLit[10];
int  pvDots;
bool wordsDrawn = false, pvWordsNight = false;

void light(uint16_t m[10], const Word& w) {
  for (int i = 0; i < w.n; i++) m[w.r] |= 1u << (w.c + i);
}

void renderWords(const struct tm& lt, const ClockState& st) {
  uint16_t m[10] = {0};
  int dots = 0;
  if (st.timeValid) {
    light(m, W_IT); light(m, W_IS);
    light(m, lt.tm_hour >= 12 ? W_PM : W_AM);
    const int m5 = lt.tm_min / 5;
    int h = lt.tm_hour + (m5 >= 7 ? 1 : 0);        // "...TO" names the next hour
    h %= 12; if (h == 0) h = 12;
    switch (m5) {
      case 0:  light(m, W_OCLOCK); break;
      case 1:  light(m, W_MFIVE); light(m, W_PAST); break;
      case 2:  light(m, W_MTEN); light(m, W_PAST); break;
      case 3:  light(m, W_A); light(m, W_QUARTER); light(m, W_PAST); break;
      case 4:  light(m, W_TWENTY); light(m, W_PAST); break;
      case 5:  light(m, W_TWENTY); light(m, W_MFIVE); light(m, W_PAST); break;
      case 6:  light(m, W_HALF); light(m, W_PAST); break;
      case 7:  light(m, W_TWENTY); light(m, W_MFIVE); light(m, W_TO); break;
      case 8:  light(m, W_TWENTY); light(m, W_TO); break;
      case 9:  light(m, W_MTEN); light(m, W_TO); break;
      case 10: light(m, W_A); light(m, W_QUARTER); light(m, W_TO); break;
      default: light(m, W_MFIVE); light(m, W_TO); break;
    }
    light(m, HOURS[h]);
    dots = lt.tm_min % 5;                          // exact minutes past the 5-min step
  }

  const uint16_t onC = st.night ? COL_TIME_DIM : COL_TIME, offC = 0x2104;
  const int X0 = 12, Y0 = 6, CW = 24, CH = 21;     // 11x10 grid, ends left of the GPS icon
  const bool full = !wordsDrawn || pvWordsNight != st.night;
  tft.setTextFont(1); tft.setTextSize(2);
  for (int r = 0; r < 10; r++) {
    if (!full && m[r] == pvLit[r]) continue;
    for (int c = 0; c < 11; c++) {
      const bool on = (m[r] >> c) & 1;
      if (!full && on == ((pvLit[r] >> c) & 1)) continue;
      tft.setTextColor(on ? onC : offC, COL_BG);
      tft.setCursor(X0 + c * CW + 6, Y0 + r * CH + 3);
      tft.print(GRID[r][c]);
    }
    pvLit[r] = m[r];
  }
  if (full || dots != pvDots) {
    for (int k = 0; k < 4; k++)
      tft.fillCircle(298, 92 + k * 22, 4, k < dots ? onC : offC);
    pvDots = dots;
  }
  wordsDrawn = true;
  pvWordsNight = st.night;
}

}  // namespace

// -------------------------------------------------------------------------
void resetDigital() {
  pvDateLine = RESET_MARK;
  pvTime = pvAmPm = pvDow = pvDate = RESET_MARK;
  for (int& v : pvSeg) v = -1;
  pvSegTag = RESET_MARK;
  pvFlip[0] = pvFlip[1] = -1000;
  pvBar = -1;
  for (int& v : pvNix) v = -1;
  pvNixTag = RESET_MARK;
  for (int& v : pvBin) v = -1000;
  binLabels = false;
  wordsDrawn = false;
  pvDots = -1;
}

void renderDigital(int style, const struct tm& lt, const ClockState& st) {
  switch (style) {
    case D_SEGMENT: renderSegment(lt, st); break;
    case D_FLIP:    renderFlip(lt, st);    break;
    case D_NIXIE:   renderNixie(lt, st);   break;
    case D_BINARY:  renderBinary(lt, st);  break;
    case D_WORDS:   renderWords(lt, st);   break;
    default:        renderBlock(lt, st);   break;
  }
}

}  // namespace faces
