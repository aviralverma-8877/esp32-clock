// ============================================================================
//  net_sync.cpp — WiFi + NTP time sync, used only to set the clock.
// ============================================================================
#include "net_sync.h"
#include "config.h"
#include "captive_dns.h"

#include <WiFi.h>
#include <WebServer.h>
#include <HTTPClient.h>
#include <Preferences.h>
#include <ArduinoJson.h>
#include <esp_sntp.h>
#include <time.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>

namespace net {
namespace {

Preferences prefs;
String gSsid, gPass, gTz = "UTC0";
String gCal;                         // Google Calendar secret iCal URL ("" = none)
SemaphoreHandle_t calMtx = nullptr;  // gCal: written by the portal, read by the calendar task
bool calFlag = false;                // calendar URL changed in the portal
SemaphoreHandle_t radioMtx = nullptr;
volatile bool preempt = false;       // a foreground user is waiting for the radio
WebServer server(80);
CaptiveDns dns;
bool portalUp = false;
bool portalHasRadio = false;         // false while the portal waits for the radio
bool credsFlag = false;
String gApName;
volatile uint8_t lastDiscReason = 0;  // last STA disconnect reason (WiFi event task)
char connErr[64] = "";               // last connectSta failure (written under the radio lock)
char syncErr[64] = "";               // last syncOnce failure (loop task only)

// A short, user-facing reason for a failed connect.
String connectError(uint8_t reason) {
  switch (reason) {
    case WIFI_REASON_NO_AP_FOUND:
      return "network not found (it must be 2.4 GHz and in range)";
    case WIFI_REASON_AUTH_FAIL: case WIFI_REASON_4WAY_HANDSHAKE_TIMEOUT:
    case WIFI_REASON_HANDSHAKE_TIMEOUT: case WIFI_REASON_AUTH_EXPIRE:
      return "wrong password";
    case 0: return "no answer from the router (timeout)";
    default: return "could not connect (reason " + String(reason) + ")";
  }
}

const char* PORTAL_IP = "192.168.4.1";

// Build a fixed-offset POSIX TZ string from a UTC offset in seconds.
// POSIX writes the offset with the opposite sign of UTC, e.g. +5:30 -> "UTC-5:30".
String posixFromOffset(long offsetSec) {
  char sign = (offsetSec >= 0) ? '-' : '+';
  long mag = labs(offsetSec);
  int hh = mag / 3600, mm = (mag % 3600) / 60;
  char buf[24];
  if (mm) snprintf(buf, sizeof(buf), "UTC%c%d:%02d", sign, hh, mm);
  else    snprintf(buf, sizeof(buf), "UTC%c%d", sign, hh);
  return String(buf);
}

void applyTz() { setenv("TZ", gTz.c_str(), 1); tzset(); }

// Escape text for HTML element content and single/double-quoted attributes.
// SSIDs come from the air (nearby networks) and from the form, so never trust them.
String htmlEscape(const String& in) {
  String out; out.reserve(in.length() + 8);
  for (size_t i = 0; i < in.length(); i++) {
    char c = in[i];
    switch (c) {
      case '&':  out += "&amp;";  break;
      case '<':  out += "&lt;";   break;
      case '>':  out += "&gt;";   break;
      case '"':  out += "&quot;"; break;
      case '\'': out += "&#39;";  break;
      default:   out += c;
    }
  }
  return out;
}

// Ask a free geo-IP service for this connection's UTC offset + zone name.
// Non-fatal: on failure we keep whatever TZ we already have.
bool fetchTimezone() {
  HTTPClient http;
  http.setConnectTimeout(4000); http.setTimeout(4000);
  if (!http.begin("http://ip-api.com/json/?fields=status,offset,timezone")) return false;
  int code = http.GET();
  bool ok = false;
  if (code == 200) {
    JsonDocument doc;
    if (!deserializeJson(doc, http.getStream()) && doc["status"] == "ok") {
      long off = doc["offset"] | 0;      // seconds east of UTC (incl. DST)
      gTz = posixFromOffset(off);
      prefs.putString("tz", gTz);
      Serial.printf("[net] timezone %s  offset %lds -> TZ=%s\n",
                    (const char*)(doc["timezone"] | "?"), off, gTz.c_str());
      ok = true;
    }
  }
  http.end();
  return ok;
}


// Portal HTML -------------------------------------------------------------
String pageHead(const String& title) {
  return "<!doctype html><meta charset=utf-8>"
         "<meta name=viewport content='width=device-width,initial-scale=1'>"
         "<title>" + title + "</title><style>"
         "body{font:16px system-ui;margin:0;background:#0c0e12;color:#e8ebf1}"
         "main{max-width:420px;margin:0 auto;padding:24px 18px}"
         "h1{font-size:22px}label{display:block;margin:14px 0 4px;color:#9aa3b5}"
         "input,select{width:100%;padding:11px;border-radius:9px;border:1px solid #2a3140;"
         "background:#151922;color:#e8ebf1;font-size:16px;box-sizing:border-box}"
         "button{margin-top:20px;width:100%;padding:13px;border:0;border-radius:10px;"
         "background:#2bc2e3;color:#06222b;font-size:17px;font-weight:600}"
         ".m{color:#9aa3b5;font-size:14px;margin-top:16px}"
         ".nets{border:1px solid #2a3140;border-radius:9px;overflow:hidden}"
         ".net{display:flex;align-items:center;gap:10px;margin:0;padding:12px;color:#e8ebf1;"
         "border-bottom:1px solid #2a3140}"
         ".net input{width:auto;margin:0}.nm{flex:1;word-break:break-all}"
         ".sg{color:#2bc2e3;font-size:13px;white-space:nowrap}"
         ".nets>input{border:0;border-radius:0}"
         ".btn2{display:block;text-align:center;margin-top:10px;padding:10px;border:1px solid #2a3140;"
         "border-radius:9px;color:#2bc2e3;text-decoration:none}</style><main>";
}

// Async WiFi scan. With the AP running a full scan takes ~7-8 s, but the core
// reports WIFI_SCAN_FAILED once 6 s have passed (its timeout is 20 x the
// per-channel time). Restarting then aborts the scan that is still running
// and yields an empty list, so we track our own start time and keep waiting.
constexpr uint32_t SCAN_WAIT_MS = 15000;
uint32_t scanStartMs = 0;

void startScan() {
  WiFi.scanDelete();
  const int r = WiFi.scanNetworks(true);
  scanStartMs = millis() | 1;
  Serial.printf("[net] scan start -> %d\n", r);
}

// >= 0: networks found; -1: still scanning (or we're still within SCAN_WAIT_MS)
int scanState() {
  const int st = WiFi.scanComplete();
  if (st >= 0) return st;
  if (scanStartMs && millis() - scanStartMs < SCAN_WAIT_MS) return -1;
  return st;                                              // -2: never started / gave up
}

// Nearby networks from the last scan: unique SSIDs, strongest first.
struct Net { String ssid; int rssi; bool open; };
int listNetworks(Net* out, int max) {
  const int n = WiFi.scanComplete();
  int k = 0;
  for (int i = 0; i < n; i++) {
    const String ssid = WiFi.SSID(i);
    if (!ssid.length()) continue;                         // hidden network
    int j = 0;
    while (j < k && out[j].ssid != ssid) j++;
    if (j < k) { if (WiFi.RSSI(i) > out[j].rssi) out[j].rssi = WiFi.RSSI(i); continue; }
    if (k == max) continue;
    out[k++] = {ssid, WiFi.RSSI(i), WiFi.encryptionType(i) == WIFI_AUTH_OPEN};
  }
  for (int a = 1; a < k; a++)                             // sort by signal
    for (int b = a; b > 0 && out[b].rssi > out[b - 1].rssi; b--) { Net t = out[b]; out[b] = out[b - 1]; out[b - 1] = t; }
  return k;
}

const char* bars(int rssi) {
  return rssi >= -55 ? "&#9602;&#9604;&#9606;&#9608;" : rssi >= -67 ? "&#9602;&#9604;&#9606;"
       : rssi >= -78 ? "&#9602;&#9604;" : "&#9602;";
}

void handleRoot() {
  const int state = scanState();                          // -1 running, -2 none yet
  if (state < 0) {
    if (state == -2) startScan();
    String p = pageHead("Scanning");
    p += "<meta http-equiv=refresh content=2><h1>Scanning for WiFi&hellip;</h1>"
         "<p class=m>This takes a few seconds.</p></main>";
    server.send(200, "text/html", p);
    return;
  }

  const bool haveCal = gCal.length() > 0;
  Net nets[20];
  const int n = listNetworks(nets, 20);
  bool savedListed = false;
  for (int i = 0; i < n; i++) savedListed |= nets[i].ssid == gSsid;

  String p = pageHead("Clock WiFi setup");
  p += "<h1>Set up WiFi</h1>"
       "<p class=m>The clock uses WiFi only to get the time (and your calendar, if set), "
       "then goes offline.</p>"
       "<form method=POST action=/save>"
       "<label>Choose your network</label><div class=nets>";
  if (!n) p += "<p class=m>No networks found.</p>";
  for (int i = 0; i < n; i++) {
    const String e = htmlEscape(nets[i].ssid);
    const bool checked = nets[i].ssid == gSsid || (!gSsid.length() && i == 0);
    p += "<label class=net><input type=radio name=s value='" + e + "'" + (checked ? " checked" : "") +
         "><span class=nm>" + e + "</span><span class=sg>" + (nets[i].open ? "" : "&#128274; ") +
         bars(nets[i].rssi) + "</span></label>";
  }
  const bool other = !n || (gSsid.length() && !savedListed);
  p += "<label class=net><input type=radio name=s id=so_r value=''" + String(other ? " checked" : "") +
       "><span class=nm>Other / hidden network</span></label>"
       "<input name=so placeholder='Network name' oninput=\"so_r.checked=true\" value='" +
       (other ? htmlEscape(gSsid) : String()) + "'>"
       "</div><a class=btn2 href=/rescan>&#8635; Scan again</a>"
       "<label>Password</label><input name=p type=password" +
       String(gSsid.length() ? " placeholder='unchanged if empty'" : "") + ">"
       "<label>Google Calendar (optional)</label>"
       "<input name=c type=url autocomplete=off placeholder='" +
       String(haveCal ? "set - leave empty to keep" : "https://calendar.google.com/calendar/ical/...") + "'>";
  if (haveCal) p += "<label><input type=checkbox name=cx style='width:auto'> Remove calendar</label>";
  p += "<p class=m>Paste your calendar's <b>secret address in iCal format</b>: Google Calendar "
       "&rarr; Settings &rarr; your calendar &rarr; Integrate calendar. Anyone with this address "
       "can read the calendar; it is stored only on this clock.</p>"
       "<button type=submit>Save &amp; sync time</button></form>";
  p += "</main>";
  server.send(200, "text/html", p);
}

void handleRescan() {
  startScan();
  server.sendHeader("Location", "/", true);
  server.send(302, "text/plain", "");
}

void setCalUrl(const String& url) {
  xSemaphoreTake(calMtx, portMAX_DELAY);
  gCal = url;
  xSemaphoreGive(calMtx);
}

}  // namespace

// Save WiFi + calendar settings; shared by the portal form and USB setup.
// An empty password with the same SSID keeps the saved one. Returns a short
// note on what happened to the calendar address.
String applySettings(const String& ssidIn, const String& passIn, const String& calIn, bool removeCal) {
  String ssid = ssidIn; ssid.trim();
  String pass = passIn;
  if (pass.length() == 0 && ssid == gSsid) pass = gPass;   // keep the saved password
  gSsid = ssid; gPass = pass;
  prefs.putString("ssid", gSsid);
  prefs.putString("pass", gPass);

  String calNote = hasCalendar() ? "unchanged" : "not set";
  String cal = calIn; cal.trim();
  if (cal.startsWith("webcal://")) cal = "https://" + cal.substring(9);
  if (removeCal) {
    setCalUrl(""); prefs.remove("ical"); calFlag = true; calNote = "removed";
  } else if (cal.length()) {
    if (cal.startsWith("https://") && cal.length() < 480) {
      setCalUrl(cal); prefs.putString("ical", cal); calFlag = true;
      calNote = cal.startsWith("https://calendar.google.com/") ? "saved"
              : "saved (not a Google address - make sure it is an .ics link)";
    } else {
      calNote = "NOT saved: it must be an https:// iCal address";
    }
  }
  return calNote;
}

namespace {

void handleSave() {
  // A typed "Other / hidden network" name wins over the (pre-checked) list choice.
  String ssid = server.arg("so"); ssid.trim();
  if (!ssid.length()) ssid = server.arg("s");
  ssid.trim();
  if (!ssid.length()) {                                   // nothing chosen: back to the form
    server.sendHeader("Location", "/", true);
    server.send(302, "text/plain", "");
    return;
  }
  const String calNote = applySettings(ssid, server.arg("p"), server.arg("c"), server.hasArg("cx"));
  credsFlag = true;
  String p = pageHead("Connecting");
  p += "<h1>Saved</h1><p class=m>The clock is connecting to <b>" + htmlEscape(gSsid) +
       "</b> to set the time. Calendar: " + calNote + ".</p>"
       "<p class=m>You can close this page.</p></main>";
  server.send(200, "text/html", p);
}

void handleCaptive() {                           // redirect everything to root
  server.sendHeader("Location", String("http://") + PORTAL_IP, true);
  server.send(302, "text/plain", "");
}

// Bring up the AP, DNS and web server. Only once the portal owns the radio.
void portalRadioUp() {
  WiFi.persistent(false);
  WiFi.mode(WIFI_AP_STA);                 // AP for the portal, STA for scanning
  WiFi.softAP(gApName.c_str());           // open network
  delay(100);
  dns.start(WiFi.softAPIP());
  server.begin();
  startScan();                            // async scan for the network list
  Serial.printf("[net] portal up: AP '%s' at %s\n", gApName.c_str(), PORTAL_IP);
}

}  // namespace

// ---------------------------------------------------------------------------
void begin(const char* defaultTz) {
  prefs.begin("clock", false);
  gSsid = prefs.getString("ssid", "");
  gPass = prefs.getString("pass", "");
  gTz   = prefs.getString("tz", defaultTz);
  gCal  = prefs.isKey("ical") ? prefs.getString("ical", "") : String();
  applyTz();
  WiFi.onEvent([](WiFiEvent_t, WiFiEventInfo_t info) {
    lastDiscReason = info.wifi_sta_disconnected.reason;
  }, ARDUINO_EVENT_WIFI_STA_DISCONNECTED);
  radioMtx = xSemaphoreCreateMutex();
  calMtx = xSemaphoreCreateMutex();
  server.on("/", handleRoot);             // once: each on() allocates a handler
  server.on("/save", HTTP_POST, handleSave);
  server.on("/rescan", handleRescan);
  server.onNotFound(handleCaptive);
  uint8_t mac[6]; WiFi.macAddress(mac);
  char nm[20]; snprintf(nm, sizeof(nm), "%s%02X%02X", WIFI_AP_PREFIX, mac[4], mac[5]);
  gApName = nm;
  WiFi.persistent(false);
  WiFi.mode(WIFI_OFF);
}

bool haveCreds() { return gSsid.length() > 0; }
String tz() { return gTz; }
String apName() { return gApName; }
String qrPayload() { return "WIFI:T:nopass;S:" + gApName + ";;"; }
const char* portalIp() { return PORTAL_IP; }

bool hasCalendar() {
  xSemaphoreTake(calMtx, portMAX_DELAY);
  const bool has = gCal.length() > 0;
  xSemaphoreGive(calMtx);
  return has;
}
String calendarUrl() {
  xSemaphoreTake(calMtx, portMAX_DELAY);
  const String url = gCal;
  xSemaphoreGive(calMtx);
  return url;
}
bool calendarJustChanged() { bool f = calFlag; calFlag = false; return f; }

// --- radio ownership --------------------------------------------------------
bool lockRadio(uint32_t waitMs) {
  preempt = true;                          // ask a background download to stop
  const bool ok = xSemaphoreTake(radioMtx, pdMS_TO_TICKS(waitMs)) == pdTRUE;
  preempt = false;
  if (!ok) Serial.println("[net] radio busy - giving up");
  return ok;
}
bool tryLockRadio() { return !preempt && xSemaphoreTake(radioMtx, 0) == pdTRUE; }
void unlockRadio() { xSemaphoreGive(radioMtx); }
bool radioPreempted() { return preempt; }

void radioOff() { WiFi.disconnect(true, true); WiFi.mode(WIFI_OFF); }

bool connectSta(uint32_t timeoutMs) {
  if (!haveCreds()) return false;
  const uint32_t t0 = millis();
  Serial.printf("[net] connecting to %s ...\n", gSsid.c_str());
  WiFi.persistent(false);
  WiFi.mode(WIFI_STA);
  lastDiscReason = 0;
  WiFi.begin(gSsid.c_str(), gPass.c_str());
  while (WiFi.status() != WL_CONNECTED && millis() - t0 < timeoutMs && !preempt) delay(100);
  if (WiFi.status() != WL_CONNECTED) {
    strlcpy(connErr, preempt ? "interrupted" : connectError(lastDiscReason).c_str(), sizeof(connErr));
    Serial.printf("[net] WiFi connect FAILED: %s (status %d, reason %u)\n", connErr,
                  (int)WiFi.status(), (unsigned)lastDiscReason);
    radioOff();
    return false;
  }
  Serial.printf("[net] connected, IP %s\n", WiFi.localIP().toString().c_str());
  return true;
}

bool syncOnce(uint32_t timeoutMs) {
  if (!haveCreds()) { strlcpy(syncErr, "no WiFi saved", sizeof(syncErr)); return false; }
  if (!lockRadio(15000)) { strlcpy(syncErr, "radio busy, try again", sizeof(syncErr)); return false; }
  const uint32_t t0 = millis();
  if (!connectSta(timeoutMs)) {
    strlcpy(syncErr, connErr, sizeof(syncErr));    // still holding the lock
    unlockRadio();
    return false;
  }

  // Wait for an actual SNTP reply, not just "clock looks plausible": when the
  // time is already known (GPS or an earlier sync) that check would pass at
  // once and the radio would go off before NTP ever answered.
  sntp_set_sync_status(SNTP_SYNC_STATUS_RESET);
  configTime(0, 0, NTP_SERVER_1, NTP_SERVER_2);     // UTC via SNTP (sets TZ=UTC!)
  // Read the status once per pass: sntp_get_sync_status() returns COMPLETED only
  // once and then resets itself to RESET, so a second read would say "not synced".
  bool ok = false;
  while (!ok && millis() - t0 < timeoutMs) {
    ok = sntp_get_sync_status() == SNTP_SYNC_STATUS_COMPLETED;
    if (!ok) delay(100);
  }

  if (ok) fetchTimezone();                          // may refine gTz
  else {
    strlcpy(syncErr, "connected, but no internet (time server did not answer)", sizeof(syncErr));
    Serial.println("[net] NTP timed out");
  }
  applyTz();                                        // always undo configTime's TZ=UTC

  sntp_stop();
  radioOff();
  unlockRadio();
  Serial.printf("[net] sync %s, WiFi OFF\n", ok ? "OK" : "FAILED");
  return ok;
}

// --- portal ---------------------------------------------------------------
void startPortal() {
  if (portalUp) return;
  portalUp = true;
  credsFlag = false;
  // Hold the radio for as long as the portal is up (stops background fetches).
  // If a download doesn't let go in time, keep `preempt` raised and finish
  // bringing the portal up from portalService() once it has: never touch the
  // radio while the calendar task owns it.
  preempt = true;
  portalHasRadio = xSemaphoreTake(radioMtx, pdMS_TO_TICKS(15000)) == pdTRUE;
  if (portalHasRadio) { preempt = false; portalRadioUp(); }
  else Serial.println("[net] radio busy - portal waits for it");
}

void stopPortal() {
  if (!portalUp) return;
  if (portalHasRadio) {
    server.stop();
    dns.stop();
    radioOff();
    unlockRadio();
  }
  preempt = false;                        // also when we were still waiting
  portalHasRadio = false;
  portalUp = false;
  Serial.println("[net] portal down");
}

bool portalRunning() { return portalUp; }
void portalService() {
  if (!portalUp) return;
  if (!portalHasRadio) {                            // still waiting for the download to stop
    if (xSemaphoreTake(radioMtx, 0) != pdTRUE) return;
    portalHasRadio = true; preempt = false;
    portalRadioUp();
  }
  dns.process();
  server.handleClient();
  static int lastState = 99;                        // log scan results as they land
  const int st = scanState();
  if (st != lastState) {
    if (st >= 0) Serial.printf("[net] scan done: %d networks\n", st);
    else if (st == -2 && lastState == -1) Serial.println("[net] scan gave up");
    lastState = st;
  }
}
void portalRescan() { if (portalUp && portalHasRadio) startScan(); }
bool credsJustSaved() { bool f = credsFlag; credsFlag = false; return f; }
String savedSsid() { return gSsid; }
String lastError() { return String(syncErr); }
void forgetSettings() {
  gSsid = ""; gPass = "";
  prefs.remove("ssid"); prefs.remove("pass"); prefs.remove("ical");
  setCalUrl(""); calFlag = true;
}
bool havePass() { return gPass.length() > 0; }

// --- USB setup (the GitHub page talks to the clock over Web Serial) ----------
String pctEncode(const String& in) {
  static const char* HEX_ = "0123456789ABCDEF";
  String out;
  for (size_t i = 0; i < in.length(); i++) {
    const uint8_t c = in[i];
    if (isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~') out += (char)c;
    else { out += '%'; out += HEX_[c >> 4]; out += HEX_[c & 15]; }
  }
  return out;
}
String pctDecode(const String& in) {
  String out;
  for (size_t i = 0; i < in.length(); i++) {
    char c = in[i];
    if (c == '%' && i + 2 < in.length() && isxdigit((uint8_t)in[i + 1]) && isxdigit((uint8_t)in[i + 2])) {
      char h[3] = {in[i + 1], in[i + 2], 0};
      out += (char)strtol(h, nullptr, 16); i += 2;
    } else out += (c == '+') ? ' ' : c;
  }
  return out;
}

// One-shot scan for USB setup: "@net <rssi> <open 0/1> <ssid>" lines, then "@scan <n>".
void printScan(Print& out) {
  bool own = false;
  if (portalUp) {
    if (!portalHasRadio) { out.println("@err radio busy"); return; }
    startScan();
    while (scanState() == -1) delay(100);
  } else {
    if (!lockRadio(15000)) { out.println("@err radio busy"); return; }
    own = true;
    WiFi.persistent(false);
    WiFi.mode(WIFI_STA);
    WiFi.scanNetworks(false);
  }
  Net nets[20];
  const int n = listNetworks(nets, 20);
  for (int i = 0; i < n; i++)
    out.printf("@net %d %d %s\n", nets[i].rssi, nets[i].open ? 1 : 0, pctEncode(nets[i].ssid).c_str());
  out.printf("@scan %d\n", n);
  if (own) { WiFi.scanDelete(); radioOff(); unlockRadio(); }
}

}  // namespace net
