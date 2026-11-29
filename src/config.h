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
#define DEFAULT_FACE_ANALOG   false   // false = digital on boot, true = analog
#define SHOW_SECOND_HAND      true    // analog: draw the red second hand

// ---- Time sync ----------------------------------------------------------
//  How often to re-discipline the ESP32 internal RTC from GPS, in ms.
//  GPS is the reference; the ESP32 crystal carries time between syncs.
#define RESYNC_INTERVAL_MS   (5UL * 60UL * 1000UL)   // every 5 minutes

// ---- Serial debug -------------------------------------------------------
#define DEBUG_BAUD   115200
