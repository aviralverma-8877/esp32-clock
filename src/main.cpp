// ============================================================================
//  Smart Desk Clock  —  GPS + WiFi/NTP clock
//  Target: ESP32-WROOM-32 ("RJ9 Adapter" board)
//  Display: ST7789 240x320 SPI panel (landscape) driven by TFT_eSPI
//  GPS: ATK-NEO-6M (NMEA, RX-only on GPIO32)
//
//  12 clock faces (6 digital, 6 analog — see faces_*.cpp), one button:
//    BTN1  short press : next face style (name shown briefly at the bottom)
//    BTN1  long  press : digital -> seconds on/off ; analog -> second hand on/off
//    BTN2  short press : toggle 12-hour (AM/PM) <-> 24-hour
//    BTN2  long  press : open WiFi setup (save/update credentials) anytime
//    While the WiFi setup screen is up, any button press closes ("skips") it.
//  Face + options are saved to flash and restored at boot.
//
//  Display setup (ST7789, BGR order, MADCTL rewrite) mirrors the user's
//  immich-esp-client project for the same board.
//
//  Time model:  GPS (NEO-6M) first, WiFi/NTP fallback  ->  ESP32 internal RTC.
// ============================================================================
#include <Arduino.h>
#include <TFT_eSPI.h>
#include <TinyGPSPlus.h>
#include <Preferences.h>
#include <qrcode.h>
#include <time.h>
#include "pins.h"
#include "config.h"
#include "display.h"
#include "faces.h"
#include "net_sync.h"

// ---- Display (TFT_eSPI; pins + ST7789 driver come from platformio.ini) --
TFT_eSPI    tft  = TFT_eSPI();
TFT_eSprite face = TFT_eSprite(&tft);   // shared off-screen canvas for all faces
bool        faceReady = false;

// ---- GPS on UART1, RX-only ----------------------------------------------
TinyGPSPlus gps;
HardwareSerial GPSser(1);

// ---- UI state (persisted in NVS namespace "ui") -------------------------
Preferences uiPrefs;
int  faceIdx        = 0;
bool use24h         = USE_24H_DEFAULT;
bool showSeconds    = SHOW_SECONDS;
bool showSecondHand = SHOW_SECOND_HAND;

bool timeValid      = false;
bool portalForced   = false;    // set by BTN2 long-press to (re)open WiFi setup
void closePortal();             // defined with the time-acquisition logic below
unsigned long lastSyncMs    = 0;
unsigned long lastDrawMs    = 0;
unsigned long lastGpsCharMs = 0;

int pvIconState = -1;           // packed GPS-icon state (redraw on change)

// Style-name toast in the bottom strip after switching faces.
const unsigned long TOAST_MS = 1500;
unsigned long toastUntil = 0;
bool toastDrawn = false;

void loadUiPrefs() {
  uiPrefs.begin("ui", false);
  faceIdx = uiPrefs.getInt("face", DEFAULT_FACE_ANALOG ? 6 : 0);
  if (faceIdx < 0 || faceIdx >= faces::count()) faceIdx = 0;
  use24h         = uiPrefs.getBool("h24",  USE_24H_DEFAULT);
  showSeconds    = uiPrefs.getBool("secs", SHOW_SECONDS);
  showSecondHand = uiPrefs.getBool("shand", SHOW_SECOND_HAND);
}
void saveUiPrefs() {            // putX only writes flash when the value changed
  uiPrefs.putInt("face", faceIdx);
  uiPrefs.putBool("h24", use24h);
  uiPrefs.putBool("secs", showSeconds);
  uiPrefs.putBool("shand", showSecondHand);
}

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
void clearAll() {
  tft.fillScreen(COL_BG);
  pvIconState = -1;
  toastDrawn = false;
  faces::reset();
}

void showToast() { toastUntil = millis() + TOAST_MS; toastDrawn = false; }

void serviceToast() {
  if (!toastUntil) return;
  if ((long)(millis() - toastUntil) >= 0) {           // expired: clear the strip
    tft.fillRect(0, TOAST_Y, tft.width(), tft.height() - TOAST_Y, COL_BG);
    toastUntil = 0; toastDrawn = false;
    return;
  }
  if (toastDrawn) return;
  toastDrawn = true;
  char buf[40];
  snprintf(buf, sizeof(buf), "%s  %s   %d/%d", faces::name(faceIdx),
           faces::isAnalog(faceIdx) ? "analog" : "digital", faceIdx + 1, faces::count());
  tft.fillRect(0, TOAST_Y, tft.width(), tft.height() - TOAST_Y, COL_BG);
  tft.setTextSize(1); tft.setTextDatum(TC_DATUM);
  tft.setTextColor(COL_MUTED, COL_BG);
  tft.drawString(buf, tft.width() / 2, TOAST_Y, 2);
  tft.setTextDatum(TL_DATUM);
}

void render() {
  time_t now = time(nullptr); struct tm lt; localtime_r(&now, &lt);
  ClockState st{timeValid, use24h, showSeconds, showSecondHand, timeValid && isNight(lt)};
  faces::render(faceIdx, lt, st);
  int sats = gps.satellites.isValid() ? gps.satellites.value() : 0;
  drawGpsIcon(timeValid, sats, (millis() / 500) % 2);
  serviceToast();
}

// ============================================================================
void btnShort(Btn& b) {
  if (net::portalRunning()) { closePortal(); return; }                 // skip setup
  if (&b == &b1) {                                                     // next face style
    faceIdx = (faceIdx + 1) % faces::count();
    showToast();
  } else {
    use24h = !use24h;                                                  // BTN2: 12/24h
  }
  saveUiPrefs(); clearAll(); render();
}
void btnLong(Btn& b) {
  if (net::portalRunning()) { closePortal(); return; }                 // skip setup
  if (&b == &b1) {                                     // BTN1 long: seconds detail
    if (faces::isAnalog(faceIdx)) showSecondHand = !showSecondHand;
    else                          showSeconds    = !showSeconds;
    saveUiPrefs(); clearAll(); render();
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
  tft.drawString("goes offline.", x, y, 1); y += 22;
  tft.setTextColor(COL_DATE, COL_BG);
  tft.drawString("Any button: skip", x, y, 1);
  // AP address hint under the QR
  tft.setTextDatum(TC_DATUM);
  tft.setTextColor(COL_MUTED, COL_BG);
  tft.drawString(net::portalIp(), 66, 182, 1);
  tft.setTextDatum(TL_DATUM);
}

// ============================================================================
//  Time acquisition: GPS gets a head start (handled in loop, can set the time
//  at any moment), then saved WiFi/NTP, then the captive portal if needed.
// ============================================================================
bool portalShown = false;
unsigned long lastWifiTry = 0, lastWifiSync = 0, portalStartMs = 0;
unsigned long portalSkippedMs = 0;      // when the user last skipped setup (0 = never)

void openPortal(unsigned long nowMs) { net::startPortal(); portalShown = false; portalStartMs = nowMs; }

// Close the setup portal and go back to the clock. If the user skipped it,
// don't nag again for PORTAL_SNOOZE_MS (GPS may still deliver the time).
void closePortal() {
  net::stopPortal();
  portalShown = false; portalForced = false;
  portalSkippedMs = millis() | 1;       // |1 keeps it non-zero
  clearAll();
}

void manageTime(unsigned long nowMs) {
  // user-requested WiFi (re)setup, even when the time is already known
  if (portalForced && !net::portalRunning()) openPortal(nowMs);

  if (net::portalRunning()) {
    // GPS delivered the time while the automatic (first-run / no-time) portal
    // was up: no reason to keep waiting for WiFi, go back to the clock.
    if (timeValid && !portalForced) {
      net::stopPortal(); portalShown = false; clearAll();
      return;
    }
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
  if (portalSkippedMs && nowMs - portalSkippedMs < PORTAL_SNOOZE_MS) return;  // user said skip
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
#ifdef FW_VERSION
  Serial.println("\n[BOOT] Smart Desk Clock fw " FW_VERSION);
#else
  Serial.println("\n[BOOT] Smart Desk Clock (dev build)");
#endif

  pinMode(LED_USER, OUTPUT); digitalWrite(LED_USER, LOW);
  pinMode(BTN1, INPUT); pinMode(BTN2, INPUT);

  GPSser.begin(GPS_BAUD, SERIAL_8N1, GPS_RX, GPS_TX);
  net::begin(TZ_POSIX);           // load saved WiFi creds + timezone, apply TZ
  loadUiPrefs();                  // face + 12/24h + seconds options

  tft.init();
  applyPanel(DISPLAY_ROTATION, PANEL_BGR, PANEL_INVERT);

  face.setColorDepth(16);
  faceReady = (face.createSprite(CANVAS, CANVAS) != nullptr);
  Serial.printf("[BOOT] canvas sprite %s, face %d (%s)\n",
                faceReady ? "ready" : "FAILED (direct draw)", faceIdx, faces::name(faceIdx));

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
  serviceButton(b1); serviceButton(b2);   // also live on the setup screen (skip)

  // Serial shortcuts mirroring the buttons (handy for testing over USB):
  //   f = next face (BTN1 short)  s = seconds toggle (BTN1 long)  h = 12/24h (BTN2)
  while (Serial.available()) {
    char c = Serial.read();
    if (c == 'f')      { btnShort(b1); Serial.printf("[UI] face %d: %s\n", faceIdx, faces::name(faceIdx)); }
    else if (c == 's') btnLong(b1);
    else if (c == 'h') btnShort(b2);
  }

  if (net::portalRunning()) {        // setup screen is up; just service the portal
    net::portalService();
    digitalWrite(LED_USER, (nowMs / 300) % 2);
    return;
  }

  if (!timeValid) digitalWrite(LED_USER, (nowMs / 500) % 2);
  if (nowMs - lastDrawMs >= 200) { lastDrawMs = nowMs; render(); }

  static unsigned long lastWarn = 0;
  if (lastGpsCharMs && nowMs - lastGpsCharMs > 5000 && nowMs - lastWarn > 5000) {
    lastWarn = nowMs;
    Serial.println("[WARN] no GPS data on GPIO32 for 5s — check antenna/wiring");
  }
}
