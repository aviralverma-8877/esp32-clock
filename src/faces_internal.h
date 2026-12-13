// ============================================================================
//  faces_internal.h — shared between faces.cpp, faces_digital.cpp and
//  faces_analog.cpp. Not for use outside the faces module.
// ============================================================================
#pragma once
#include "faces.h"
#include "display.h"
#include <Arduino.h>

namespace faces {

enum DigitalStyle { D_BLOCK, D_SEGMENT, D_FLIP, D_NIXIE, D_BINARY, D_WORDS };
enum AnalogStyle  { A_CLASSIC, A_ROMAN, A_NUMBERS, A_RAILWAY, A_MINIMAL, A_24H };

void resetDigital();
void resetAnalog();
void resetAgenda();
void renderAgenda(const struct tm& lt, const ClockState& st);
void renderDigital(int style, const struct tm& lt, const ClockState& st);
void renderAnalog(int style, const struct tm& lt, const ClockState& st);

extern const char* const DOW[7];
extern const char* const MON[12];

// Paint a w x h screen region at (x, y) without flicker: draw into the
// off-screen canvas, then push just that rectangle. `draw(g, ox, oy)` paints
// with its origin at (ox, oy) on target `g`. Falls back to drawing straight
// on the panel when the canvas is unavailable or the region is too big.
template <typename F>
void compose(int x, int y, int w, int h, uint16_t bg, F draw) {
  if (faceReady && w <= CANVAS && h <= CANVAS) {
    face.fillRect(0, 0, w, h, bg);
    draw(static_cast<TFT_eSPI&>(face), 0, 0);
    face.pushSprite(x, y, 0, 0, w, h);
  } else {
    tft.fillRect(x, y, w, h, bg);
    draw(tft, x, y);
  }
}

}  // namespace faces
