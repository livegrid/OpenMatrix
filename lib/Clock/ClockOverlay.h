#pragma once

#include <Arduino.h>
#include <Matrix.h>

#include <vector>

#include "StateManager.h"

enum ClockEffect : uint8_t {
  CLOCK_EFFECT_MORPH = 0,    // pixels fly from the old digit into the new one
  CLOCK_EFFECT_SLIDE,        // odometer roll with a springy settle
  CLOCK_EFFECT_SHATTER,      // old digit bursts apart, new one is scanned in
  CLOCK_EFFECT_RANDOM,
  CLOCK_EFFECT_COUNT
};

enum ClockPosition : uint8_t { CLOCK_POS_TOP = 0, CLOCK_POS_MIDDLE, CLOCK_POS_BOTTOM };
enum ClockSize : uint8_t {
  CLOCK_SIZE_SMALL = 0,
  CLOCK_SIZE_MEDIUM,
  CLOCK_SIZE_LARGE,
  CLOCK_SIZE_XL,
  CLOCK_SIZE_COUNT
};
enum ClockLayout : uint8_t { CLOCK_LAYOUT_ROW = 0, CLOCK_LAYOUT_STACKED };
enum ClockColor : uint8_t {
  CLOCK_COLOR_AURORA = 0,
  CLOCK_COLOR_WHITE,
  CLOCK_COLOR_AMBER,
  CLOCK_COLOR_ICE,
  CLOCK_COLOR_CUSTOM,  // settings.clock.customColor (0xRRGGBB)
  CLOCK_COLOR_COUNT
};

// Animated HH:MM clock blended over whatever the current mode drew.
//
// The clock renders coverage (and how far each pixel is pushed toward white)
// into a small buffer covering just its own box, kept in internal RAM.
// Colours are resolved per pixel while blending, from lookup tables, so the
// whole overlay costs about a millisecond a frame. That matters on MBI5153
// panels: the driver times its refresh stop for a fixed window, and a slow
// frame shows up as rolling scan lines.
//
// compose() blends into a target layer. In aquarium mode the target is the
// foreground (fish and plants) with the background as the pixel underneath,
// so the clock and its black border sit on top of everything and the
// aquarium's normal compositor pass pushes it out. In other modes the target
// is the background, and restore() puts back what was covered because GIF
// and DMX frames only redraw part of it.
class ClockOverlay {
 public:
  struct Point {
    float x, y;
  };
  using Polyline = std::vector<Point>;

  ClockOverlay(Matrix* matrix, StateManager* stateManager);

  bool isEnabled() const;

  // Blend the clock into `target` after the mode has drawn and before the
  // frame is pushed. With `under` set (aquarium: target = foreground, under =
  // background), transparent target pixels take their base from `under` and
  // nothing needs restoring.
  void compose(GFX_Layer* target, GFX_Layer* under = nullptr);
  // Undo compose() once the frame has been pushed.
  void restore();

  // Make the next frame replay the intro (all digits animate in).
  void reset();

 private:
  struct Particle {
    float sx, sy;  // start (or position for shatter)
    float tx, ty;  // target (or velocity for shatter)
    float arc;     // sideways bow of the flight path
    float delay;   // 0..1 fraction of the transition
  };

  struct Slot {
    int8_t cur = -1;   // glyph shown / being transitioned to
    int8_t prev = -1;  // glyph being transitioned from
    uint32_t start = 0;
    uint16_t duration = 0;
    uint8_t effect = CLOCK_EFFECT_MORPH;
    uint16_t count = 0;
    Particle* parts = nullptr;
  };

  static constexpr int kGlyphBlank = 10;
  static constexpr int kGlyphDash = 11;
  static constexpr int kGlyphCount = 12;

  Matrix* matrix;
  StateManager* stateManager;

  // Layout
  uint8_t viewW = 0, viewH = 0;
  uint8_t layoutKey[4] = {0xFF, 0xFF, 0xFF, 0xFF};
  int16_t digitW = 0, digitH = 0;
  float stroke = 2;   // numeral stroke width in pixels
  int16_t thick = 0;  // colon dot diameter
  bool stacked = false;
  int16_t slotX[4] = {0, 0, 0, 0};
  int16_t slotY[4] = {0, 0, 0, 0};
  int16_t originY = 0;
  int16_t digitsH = 0;  // height of the digit block (one row or two)
  int16_t dotX[2] = {0, 0}, dotY[2] = {0, 0};  // colon dots, top-left
  int16_t slotPitch = 0;  // digitW + gap between the two digits of a pair
  // Row layout is centred on the digits' visible ink, not their slots, so a
  // one-digit hour ( 9:41) or a narrow 1 at either end stays centred; eased
  // so changes such as 9:59 -> 10:00 glide.
  float shiftX = 0;
  int16_t sx = 0;  // shiftX rounded, applied to everything drawn this frame
  bool introShift = true;
  uint32_t lastShiftMs = 0;
  bool showMeridiem = false;
  int16_t meridiemX = 0, meridiemY = 0;

  // Glyph coverage masks, digitW * digitH each.
  uint8_t* masks = nullptr;
  uint16_t litCount[kGlyphCount] = {0};
  int8_t inkL[kGlyphCount] = {0}, inkR[kGlyphCount] = {0};  // lit column span, -1 if blank
  uint16_t particleCap = 0;
  uint8_t* dotMask = nullptr;  // thick x thick

  // Overlay box (view coordinates) and its buffers.
  int16_t boxX0 = 0, boxY0 = 0, boxW = 0, boxH = 0;
  uint8_t* ovl = nullptr;    // per pixel: coverage, whiteness (internal RAM)
  CRGB* saved = nullptr;     // target pixels under the last compose(), box sized
  uint8_t* rowHue = nullptr; // per box row: aurora hue
  CRGB* rowColor = nullptr;  // per box row: gradient colour for fixed palettes
  bool aurora = true;
  int16_t dirtyX0 = 0, dirtyY0 = 0, dirtyX1 = -1, dirtyY1 = -1;  // drawn this frame (inclusive)
  int16_t savedX0 = 0, savedY0 = 0, savedX1 = -1, savedY1 = -1;
  bool hasSaved = false;
  GFX_Layer* savedLayer = nullptr;

  Slot slots[4];
  uint32_t lastSecondMs = 0;
  int lastSecond = -1;
  int8_t frameEffect = -1;
  uint32_t glintStart = 0;
  uint32_t lastFrameMs = 0;
  bool wasSynced = false;

  bool ensureLayout();
  void freeLayout();
  void buildGlyphs();
  const uint8_t* mask(int glyph) const { return masks + (size_t)glyph * digitW * digitH; }

  void beginTransition(Slot& slot, int8_t from, int8_t to, uint32_t now);
  void renderSlot(Slot& slot, int16_t ox, int16_t oy, uint32_t now);
  void renderColon(uint32_t now, bool synced);
  void renderMeridiem(bool pm);
  void applyGlint(uint32_t now);

  void drawMask(int glyph, int16_t ox, float oy, uint8_t alpha,
                int16_t clipY0, int16_t clipY1, uint8_t whiten = 0);
  // white: 0 = the palette colour, 255 = pure white.
  void plot(int16_t x, int16_t y, uint8_t white, uint8_t a);
  void splat(float x, float y, uint8_t white, uint8_t a);
  void prepareColors();
  inline CRGB colorAt(int16_t x, int16_t y) const;
  uint8_t baseHue = 0;

  CRGB* layerPixel(GFX_Layer* layer, int16_t x, int16_t y);
};
