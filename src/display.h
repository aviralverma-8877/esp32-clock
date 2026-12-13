// ============================================================================
//  display.h — shared display objects + palette (RGB565).
//  The panel's BGR order is fixed at MADCTL level (applyPanel in main.cpp),
//  so these are plain RGB565 values.
// ============================================================================
#pragma once
#include <TFT_eSPI.h>

extern TFT_eSPI    tft;
extern TFT_eSprite face;        // CANVAS x CANVAS off-screen canvas (flicker-free)
extern bool        faceReady;   // false if the sprite could not be allocated

constexpr int CANVAS = 209;     // canvas side (analog face diameter), px
constexpr int TOAST_Y = 224;    // bottom strip reserved for the style-name toast

#define COL_BG        TFT_BLACK
#define COL_TIME      0x07FF            // cyan
#define COL_TIME_DIM  0x03EF            // dim cyan (night)
#define COL_DATE      TFT_WHITE
#define COL_MUTED     0x8410            // grey
#define COL_OK        0x07E0            // green
#define COL_WARN      0xFD20            // amber
#define COL_RED       0xF800            // second hand

// Halve brightness of an RGB565 colour (night mode).
inline uint16_t dim565(uint16_t c) { return (c >> 1) & 0x7BEF; }
