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
//    BOOT  press       : clock face <-> clock + calendar screen
//    While the WiFi setup screen is up, any button press closes ("skips") it.
//  Face + options are saved to flash and restored at boot.
//
//  Google Calendar (optional, secret iCal URL entered in the WiFi setup page):
//  the BOOT button toggles a clock + calendar screen (the faces show only the
//  clock), and a full-screen reminder appears CAL_REMIND_MIN before / at the
//  start of each event (any button dismisses it).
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
#include "calendar.h"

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

// Calendar: local copy of the background task's snapshot.
cal::Snapshot calSnap;
uint32_t calSeen = 0xFFFFFFFF;
bool calendarScreen = false;    // BOOT button: clock + calendar screen instead of the face

// Reminder alert (full screen until a button press or CAL_ALERT_MS).
struct AlertKey { uint32_t uid; int64_t start; uint8_t stage; };
AlertKey alerted[12]; int alertedNext = 0;
bool alertActive = false;
unsigned long alertUntil = 0;

// Style-name toast in the bottom strip after switching faces.
const unsigned long TOAST_MS = 1500;
unsigned long toastUntil = 0;
bool toastDrawn = false;

void loadUiPrefs() {
  uiPrefs.begin("ui", false);
  int firstAnalog = 0;
  while (firstAnalog < faces::count() - 1 && !faces::isAnalog(firstAnalog)) firstAnalog++;
  faceIdx = uiPrefs.getInt("face", DEFAULT_FACE_ANALOG ? firstAnalog : 0);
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
Btn b0{BTN_BOOT, HIGH, HIGH, 0, 0, false};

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

  // UTC date -> epoch without touching TZ (the calendar task converts local
  // times on the other core and must never see a temporary TZ=UTC).
  int y = gps.date.year(), m = gps.date.month();
  y -= m <= 2;
  const long era = y / 400, yoe = y - era * 400;
  const long doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + gps.date.day() - 1;
  const long days = era * 146097 + yoe * 365 + yoe / 4 - yoe / 100 + doy - 719468;
  time_t epoch = (time_t)days * 86400 + gps.time.hour() * 3600 + gps.time.minute() * 60
                 + gps.time.second();
  struct timeval tv = { epoch, 0 }; settimeofday(&tv, nullptr);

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

// ============================================================================
//  Calendar: next-event line + reminder alerts
// ============================================================================
String hhmm(time_t t) {
  struct tm l; localtime_r(&t, &l);
  char b[12];
  if (use24h) snprintf(b, sizeof(b), "%02d:%02d", l.tm_hour, l.tm_min);
  else { int h = l.tm_hour % 12; if (!h) h = 12; snprintf(b, sizeof(b), "%d:%02d%s", h, l.tm_min, l.tm_hour >= 12 ? "pm" : "am"); }
  return String(b);
}

void updateCalendar() {
  if (cal::version() == calSeen) return;
  cal::snapshot(calSnap);
  calSeen = calSnap.version;
}

// Word-wrap `s` into lines of <= 300 px in `font`, centred from y. Draws only
// when `draw`. Returns whether it all fit in maxLines; if not (and drawing),
// the last line ends with "...".
bool wrapTitle(const String& s, uint8_t font, int maxLines, int y, bool draw) {
  const int lineH = font == 4 ? 32 : 18;
  String rest = s;
  for (int line = 0; line < maxLines && rest.length(); line++) {
    int cut = rest.length();
    while (cut > 0 && tft.textWidth(rest.substring(0, cut), font) > 300) {
      int sp = rest.lastIndexOf(' ', cut - 1);
      cut = sp > 0 ? sp : cut - 1;
    }
    if (cut <= 0) cut = 1;
    String out = rest.substring(0, cut);
    rest = rest.substring(cut); rest.trim();
    if (draw && line == maxLines - 1 && rest.length()) {   // truncated: end with "..."
      while (out.length() && tft.textWidth(out + "...", font) > 300) out.remove(out.length() - 1);
      out.trim(); out += "...";
    }
    if (draw) tft.drawString(out, tft.width() / 2, y, font);
    y += lineH;
  }
  return rest.length() == 0;
}

void drawAlert(const ical::Event& e, int stage, time_t now) {
  tft.fillScreen(COL_BG);
  tft.setTextSize(1);
  tft.setTextDatum(TC_DATUM);
  char title[24];
  if (stage == 0) snprintf(title, sizeof(title), "IN %ld MIN", (long)((e.start - now + 59) / 60));
  else            snprintf(title, sizeof(title), "STARTING NOW");
  tft.setTextColor(COL_WARN, COL_BG);
  tft.drawString(title, tft.width() / 2, 22, 4);
  // word-wrap the full title: big font if it wraps into 3 lines, else small
  // font over 6 (ending in "..." if even that isn't enough)
  const String title0 = e.summary[0] ? String(e.summary) : String("(no title)");
  const bool big = wrapTitle(title0, 4, 3, 0, false);
  const uint8_t font = big ? 4 : 2;
  tft.setTextColor(COL_DATE, COL_BG);
  wrapTitle(title0, font, big ? 3 : 6, big ? 66 : 62, true);
  tft.setTextColor(COL_TIME, COL_BG);
  tft.drawString(hhmm((time_t)e.start) + " - " + hhmm((time_t)e.end), tft.width() / 2, 180, 4);
  tft.setTextColor(COL_MUTED, COL_BG);
  tft.drawString("press any button", tft.width() / 2, 220, 2);
  tft.setTextDatum(TL_DATUM);
}

bool wasAlerted(uint32_t uid, int64_t start, uint8_t stage) {
  for (const AlertKey& k : alerted) if (k.uid == uid && k.start == start && k.stage == stage) return true;
  return false;
}

void checkAlerts(time_t now) {
  if (alertActive || !timeValid || net::portalRunning()) return;
  for (int i = 0; i < calSnap.n; i++) {
    const ical::Event& e = calSnap.ev[i];
    if (e.allDay) continue;
    int stage = -1;
    if (now >= e.start - CAL_REMIND_MIN * 60LL && now < e.start) stage = 0;
    else if (now >= e.start && now < e.start + 120) stage = 1;
    if (stage < 0 || wasAlerted(e.uid, e.start, stage)) continue;
    alerted[alertedNext] = {e.uid, e.start, (uint8_t)stage};
    alertedNext = (alertedNext + 1) % (int)(sizeof(alerted) / sizeof(alerted[0]));
    Serial.printf("[cal] alert: %s (%s)\n", e.summary, stage ? "now" : "soon");
    alertActive = true;
    alertUntil = millis() + CAL_ALERT_MS;
    drawAlert(e, stage, now);
    return;
  }
}

void endAlert() {
  alertActive = false;
  digitalWrite(LED_USER, LOW);
  clearAll();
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
  updateCalendar();
  ClockState st{timeValid, use24h, showSeconds, showSecondHand, timeValid && isNight(lt),
                now, &calSnap};
  if (calendarScreen) faces::renderCalendar(lt, st);
  else                faces::render(faceIdx, lt, st);
  int sats = gps.satellites.isValid() ? gps.satellites.value() : 0;
  drawGpsIcon(timeValid, sats, (millis() / 500) % 2);
  serviceToast();
}

// ============================================================================
void btnShort(Btn& b) {
  if (alertActive) { endAlert(); render(); return; }                   // dismiss reminder
  if (net::portalRunning()) { closePortal(); return; }                 // skip setup
  if (&b == &b0) {                                                     // BOOT: calendar screen
    calendarScreen = !calendarScreen;
    if (calendarScreen) { toastUntil = 0; toastDrawn = false; }   // its list uses the toast strip
    Serial.printf("[UI] %s\n", calendarScreen ? "calendar screen" : "clock face");
  } else if (&b == &b1) {                                              // next face style
    calendarScreen = false;
    faceIdx = (faceIdx + 1) % faces::count();
    showToast();
  } else {
    use24h = !use24h;                                                  // BTN2: 12/24h
  }
  saveUiPrefs(); clearAll(); render();
}
void btnLong(Btn& b) {
  if (alertActive) { endAlert(); render(); return; }                   // dismiss reminder
  if (net::portalRunning()) { closePortal(); return; }                 // skip setup
  if (&b == &b0) { btnShort(b); return; }             // BOOT long = same as short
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

// ---- USB setup -------------------------------------------------------------
// The GitHub page (Web Serial) sends one command per line, starting with '@':
//   @info                       -> @info fw=.. time=0/1 ssid=<pct> pass=0/1 cal=0/1 calst=<pct> calv=<n> portal=0/1
//                                  (calv counts finished calendar downloads)
//   @scan                       -> @net <rssi> <open> <ssid-pct> ... then @scan <n>
//   @set ssid=..&pass=..&cal=..&calx=1   (values %-encoded; pass/cal optional)
//                               -> @saved cal=<note-pct>, then @sync ok | @sync fail <reason-pct>
//   @forget                     -> clears saved WiFi + calendar -> @forgot
// Replies start with '@' so they stand out from the normal log.
void serialCmdInfo() {
  cal::Snapshot s; cal::snapshot(s);
#ifdef FW_VERSION
  const char* fw = FW_VERSION;
#else
  const char* fw = "dev";
#endif
  Serial.printf("@info fw=%s time=%d ssid=%s pass=%d cal=%d calst=%s calv=%u portal=%d\n", fw, timeValid ? 1 : 0,
                net::pctEncode(net::savedSsid()).c_str(), net::havePass() ? 1 : 0,
                net::hasCalendar() ? 1 : 0, net::pctEncode(String(s.status)).c_str(),
                (unsigned)s.attempts, net::portalRunning() ? 1 : 0);
}

void serialCmdSet(const String& args) {
  String ssid, pass, calUrl; bool calx = false, haveSsid = false;
  int i = 0;
  while (i < (int)args.length()) {
    int amp = args.indexOf('&', i); if (amp < 0) amp = args.length();
    const String kv = args.substring(i, amp);
    const int eq = kv.indexOf('=');
    const String k = eq < 0 ? kv : kv.substring(0, eq);
    const String v = eq < 0 ? String() : net::pctDecode(kv.substring(eq + 1));
    if (k == "ssid") { ssid = v; haveSsid = true; }
    else if (k == "pass") pass = v;
    else if (k == "cal") calUrl = v;
    else if (k == "calx") calx = v == "1";
    i = amp + 1;
  }
  if (!haveSsid) ssid = net::savedSsid();          // calendar-only change keeps WiFi
  ssid.trim();
  if (!ssid.length()) { Serial.println("@err no WiFi network given"); return; }
  // Leave the portal first (it owns the radio), then hold the radio while the
  // credentials change so a calendar download can't be using them.
  if (net::portalRunning()) net::stopPortal();
  portalShown = false; portalForced = false;
  const bool locked = net::lockRadio(15000);
  const String note = net::applySettings(ssid, pass, calUrl, calx);
  if (locked) net::unlockRadio();
  Serial.printf("@saved cal=%s\n", net::pctEncode(note).c_str());

  // Same as saving from the setup page: connect, set the time.
  drawMessage("Connecting WiFi", "setting the time");
  const unsigned long nowMs = millis();
  const bool ok = net::syncOnce(WIFI_CONNECT_MS);
  if (ok) { timeValid = true; lastSyncMs = lastWifiSync = nowMs; }
  if (ok && net::hasCalendar()) cal::refreshNow();  // WiFi may have been the problem: retry now
  if (ok) Serial.println("@sync ok");
  else Serial.printf("@sync fail %s\n", net::pctEncode(net::lastError()).c_str());
  if (!ok) { drawMessage("WiFi failed", net::lastError().substring(0, 26)); delay(2500); }
  clearAll();
}

void serialCommand(String line) {
  line.trim();
  if (line == "info") serialCmdInfo();
  else if (line == "scan") net::printScan(Serial);
  else if (line.startsWith("set ")) serialCmdSet(line.substring(4));
  else if (line == "forget") { net::forgetSettings(); Serial.println("@forgot"); }
  else Serial.println("@err unknown command");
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
      if (net::syncOnce(WIFI_CONNECT_MS)) {
        timeValid = true; lastSyncMs = lastWifiSync = nowMs;
        if (net::hasCalendar()) cal::refreshNow();   // WiFi may have been the problem: retry now
      }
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
    // not while a reminder is on screen: the "Refreshing" message would wipe it
    if (WIFI_RESYNC_MS && net::haveCreds() && !alertActive && nowMs - lastWifiSync >= WIFI_RESYNC_MS) {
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
  Serial.setRxBufferSize(1024);   // a USB-setup line (long password + calendar URL) fits
  Serial.begin(DEBUG_BAUD); delay(200);
#ifdef FW_VERSION
  Serial.println("\n[BOOT] Smart Desk Clock fw " FW_VERSION);
#else
  Serial.println("\n[BOOT] Smart Desk Clock (dev build)");
#endif

  pinMode(LED_USER, OUTPUT); digitalWrite(LED_USER, LOW);
  pinMode(BTN1, INPUT); pinMode(BTN2, INPUT);
  pinMode(BTN_BOOT, INPUT_PULLUP);

  GPSser.begin(GPS_BAUD, SERIAL_8N1, GPS_RX, GPS_TX);
  net::begin(TZ_POSIX);           // load saved WiFi creds + timezone, apply TZ
  loadUiPrefs();                  // face + 12/24h + seconds options
  cal::begin();                   // background calendar download (if a URL is set)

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
  serviceButton(b0);

  // Serial shortcuts mirroring the buttons (handy for testing over USB):
  //   f = next face (BTN1 short)  s = seconds toggle (BTN1 long)  h = 12/24h (BTN2)
  //   w = open WiFi / calendar setup (BTN2 long)   a = calendar screen (BOOT)
  static String serLine;               // an '@' command being received
  static bool serCmd = false;
  while (Serial.available()) {
    char c = Serial.read();
    if (serCmd) {
      if (c == '\n' || c == '\r') { serCmd = false; serialCommand(serLine); serLine = ""; }
      else if (serLine.length() < 1024) serLine += c;
      continue;
    }
    if (c == '@') { serCmd = true; serLine = ""; continue; }
    if (c == 'f')      { btnShort(b1); Serial.printf("[UI] face %d: %s\n", faceIdx, faces::name(faceIdx)); }
    else if (c == 's') btnLong(b1);
    else if (c == 'h') btnShort(b2);
    else if (c == 'w') btnLong(b2);
    else if (c == 'n') net::portalRescan();
    else if (c == 'a') btnShort(b0);
    else if (c == 'r') cal::refreshNow();
  }

  if (net::calendarJustChanged()) cal::refreshNow();   // new URL from the portal

  if (net::portalRunning()) {        // setup screen is up; just service the portal
    net::portalService();
    digitalWrite(LED_USER, (nowMs / 300) % 2);
    return;
  }

  updateCalendar();
  checkAlerts(time(nullptr));
  if (alertActive) {                 // reminder on screen: blink, wait for button / timeout
    digitalWrite(LED_USER, (nowMs / 120) % 2);
    if ((long)(nowMs - alertUntil) >= 0) { endAlert(); render(); }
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
