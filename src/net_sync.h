// ============================================================================
//  net_sync.h — WiFi + NTP time sync with captive-portal provisioning.
//
//  Policy: WiFi is used ONLY to fetch the time, then the radio is turned OFF.
//   - syncOnce(): connect with saved creds -> NTP (UTC) -> fetch timezone
//     offset over HTTP -> set the system clock + TZ -> disconnect + WiFi off.
//   - When there are no creds (or they fail) the caller runs the captive
//     portal: an open SoftAP + a tiny web form. A QR code (qrPayload) lets a
//     phone join the AP; the portal page then takes the home WiFi details.
//   - Credentials, the resolved POSIX timezone and the optional calendar URL
//     are kept in NVS (flash).
// ============================================================================
#pragma once
#include <Arduino.h>

namespace net {

// Load saved creds + timezone from NVS. `defaultTz` is used until one is learnt.
void begin(const char* defaultTz);

bool   haveCreds();            // are WiFi credentials stored?
String tz();                   // current POSIX TZ string (NVS or default)

// Connect (saved creds) -> NTP -> timezone -> set clock -> WiFi OFF.
// Returns true if the system time was set. Blocks up to timeoutMs.
bool syncOnce(uint32_t timeoutMs);

// --- Google Calendar secret iCal URL (set in the portal, kept in NVS) ------
bool   hasCalendar();
String calendarUrl();          // read it only while holding the radio lock
bool   calendarJustChanged();  // true once after the portal changed it

// --- Radio ownership --------------------------------------------------------
//  One user of the WiFi radio at a time. Foreground users (NTP sync, portal)
//  call lockRadio(), which asks a background user (calendar download) to
//  stop via radioPreempted() and waits for it. Background users call
//  tryLockRadio() and give up if the radio is busy.
bool lockRadio(uint32_t waitMs);
bool tryLockRadio();
void unlockRadio();
bool radioPreempted();
bool connectSta(uint32_t timeoutMs);   // caller must hold the radio lock
void radioOff();

// --- Captive portal (non-blocking; drive from loop) ----------------------
void   startPortal();          // open SoftAP + DNS + web server
void   stopPortal();           // tear it all down, WiFi OFF
bool   portalRunning();
void   portalService();        // call often: handles DNS + HTTP
void   portalRescan();         // same as the page's "Scan again" (testing)
bool   credsJustSaved();       // true once, right after the user submits creds

// --- Settings (portal form and USB setup) --------------------------------
// Saves to NVS. Empty pass + same SSID keeps the saved password. Returns a
// note on the calendar address ("saved", "removed", "unchanged", ...).
String applySettings(const String& ssid, const String& pass, const String& cal, bool removeCal);
String savedSsid();
String lastError();                    // why the last syncOnce() failed (loop task)
void   forgetSettings();               // clear saved WiFi + calendar
bool   havePass();
String pctEncode(const String& in);    // URL-style %XX encoding for serial lines
String pctDecode(const String& in);
void   printScan(Print& out);          // blocking scan for USB setup (radio lock)

String apName();               // SoftAP SSID (e.g. "DeskClock-A1B2")
String qrPayload();            // "WIFI:T:nopass;S:<ap>;;" for the on-screen QR
const char* portalIp();        // "192.168.4.1"

}  // namespace net
