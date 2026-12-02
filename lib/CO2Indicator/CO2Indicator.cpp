#include "CO2Indicator.h"

#include <math.h>

#include "GeneralSettings.h"
#include "PanelOrientation.h"

namespace {

struct Stop {
  float ppm;
  uint8_t r, g, b;
};

// Fresh air -> stuffy -> ventilate now.
const Stop kStops[] = {
    {600, 0, 200, 80},     // green
    {800, 90, 220, 0},     // lime
    {1000, 255, 200, 0},   // yellow
    {1400, 255, 110, 0},   // orange
    {2000, 255, 0, 0},     // red
};
constexpr int kStopCount = sizeof(kStops) / sizeof(kStops[0]);

}  // namespace

CO2Indicator::CO2Indicator(Matrix* matrix, StateManager* stateManager)
    : matrix(matrix), stateManager(stateManager) {}

bool CO2Indicator::isEnabled() const {
  return stateManager->getState()->settings.co2Indicator.enabled;
}

CRGB CO2Indicator::colorForPpm(float ppm) {
  if (ppm <= kStops[0].ppm) return CRGB(kStops[0].r, kStops[0].g, kStops[0].b);
  for (int i = 1; i < kStopCount; i++) {
    if (ppm <= kStops[i].ppm) {
      const Stop& a = kStops[i - 1];
      const Stop& b = kStops[i];
      const float t = (ppm - a.ppm) / (b.ppm - a.ppm);
      return CRGB(a.r + (b.r - a.r) * t, a.g + (b.g - a.g) * t, a.b + (b.b - a.b) * t);
    }
  }
  const Stop& last = kStops[kStopCount - 1];
  return CRGB(last.r, last.g, last.b);
}

CRGB* CO2Indicator::pixelAt(GFX_Layer* layer, int16_t x, int16_t y) {
  int16_t bx = x, by = y;
#ifdef PANEL_AURA
  panelVisualToBuffer(x, y, matrix->getRotation(), matrix->getBufferWidth(),
                      matrix->getBufferHeight(), bx, by);
#endif
  if (bx < 0 || by < 0 || bx >= layer->getWidth() || by >= layer->getHeight()) {
    return nullptr;
  }
  return &layer->pixels->data[by][bx];
}

void CO2Indicator::draw(GFX_Layer* target, bool foreground) {
  hasSaved = false;
  if (!target) return;

  const int16_t W = matrix->getXResolution();
  const int16_t H = matrix->getYResolution();
  const int16_t side = constrain((int)lroundf(min(W, H) / 13.0f), 3, kMaxSide - 2);
  // Square plus a 1 px black border, inset 1 px from the panel edge.
  const int16_t outer = side + 2;
  const int16_t ox = W - 1 - outer;
  const int16_t oy = 1;

  const uint32_t now = millis();
  const float ppm = stateManager->getState()->environment.co2.value;
  const bool hasReading = ppm > 0;

  // Ease toward the target colour so changes glide instead of jumping.
  const CRGB want = hasReading ? colorForPpm(ppm) : CRGB(70, 70, 70);
  const float dt = hasColor ? min<uint32_t>(now - lastMs, 500) : 0;
  lastMs = now;
  if (!hasColor) {
    curR = want.r;
    curG = want.g;
    curB = want.b;
    hasColor = true;
  } else {
    const float k = min(1.0f, dt / 600.0f);
    curR += (want.r - curR) * k;
    curG += (want.g - curG) * k;
    curB += (want.b - curB) * k;
  }

  // Breathe when the air needs attention (faster at red), slow pulse while
  // the sensor has no reading yet.
  float level = 1.0f;
  if (!hasReading) {
    level = 0.55f + 0.25f * sinf(now * (2 * PI / 2400.0f));
  } else if (ppm >= 1400) {
    const float period = ppm >= 2000 ? 900.0f : 1600.0f;
    level = 0.78f + 0.22f * sinf(now * (2 * PI / period));
  }

  const CRGB edge = foreground ? CRGB(0, 0, 1) : CRGB(0, 0, 0);
  for (int16_t y = 0; y < outer; y++) {
    for (int16_t x = 0; x < outer; x++) {
      CRGB* px = pixelAt(target, ox + x, oy + y);
      if (!px) continue;
      if (!foreground) saved[y * kMaxSide + x] = *px;
      const bool border = x == 0 || y == 0 || x == outer - 1 || y == outer - 1;
      if (border) {
        *px = edge;
        continue;
      }
      // Soften the square's corners a little.
      const bool corner = (x == 1 || x == outer - 2) && (y == 1 || y == outer - 2);
      const float l = level * (corner && side > 3 ? 0.55f : 1.0f);
      CRGB c((uint8_t)(curR * l), (uint8_t)(curG * l), (uint8_t)(curB * l));
      if (foreground && !c.r && !c.g && !c.b) c.b = 1;
      *px = c;
    }
  }

  if (!foreground) {
    savedLayer = target;
    savedX0 = ox;
    savedY0 = oy;
    savedSide = outer;
    hasSaved = true;
  }
}

void CO2Indicator::restore() {
  if (!hasSaved || !savedLayer) return;
  for (int16_t y = 0; y < savedSide; y++) {
    for (int16_t x = 0; x < savedSide; x++) {
      CRGB* px = pixelAt(savedLayer, savedX0 + x, savedY0 + y);
      if (px) *px = saved[y * kMaxSide + x];
    }
  }
  hasSaved = false;
}
