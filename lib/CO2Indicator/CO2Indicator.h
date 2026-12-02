#pragma once

#include <Arduino.h>
#include <Matrix.h>

#include "StateManager.h"

// Small square "cue light" in the top-right corner whose colour follows the
// CO2 reading: green at fresh air, through lime, yellow and orange, to red at
// 2000 ppm and above. From 1400 ppm it breathes so it catches the eye. A
// one-pixel black border keeps it readable over any scene.
//
// draw() writes into a layer after the mode has drawn. In aquarium mode pass
// the foreground (fish layer) with `foreground` set: pure black there is
// transparent, so the border is written as (0,0,1). Otherwise pass the
// background and call restore() once the frame is pushed, because GIF and
// DMX modes only redraw part of it.
class CO2Indicator {
 public:
  CO2Indicator(Matrix* matrix, StateManager* stateManager);

  bool isEnabled() const;
  void draw(GFX_Layer* target, bool foreground);
  void restore();

  // Colour for a ppm reading (before breathing/brightness), exposed for tests.
  static CRGB colorForPpm(float ppm);

 private:
  static constexpr int kMaxSide = 16;  // square + border, upper bound

  Matrix* matrix;
  StateManager* stateManager;

  float curR = 0, curG = 0, curB = 0;
  bool hasColor = false;
  uint32_t lastMs = 0;

  CRGB saved[kMaxSide * kMaxSide];
  GFX_Layer* savedLayer = nullptr;
  int16_t savedX0 = 0, savedY0 = 0, savedSide = 0;
  bool hasSaved = false;

  CRGB* pixelAt(GFX_Layer* layer, int16_t x, int16_t y);
};
