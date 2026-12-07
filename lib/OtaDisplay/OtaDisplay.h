#pragma once

#include <Arduino.h>
#include <Matrix.h>

// Full-screen progress display while the firmware is updated over OTA.
//
// ElegantOTA callbacks feed it from the web server task (begin/progress/end);
// the display task calls render() every frame while isActive(). It shows a
// ring that fills clockwise with a flowing shimmer, a glowing head, and
// "data" particles streaming into it, with the percentage in the middle.
// Success floods the ring green with a check mark before the reboot; failure
// turns it red with a cross and hands the display back after a few seconds.
class OtaDisplay {
 public:
  static OtaDisplay& get();

  void begin();
  // `received` bytes so far out of the request's Content-Length.
  void progress(size_t received, size_t total);
  void end(bool success);

  bool isActive();
  void render(Matrix* matrix);

 private:
  enum class Phase : uint8_t { IDLE, RUNNING, SUCCESS, FAILED };

  struct Particle {
    float sx, sy;   // start position
    float p;        // 0..1 along the path to the ring head
    float speed;    // path fraction per second
  };
  static constexpr int kParticles = 28;
  static constexpr uint32_t kFailHoldMs = 6000;
  static constexpr uint32_t kStallMs = 30000;

  OtaDisplay() = default;

  volatile Phase phase = Phase::IDLE;
  volatile size_t received = 0;
  volatile size_t total = 0;
  volatile uint32_t lastEventMs = 0;
  volatile uint32_t endedMs = 0;

  float shown = 0;  // eased fraction drawn
  uint32_t lastFrameMs = 0;
  uint32_t phaseSeenMs = 0;
  Phase phaseSeen = Phase::IDLE;
  Particle parts[kParticles];
  bool partsReady = false;

  CRGB* frame = nullptr;
  int16_t frameW = 0, frameH = 0;

  void add(int16_t x, int16_t y, CRGB c, float k);
  void splat(float x, float y, CRGB c, float k);
  void thickLine(float x0, float y0, float x1, float y1, float w, CRGB c, float k);
  void respawn(Particle& pt, float cx, float cy, float r);
};
