// ============================================================================
//  faces_analog.cpp — analog clock faces, drawn into the off-screen canvas
//  (flicker-free) and pushed once per second (or per minute without the
//  second hand). Hands are anti-aliased wedges.
//
//    Classic   stick indices, tapered hands, date window at 3 o'clock
//    Roman     Roman numerals (IIII at four, clock-maker style), gold hands
//    Numbers   Arabic 1-12 with a full minute track
//    Railway   white dial, bold bar indices and hands, red "lollipop" seconds
//    Minimal   dots only, slim hands, orbiting seconds dot
//    24 hour   hour hand turns once a day, night/day band, midnight at top
//
//  Weekday and date sit in the side margins left and right of the dial.
// ============================================================================
#include "faces_internal.h"
#include <math.h>

namespace faces {
namespace {

constexpr int R  = CANVAS / 2;        // 104: dial radius
constexpr int CX = 160, CY = 118;     // dial centre on screen (clears the toast strip)

int    pvKey = -1;
String pvSideL = "\x01", pvSideR = "\x01";

inline float rad(float deg) { return deg * DEG_TO_RAD; }
inline float ptX(int cx, float r, float a) { return cx + r * sinf(a); }   // 12 o'clock = up
inline float ptY(int cy, float r, float a) { return cy - r * cosf(a); }

// Tapered hand from `tail` behind the centre to `len` ahead (radii in px).
void hand(TFT_eSPI& g, int cx, int cy, float a, float len, float tail,
          float rBase, float rTip, uint16_t col, uint16_t bg) {
  g.drawWedgeLine(ptX(cx, -tail, a), ptY(cy, -tail, a), ptX(cx, len, a), ptY(cy, len, a),
                  rBase, rTip, col, bg);
}

// Radial tick from r0 to r1, `w` px wide, anti-aliased.
void tick(TFT_eSPI& g, int cx, int cy, float a, float r0, float r1, float w,
          uint16_t col, uint16_t bg) {
  g.drawWideLine(ptX(cx, r0, a), ptY(cy, r0, a), ptX(cx, r1, a), ptY(cy, r1, a), w, col, bg);
}

// Radial bar with square ends (crisp, railway-style index).
void bar(TFT_eSPI& g, int cx, int cy, float a, float r0, float r1, float w, uint16_t col) {
  const float s = sinf(a), c = cosf(a), hw = w * 0.5f;
  const float x0 = cx + r0 * s, y0 = cy - r0 * c, x1 = cx + r1 * s, y1 = cy - r1 * c;
  const float nx = hw * c, ny = hw * s;                    // perpendicular offset
  g.fillTriangle(x0 + nx, y0 + ny, x0 - nx, y0 - ny, x1 + nx, y1 + ny, col);
  g.fillTriangle(x0 - nx, y0 - ny, x1 - nx, y1 - ny, x1 + nx, y1 + ny, col);
}

void label(TFT_eSPI& g, int cx, int cy, float a, float r, const char* s, uint8_t font,
           uint16_t col) {
  g.setTextDatum(MC_DATUM);
  g.setTextColor(col);                                     // transparent
  g.drawString(s, ptX(cx, r, a), ptY(cy, r, a) + 1, font);
}

// -------------------------------------------------------------------------
void drawDial(TFT_eSPI& g, int cx, int cy, int style, const struct tm& lt,
              const ClockState& st) {
  auto N = [&](uint16_t c) { return st.night ? dim565(c) : c; };
  const bool hands = st.timeValid;
  const bool secs  = hands && st.showSecondHand;
  const float sa = rad(lt.tm_sec * 6);
  const float ma = rad(lt.tm_min * 6 + lt.tm_sec * 0.1f);
  const float ha = rad((lt.tm_hour % 12) * 30 + lt.tm_min * 0.5f);
  const uint16_t bg = COL_BG;
  g.setTextSize(1);

  switch (style) {
    // --------------------------------------------------------- Classic --
    default:
    case A_CLASSIC: {
      g.drawCircle(cx, cy, R - 1, COL_MUTED);
      g.drawCircle(cx, cy, R - 2, COL_MUTED);
      for (int i = 0; i < 12; i++) {
        const bool major = i % 3 == 0;
        tick(g, cx, cy, rad(i * 30), R - 6, major ? R - 19 : R - 12, major ? 3.5f : 1.5f,
             major ? COL_DATE : COL_MUTED, bg);
      }
      if (hands) {                                         // date window at 3 o'clock
        const int wx = cx + 52, wy = cy - 9;
        g.drawRect(wx, wy, 26, 18, COL_MUTED);
        char d[4]; snprintf(d, sizeof(d), "%d", lt.tm_mday);
        g.setTextDatum(MC_DATUM); g.setTextColor(N(COL_DATE));
        g.drawString(d, wx + 13, wy + 10, 2);
      }
      if (hands) {
        hand(g, cx, cy, ha, R * 0.52f, 10, 4.5f, 1.5f, N(COL_TIME), bg);
        hand(g, cx, cy, ma, R * 0.80f, 12, 3.0f, 1.0f, N(COL_DATE), bg);
      }
      if (secs) hand(g, cx, cy, sa, R * 0.90f, 20, 1.2f, 0.8f, COL_RED, bg);
      g.fillSmoothCircle(cx, cy, 5, N(COL_DATE), bg);
      g.fillCircle(cx, cy, 2, secs ? COL_RED : bg);
      break;
    }

    // ----------------------------------------------------------- Roman --
    case A_ROMAN: {
      const uint16_t ivory = N(0xF79E), gold = N(0xFDA0);
      g.drawCircle(cx, cy, R - 1, ivory);
      g.drawCircle(cx, cy, R - 33, 0x4208);
      for (int i = 0; i < 60; i++) {                       // minute track
        const float a = rad(i * 6);
        if (i % 5) g.fillCircle(ptX(cx, R - 7, a), ptY(cy, R - 7, a), 1, COL_MUTED);
        else       g.fillSmoothCircle(ptX(cx, R - 7, a), ptY(cy, R - 7, a), 2, ivory, bg);
      }
      static const char* const ROM[12] = {"XII", "I", "II", "III", "IIII", "V",
                                          "VI", "VII", "VIII", "IX", "X", "XI"};
      for (int i = 0; i < 12; i++) label(g, cx, cy, rad(i * 30), R - 22, ROM[i], 2, ivory);
      if (hands) {
        hand(g, cx, cy, ha, R * 0.50f, 8, 4.5f, 1.0f, gold, bg);
        hand(g, cx, cy, ma, R * 0.74f, 10, 3.0f, 0.8f, gold, bg);
      }
      if (secs) hand(g, cx, cy, sa, R * 0.86f, 18, 1.0f, 0.6f, ivory, bg);
      g.fillSmoothCircle(cx, cy, 5, gold, bg);
      g.fillCircle(cx, cy, 2, bg);
      break;
    }

    // --------------------------------------------------------- Numbers --
    case A_NUMBERS: {
      const uint16_t ink = N(0xE71C);
      for (int i = 0; i < 60; i++) {
        const bool five = i % 5 == 0;
        tick(g, cx, cy, rad(i * 6), R - 3, five ? R - 13 : R - 8, five ? 3.0f : 1.0f,
             five ? ink : COL_MUTED, bg);
      }
      for (int i = 1; i <= 12; i++) {
        char s[3]; snprintf(s, sizeof(s), "%d", i);
        label(g, cx, cy, rad(i * 30), R - 29, s, 4, ink);
      }
      if (hands) {
        hand(g, cx, cy, ha, R * 0.48f, 10, 5.0f, 2.0f, ink, bg);
        hand(g, cx, cy, ma, R * 0.76f, 12, 3.5f, 1.5f, ink, bg);
      }
      if (secs) hand(g, cx, cy, sa, R * 0.88f, 22, 1.2f, 0.8f, COL_WARN, bg);
      g.fillSmoothCircle(cx, cy, 5, secs ? COL_WARN : ink, bg);
      break;
    }

    // --------------------------------------------------------- Railway --
    case A_RAILWAY: {
      const uint16_t dial = st.night ? 0x8410 : 0xFFFF, ink = 0x0000, red = 0xE8E4;
      g.fillSmoothCircle(cx, cy, R - 1, dial, bg);
      g.drawCircle(cx, cy, R - 1, 0x4208);
      for (int i = 0; i < 60; i++) {
        const bool hr = i % 5 == 0;
        bar(g, cx, cy, rad(i * 6), R - 6, hr ? R - 30 : R - 13, hr ? 7.0f : 2.5f, ink);
      }
      if (hands) {
        hand(g, cx, cy, ha, R * 0.62f, R * 0.18f, 5.5f, 4.5f, ink, dial);
        hand(g, cx, cy, ma, R * 0.93f, R * 0.20f, 4.0f, 3.0f, ink, dial);
      }
      if (secs) {
        hand(g, cx, cy, sa, R * 0.60f, R * 0.28f, 1.3f, 1.3f, red, dial);
        g.fillSmoothCircle(ptX(cx, R * 0.62f, sa), ptY(cy, R * 0.62f, sa), 8, red, dial);
        g.fillSmoothCircle(cx, cy, 3, red, dial);
      }
      break;
    }

    // --------------------------------------------------------- Minimal --
    case A_MINIMAL: {
      for (int i = 0; i < 12; i++) {
        const float a = rad(i * 30);
        const int x = ptX(cx, R - 16, a), y = ptY(cy, R - 16, a);
        if (i == 0)          g.fillSmoothCircle(x, y, 4, N(COL_TIME), bg);
        else if (i % 3 == 0) g.fillSmoothCircle(x, y, 3, N(COL_DATE), bg);
        else                 g.fillSmoothCircle(x, y, 2, 0x630C, bg);
      }
      if (hands) {
        hand(g, cx, cy, ha, R * 0.52f, 0, 2.5f, 2.0f, N(COL_TIME), bg);
        hand(g, cx, cy, ma, R * 0.82f, 0, 1.6f, 1.2f, N(COL_DATE), bg);
        g.fillSmoothCircle(cx, cy, 4, N(COL_DATE), bg);
      }
      if (secs)                                            // seconds dot orbits the rim
        g.fillSmoothCircle(ptX(cx, R - 5, sa), ptY(cy, R - 5, sa), 4, COL_RED, bg);
      break;
    }

    // --------------------------------------------------------- 24 hour --
    case A_24H: {
      // drawSmoothArc angles start at 6 o'clock and run clockwise, so with
      // midnight at the top, night (18:00 -> 06:00) is 90..270.
      const uint16_t nightBand = 0x000C, dayBand = 0x3100;
      g.drawSmoothArc(cx, cy, R - 2, R - 26, 90, 270, nightBand, bg);
      g.drawSmoothArc(cx, cy, R - 2, R - 26, 270, 360, dayBand, bg);
      g.drawSmoothArc(cx, cy, R - 2, R - 26, 0, 90, dayBand, bg);
      for (int h = 0; h < 24; h++) {
        const float a = rad(h * 15);
        if (h % 2 == 0) {
          char s[3]; snprintf(s, sizeof(s), "%d", h);
          label(g, cx, cy, a, R - 14, s, 2, N(h >= 6 && h < 18 ? COL_WARN : 0x9CDF));
        } else {
          g.fillCircle(ptX(cx, R - 14, a), ptY(cy, R - 14, a), 1, COL_MUTED);
        }
      }
      for (int i = 0; i < 60; i += 5)                      // minute marks for the minute hand
        tick(g, cx, cy, rad(i * 6), R - 30, R - 35, 1.5f, COL_MUTED, bg);
      g.setTextDatum(MC_DATUM); g.setTextColor(COL_MUTED);
      g.drawString("24h", cx, cy + 34, 2);
      if (hands) {
        const float ha24 = rad(lt.tm_hour * 15 + lt.tm_min * 0.25f);
        hand(g, cx, cy, ha24, R * 0.62f, 10, 4.5f, 1.5f, N(COL_WARN), bg);
        hand(g, cx, cy, ma, R * 0.66f, 10, 3.0f, 1.0f, N(COL_DATE), bg);
      }
      if (secs) hand(g, cx, cy, sa, R * 0.70f, 16, 1.0f, 0.6f, COL_RED, bg);
      g.fillSmoothCircle(cx, cy, 5, N(COL_WARN), bg);
      g.fillCircle(cx, cy, 2, bg);
      break;
    }
  }
  g.setTextDatum(TL_DATUM);
}

// Weekday in the left margin, day + month in the right margin.
void drawSideDate(const struct tm& lt, const ClockState& st) {
  String l, r1, r2;
  if (st.timeValid) { l = DOW[lt.tm_wday]; r1 = String(lt.tm_mday); r2 = MON[lt.tm_mon]; }
  const String night = st.night ? "n" : "d";
  tft.setTextSize(1);
  tft.setTextDatum(MC_DATUM);
  tft.setTextPadding(52);
  if (l + night != pvSideL) {
    pvSideL = l + night;
    tft.setTextColor(st.night ? dim565(COL_WARN) : COL_WARN, COL_BG);
    tft.drawString(l.length() ? l : String(" "), 28, CY, 4);
  }
  if (r1 + r2 + night != pvSideR) {
    pvSideR = r1 + r2 + night;
    tft.setTextColor(st.night ? dim565(COL_DATE) : COL_DATE, COL_BG);
    tft.drawString(r1.length() ? r1 : String(" "), 292, CY - 10, 4);
    tft.setTextColor(COL_MUTED, COL_BG);
    tft.drawString(r2.length() ? r2 : String(" "), 292, CY + 14, 2);
  }
  tft.setTextPadding(0);
  tft.setTextDatum(TL_DATUM);
}

}  // namespace

// -------------------------------------------------------------------------
void resetAnalog() {
  pvKey = -1;
  pvSideL = pvSideR = "\x01";
}

void renderAnalog(int style, const struct tm& lt, const ClockState& st) {
  // Redraw only when something visible moved: every second with the second
  // hand, every minute without it.
  const int moving = !st.timeValid ? 9999
                   : st.showSecondHand ? lt.tm_sec : 100 + lt.tm_hour * 60 + lt.tm_min;
  const int key = moving + style * 10000 + (st.night ? 100000 : 0)
                + (st.showSecondHand ? 0 : 200000);
  if (key != pvKey) {
    pvKey = key;
    if (faceReady) {
      face.fillSprite(COL_BG);
      drawDial(face, R, R, style, lt, st);
      face.pushSprite(CX - R, CY - R);
    } else {                                     // no canvas: draw straight on the panel
      tft.fillCircle(CX, CY, R, COL_BG);
      drawDial(tft, CX, CY, style, lt, st);
    }
  }
  drawSideDate(lt, st);
}

}  // namespace faces
