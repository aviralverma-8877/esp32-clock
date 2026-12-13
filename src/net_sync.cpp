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

namespace net {
namespace {

Preferences prefs;
String gSsid, gPass, gTz = "UTC0";
WebServer server(80);
CaptiveDns dns;
bool portalUp = false;
bool credsFlag = false;
String gApName;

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

void radioOff() { WiFi.disconnect(true, true); WiFi.mode(WIFI_OFF); }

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
         ".m{color:#9aa3b5;font-size:14px;margin-top:16px}</style><main>";
}

void handleRoot() {
  String opts;
  int n = WiFi.scanComplete();
  if (n == -2) WiFi.scanNetworks(true);          // kick off async scan
  for (int i = 0; i < n; i++) {
    String ssid = WiFi.SSID(i);
    if (ssid.length()) opts += "<option value='" + htmlEscape(ssid) + "'>";
  }
  String p = pageHead("Clock WiFi setup");
  p += "<h1>Set up WiFi</h1>"
       "<p class=m>The clock uses WiFi only to get the time, then goes offline.</p>"
       "<form method=POST action=/save>"
       "<label>Network name</label>"
       "<input name=s list=nets autofocus required><datalist id=nets>" + opts + "</datalist>"
       "<label>Password</label><input name=p type=password>"
       "<button type=submit>Save &amp; sync time</button></form>";
  p += "</main>";
  server.send(200, "text/html", p);
}

void handleSave() {
  gSsid = server.arg("s"); gPass = server.arg("p");
  prefs.putString("ssid", gSsid);
  prefs.putString("pass", gPass);
  credsFlag = true;
  String p = pageHead("Connecting");
  p += "<h1>Saved</h1><p class=m>The clock is connecting to <b>" + htmlEscape(gSsid) +
       "</b> to set the time. You can close this page.</p></main>";
  server.send(200, "text/html", p);
}

void handleCaptive() {                           // redirect everything to root
  server.sendHeader("Location", String("http://") + PORTAL_IP, true);
  server.send(302, "text/plain", "");
}

}  // namespace

// ---------------------------------------------------------------------------
void begin(const char* defaultTz) {
  prefs.begin("clock", false);
  gSsid = prefs.getString("ssid", "");
  gPass = prefs.getString("pass", "");
  gTz   = prefs.getString("tz", defaultTz);
  applyTz();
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

bool syncOnce(uint32_t timeoutMs) {
  if (!haveCreds()) return false;
  uint32_t t0 = millis();
  Serial.printf("[net] connecting to %s ...\n", gSsid.c_str());
  WiFi.persistent(false);
  WiFi.mode(WIFI_STA);
  WiFi.begin(gSsid.c_str(), gPass.c_str());
  while (WiFi.status() != WL_CONNECTED && millis() - t0 < timeoutMs) delay(100);
  if (WiFi.status() != WL_CONNECTED) {
    Serial.println("[net] WiFi connect FAILED");
    radioOff();
    return false;
  }
  Serial.printf("[net] connected, IP %s — NTP...\n", WiFi.localIP().toString().c_str());

  // Wait for an actual SNTP reply, not just "clock looks plausible": when the
  // time is already known (GPS or an earlier sync) that check would pass at
  // once and the radio would go off before NTP ever answered.
  sntp_set_sync_status(SNTP_SYNC_STATUS_RESET);
  configTime(0, 0, NTP_SERVER_1, NTP_SERVER_2);     // UTC via SNTP (sets TZ=UTC!)
  while (sntp_get_sync_status() != SNTP_SYNC_STATUS_COMPLETED && millis() - t0 < timeoutMs)
    delay(100);
  bool ok = sntp_get_sync_status() == SNTP_SYNC_STATUS_COMPLETED;

  if (ok) fetchTimezone();                          // may refine gTz
  else Serial.println("[net] NTP timed out");
  applyTz();                                        // always undo configTime's TZ=UTC

  sntp_stop();
  radioOff();
  Serial.printf("[net] sync %s, WiFi OFF\n", ok ? "OK" : "FAILED");
  return ok;
}

// --- portal ---------------------------------------------------------------
void startPortal() {
  if (portalUp) return;
  WiFi.persistent(false);
  WiFi.mode(WIFI_AP_STA);                 // AP for the portal, STA for scanning
  WiFi.softAP(gApName.c_str());           // open network
  delay(100);
  dns.start(WiFi.softAPIP());
  server.on("/", handleRoot);
  server.on("/save", HTTP_POST, handleSave);
  server.onNotFound(handleCaptive);
  server.begin();
  WiFi.scanNetworks(true);                // async scan for the dropdown
  portalUp = true;
  credsFlag = false;
  Serial.printf("[net] portal up: AP '%s' at %s\n", gApName.c_str(), PORTAL_IP);
}

void stopPortal() {
  if (!portalUp) return;
  server.stop();
  dns.stop();
  radioOff();
  portalUp = false;
  Serial.println("[net] portal down");
}

bool portalRunning() { return portalUp; }
void portalService() { if (portalUp) { dns.process(); server.handleClient(); } }
bool credsJustSaved() { bool f = credsFlag; credsFlag = false; return f; }

}  // namespace net
