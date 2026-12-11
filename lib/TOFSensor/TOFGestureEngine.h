#pragma once

#include <Arduino.h>
#include <freertos/FreeRTOS.h>
#include <freertos/portmacro.h>
#include "TOFSensor.h"
#include "gesture_model.h"

enum class TOFMotionEvent : uint8_t {
    NONE = 0,
    PALM_SWIPE_LEFT,
    PALM_SWIPE_RIGHT,
    RAISED_SWAY_LEFT,
    RAISED_SWAY_RIGHT,
    RAISED_WAVE,
    JUMP,
};

struct TOFGestureSnapshot {
    bool bgReady;
    uint8_t calibProgress;
    uint8_t calibTarget;

    int8_t labelIndex;
    const char* label;
    float confidence;
    float probs[TofGestureModel::kNumClasses];

    TOFMotionEvent activeMotion;
    const char* motionLabel;
    uint32_t motionRemainingMs;

    uint8_t fgCount;
    uint8_t movingCount;
    uint8_t absorbingCount;
    uint32_t inferUs;

    bool hasPalmPoint;
    float palmX;
    float palmY;
    bool hasRaisedPoint;
    float raisedX;
    float raisedY;

    // For compact visualization on the LED matrix
    uint16_t cleanDepth[64];
    uint8_t cellFlags[64];  // bit0=fg, bit1=moving, bit2=absorbing
};

class TOFGestureEngine {
public:
    static constexpr uint8_t kCellFlagFg = 0x01;
    static constexpr uint8_t kCellFlagMoving = 0x02;
    static constexpr uint8_t kCellFlagAbsorbing = 0x04;

    explicit TOFGestureEngine(TOFSensor* tofSensor);

    void resetBackground();
    void update();
    TOFGestureSnapshot getSnapshot() const;

    static const char* motionEventName(TOFMotionEvent ev);

private:
    static constexpr uint8_t kCalibFrames = 20;          // ~1.3 s at 15 Hz
    static constexpr uint16_t kInvalidFarStreak = 15;    // ~1.0 s before far recovery
    static constexpr float kBgThresholdMm = 150.0f;
    static constexpr float kBgStillHoldSec = 12.0f;
    static constexpr float kBgAbsorbTauSec = 18.0f;
    static constexpr float kBgOpenRecoveryTauSec = 1.5f;
    static constexpr float kBgIdleDriftTauSec = 12.0f;
    static constexpr float kBgFastTauSec = 0.35f;
    static constexpr float kBgMotionThreshMm = 50.0f;
    static constexpr float kProbEmaAlpha = 0.45f;

    static constexpr uint8_t kTrailCap = 20;
    struct TrailPt {
        float x;
        float y;
        uint32_t tMs;
    };
    struct HeightPt {
        float y;
        uint32_t tMs;
    };

    TOFSensor* sensor;
    mutable portMUX_TYPE mux = portMUX_INITIALIZER_UNLOCKED;
    TOFGestureSnapshot snapshot{};

    // Calibration state
    bool bgReady = false;
    uint8_t calibCount = 0;
    uint16_t calibBuf[kCalibFrames][64]{};

    // Flicker-proof motion-gated dynamic background
    float bgMm[64]{};
    float fastEma[64]{};
    float stillSec[64]{};
    uint16_t invalidStreak[64]{};
    uint8_t prevValid[64]{};
    float lastValidDepth[64]{};
    float lastValidAge[64]{};
    uint8_t moveStreak[64]{};
    uint8_t cellMoving[64]{};
    uint8_t cellAbsorbing[64]{};
    uint32_t lastUpdateMs = 0;

    // Scratch arrays (kept in object so stack stays tiny)
    float rawDepth[64]{};
    int8_t rawStatus[64]{};
    float featBuf[3 * 64]{};

    // Smoothed CNN probabilities
    bool hasProbEma = false;
    float probEma[TofGestureModel::kNumClasses]{};
    int8_t idxEmpty = -1;
    int8_t idxPerson = -1;
    int8_t idxPalm = -1;
    int8_t idxRaised = -1;

    // Movement gesture trails
    TrailPt palmTrail[kTrailCap]{};
    uint8_t palmTrailLen = 0;
    bool hasSmoothPalm = false;
    float smoothPalmX = 0.0f;
    float smoothPalmY = 0.0f;

    TrailPt raisedTrail[kTrailCap]{};
    uint8_t raisedTrailLen = 0;
    bool hasSmoothRaised = false;
    float smoothRaisedX = 0.0f;
    float smoothRaisedY = 0.0f;

    HeightPt bodyTrail[kTrailCap]{};
    uint8_t bodyTrailLen = 0;

    TOFMotionEvent lastMotion = TOFMotionEvent::NONE;
    uint32_t motionUntilMs = 0;
    uint32_t motionCooldownUntilMs = 0;

    void resolveLabelIndices();
    void readOrientedFrame();
    void finalizeCalibration();
    void stepDynamicBackground(float dtSec);
    void stepMovementGestures(int bestIdx, float bestConf, uint32_t nowMs);
    void triggerMotion(TOFMotionEvent ev, uint32_t nowMs);
};
