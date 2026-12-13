// ============================================================================
//  faces.cpp — face registry: order, names, dispatch.
// ============================================================================
#include "faces_internal.h"

namespace faces {

const char* const DOW[7]  = {"SUN", "MON", "TUE", "WED", "THU", "FRI", "SAT"};
const char* const MON[12] = {"JAN", "FEB", "MAR", "APR", "MAY", "JUN",
                             "JUL", "AUG", "SEP", "OCT", "NOV", "DEC"};

namespace {
struct Face { const char* name; bool analog; uint8_t style; };

// BTN1 cycles through this list top to bottom, then wraps.
const Face kFaces[] = {
  {"Block",         false, D_BLOCK},
  {"Seven segment", false, D_SEGMENT},
  {"Flip",          false, D_FLIP},
  {"Nixie",         false, D_NIXIE},
  {"Binary",        false, D_BINARY},
  {"Words",         false, D_WORDS},
  {"Classic",       true,  A_CLASSIC},
  {"Roman",         true,  A_ROMAN},
  {"Numbers",       true,  A_NUMBERS},
  {"Railway",       true,  A_RAILWAY},
  {"Minimal",       true,  A_MINIMAL},
  {"24 hour",       true,  A_24H},
};
constexpr int kCount = sizeof(kFaces) / sizeof(kFaces[0]);

int clampIdx(int i) { return (i >= 0 && i < kCount) ? i : 0; }
}  // namespace

int         count()          { return kCount; }
const char* name(int i)      { return kFaces[clampIdx(i)].name; }
bool        isAnalog(int i)  { return kFaces[clampIdx(i)].analog; }

void reset() { resetDigital(); resetAnalog(); resetAgenda(); }

void renderCalendar(const struct tm& lt, const ClockState& st) { renderAgenda(lt, st); }

void render(int i, const struct tm& lt, const ClockState& st) {
  const Face& f = kFaces[clampIdx(i)];
  if (f.analog) renderAnalog(f.style, lt, st);
  else          renderDigital(f.style, lt, st);
}

}  // namespace faces
