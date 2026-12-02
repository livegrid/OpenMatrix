#include "OtaDisplay.h"

#include <esp_heap_caps.h>
#include <esp_random.h>
#include <math.h>

#include <Fonts/Font4x5Fixed.h>
#include <Fonts/Font5x7Fixed.h>

namespace {

inline float frand() { return (esp_random() & 0xFFFF) / 65535.0f; }
inline float clamp01(float v) { return v < 0 ? 0 : (v > 1 ? 1 : v); }
inline uint8_t sat(int v) { return v > 255 ? 255 : (v < 0 ? 0 : v); }

}  // namespace

OtaDisplay& OtaDisplay::get() {
  static OtaDisplay instance;
  return instance;
}

void OtaDisplay::begin() {
  received = 0;
  total = 0;
  lastEventMs = millis();
  phase = Phase::RUNNING;
}

void OtaDisplay::progress(size_t got, size_t all) {
  received = got;
  if (all) total = all;
  lastEventMs = millis();
  if (phase != Phase::RUNNING) phase = Phase::RUNNING;
}

void OtaDisplay::end(bool success) {
  endedMs = millis();
  phase = success ? Phase::SUCCESS : Phase::FAILED;
}

bool OtaDisplay::isActive() {
  const uint32_t now = millis();
  switch (phase) {
    case Phase::RUNNING:
      // An upload that started and then went quiet: give the display back.
      if (now - lastEventMs > kStallMs) {
        phase = Phase::IDLE;
        return false;
      }
      return true;
    case Phase::SUCCESS:
      return true;  // ElegantOTA reboots shortly after
    case Phase::FAILED:
      if (now - endedMs > kFailHoldMs) {
        phase = Phase::IDLE;
        return false;
      }
      return true;
    default:
      return false;
  }
}

void OtaDisplay::add(int16_t x, int16_t y, CRGB c, float k) {
  if (x < 0 || y < 0 || x >= frameW || y >= frameH || k <= 0) return;
  CRGB& p = frame[y * frameW + x];
  p.r = sat(p.r + (int)(c.r * k));
  p.g = sat(p.g + (int)(c.g * k));
  p.b = sat(p.b + (int)(c.b * k));
}

void OtaDisplay::splat(float x, float y, CRGB c, float k) {
  const int16_t ix = (int16_t)floorf(x), iy = (int16_t)floorf(y);
  const float ax = x - ix, ay = y - iy;
  add(ix, iy, c, k * (1 - ax) * (1 - ay));
  add(ix + 1, iy, c, k * ax * (1 - ay));
  add(ix, iy + 1, c, k * (1 - ax) * ay);
  add(ix + 1, iy + 1, c, k * ax * ay);
}

void OtaDisplay::thickLine(float x0, float y0, float x1, float y1, float w, CRGB c, float k) {
  const int16_t minX = (int16_t)floorf(fminf(x0, x1) - w), maxX = (int16_t)ceilf(fmaxf(x0, x1) + w);
  const int16_t minY = (int16_t)floorf(fminf(y0, y1) - w), maxY = (int16_t)ceilf(fmaxf(y0, y1) + w);
  const float dx = x1 - x0, dy = y1 - y0, len2 = dx * dx + dy * dy;
  for (int16_t y = minY; y <= maxY; y++) {
    for (int16_t x = minX; x <= maxX; x++) {
      float t = len2 > 0 ? ((x - x0) * dx + (y - y0) * dy) / len2 : 0;
      t = clamp01(t);
      const float qx = x0 + dx * t - x, qy = y0 + dy * t - y;
      const float cov = clamp01(w * 0.5f + 0.5f - sqrtf(qx * qx + qy * qy));
      add(x, y, c, cov * k);
    }
  }
}

void OtaDisplay::respawn(Particle& pt, float cx, float cy, float r) {
  const float a = frand() * 2 * PI;
  const float rad = r * (1.45f + frand() * 0.8f);
  pt.sx = cx + rad * sinf(a);
  pt.sy = cy - rad * cosf(a);
  pt.p = 0;
  pt.speed = 0.55f + frand() * 0.9f;
}

void OtaDisplay::render(Matrix* matrix) {
  GFX_Layer* layer = matrix->background;
  const int16_t W = matrix->getXResolution(), H = matrix->getYResolution();
  if (!frame || W != frameW || H != frameH) {
    free(frame);
    frame = (CRGB*)heap_caps_malloc(sizeof(CRGB) * W * H, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!frame) frame = (CRGB*)malloc(sizeof(CRGB) * W * H);
    if (!frame) return;
    frameW = W;
    frameH = H;
    partsReady = false;
  }
  memset(frame, 0, sizeof(CRGB) * W * H);

  const uint32_t now = millis();
  const float dt = lastFrameMs ? min<uint32_t>(now - lastFrameMs, 100) / 1000.0f : 0;
  lastFrameMs = now;
  const Phase ph = phase;
  if (ph != phaseSeen) {
    phaseSeen = ph;
    phaseSeenMs = now;
    if (ph == Phase::RUNNING) shown = 0;
  }
  const float sincePhase = (now - phaseSeenMs) / 1000.0f;

  // Target fraction; success fills the rest of the ring.
  float target = 0;
  const size_t tot = total, got = received;
  if (tot > 0) target = clamp01((float)got / tot);
  if (ph == Phase::SUCCESS) target = 1;
  shown += (target - shown) * clamp01(dt * 6.0f);

  // Layout: ring centred, nudged up to leave a label line when there is room.
  const float r = min(W, H) * 0.38f;
  const float thick = fmaxf(2.0f, r * 0.17f);
  const bool labelRoom = (H - (H * 0.5f + r + thick * 0.5f)) >= 8;
  const float cx = (W - 1) * 0.5f, cy = (H - 1) * 0.5f - (labelRoom ? 3 : 0);

  // Ring: filled part flows aqua -> violet with a shimmer; dim track behind.
  const int16_t x0 = (int16_t)floorf(cx - r - thick), x1 = (int16_t)ceilf(cx + r + thick);
  const int16_t y0 = (int16_t)floorf(cy - r - thick), y1 = (int16_t)ceilf(cy + r + thick);
  const float successPulse = ph == Phase::SUCCESS ? 0.75f + 0.25f * sinf(sincePhase * 9.0f) : 1.0f;
  for (int16_t y = y0; y <= y1; y++) {
    for (int16_t x = x0; x <= x1; x++) {
      const float dx = x - cx, dy = y - cy;
      const float d = sqrtf(dx * dx + dy * dy);
      const float cov = clamp01(thick * 0.5f + 0.5f - fabsf(d - r));
      if (cov <= 0) continue;
      float frac = atan2f(dx, -dy) / (2 * PI);
      if (frac < 0) frac += 1;
      CRGB c;
      if (ph == Phase::FAILED) {
        c = CRGB(220, 20, 20);
      } else if (ph == Phase::SUCCESS) {
        c = CRGB(30, 230, 90);
        c.nscale8((uint8_t)(255 * successPulse));
      } else if (frac <= shown) {
        const float shimmer = 0.72f + 0.28f * sinf(frac * 26.0f - now * 0.009f);
        c = CRGB(CHSV((uint8_t)(128 + frac * 70), 210, 255));
        c.nscale8((uint8_t)(255 * shimmer));
      } else {
        c = CRGB(20, 22, 34);  // track
      }
      add(x, y, c, cov);
    }
  }

  if (ph == Phase::RUNNING) {
    // Glowing head at the leading edge.
    const float a = shown * 2 * PI;
    const float hx = cx + r * sinf(a), hy = cy - r * cosf(a);
    const float glow = thick * 1.7f;
    for (int16_t y = (int16_t)(hy - glow - 1); y <= (int16_t)(hy + glow + 1); y++) {
      for (int16_t x = (int16_t)(hx - glow - 1); x <= (int16_t)(hx + glow + 1); x++) {
        const float d = sqrtf((x - hx) * (x - hx) + (y - hy) * (y - hy));
        const float k = clamp01(1 - d / glow);
        add(x, y, CRGB(255, 255, 255), k * k * 0.9f);
      }
    }
    // Data particles streaming into the head.
    if (!partsReady) {
      for (Particle& pt : parts) {
        respawn(pt, cx, cy, r);
        pt.p = frand();
      }
      partsReady = true;
    }
    for (Particle& pt : parts) {
      pt.p += pt.speed * dt;
      if (pt.p >= 1) respawn(pt, cx, cy, r);
      const float e = pt.p * pt.p;  // accelerate into the ring
      const float px = pt.sx + (hx - pt.sx) * e, py = pt.sy + (hy - pt.sy) * e;
      const float k = sinf(pt.p * PI) * 1.4f;
      splat(px, py, CRGB(150, 240, 255), k);
    }
  } else if (ph == Phase::SUCCESS) {
    // Check mark drawn in over half a second.
    const float s = r * 0.5f, w = fmaxf(2.0f, thick * 0.8f);
    const float p = clamp01(sincePhase / 0.5f);
    const float ax = cx - s * 0.55f, ay = cy + s * 0.05f;
    const float bx = cx - s * 0.12f, by = cy + s * 0.45f;
    const float qx = cx + s * 0.6f, qy = cy - s * 0.4f;
    const float p1 = clamp01(p / 0.4f), p2 = clamp01((p - 0.4f) / 0.6f);
    thickLine(ax, ay, ax + (bx - ax) * p1, ay + (by - ay) * p1, w, CRGB(255, 255, 255), 1);
    if (p2 > 0) thickLine(bx, by, bx + (qx - bx) * p2, by + (qy - by) * p2, w, CRGB(255, 255, 255), 1);
  } else if (ph == Phase::FAILED) {
    const float s = r * 0.38f, w = fmaxf(2.0f, thick * 0.8f);
    thickLine(cx - s, cy - s, cx + s, cy + s, w, CRGB(255, 80, 80), 1);
    thickLine(cx - s, cy + s, cx + s, cy - s, w, CRGB(255, 80, 80), 1);
  }

  // Push the frame (drawPixel handles panel rotation).
  for (int16_t y = 0; y < H; y++)
    for (int16_t x = 0; x < W; x++) layer->drawPixel(x, y, frame[y * W + x]);

  // Text on top: percentage in the ring, status label below it.
  auto centered = [&](const char* txt, const GFXfont* font, uint8_t size, int16_t baseY, CRGB c) {
    layer->setFont(font);
    layer->setTextSize(size);
    int16_t bx, by;
    uint16_t bw, bh;
    layer->getTextBounds(txt, 0, 0, &bx, &by, &bw, &bh);
    layer->setTextColor(layer->color565(c.r, c.g, c.b));
    layer->setCursor((int16_t)lroundf(cx - bw * 0.5f) - bx, baseY);
    layer->print(txt);
    layer->setTextSize(1);
  };
  if (ph == Phase::RUNNING) {
    char pct[6];
    snprintf(pct, sizeof(pct), "%d%%", (int)(shown * 100 + 0.001f));
    const float inner = 2 * (r - thick) - 2;
    const uint8_t size = (int)strlen("100%") * 12 <= inner ? 2 : 1;
    centered(pct, &Font5x7Fixed, size, (int16_t)lroundf(cy + (size == 2 ? 7 : 3)), CRGB(255, 255, 255));
  }
  if (labelRoom) {
    const char* label = ph == Phase::SUCCESS ? "REBOOTING" : ph == Phase::FAILED ? "FAILED" : "UPDATING";
    const CRGB lc = ph == Phase::FAILED ? CRGB(255, 90, 90) : ph == Phase::SUCCESS ? CRGB(120, 255, 160) : CRGB(150, 170, 200);
    centered(label, &Font4x5Fixed, 1, H - 2, lc);
  }
}
