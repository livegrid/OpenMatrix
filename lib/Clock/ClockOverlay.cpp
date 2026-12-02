#include "ClockOverlay.h"

#include <esp_heap_caps.h>
#include <esp_random.h>

#include <algorithm>
#include <cmath>
#include <utility>
#include <vector>

#include "GeneralSettings.h"
#include "PanelOrientation.h"
#include "TimeService.h"

namespace {

// Squircle exponent for the bowls: 2 is an ellipse, higher is squarer.
// 2.5 gives the slightly squared-off curves of DIN-style display faces.
constexpr float kBowl = 2.5f;

// Appends a superellipse arc. Angles in degrees, y grows downwards, so 270 is
// the top of the bowl and 90 the bottom.
void arc(ClockOverlay::Polyline& pl, float cx, float cy, float rx, float ry,
         float t0, float t1, float n = kBowl, int steps = 28) {
  const float e = 2.0f / n;
  for (int i = 0; i <= steps; i++) {
    const float t = (t0 + (t1 - t0) * i / steps) * (PI / 180.0f);
    const float c = cosf(t), s = sinf(t);
    pl.push_back({cx + rx * copysignf(powf(fabsf(c), e), c),
                  cy + ry * copysignf(powf(fabsf(s), e), s)});
  }
}

// Centre-line strokes for each glyph in a unit box (x right, y down).
// 0-9, then 10 = blank, 11 = dash.
void glyphOutline(int g, std::vector<ClockOverlay::Polyline>& out) {
  out.emplace_back();
  ClockOverlay::Polyline& a = out.back();
  switch (g) {
    case 0:
      arc(a, 0.5f, 0.5f, 0.5f, 0.5f, 0, 360, kBowl, 48);
      break;
    case 1:  // centred stem with a short flag, no foot
      a = {{0.30f, 0.17f}, {0.60f, 0.0f}, {0.60f, 1.0f}};
      break;
    case 2:
      arc(a, 0.5f, 0.27f, 0.5f, 0.27f, 180, 385);
      a.push_back({0.0f, 1.0f});
      a.push_back({1.0f, 1.0f});
      break;
    case 3: {  // smaller upper bowl over a fuller lower one
      arc(a, 0.49f, 0.24f, 0.46f, 0.24f, 205, 450);
      out.emplace_back();
      arc(out.back(), 0.5f, 0.73f, 0.5f, 0.27f, 270, 515);
      break;
    }
    case 4:
      a = {{0.70f, 1.0f}, {0.70f, 0.0f}, {0.0f, 0.70f}, {1.0f, 0.70f}};
      break;
    case 5:
      a = {{0.94f, 0.0f}, {0.10f, 0.0f}, {0.05f, 0.47f}};
      arc(a, 0.5f, 0.68f, 0.5f, 0.32f, 213, 520);
      break;
    case 6:
    case 9: {
      arc(a, 0.5f, 0.68f, 0.5f, 0.32f, 0, 360, kBowl, 40);
      out.emplace_back();
      arc(out.back(), 0.7f, 0.68f, 0.68f, 0.68f, 180, 282, 2.0f);  // stem
      if (g == 9) {  // a 9 is a 6 turned half way round
        for (auto& pl : out)
          for (auto& p : pl) p = {1.0f - p.x, 1.0f - p.y};
      }
      break;
    }
    case 7:
      a = {{0.0f, 0.0f}, {1.0f, 0.0f}, {0.36f, 1.0f}};
      break;
    case 8: {
      arc(a, 0.5f, 0.235f, 0.42f, 0.235f, 0, 360, kBowl, 40);
      out.emplace_back();
      arc(out.back(), 0.5f, 0.725f, 0.5f, 0.275f, 0, 360, kBowl, 40);
      break;
    }
    case 11:
      a = {{0.15f, 0.5f}, {0.85f, 0.5f}};
      break;
    default:  // blank
      break;
  }
}

float segmentDistanceSq(float px, float py, float ax, float ay, float bx, float by) {
  const float dx = bx - ax, dy = by - ay;
  const float len = dx * dx + dy * dy;
  float t = len > 0 ? ((px - ax) * dx + (py - ay) * dy) / len : 0;
  t = t < 0 ? 0 : (t > 1 ? 1 : t);
  const float qx = ax + dx * t - px, qy = ay + dy * t - py;
  return qx * qx + qy * qy;
}

// 4x5 "A"/"P" and 5x5 "M" for the 12-hour indicator, one row per byte.
// Corners are left half-lit (2) so the letters read rounded, not blocky.
const uint8_t kGlyphA[5][4] = {{2, 1, 1, 2}, {1, 0, 0, 1}, {1, 1, 1, 1}, {1, 0, 0, 1}, {1, 0, 0, 1}};
const uint8_t kGlyphP[5][4] = {{1, 1, 1, 2}, {1, 0, 0, 1}, {1, 1, 1, 2}, {1, 0, 0, 0}, {1, 0, 0, 0}};
const uint8_t kGlyphM[5] = {0b10001, 0b11011, 0b10101, 0b10001, 0b10001};

void* psAlloc(size_t bytes) {
  void* p = heap_caps_malloc(bytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
  if (!p) p = malloc(bytes);
  return p;
}

void* fastAlloc(size_t bytes) {
  void* p = heap_caps_malloc(bytes, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
  if (!p) p = psAlloc(bytes);
  return p;
}

// Aurora palette: hue -> RGB at fixed saturation, built once.
CRGB gHueLut[256];
bool gHueLutReady = false;
void buildHueLut() {
  if (gHueLutReady) return;
  for (int h = 0; h < 256; h++) gHueLut[h] = CRGB(CHSV((uint8_t)h, 185, 255));
  gHueLutReady = true;
}

inline float frand() { return (esp_random() & 0xFFFF) / 65535.0f; }
inline float clamp01(float v) { return v < 0 ? 0 : (v > 1 ? 1 : v); }
inline float smoothstep(float e0, float e1, float x) {
  const float t = clamp01((x - e0) / (e1 - e0));
  return t * t * (3 - 2 * t);
}
inline float easeInOutCubic(float t) {
  return t < 0.5f ? 4 * t * t * t : 1 - powf(-2 * t + 2, 3) / 2;
}
inline float easeInCubic(float t) { return t * t * t; }
inline float easeOutCubic(float t) { return 1 - powf(1 - t, 3); }
inline float easeOutBack(float t) {
  const float c1 = 1.70158f, c3 = c1 + 1;
  return 1 + c3 * powf(t - 1, 3) + c1 * powf(t - 1, 2);
}
inline uint8_t satAdd8(uint8_t a, uint16_t b) { return (a + b) > 255 ? 255 : a + b; }
inline CRGB mixWhite(CRGB c, uint8_t amount) {
  return CRGB(c.r + (((255 - c.r) * amount) >> 8), c.g + (((255 - c.g) * amount) >> 8),
              c.b + (((255 - c.b) * amount) >> 8));
}

}  // namespace

ClockOverlay::ClockOverlay(Matrix* matrix, StateManager* stateManager)
    : matrix(matrix), stateManager(stateManager) {}

bool ClockOverlay::isEnabled() const {
  return stateManager->getState()->settings.clock.enabled;
}

void ClockOverlay::reset() {
  introShift = true;
  for (Slot& s : slots) {
    s.cur = -1;
    s.prev = -1;
    s.start = 0;
    s.count = 0;
  }
  glintStart = 0;
}

// ---------------------------------------------------------------------------
// Layout and glyphs

void ClockOverlay::freeLayout() {
  free(masks);
  masks = nullptr;
  free(ovl);
  ovl = nullptr;
  free(saved);
  saved = nullptr;
  free(rowHue);
  rowHue = nullptr;
  free(rowColor);
  rowColor = nullptr;
  hasSaved = false;
  free(dotMask);
  dotMask = nullptr;
  for (Slot& s : slots) {
    free(s.parts);
    s.parts = nullptr;
    s.count = 0;
  }
}

bool ClockOverlay::ensureLayout() {
  const auto& cfg = stateManager->getState()->settings.clock;
  const uint8_t W = matrix->getXResolution();
  const uint8_t H = matrix->getYResolution();
  const uint8_t opts = (cfg.size & 3) | ((cfg.position & 3) << 2) | (cfg.format24h ? 0x10 : 0) |
                       (cfg.layout == CLOCK_LAYOUT_STACKED ? 0x20 : 0) | (cfg.meridiem ? 0x40 : 0);
  if (masks && layoutKey[0] == W && layoutKey[1] == H && layoutKey[2] == opts) {
    return true;
  }

  freeLayout();
  viewW = W;
  viewH = H;
  layoutKey[0] = W;
  layoutKey[1] = H;
  layoutKey[2] = opts;

  // Size the digits to the panel, shrinking until everything fits.
  //   Row:     HH:MM on one line.
  //   Stacked: HH over MM with no colon, separated by a small gap.
  stacked = cfg.layout == CLOCK_LAYOUT_STACKED;
  showMeridiem = !cfg.format24h && cfg.meridiem;
  const int16_t meridiemH = showMeridiem ? 7 : 0;
  int16_t gap = 1, colonW = 0, rowGap = 0, totalW = 0;
  // Find the largest clock that fits, then take a share of it per ClockSize,
  // so the four sizes stay distinct on any panel shape.
  static const float kSizeScale[CLOCK_SIZE_COUNT] = {0.50f, 0.66f, 0.83f, 1.0f};
  const uint8_t sizeIdx = cfg.size < CLOCK_SIZE_COUNT ? cfg.size : CLOCK_SIZE_LARGE;
  auto measure = [&]() {
    digitW = max<int16_t>(5, lroundf(digitH * 0.58f));
    stroke = max(2.0f, digitH * 0.13f);
    thick = max<int16_t>(2, lroundf(stroke * 1.1f));  // colon dot diameter
    gap = max<int16_t>(1, lroundf(digitW * 0.16f));
    slotPitch = digitW + gap;
    if (stacked) {
      rowGap = max<int16_t>(4, lroundf(digitH * 0.2f));  // breathing room between rows
      totalW = 2 * digitW + gap;
      digitsH = 2 * digitH + rowGap;
    } else {
      colonW = thick + 2 * max<int16_t>(2, gap);
      totalW = 4 * digitW + 2 * gap + colonW;
      digitsH = digitH;
    }
    return totalW <= W - 4 && digitsH + meridiemH <= H - 6;
  };
  digitH = H;
  while (!measure() && digitH > 9) digitH--;
  digitH = max<int16_t>(9, lroundf(digitH * kSizeScale[sizeIdx]));
  measure();

  const int16_t blockH = digitsH + meridiemH;
  switch (cfg.position) {
    case CLOCK_POS_TOP: originY = 3; break;
    case CLOCK_POS_BOTTOM: originY = H - blockH - 3; break;
    default: originY = (H - blockH) / 2; break;
  }

  const int16_t x0 = (W - totalW) / 2;
  if (stacked) {
    const int16_t minutesY = originY + digitH + rowGap;
    slotX[0] = slotX[2] = x0;
    slotX[1] = slotX[3] = x0 + digitW + gap;
    slotY[0] = slotY[1] = originY;
    slotY[2] = slotY[3] = minutesY;
  } else {
    slotX[0] = x0;
    slotX[1] = x0 + digitW + gap;
    const int16_t colonX = slotX[1] + digitW;
    slotX[2] = colonX + colonW;
    slotX[3] = slotX[2] + digitW + gap;
    for (int i = 0; i < 4; i++) slotY[i] = originY;
    dotX[0] = dotX[1] = colonX + (colonW - thick) / 2;
    dotY[0] = originY + lroundf(digitH * 0.3f - thick * 0.5f);
    dotY[1] = originY + lroundf(digitH * 0.7f - thick * 0.5f);
  }
  meridiemX = slotX[3] + digitW - 10;
  meridiemY = originY + digitsH + 2;

  // Overlay box: the clock plus room for particles and the border.
  // Particles and border need room; row layout also slides up to half a slot.
  const int16_t margin = max<int16_t>(3, digitH / 3) + (stacked ? 0 : slotPitch / 2);
  boxX0 = max<int16_t>(0, x0 - margin);
  boxY0 = max<int16_t>(0, originY - margin);
  boxW = min<int16_t>(W, x0 + totalW + margin) - boxX0;
  boxH = min<int16_t>(H, originY + blockH + margin) - boxY0;
  ovl = (uint8_t*)fastAlloc((size_t)boxW * boxH * 2);
  rowHue = (uint8_t*)fastAlloc(boxH);
  rowColor = (CRGB*)fastAlloc(sizeof(CRGB) * boxH);
  saved = (CRGB*)psAlloc(sizeof(CRGB) * boxW * boxH);
  if (!ovl || !rowHue || !rowColor || !saved) {
    log_e("[Clock] Out of memory for overlay buffers");
    freeLayout();
    return false;
  }
  memset(ovl, 0, (size_t)boxW * boxH * 2);
  dirtyX0 = W;
  dirtyY0 = H;
  dirtyX1 = -1;
  dirtyY1 = -1;
  buildHueLut();

  buildGlyphs();
  if (!masks) return false;

  for (Slot& s : slots) {
    s.parts = (Particle*)psAlloc(sizeof(Particle) * particleCap);
  }
  reset();
  log_i("[Clock] Layout %ux%u digit=%dx%d stroke=%.1f box=%dx%d", W, H, digitW, digitH,
        stroke, boxW, boxH);
  return true;
}

// Numerals are drawn like a typeface: centre-line strokes (straight runs and
// squircle bowls) with round ends, rendered from a distance field so every
// size gets clean anti-aliased curves. All digits share one width.
void ClockOverlay::buildGlyphs() {
  const size_t glyphPx = (size_t)digitW * digitH;
  masks = (uint8_t*)psAlloc(glyphPx * kGlyphCount);
  dotMask = (uint8_t*)psAlloc((size_t)thick * thick);
  if (!masks || !dotMask) {
    free(masks);
    masks = nullptr;
    return;
  }

  const float hw = stroke * 0.5f;
  const float spanX = digitW - stroke, spanY = digitH - stroke;
  std::vector<Polyline> outline;
  std::vector<float> segs;  // x0, y0, x1, y1 in pixels
  particleCap = 1;
  for (int g = 0; g < kGlyphCount; g++) {
    outline.clear();
    glyphOutline(g, outline);
    segs.clear();
    for (const Polyline& pl : outline) {
      for (size_t i = 1; i < pl.size(); i++) {
        segs.push_back(hw + pl[i - 1].x * spanX);
        segs.push_back(hw + pl[i - 1].y * spanY);
        segs.push_back(hw + pl[i].x * spanX);
        segs.push_back(hw + pl[i].y * spanY);
      }
    }

    uint8_t* m = masks + glyphPx * g;
    uint16_t lit = 0;
    int8_t left = -1, right = -1;
    for (int y = 0; y < digitH; y++) {
      for (int x = 0; x < digitW; x++) {
        float acc = 0;
        for (int sy = 0; sy < 2; sy++) {
          for (int sx = 0; sx < 2; sx++) {
            const float px = x + 0.25f + 0.5f * sx, py = y + 0.25f + 0.5f * sy;
            float best = 1e9f;
            for (size_t k = 0; k + 3 < segs.size(); k += 4) {
              best = min(best, segmentDistanceSq(px, py, segs[k], segs[k + 1],
                                                 segs[k + 2], segs[k + 3]));
            }
            acc += clamp01(hw - sqrtf(best) + 0.5f);
          }
        }
        const uint8_t v = (uint8_t)lroundf(acc * 63.75f);
        m[y * digitW + x] = v;
        if (v >= 128) lit++;
        if (v >= 64) {
          if (left < 0 || x < left) left = x;
          if (x > right) right = x;
        }
      }
    }
    litCount[g] = lit;
    inkL[g] = left;
    inkR[g] = right;
    particleCap = max<uint16_t>(particleCap, lit);
  }

  const float r = thick * 0.5f;
  for (int y = 0; y < thick; y++) {
    for (int x = 0; x < thick; x++) {
      if (thick <= 2) {
        dotMask[y * thick + x] = 255;
        continue;
      }
      int hits = 0;
      for (int sy = 0; sy < 4; sy++)
        for (int sx = 0; sx < 4; sx++) {
          const float dx = x + (sx + 0.5f) / 4 - r, dy = y + (sy + 0.5f) / 4 - r;
          hits += dx * dx + dy * dy <= r * r + 0.25f;
        }
      dotMask[y * thick + x] = hits >= 16 ? 255 : hits * 16;
    }
  }
}

// ---------------------------------------------------------------------------
// Drawing primitives (into the premultiplied overlay buffer)

// Per-frame colour tables: one gradient entry per box row.
void ClockOverlay::prepareColors() {
  const auto& cfg = stateManager->getState()->settings.clock;
  aurora = cfg.color == CLOCK_COLOR_AURORA || cfg.color >= CLOCK_COLOR_COUNT;
  const CRGB custom((cfg.customColor >> 16) & 0xFF, (cfg.customColor >> 8) & 0xFF,
                    cfg.customColor & 0xFF);
  for (int16_t r = 0; r < boxH; r++) {
    const float v = clamp01((float)(boxY0 + r - originY) / max<int16_t>(1, digitsH));
    if (aurora) {
      // Aurora: a slowly drifting two-tone vertical gradient.
      rowHue[r] = baseHue + (uint8_t)(v * 70);
      continue;
    }
    switch (cfg.color) {
      case CLOCK_COLOR_WHITE:
        rowColor[r] = CRGB(255, 244, 228);
        break;
      case CLOCK_COLOR_AMBER:
        rowColor[r] = CRGB(255, 190 - (uint8_t)(90 * v), 40 - (uint8_t)(30 * v));
        break;
      case CLOCK_COLOR_ICE:
        rowColor[r] = CRGB(150 - (uint8_t)(100 * v), 230 - (uint8_t)(110 * v), 255);
        break;
      default: {  // custom: the chosen colour, easing ~25% deeper toward the bottom
        const uint8_t k = 255 - (uint8_t)(64 * v);
        rowColor[r] = CRGB((custom.r * k) >> 8, (custom.g * k) >> 8, (custom.b * k) >> 8);
        break;
      }
    }
  }
}

inline CRGB ClockOverlay::colorAt(int16_t x, int16_t y) const {
  int16_t r = y - boxY0;
  r = r < 0 ? 0 : (r >= boxH ? boxH - 1 : r);
  return aurora ? gHueLut[(uint8_t)(rowHue[r] + (x >> 1))] : rowColor[r];
}

void ClockOverlay::plot(int16_t x, int16_t y, uint8_t white, uint8_t a) {
  if (!a) return;
  const int16_t bx = x - boxX0, by = y - boxY0;
  if (bx < 0 || by < 0 || bx >= boxW || by >= boxH) return;
  uint8_t* p = ovl + ((size_t)by * boxW + bx) * 2;
  const uint16_t old = p[0];
  if (white || p[1]) {
    p[1] = (uint8_t)((p[1] * old + white * a) / (old + a));  // coverage-weighted
  }
  p[0] = satAdd8(p[0], a);
  if (x < dirtyX0) dirtyX0 = x;
  if (x > dirtyX1) dirtyX1 = x;
  if (y < dirtyY0) dirtyY0 = y;
  if (y > dirtyY1) dirtyY1 = y;
}

void ClockOverlay::splat(float x, float y, uint8_t c, uint8_t a) {
  const float fx = floorf(x), fy = floorf(y);
  const float ax = x - fx, ay = y - fy;
  const int16_t ix = (int16_t)fx, iy = (int16_t)fy;
  plot(ix, iy, c, (uint8_t)(a * (1 - ax) * (1 - ay)));
  plot(ix + 1, iy, c, (uint8_t)(a * ax * (1 - ay)));
  plot(ix, iy + 1, c, (uint8_t)(a * (1 - ax) * ay));
  plot(ix + 1, iy + 1, c, (uint8_t)(a * ax * ay));
}

void ClockOverlay::drawMask(int glyph, int16_t ox, float oy, uint8_t alpha,
                            int16_t clipY0, int16_t clipY1, uint8_t whiten) {
  if (glyph < 0 || glyph >= kGlyphCount || !alpha) return;
  const uint8_t* m = mask(glyph);
  const float fy = floorf(oy);
  const int16_t iy = (int16_t)fy;
  const uint8_t wLow = (uint8_t)((oy - fy) * 255);  // weight of the row below
  const uint8_t wHigh = 255 - wLow;
  for (int16_t j = 0; j < digitH; j++) {
    const int16_t y0 = iy + j, y1 = y0 + 1;
    for (int16_t i = 0; i < digitW; i++) {
      const uint8_t mv = m[j * digitW + i];
      if (!mv) continue;
      const uint8_t a = (mv * alpha) >> 8;
      const int16_t x = ox + i;
      if (y0 >= clipY0 && y0 <= clipY1) plot(x, y0, whiten, (a * wHigh) >> 8);
      if (wLow && y1 >= clipY0 && y1 <= clipY1) plot(x, y1, whiten, (a * wLow) >> 8);
    }
  }
}

// ---------------------------------------------------------------------------
// Transitions

void ClockOverlay::beginTransition(Slot& slot, int8_t from, int8_t to, uint32_t now) {
  uint8_t effect = stateManager->getState()->settings.clock.effect;
  if (effect >= CLOCK_EFFECT_RANDOM) {
    // One effect per tick so digits that change together match.
    if (frameEffect < 0) frameEffect = esp_random() % CLOCK_EFFECT_RANDOM;
    effect = frameEffect;
  }

  const int8_t g0 = from < 0 ? kGlyphBlank : from;
  slot.prev = g0;
  slot.cur = to;
  slot.start = now ? now : 1;
  slot.effect = effect;
  slot.count = 0;

  const float cx = digitW * 0.5f, cy = digitH * 0.5f;
  const float scale = digitH / 22.0f;

  if (effect == CLOCK_EFFECT_MORPH && slot.parts) {
    slot.duration = 950;
    // Pair the old and new lit pixels by angle around the centre so the
    // swarm swirls into place instead of crossing over itself.
    std::vector<std::pair<float, uint16_t>> src, dst;
    src.reserve(litCount[g0]);
    dst.reserve(litCount[to]);
    const uint8_t* m0 = mask(g0);
    const uint8_t* m1 = mask(to);
    for (int16_t y = 0; y < digitH; y++)
      for (int16_t x = 0; x < digitW; x++) {
        const float ang = atan2f(y - cy, x - cx);
        const uint16_t idx = y * digitW + x;
        if (m0[idx] >= 128) src.emplace_back(ang, idx);
        if (m1[idx] >= 128) dst.emplace_back(ang, idx);
      }
    std::sort(src.begin(), src.end());
    std::sort(dst.begin(), dst.end());
    const size_t nS = src.size(), nD = dst.size();
    const size_t n = min<size_t>(max(nS, nD), particleCap);
    for (size_t k = 0; k < n; k++) {
      Particle& p = slot.parts[k];
      if (nS) {
        const uint16_t idx = src[k * nS / n].second;
        p.sx = idx % digitW;
        p.sy = idx / digitW;
      } else {  // appearing from nothing: gather from a loose cloud
        p.sx = cx + (frand() - 0.5f) * digitW * 2.2f;
        p.sy = cy + (frand() - 0.5f) * digitH * 1.6f;
      }
      if (nD) {
        const uint16_t idx = dst[k * nD / n].second;
        p.tx = idx % digitW;
        p.ty = idx / digitW;
      } else {  // vanishing: drift outwards
        p.tx = p.sx + (p.sx - cx) * 1.5f + (frand() - 0.5f) * 4;
        p.ty = p.sy + (p.sy - cy) * 1.5f + (frand() - 0.5f) * 4;
      }
      p.arc = (frand() - 0.5f) * digitH * 0.28f;
      p.delay = frand() * 0.18f;
    }
    slot.count = n;
  } else if (effect == CLOCK_EFFECT_SHATTER && slot.parts) {
    slot.duration = 1150;
    const uint8_t* m0 = mask(g0);
    uint16_t n = 0;
    for (int16_t y = 0; y < digitH && n < particleCap; y++)
      for (int16_t x = 0; x < digitW && n < particleCap; x++) {
        if (m0[y * digitW + x] < 128) continue;
        Particle& p = slot.parts[n++];
        float dx = x - cx, dy = y - cy;
        const float len = sqrtf(dx * dx + dy * dy) + 0.001f;
        dx /= len;
        dy /= len;
        const float speed = (10 + frand() * 22) * scale;
        p.sx = x;
        p.sy = y;
        p.tx = dx * speed + (frand() - 0.5f) * 8 * scale;          // vx px/s
        p.ty = dy * speed - (10 + frand() * 18) * scale;            // vy px/s
        p.arc = 0;
        p.delay = frand() * 0.12f;
      }
    slot.count = n;
  } else {
    slot.effect = CLOCK_EFFECT_SLIDE;
    slot.duration = 700;
  }
}

void ClockOverlay::renderSlot(Slot& slot, int16_t ox, int16_t oy, uint32_t now) {
  const int16_t clip0 = 0, clip1 = viewH - 1;
  if (!slot.start) {
    drawMask(slot.cur, ox, oy, 255, clip0, clip1);
    return;
  }
  const float p = (now - slot.start) / (float)slot.duration;
  if (p >= 1) {
    slot.start = 0;
    drawMask(slot.cur, ox, oy, 255, clip0, clip1);
    return;
  }

  const int8_t g0 = slot.prev, g1 = slot.cur;
  switch (slot.effect) {
    case CLOCK_EFFECT_MORPH: {
      drawMask(g0, ox, oy, (uint8_t)(200 * (1 - smoothstep(0, 0.2f, p))), clip0, clip1);
      drawMask(g1, ox, oy, (uint8_t)(255 * smoothstep(0.6f, 1.0f, p)), clip0, clip1);
      const bool vanishing = litCount[g1] == 0;
      const float tail = 1 - smoothstep(0.82f, 1.0f, p);
      for (uint16_t k = 0; k < slot.count; k++) {
        const Particle& pt = slot.parts[k];
        const float tp = clamp01((p - pt.delay) / 0.68f);
        const float e = easeInOutCubic(tp);
        float nx = -(pt.ty - pt.sy), ny = pt.tx - pt.sx;
        const float len = sqrtf(nx * nx + ny * ny);
        if (len > 0.01f) {
          nx /= len;
          ny /= len;
        }
        const float bow = sinf(e * PI) * pt.arc;
        const float x = pt.sx + (pt.tx - pt.sx) * e + nx * bow;
        const float y = pt.sy + (pt.ty - pt.sy) * e + ny * bow;
        float a = 255 * tail;
        if (vanishing) a *= 1 - e;
        if (litCount[g0] == 0) a *= smoothstep(0, 0.15f, tp);  // fade in from the cloud
        splat(ox + x, oy + y, (uint8_t)(120 * sinf(e * PI)), (uint8_t)a);
      }
      break;
    }

    case CLOCK_EFFECT_SHATTER: {
      const float g = 75.0f * (digitH / 22.0f);
      for (uint16_t k = 0; k < slot.count; k++) {
        const Particle& pt = slot.parts[k];
        const float lp = p - pt.delay;
        if (lp < 0) {
          plot(ox + (int16_t)pt.sx, oy + (int16_t)pt.sy, 0, 255);
          continue;
        }
        const float t = lp * slot.duration / 1000.0f;
        const float x = pt.sx + pt.tx * t;
        const float y = pt.sy + pt.ty * t + 0.5f * g * t * t;
        const float a = 255 * (1 - smoothstep(0.15f, 0.75f, lp));
        if (a < 2) continue;
        const uint8_t hot = (uint8_t)(255 * (1 - smoothstep(0, 0.25f, lp)));
        splat(ox + x, oy + y, hot, (uint8_t)a);
      }
      // Scan the new digit in from the top with a bright leading edge.
      if (p > 0.3f) {
        const float r = smoothstep(0.3f, 0.85f, p) * (digitH + 1);
        const int16_t edge = oy + (int16_t)r;
        drawMask(g1, ox, oy, 255, oy, edge - 1);
        if (p < 0.9f) {
          drawMask(g1, ox, oy, 255, edge, edge, 255);
          for (int16_t i = -1; i <= digitW; i++) {
            plot(ox + i, edge, 255, 50);
          }
        } else {
          drawMask(g1, ox, oy, 255, edge, oy + digitH);
        }
      }
      break;
    }

    default: {  // CLOCK_EFFECT_SLIDE
      const int16_t c0 = oy, c1 = oy + digitH - 1;
      const float travel = digitH + 2;
      const float e0 = easeInCubic(clamp01(p / 0.7f));
      const float y0 = oy + e0 * travel;
      const uint8_t a0 = (uint8_t)(255 * (1 - e0));
      drawMask(g0, ox, y0, a0, c0, c1);
      drawMask(g0, ox, y0 - 2, a0 / 4, c0, c1);  // motion trail
      const float q = clamp01((p - 0.12f) / 0.88f);
      const float e1 = easeOutBack(q);
      const float y1 = oy - (1 - e1) * travel;
      drawMask(g1, ox, y1, (uint8_t)(255 * clamp01(q * 3)), c0, c1);
      if (q < 0.6f) drawMask(g1, ox, y1 - 2, (uint8_t)(70 * (1 - q / 0.6f)), c0, c1);
      break;
    }
  }
}

void ClockOverlay::renderColon(uint32_t now, bool synced) {
  float level;
  if (synced) {
    // Bright on the tick, then a slow exhale until the next second.
    const float frac = clamp01((now - lastSecondMs) / 1000.0f);
    level = 0.55f + 0.45f * (1 - easeOutCubic(frac));
  } else {
    level = 0.25f + 0.2f * sinf(now * 0.004f);
  }
  const uint8_t a = (uint8_t)(255 * level);
  for (int d = 0; d < 2; d++)
    for (int16_t y = 0; y < thick; y++)
      for (int16_t x = 0; x < thick; x++) {
        const int16_t px = dotX[d] + sx + x, py = dotY[d] + y;
        plot(px, py, 0, (dotMask[y * thick + x] * a) >> 8);
      }
}

void ClockOverlay::renderMeridiem(bool pm) {
  auto put = [&](int16_t x, int16_t y, uint8_t level) {
    if (level) plot(x, meridiemY + y, 0, level == 1 ? 200 : 80);
  };
  const uint8_t (*first)[4] = pm ? kGlyphP : kGlyphA;
  for (int y = 0; y < 5; y++) {
    for (int x = 0; x < 4; x++) put(meridiemX + sx + x, y, first[y][x]);
    for (int x = 0; x < 5; x++) put(meridiemX + sx + 5 + x, y, (kGlyphM[y] >> (4 - x)) & 1);
  }
}

void ClockOverlay::applyGlint(uint32_t now) {
  if (!glintStart || (int32_t)(now - glintStart) < 0) return;
  const float q = (now - glintStart) / 650.0f;
  if (q >= 1) {
    glintStart = 0;
    return;
  }
  const float from = slotX[0] + sx - digitsH, to = slotX[3] + sx + digitW + digitH;
  const float g = from + (to - from) * easeInOutCubic(q);
  for (int16_t y = dirtyY0; y <= dirtyY1; y++)
    for (int16_t x = dirtyX0; x <= dirtyX1; x++) {
      uint8_t* p = ovl + ((size_t)(y - boxY0) * boxW + (x - boxX0)) * 2;
      if (!p[0]) continue;
      const float d = fabsf(x + (y - originY) * 0.5f - g);
      if (d >= 2.5f) continue;
      const uint8_t k = (uint8_t)(200 * (1 - d / 2.5f));
      p[1] += ((255 - p[1]) * k) >> 8;
    }
}

// ---------------------------------------------------------------------------
// Frame

CRGB* ClockOverlay::layerPixel(GFX_Layer* layer, int16_t x, int16_t y) {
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

void ClockOverlay::compose(GFX_Layer* target, GFX_Layer* under) {
  if (!target || !ensureLayout()) return;
  const auto& cfg = stateManager->getState()->settings.clock;
  const uint32_t now = millis();
  hasSaved = false;

  // Wipe what the previous frame drew.
  if (dirtyX1 >= dirtyX0) {
    const size_t rowBytes = (size_t)(dirtyX1 - dirtyX0 + 1) * 2;
    for (int16_t y = dirtyY0; y <= dirtyY1; y++) {
      memset(ovl + ((size_t)(y - boxY0) * boxW + (dirtyX0 - boxX0)) * 2, 0, rowBytes);
    }
  }
  dirtyX0 = viewW;
  dirtyY0 = viewH;
  dirtyX1 = -1;
  dirtyY1 = -1;

  // Coming back after the menu or a mode with the clock hidden: replay intro.
  if (now - lastFrameMs > 500) reset();
  lastFrameMs = now;

  struct tm t;
  const bool synced = TimeService::getInstance().getLocalTime(t);
  int8_t target4[4] = {kGlyphDash, kGlyphDash, kGlyphDash, kGlyphDash};
  bool pm = false;
  if (synced) {
    int hour = t.tm_hour;
    if (!cfg.format24h) {
      pm = hour >= 12;
      hour %= 12;
      if (hour == 0) hour = 12;
    }
    // Row layout drops the leading zero in 12h ( 9:41); stacked keeps it (09
    // over 41) so the hour row stays a balanced pair.
    target4[0] = (!cfg.format24h && hour < 10 && !stacked) ? kGlyphBlank : hour / 10;
    target4[1] = hour % 10;
    target4[2] = t.tm_min / 10;
    target4[3] = t.tm_min % 10;
    if (t.tm_sec != lastSecond) {
      lastSecond = t.tm_sec;
      lastSecondMs = now;
    }
  }

  frameEffect = -1;
  for (int i = 0; i < 4; i++) {
    if (slots[i].cur != target4[i]) {
      const bool intro = slots[i].cur < 0;
      beginTransition(slots[i], slots[i].cur, target4[i], now);
      if (i == 3 && synced && !intro) glintStart = now + slots[i].duration;
    }
  }
  if (synced && !wasSynced) glintStart = now + 1200;
  wasSynced = synced;

  baseHue = (uint8_t)(now / 230);
  // Row layout: centre the visible ink of the time being shown (target
  // glyphs, so a change glides toward its final spot). Snap on intro or
  // rebuild, otherwise ease (about 90% of the way in a quarter second).
  float wantShift = 0.0f;
  if (!stacked) {
    const int first = (target4[0] == kGlyphBlank) ? 1 : 0;
    const int8_t gl = target4[first], gr = target4[3];
    if (inkL[gl] >= 0 && inkR[gr] >= 0) {
      const float left = slotX[first] + inkL[gl];
      const float right = slotX[3] + inkR[gr] + 1;
      wantShift = viewW * 0.5f - (left + right) * 0.5f;
    }
  }
  const uint32_t dt = min<uint32_t>(now - lastShiftMs, 200);
  lastShiftMs = now;
  if (introShift) {
    shiftX = wantShift;
    introShift = false;
  } else {
    shiftX += (wantShift - shiftX) * min(1.0f, dt / 110.0f);
  }
  sx = (int16_t)lroundf(shiftX);
  for (int i = 0; i < 4; i++) renderSlot(slots[i], slotX[i] + sx, slotY[i], now);
  if (!stacked) renderColon(now, synced);
  if (showMeridiem && synced) renderMeridiem(pm);
  if (dirtyX1 < dirtyX0) return;
  applyGlint(now);
  prepareColors();

  // Blend into the target layer.
  const bool outline = cfg.outline;
  const bool preserve = under == nullptr;
  const int16_t x0 = max<int16_t>(boxX0, dirtyX0 - 1), x1 = min<int16_t>(boxX0 + boxW - 1, dirtyX1 + 1);
  const int16_t y0 = max<int16_t>(boxY0, dirtyY0 - 1), y1 = min<int16_t>(boxY0 + boxH - 1, dirtyY1 + 1);
  const int16_t rw = x1 - x0 + 1;
  auto coverAt = [&](int16_t x, int16_t y) -> uint16_t {
    return ovl[((size_t)(y - boxY0) * boxW + (x - boxX0)) * 2];
  };

  for (int16_t y = y0; y <= y1; y++) {
    const uint8_t* row = ovl + ((size_t)(y - boxY0) * boxW) * 2;
    for (int16_t x = x0; x <= x1; x++) {
      const uint8_t* o = row + (size_t)(x - boxX0) * 2;
      const uint16_t a = o[0];
      uint16_t cover = a;
      if (outline) {
        // One-pixel black border: dilate coverage (diagonals a bit softer).
        // Squared so solid strokes get a full border while faint particle
        // splats only darken a little.
        for (int dy = -1; dy <= 1; dy++) {
          const int16_t ny = y + dy;
          if (ny < boxY0 || ny >= boxY0 + boxH) continue;
          for (int dx = -1; dx <= 1; dx++) {
            const int16_t nx = x + dx;
            if ((!dx && !dy) || nx < boxX0 || nx >= boxX0 + boxW) continue;
            uint16_t n = coverAt(nx, ny);
            n = (n * n) >> 8;
            if (dx && dy) n = (n * 190) >> 8;
            if (n > cover) cover = n;
          }
        }
      }
      CRGB* px = layerPixel(target, x, y);
      if (!px) continue;
      // restore() writes back the whole rectangle, so save every pixel.
      if (preserve) saved[(size_t)(y - y0) * rw + (x - x0)] = *px;
      if (!cover) continue;

      CRGB base = *px;
      if (under && !base.r && !base.g && !base.b) {
        const CRGB* u = layerPixel(under, x, y);
        if (u) base = *u;
      }
      CRGB c = colorAt(x, y);
      if (o[1]) c = mixWhite(c, o[1]);
      const uint16_t keep = 256 - cover;
      CRGB out(satAdd8((base.r * keep) >> 8, (c.r * a) >> 8),
               satAdd8((base.g * keep) >> 8, (c.g * a) >> 8),
               satAdd8((base.b * keep) >> 8, (c.b * a) >> 8));
      // The foreground treats pure black as see-through; keep the border.
      if (under && !out.r && !out.g && !out.b) out.b = 1;
      *px = out;
    }
  }
  if (preserve) {
    savedLayer = target;
    savedX0 = x0;
    savedY0 = y0;
    savedX1 = x1;
    savedY1 = y1;
    hasSaved = true;
  }
}

void ClockOverlay::restore() {
  if (!hasSaved || !savedLayer) return;
  const int16_t rw = savedX1 - savedX0 + 1;
  for (int16_t y = savedY0; y <= savedY1; y++) {
    for (int16_t x = savedX0; x <= savedX1; x++) {
      CRGB* px = layerPixel(savedLayer, x, y);
      if (px) *px = saved[(size_t)(y - savedY0) * rw + (x - savedX0)];
    }
  }
  hasSaved = false;
}
