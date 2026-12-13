// ============================================================================
//  config.h  —  user-tunable settings
// ============================================================================
#pragma once

// ---- Timezone -----------------------------------------------------------
//  POSIX TZ string. Offsets are written with the OPPOSITE sign of UTC, e.g.
//  India (UTC+5:30) = "IST-5:30".  Examples:
//    India         : "IST-5:30"
//    UK (with DST)  : "GMT0BST,M3.5.0/1,M10.5.0"
//    US Eastern     : "EST5EDT,M3.2.0,M11.1.0"
//    UTC            : "UTC0"
#define TZ_POSIX   "IST-5:30"

// ---- Clock display ------------------------------------------------------
#define USE_24H_DEFAULT   true    // false = 12-hour with AM/PM
#define SHOW_SECONDS      true

// ---- Panel orientation & colour (ST7789 on this board) ------------------
//  TFT_eSPI rotation: 1 or 3 = landscape (320x240), 0 or 2 = portrait.
#define DISPLAY_ROTATION  1
#define PANEL_BGR         true    // this board's ST7789 expects BGR colour order
#define PANEL_INVERT      false   // this board does NOT need display inversion

// ---- Clock face ---------------------------------------------------------
#define DEFAULT_FACE_ANALOG   false   // first boot only (then the last face is remembered)
#define SHOW_SECOND_HAND      true    // analog: draw the red second hand

// ---- Time sync ----------------------------------------------------------
//  How often to re-discipline the ESP32 internal RTC from GPS, in ms.
//  GPS is the reference; the ESP32 crystal carries time between syncs.
#define RESYNC_INTERVAL_MS   (5UL * 60UL * 1000UL)   // every 5 minutes

// ---- WiFi + NTP time sync ----------------------------------------------
//  WiFi is used ONLY to fetch time, then the radio is turned off. Credentials
//  are provisioned via an on-screen QR + captive portal and saved to flash.
#define NTP_SERVER_1     "pool.ntp.org"
#define NTP_SERVER_2     "time.google.com"
#define WIFI_AP_PREFIX   "DeskClock-"            // SoftAP SSID prefix
#define WIFI_CONNECT_MS  20000UL                 // per-attempt connect timeout
#define WIFI_RETRY_MS    (60UL * 1000UL)         // retry WiFi this often when no time
#define TIME_ACQUIRE_GRACE_MS  45000UL           // let GPS try first (NEO-6M cold TTFF ~30 s)
#define PORTAL_SNOOZE_MS (5UL * 60UL * 1000UL)   // after "skip", wait this long before reopening
//  Periodic NTP refresh once we already have time (corrects drift/DST). The
//  radio only comes on briefly for this. 0 disables background refresh.
#define WIFI_RESYNC_MS   (24UL * 60UL * 60UL * 1000UL)

// ---- Google Calendar (secret iCal URL, set in the WiFi setup page) -------
//  When a calendar is set, WiFi comes on briefly every CAL_REFRESH_MS to
//  download it, then goes off again.
#define CAL_REFRESH_MS    (15UL * 60UL * 1000UL)  // re-download every 15 min
#define CAL_RETRY_MS      (2UL * 60UL * 1000UL)   // after a failed download
#define CAL_WINDOW_DAYS   7                        // look this far ahead
#define CAL_MAX_EVENTS    8                        // events kept in memory
#define CAL_REMIND_MIN    10                       // alert this long before start
#define CAL_ALERT_MS      60000UL                  // alert stays up (or until a button)

// ---- Serial debug -------------------------------------------------------
#define DEBUG_BAUD   115200
