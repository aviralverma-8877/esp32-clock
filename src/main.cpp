// ============================================================================
//  Smart Desk Clock  —  Phase 1: standalone GPS clock
//  Target: ESP32-WROOM-32 ("RJ9 Adapter" board)
//  Display: ST7789 240x320 SPI panel (landscape) driven by TFT_eSPI
//  GPS: ATK-NEO-6M (NMEA, RX-only on GPIO32)
//
//  Two clock faces (digital / analog), switched with a button.
//    BTN1  short press : switch face (digital <-> analog)
//    BTN1  long  press : digital -> seconds on/off ; analog -> second hand on/off
//    BTN2  short press : toggle 12-hour (AM/PM) <-> 24-hour
//    BTN2  long  press : open WiFi setup (save/update credentials) anytime
//
//  Display setup (ST7789, BGR order, MADCTL rewrite) mirrors the user's
//  immich-esp-client project for the same board.
//
//  Time model:  NEO-6M (UTC, primary)  ->  ESP32 internal RTC (holdover).
// ============================================================================
#include <Arduino.h>
#include <TFT_eSPI.h>
#include <TinyGPSPlus.h>
#include <qrcode.h>
#include <time.h>
#include <math.h>
#include "pins.h"
#include "config.h"
#include "net_sync.h"

// ---- Display (TFT_eSPI; pins + ST7789 driver come from platformio.ini) --
TFT_eSPI tft = TFT_eSPI();

// Off-screen sprite for the analog face (flicker-free). Allocated in setup().
TFT_eSprite face = TFT_eSprite(&tft);
const int  FACE_R = 104;                 // analog face radius (px)
bool faceReady = false;

// ---- GPS on UART1, RX-only ----------------------------------------------
TinyGPSPlus gps;
HardwareSerial GPSser(1);

// ---- Colors (RGB565; panel BGR is fixed at MADCTL level in applyPanel) --
#define COL_BG        TFT_BLACK
#define COL_TIME      0x07FF            // cyan
#define COL_TIME_DIM  0x03EF            // dim cyan (night)
#define COL_DATE      TFT_WHITE
#define COL_MUTED     0x8410            // grey
#define COL_OK        0x07E0            // green
#define COL_WARN      0xFD20            // amber
#define COL_RED       0xF800            // second hand

// ---- UI state -----------------------------------------------------------
bool use24h         = USE_24H_DEFAULT;
bool showSeconds    = SHOW_SECONDS;
bool analogFace     = DEFAULT_FACE_ANALOG;
bool showSecondHand = SHOW_SECOND_HAND;
bool timeValid      = false;
bool portalForced   = false;    // set by BTN2 long-press to (re)open WiFi setup
unsigned long lastSyncMs    = 0;
unsigned long lastDrawMs     = 0;
unsigned long lastGpsCharMs  = 0;

// previous-frame caches for dirty redraw (no flicker, no full framebuffer)
String pvTime = "", pvAmPm = "", pvDate = "", pvDow = "";
int pvIconState   = -1;                  // packed GPS-icon state
int pvAnalogKey   = -1;                  // analog redraw key (sec or min)

const char* DOW[] = {"SUN","MON","TUE","WED","THU","FRI","SAT"};
const char* MON[] = {"JAN","FEB","MAR","APR","MAY","JUN",
                     "JUL","AUG","SEP","OCT","NOV","DEC"};

// ============================================================================
//  Debounced buttons with long-press (active LOW, external pull-ups).
// ============================================================================
const unsigned long DEBOUNCE_MS = 35;
const unsigned long LONGPRESS_MS = 800;
struct Btn {
  uint8_t pin; bool stable; bool last; unsigned long tChange, pressT; bool longFired;
};
Btn b1{BTN1, HIGH, HIGH, 0, 0, false};
Btn b2{BTN2, HIGH, HIGH, 0, 0, false};

// ============================================================================
//  Panel init — ST7789 with chosen rotation / BGR / inversion.
// ============================================================================
void applyPanel(uint8_t rotation, bool bgr, bool invert) {
  tft.setRotation(rotation);
  static const uint8_t kMadctl[4] = {0x00, 0x40 | 0x20, 0x40 | 0x80, 0x20 | 0x80};
  tft.writecommand(0x36);
  tft.writedata(kMadctl[rotation & 3] | (bgr ? 0x08 : 0x00));
  tft.invertDisplay(invert);
}

bool isNight(const struct tm& lt) { return (lt.tm_hour >= 22 || lt.tm_hour < 7); }

// ============================================================================
//  Dirty-cell monospace text (GLCD 6x8 font scaled); repaints changed chars.
// ============================================================================
void drawMono(int16_t x, int16_t y, uint8_t size,
              const String& s, String& prev, uint16_t fg, uint16_t bg) {
  const int16_t cw = 6 * size, ch = 8 * size;
  tft.setTextSize(size); tft.setTextWrap(false); tft.setTextFont(1);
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

// ============================================================================
//  GPS signal-bar icon (top-right corner). Redrawn only on state change.
// ============================================================================
void drawGpsIcon(bool valid, int sats, bool blinkOn) {
  int bars  = valid ? (sats >= 7 ? 3 : sats >= 4 ? 2 : sats >= 1 ? 1 : 0) : 0;
  int state = (valid ? 1000 : 0) + (sats < 0 ? 0 : min(sats, 99)) * 10
              + (valid ? 0 : (blinkOn ? 1 : 2));
  if (state == pvIconState) return;
  pvIconState = state;

  const int bx = tft.width() - 24, by = 4, baseY = by + 15, bw = 4, gap = 3;
  const int h[3] = {6, 10, 14};
  tft.fillRect(bx - 16, by - 2, 40, 20, COL_BG);         // clear box (+count)
  uint16_t col = valid ? (sats >= 1 ? COL_OK : COL_WARN) : COL_WARN;
  for (int i = 0; i < 3; i++) {
    int x = bx + i * (bw + gap);
    bool filled = valid ? (i < bars) : blinkOn;
    if (filled) tft.fillRect(x, baseY - h[i], bw, h[i], col);
    else        tft.drawRect(x, baseY - h[i], bw, h[i], COL_MUTED);
  }
  if (valid && sats >= 1) {
    tft.setTextFont(1); tft.setTextSize(1); tft.setTextColor(COL_MUTED, COL_BG);
    tft.setCursor(bx - 14, baseY - 7); tft.printf("%d", min(sats, 99));
  }
}

// ============================================================================
//  GPS -> ESP32 internal RTC
// ============================================================================
void syncTimeFromGps() {
  if (!gps.date.isValid() || !gps.time.isValid()) return;
  if (gps.date.year() < 2024) return;

  struct tm t = {};
  t.tm_year = gps.date.year() - 1900; t.tm_mon = gps.date.month() - 1;
  t.tm_mday = gps.date.day();
  t.tm_hour = gps.time.hour(); t.tm_min = gps.time.minute(); t.tm_sec = gps.time.second();

  setenv("TZ", "UTC0", 1); tzset();
  time_t epoch = mktime(&t);
  struct timeval tv = { epoch, 0 }; settimeofday(&tv, nullptr);
  setenv("TZ", net::tz().c_str(), 1); tzset();   // local zone (WiFi-learnt or default)

  timeValid = true; lastSyncMs = millis();
  Serial.printf("[SYNC] UTC %04d-%02d-%02d %02d:%02d:%02d  sats=%d\n",
                gps.date.year(), gps.date.month(), gps.date.day(),
                gps.time.hour(), gps.time.minute(), gps.time.second(),
                gps.satellites.isValid() ? gps.satellites.value() : 0);
  digitalWrite(LED_USER, HIGH); delay(30); digitalWrite(LED_USER, LOW);
}

// ============================================================================
//  Analog face — drawn into `face` sprite (or straight to tft as a fallback).
//  A clock "hand" is a tapered triangle; the second hand is a thin line.
// ============================================================================
void hand(TFT_eSPI& g, int cx, int cy, float ang, int len, int baseW, uint16_t col) {
  float s = sinf(ang), c = cosf(ang);          // 12 o'clock = up
  int ex = cx + (int)(len * s), ey = cy - (int)(len * c);
  int bx1 = cx + (int)(baseW * 0.5f * c), by1 = cy + (int)(baseW * 0.5f * s);
  int bx2 = cx - (int)(baseW * 0.5f * c), by2 = cy - (int)(baseW * 0.5f * s);
  g.fillTriangle(ex, ey, bx1, by1, bx2, by2, col);
}

void drawFace(TFT_eSPI& g, int cx, int cy, const struct tm& lt) {
  g.drawCircle(cx, cy, FACE_R - 1, COL_MUTED);
  g.drawCircle(cx, cy, FACE_R - 2, COL_MUTED);
  for (int i = 0; i < 12; i++) {                // hour ticks
    float a = i * 30 * DEG_TO_RAD;
    int ro = FACE_R - 5, ri = (i % 3 == 0) ? FACE_R - 17 : FACE_R - 10;
    uint16_t c = (i % 3 == 0) ? COL_DATE : COL_MUTED;
    int w = (i % 3 == 0) ? 3 : 1;
    for (int o = 0; o < w; o++)
      g.drawLine(cx + ri * sinf(a) + o - w/2, cy - ri * cosf(a),
                 cx + ro * sinf(a) + o - w/2, cy - ro * cosf(a), c);
  }
  float sa = lt.tm_sec * 6 * DEG_TO_RAD;
  float ma = (lt.tm_min * 6 + lt.tm_sec * 0.1f) * DEG_TO_RAD;
  float ha = ((lt.tm_hour % 12) * 30 + lt.tm_min * 0.5f) * DEG_TO_RAD;
  uint16_t hcol = isNight(lt) ? COL_TIME_DIM : COL_TIME;

  hand(g, cx, cy, ha, (int)(FACE_R * 0.52f), 9, hcol);      // hour
  hand(g, cx, cy, ma, (int)(FACE_R * 0.76f), 6, COL_DATE);  // minute
  if (showSecondHand) {
    g.drawLine(cx, cy, cx + (int)(FACE_R * 0.9f * sinf(sa)),
               cy - (int)(FACE_R * 0.9f * cosf(sa)), COL_RED);
  }
  g.fillCircle(cx, cy, 5, COL_DATE);
  g.fillCircle(cx, cy, 2, COL_BG);
}

void renderAnalog(const struct tm& lt) {
  int key = showSecondHand ? lt.tm_sec : lt.tm_min;
  if (key == pvAnalogKey) return;              // nothing moved
  pvAnalogKey = key;

  const int sx = tft.width() / 2, sy = tft.height() / 2;
  if (faceReady) {
    face.fillSprite(COL_BG);
    drawFace(face, FACE_R, FACE_R, lt);
    face.pushSprite(sx - FACE_R, sy - FACE_R);
  } else {
    tft.fillCircle(sx, sy, FACE_R, COL_BG);    // fallback: erase + redraw
    drawFace(tft, sx, sy, lt);
  }
}

// ============================================================================
//  Digital face — big centred time, weekday + date below.
// ============================================================================
void renderDigital(const struct tm& lt) {
  const uint16_t tcol = (timeValid && isNight(lt)) ? COL_TIME_DIM : COL_TIME;

  char buf[16]; String tstr, ampm = "";
  if (!timeValid) {
    tstr = showSeconds ? "--:--:--" : "--:--";
  } else {
    int h = lt.tm_hour;
    if (!use24h) { ampm = (h >= 12) ? "PM" : "AM"; h %= 12; if (h == 0) h = 12; }
    if (showSeconds) snprintf(buf, sizeof(buf), "%02d:%02d:%02d", h, lt.tm_min, lt.tm_sec);
    else             snprintf(buf, sizeof(buf), "%02d:%02d", h, lt.tm_min);
    tstr = buf;
  }
  const uint8_t tsize = showSeconds ? 6 : 7;
  const int16_t ty = showSeconds ? 70 : 64;
  int16_t tw = tstr.length() * 6 * tsize, tx = (tft.width() - tw) / 2;
  if (tstr.length() != pvTime.length()) {       // geometry changed -> clear band
    tft.fillRect(0, 56, tft.width(), 92, COL_BG);   // covers time + AM/PM row
    pvTime = ""; pvAmPm = "";
  }
  drawMono(tx, ty, tsize, tstr, pvTime, tcol, COL_BG);

  // AM/PM tucked on its own row just under the right end of the time,
  // so it never overlaps the seconds digits.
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

  String dow = timeValid ? DOW[lt.tm_wday] : "";
  String date = ""; char db[20];
  if (timeValid) { snprintf(db, sizeof(db), "%02d %s %04d", lt.tm_mday, MON[lt.tm_mon], lt.tm_year + 1900); date = db; }
  drawMono((tft.width() - (int)dow.length() * 18) / 2, 150, 3, dow, pvDow, COL_WARN, COL_BG);
  drawMono((tft.width() - (int)date.length() * 18) / 2, 190, 3, date, pvDate, COL_DATE, COL_BG);
}

// ============================================================================
void clearAll() {
  tft.fillScreen(COL_BG);
  pvTime = pvAmPm = pvDate = pvDow = "";
  pvIconState = -1; pvAnalogKey = -1;
}

void render() {
  time_t now = time(nullptr); struct tm lt; localtime_r(&now, &lt);
  if (analogFace) renderAnalog(lt);
  else            renderDigital(lt);
  int sats = gps.satellites.isValid() ? gps.satellites.value() : 0;
  drawGpsIcon(timeValid, sats, (millis() / 500) % 2);
}

// ============================================================================
void btnShort(Btn& b) {
  if (&b == &b1) { analogFace = !analogFace; clearAll(); render(); }   // switch face
  else { use24h = !use24h; if (!analogFace) { pvTime = pvAmPm = ""; } } // BTN2: 12/24h
}
void btnLong(Btn& b) {
  if (&b == &b1) {                                     // BTN1 long: seconds detail
    if (analogFace) { showSecondHand = !showSecondHand; pvAnalogKey = -1; }
    else            { showSeconds = !showSeconds; pvTime = ""; }
  } else {                                             // BTN2 long: open WiFi setup
    portalForced = true;
  }
}

void serviceButton(Btn& b) {
  unsigned long nowMs = millis();
  bool raw = digitalRead(b.pin);
  if (raw != b.last) { b.last = raw; b.tChange = nowMs; }
  if (raw != b.stable && nowMs - b.tChange > DEBOUNCE_MS) {
    b.stable = raw;
    if (b.stable == LOW) { b.pressT = nowMs; b.longFired = false; }   // pressed
    else if (!b.longFired) btnShort(b);                              // released (short)
  }
  if (b.stable == LOW && !b.longFired && nowMs - b.pressT > LONGPRESS_MS) {
    b.longFired = true; btnLong(b);
  }
}

// ============================================================================
//  QR code + full-screen message / WiFi-setup screens
// ============================================================================
static int gQrCx, gQrTop, gQrMax, gQrDrawn;
void drawQrCb(esp_qrcode_handle_t qr) {
  int size = esp_qrcode_get_size(qr), quiet = 2;
  int scale = max(1, gQrMax / (size + quiet * 2));
  int px = (size + quiet * 2) * scale, x0 = gQrCx - px / 2;
  tft.fillRect(x0, gQrTop, px, px, TFT_WHITE);
  for (int y = 0; y < size; y++)
    for (int x = 0; x < size; x++)
      if (esp_qrcode_get_module(qr, x, y))
        tft.fillRect(x0 + (x + quiet) * scale, gQrTop + (y + quiet) * scale, scale, scale, TFT_BLACK);
  gQrDrawn = px;
}
void drawQr(const String& text, int cx, int top, int maxPx) {
  gQrCx = cx; gQrTop = top; gQrMax = maxPx; gQrDrawn = 0;
  esp_qrcode_config_t cfg = ESP_QRCODE_CONFIG_DEFAULT();
  cfg.display_func = drawQrCb; cfg.qrcode_ecc_level = ESP_QRCODE_ECC_MED;
  esp_qrcode_generate(&cfg, text.c_str());
}

void drawMessage(const String& l1, const String& l2 = "") {
  tft.fillScreen(COL_BG);
  tft.setTextSize(1);                 // reset multiplier left by the big clock font
  tft.setTextDatum(MC_DATUM);
  tft.setTextColor(COL_TIME, COL_BG);
  tft.drawString(l1, tft.width() / 2, tft.height() / 2 - (l2.length() ? 12 : 0), 4);
  if (l2.length()) {
    tft.setTextColor(COL_MUTED, COL_BG);
    tft.drawString(l2, tft.width() / 2, tft.height() / 2 + 16, 2);
  }
  tft.setTextDatum(TL_DATUM);
}

// WiFi provisioning screen: QR to join the clock's hotspot + steps.
void drawPortalScreen() {
  tft.fillScreen(COL_BG);
  tft.setTextSize(1);                 // reset multiplier left by the big clock font
  // title across the top
  tft.setTextDatum(TC_DATUM);
  tft.setTextColor(COL_TIME, COL_BG);
  tft.drawString("Set WiFi to sync time", tft.width() / 2, 6, 2);
  // QR on the left
  drawQr(net::qrPayload(), 66, 34, 140);          // centre x=66, top=34
  // compact steps on the right (small font)
  tft.setTextDatum(TL_DATUM);
  const int x = 150; int y = 40;
  tft.setTextColor(COL_DATE, COL_BG); tft.drawString("1  Scan the QR", x, y, 1); y += 16;
  tft.setTextColor(COL_MUTED, COL_BG); tft.drawString("joins hotspot:", x + 10, y, 1); y += 12;
  tft.setTextColor(COL_WARN, COL_BG); tft.drawString(net::apName(), x + 10, y, 1); y += 20;
  tft.setTextColor(COL_DATE, COL_BG); tft.drawString("2  Open the page", x, y, 1); y += 16;
  tft.drawString("3  Pick your WiFi", x, y, 1); y += 22;
  tft.setTextColor(COL_MUTED, COL_BG);
  tft.drawString("Syncs time, then", x, y, 1); y += 12;
  tft.drawString("goes offline.", x, y, 1);
  // AP address hint under the QR
  tft.setTextDatum(TC_DATUM);
  tft.setTextColor(COL_MUTED, COL_BG);
  tft.drawString(net::portalIp(), 66, 182, 1);
  tft.setTextDatum(TL_DATUM);
}

// ============================================================================
//  Time acquisition: WiFi/NTP first, captive portal if needed, then offline.
//  GPS (handled in loop) can satisfy this at any time too.
// ============================================================================
bool portalShown = false;
unsigned long lastWifiTry = 0, lastWifiSync = 0, portalStartMs = 0;

void openPortal(unsigned long nowMs) { net::startPortal(); portalShown = false; portalStartMs = nowMs; }

void manageTime(unsigned long nowMs) {
  // user-requested WiFi (re)setup, even when the time is already known
  if (portalForced && !net::portalRunning()) openPortal(nowMs);

  if (net::portalRunning()) {
    if (!portalShown) { drawPortalScreen(); portalShown = true; }
    if (net::credsJustSaved()) {                    // user submitted WiFi -> save + sync
      net::stopPortal(); portalShown = false; portalForced = false;
      drawMessage("Connecting WiFi", "setting the time");
      if (net::syncOnce(WIFI_CONNECT_MS)) { timeValid = true; lastSyncMs = lastWifiSync = nowMs; }
      else { drawMessage("WiFi failed", "re-scan to retry"); delay(1600); openPortal(nowMs); }
      clearAll();
      return;
    }
    // a forced setup auto-closes after 90 s if we already have the time
    if (portalForced && timeValid && nowMs - portalStartMs > 90000UL) {
      net::stopPortal(); portalForced = false; portalShown = false; clearAll();
    }
    return;
  }

  if (timeValid) {                                  // periodic background NTP refresh
    if (WIFI_RESYNC_MS && net::haveCreds() && nowMs - lastWifiSync >= WIFI_RESYNC_MS) {
      lastWifiSync = nowMs;
      drawMessage("Refreshing time", "via WiFi");
      if (net::syncOnce(WIFI_CONNECT_MS)) lastSyncMs = nowMs;
      clearAll();
    }
    return;
  }

  // ---- no valid time yet ----
  if (nowMs < TIME_ACQUIRE_GRACE_MS) return;        // give GPS a chance first
  if (net::haveCreds()) {                           // try saved WiFi
    if (lastWifiTry == 0 || nowMs - lastWifiTry >= WIFI_RETRY_MS) {
      lastWifiTry = nowMs;
      drawMessage("Connecting WiFi", "setting the time");
      if (net::syncOnce(WIFI_CONNECT_MS)) { timeValid = true; lastSyncMs = lastWifiSync = nowMs; clearAll(); }
      else openPortal(nowMs);                       // creds bad / AP gone -> provision
    }
  } else {
    openPortal(nowMs);                              // first-run provisioning
  }
}

// ============================================================================
void setup() {
  Serial.begin(DEBUG_BAUD); delay(200);
  Serial.println("\n[BOOT] Smart Desk Clock — Phase 1 (GPS, ST7789, 2 faces)");

  pinMode(LED_USER, OUTPUT); digitalWrite(LED_USER, LOW);
  pinMode(BTN1, INPUT); pinMode(BTN2, INPUT);

  GPSser.begin(GPS_BAUD, SERIAL_8N1, GPS_RX, GPS_TX);
  net::begin(TZ_POSIX);           // load saved WiFi creds + timezone, apply TZ

  tft.init();
  applyPanel(DISPLAY_ROTATION, PANEL_BGR, PANEL_INVERT);

  face.setColorDepth(16);
  faceReady = (face.createSprite(2 * FACE_R + 1, 2 * FACE_R + 1) != nullptr);
  Serial.printf("[BOOT] analog sprite %s\n", faceReady ? "ready" : "FAILED (direct draw)");

  clearAll(); render();
  Serial.printf("[BOOT] display %dx%d, waiting for GPS NMEA on GPIO%d...\n",
                tft.width(), tft.height(), GPS_RX);
}

void loop() {
  while (GPSser.available()) { gps.encode(GPSser.read()); lastGpsCharMs = millis(); }
  unsigned long nowMs = millis();

  // GPS can set the time at any moment (free, no radio). Don't disturb a portal
  // session's screen with a resync redraw.
  if (gps.time.isUpdated() && (!timeValid || nowMs - lastSyncMs >= RESYNC_INTERVAL_MS))
    syncTimeFromGps();

  manageTime(nowMs);                 // WiFi/NTP acquisition + captive portal

  if (net::portalRunning()) {        // setup screen is up; just service the portal
    net::portalService();
    digitalWrite(LED_USER, (nowMs / 300) % 2);
    return;
  }

  serviceButton(b1); serviceButton(b2);
  if (!timeValid) digitalWrite(LED_USER, (nowMs / 500) % 2);
  if (nowMs - lastDrawMs >= 200) { lastDrawMs = nowMs; render(); }

  static unsigned long lastWarn = 0;
  if (lastGpsCharMs && nowMs - lastGpsCharMs > 5000 && nowMs - lastWarn > 5000) {
    lastWarn = nowMs;
    Serial.println("[WARN] no GPS data on GPIO32 for 5s — check antenna/wiring");
  }
}
