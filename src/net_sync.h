// ============================================================================
//  net_sync.h — WiFi + NTP time sync with captive-portal provisioning.
//
//  Policy: WiFi is used ONLY to fetch the time, then the radio is turned OFF.
//   - syncOnce(): connect with saved creds -> NTP (UTC) -> fetch timezone
//     offset over HTTP -> set the system clock + TZ -> disconnect + WiFi off.
//   - When there are no creds (or they fail) the caller runs the captive
//     portal: an open SoftAP + a tiny web form. A QR code (qrPayload) lets a
//     phone join the AP; the portal page then takes the home WiFi details.
//   - Credentials and the resolved POSIX timezone are kept in NVS (flash).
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

// --- Captive portal (non-blocking; drive from loop) ----------------------
void   startPortal();          // open SoftAP + DNS + web server
void   stopPortal();           // tear it all down, WiFi OFF
bool   portalRunning();
void   portalService();        // call often: handles DNS + HTTP
bool   credsJustSaved();       // true once, right after the user submits creds

String apName();               // SoftAP SSID (e.g. "DeskClock-A1B2")
String qrPayload();            // "WIFI:T:nopass;S:<ap>;;" for the on-screen QR
const char* portalIp();        // "192.168.4.1"

}  // namespace net
