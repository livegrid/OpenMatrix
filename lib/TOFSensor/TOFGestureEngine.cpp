#include "TOFGestureEngine.h"

#include <esp_timer.h>
#include <math.h>
#include <string.h>
#include <algorithm>

using namespace TofGestureModel;

TOFGestureEngine::TOFGestureEngine(TOFSensor* tofSensor) : sensor(tofSensor) {
    resolveLabelIndices();
    resetBackground();
}

void TOFGestureEngine::resolveLabelIndices() {
    idxEmpty = idxPerson = idxPalm = idxRaised = -1;
    for (int i = 0; i < kNumClasses; i++) {
        if (strcmp(kLabels[i], "empty") == 0) idxEmpty = i;
        else if (strcmp(kLabels[i], "person") == 0) idxPerson = i;
        else if (strcmp(kLabels[i], "palm") == 0) idxPalm = i;
        else if (strcmp(kLabels[i], "raised") == 0) idxRaised = i;
    }
}

const char* TOFGestureEngine::motionEventName(TOFMotionEvent ev) {
    switch (ev) {
        case TOFMotionEvent::PALM_SWIPE_LEFT:   return "SWIPE L";
        case TOFMotionEvent::PALM_SWIPE_RIGHT:  return "SWIPE R";
        case TOFMotionEvent::RAISED_SWAY_LEFT:  return "SWAY L";
        case TOFMotionEvent::RAISED_SWAY_RIGHT: return "SWAY R";
        case TOFMotionEvent::RAISED_WAVE:       return "WAVE";
        case TOFMotionEvent::JUMP:              return "JUMP";
        default:                                return "";
    }
}

void TOFGestureEngine::resetBackground() {
    bgReady = false;
    calibCount = 0;
    lastUpdateMs = 0;
    hasProbEma = false;
    palmTrailLen = 0;
    hasSmoothPalm = false;
    raisedTrailLen = 0;
    hasSmoothRaised = false;
    bodyTrailLen = 0;
    lastMotion = TOFMotionEvent::NONE;
    motionUntilMs = 0;
    motionCooldownUntilMs = 0;

    for (int i = 0; i < 64; i++) {
        bgMm[i] = kMaxRangeMm;
        fastEma[i] = kMaxRangeMm;
        stillSec[i] = 0.0f;
        invalidStreak[i] = 0;
        prevValid[i] = 0;
        lastValidDepth[i] = kMaxRangeMm;
        lastValidAge[i] = 999.0f;
        moveStreak[i] = 0;
        cellMoving[i] = 0;
        cellAbsorbing[i] = 0;
    }

    portENTER_CRITICAL(&mux);
    memset(&snapshot, 0, sizeof(snapshot));
    snapshot.bgReady = false;
    snapshot.calibProgress = 0;
    snapshot.calibTarget = kCalibFrames;
    snapshot.labelIndex = -1;
    snapshot.label = "CAL BG";
    snapshot.motionLabel = "";
    portEXIT_CRITICAL(&mux);
}

void TOFGestureEngine::readOrientedFrame() {
    const VL53L8CX_ResultsData* res = sensor->getResults();
    const uint16_t rot = sensor->getRotation();

    for (int i = 0; i < 64; i++) {
        rawDepth[i] = 0.0f;
        rawStatus[i] = 0;
    }

    for (uint8_t y = 0; y < 8; y++) {
        for (uint8_t x = 0; x < 8; x++) {
            uint8_t zone = y * 8 + (7 - x);
            uint8_t px = x, py = y;
            switch (rot) {
                case 90:  px = 7 - y; py = x;     break;
                case 180: px = 7 - x; py = 7 - y; break;
                case 270: px = y;     py = 7 - x; break;
                default:  px = x;     py = y;     break;
            }
            uint8_t outIdx = py * 8 + px;
            if (res->nb_target_detected[zone] > 0) {
                uint16_t zIdx = zone * VL53L8CX_NB_TARGET_PER_ZONE;
                int16_t d = res->distance_mm[zIdx];
                rawDepth[outIdx] = (d > 0) ? (float)d : 0.0f;
                rawStatus[outIdx] = (int8_t)res->target_status[zIdx];
            }
        }
    }
}

void TOFGestureEngine::finalizeCalibration() {
    uint16_t samples[kCalibFrames];
    for (int i = 0; i < 64; i++) {
        int n = 0;
        for (uint8_t k = 0; k < calibCount; k++) {
            uint16_t v = calibBuf[k][i];
            if (v >= (uint16_t)kMinRangeMm && v <= (uint16_t)kMaxRangeMm) {
                samples[n++] = v;
            }
        }
        float bg = kMaxRangeMm;
        if (n > 0) {
            std::sort(samples, samples + n);
            bg = (float)samples[(n - 1) / 2];
        }
        bgMm[i] = bg;
        fastEma[i] = bg;
        lastValidDepth[i] = bg;
        stillSec[i] = 0.0f;
        invalidStreak[i] = 0;
        prevValid[i] = 0;
        lastValidAge[i] = 999.0f;
        moveStreak[i] = 0;
        cellMoving[i] = 0;
        cellAbsorbing[i] = 0;
    }
    bgReady = true;
    lastUpdateMs = millis();
    log_i("TOFGestureEngine: background calibrated (%u frames)", (unsigned)calibCount);
}

void TOFGestureEngine::stepDynamicBackground(float dt) {
    float effDepth[64];
    uint8_t hasObs[64];
    uint8_t isFg[64];
    memset(isFg, 0, sizeof(isFg));

    const float alphaFast = 1.0f - expf(-dt / kBgFastTauSec);

    // Pass 1: flicker-proof per-cell motion vs edge dropouts
    for (int i = 0; i < 64; i++) {
        float clean = sanitizeDepth(rawDepth[i], rawStatus[i]);
        if (clean >= kMinRangeMm) {
            invalidStreak[i] = 0;
            effDepth[i] = clean;
            hasObs[i] = 1;

            bool fgNow = (bgMm[i] - clean) >= kBgThresholdMm;
            if (fgNow) isFg[i] = 1;

            if (!prevValid[i]) {
                bool isFlicker =
                    (lastValidAge[i] < 4.0f) && (fabsf(clean - lastValidDepth[i]) < 120.0f);
                fastEma[i] = clean;
                moveStreak[i] = 0;
                cellMoving[i] = 0;
                if (!isFlicker && fgNow) {
                    stillSec[i] = 0.0f;
                } else {
                    stillSec[i] = fminf(3600.0f, stillSec[i] + dt);
                }
            } else {
                float motionDelta = fabsf(clean - fastEma[i]);
                if (motionDelta >= kBgMotionThreshMm) {
                    if (moveStreak[i] < 255) moveStreak[i]++;
                } else {
                    moveStreak[i] = 0;
                }
                cellMoving[i] = (moveStreak[i] >= 2) ? 1 : 0;
                fastEma[i] += (clean - fastEma[i]) * alphaFast;
                if (cellMoving[i]) {
                    stillSec[i] = 0.0f;
                } else {
                    stillSec[i] = fminf(3600.0f, stillSec[i] + dt);
                }
            }

            prevValid[i] = 1;
            lastValidDepth[i] = clean;
            lastValidAge[i] = 0.0f;
        } else {
            prevValid[i] = 0;
            moveStreak[i] = 0;
            cellMoving[i] = 0;
            lastValidAge[i] = fminf(999.0f, lastValidAge[i] + dt);
            if (invalidStreak[i] < 60000) invalidStreak[i]++;
            stillSec[i] = fminf(3600.0f, stillSec[i] + dt);

            if (invalidStreak[i] >= kInvalidFarStreak) {
                effDepth[i] = kMaxRangeMm;
                hasObs[i] = 1;
            } else {
                effDepth[i] = bgMm[i];
                hasObs[i] = 0;
            }
        }
    }

    // Pass 2: Blob-coupled stillness (requires >=2 moving cells in blob)
    uint8_t visited[64];
    uint8_t queue[64];
    memset(visited, 0, sizeof(visited));

    for (uint8_t start = 0; start < 64; start++) {
        if (!isFg[start] || visited[start]) continue;
        uint8_t qh = 0, qt = 0;
        queue[qt++] = start;
        visited[start] = 1;
        uint8_t movingCells = 0;
        uint8_t maxStreak = 0;

        while (qh < qt) {
            uint8_t idx = queue[qh++];
            if (cellMoving[idx]) movingCells++;
            if (moveStreak[idx] > maxStreak) maxStreak = moveStreak[idx];
            uint8_t x = idx & 7;
            uint8_t y = idx >> 3;
            const int8_t dx[4] = { 1, -1, 0, 0 };
            const int8_t dy[4] = { 0, 0, 1, -1 };
            for (int d = 0; d < 4; d++) {
                int nx = (int)x + dx[d];
                int ny = (int)y + dy[d];
                if (nx < 0 || nx >= 8 || ny < 0 || ny >= 8) continue;
                uint8_t nIdx = (uint8_t)(ny * 8 + nx);
                if (!visited[nIdx] && isFg[nIdx]) {
                    visited[nIdx] = 1;
                    queue[qt++] = nIdx;
                }
            }
        }

        bool confirmedMoving = (movingCells >= 2) || (qt <= 2 && maxStreak >= 3);
        if (confirmedMoving) {
            for (uint8_t k = 0; k < qt; k++) {
                stillSec[queue[k]] = 0.0f;
            }
        }
    }

    // Pass 3: Dual-rate background update
    memset(cellAbsorbing, 0, sizeof(cellAbsorbing));
    const float alphaOpen = 1.0f - expf(-dt / kBgOpenRecoveryTauSec);
    const float alphaIdle = 1.0f - expf(-dt / kBgIdleDriftTauSec);
    const float alphaAbsorb = 1.0f - expf(-dt / kBgAbsorbTauSec);

    for (int i = 0; i < 64; i++) {
        if (!hasObs[i]) continue;
        float d = effDepth[i];
        float bg = bgMm[i];
        if (d > bg + 50.0f) {
            bgMm[i] = bg + (d - bg) * alphaOpen;
        } else if (!isFg[i]) {
            bgMm[i] = bg + (d - bg) * alphaIdle;
        } else if (stillSec[i] >= kBgStillHoldSec) {
            bgMm[i] = bg + (d - bg) * alphaAbsorb;
            cellAbsorbing[i] = 1;
        }
    }
}

void TOFGestureEngine::triggerMotion(TOFMotionEvent ev, uint32_t nowMs) {
    lastMotion = ev;
    motionUntilMs = nowMs + 1500;
    motionCooldownUntilMs = nowMs + 700;
    log_i("TOFGesture: EVENT -> %s", motionEventName(ev));
}

void TOFGestureEngine::stepMovementGestures(int bestIdx, float bestConf, uint32_t nowMs) {
    const float pRaised = (idxRaised >= 0) ? probEma[idxRaised] : 0.0f;

    // 1. Palm sideways swipe (PALM SWIPE L / R)
    if (bestIdx == idxPalm && bestConf >= 0.45f) {
        float sumX = 0, sumY = 0, sumW = 0;
        float fbX = 0, fbY = 0, fbClose = -1.0f;
        for (int y = 0; y < 8; y++) {
            for (int x = 0; x < 8; x++) {
                int i = y * 8 + x;
                float fg = featBuf[i];
                if (fg <= 0.0f) continue;
                float rel = featBuf[64 + i];
                float close = featBuf[128 + i];
                if (close > fbClose) {
                    fbClose = close;
                    fbX = x + 0.5f;
                    fbY = y + 0.5f;
                }
                if (rel > 0.12f) {
                    float w = rel * fg;
                    sumX += (x + 0.5f) * w;
                    sumY += (y + 0.5f) * w;
                    sumW += w;
                }
            }
        }
        if (sumW > 0.0f || fbClose >= 0.0f) {
            float px = (sumW > 0.0f) ? (sumX / sumW) : fbX;
            float py = (sumW > 0.0f) ? (sumY / sumW) : fbY;
            if (!hasSmoothPalm) {
                smoothPalmX = px;
                smoothPalmY = py;
                hasSmoothPalm = true;
            } else {
                smoothPalmX += (px - smoothPalmX) * 0.55f;
                smoothPalmY += (py - smoothPalmY) * 0.55f;
            }
            // Prune >750ms old points & push
            uint8_t keep = 0;
            for (uint8_t k = 0; k < palmTrailLen; k++) {
                if (nowMs - palmTrail[k].tMs <= 750) palmTrail[keep++] = palmTrail[k];
            }
            if (keep >= kTrailCap) {
                memmove(palmTrail, palmTrail + 1, sizeof(TrailPt) * (kTrailCap - 1));
                keep = kTrailCap - 1;
            }
            palmTrail[keep++] = { smoothPalmX, smoothPalmY, nowMs };
            palmTrailLen = keep;

            if (nowMs >= motionCooldownUntilMs && palmTrailLen >= 4) {
                float dx = palmTrail[palmTrailLen - 1].x - palmTrail[0].x;
                float dy = palmTrail[palmTrailLen - 1].y - palmTrail[0].y;
                if (fabsf(dx) >= 1.8f && fabsf(dx) > fabsf(dy) * 1.25f) {
                    triggerMotion(dx > 0.0f ? TOFMotionEvent::PALM_SWIPE_RIGHT : TOFMotionEvent::PALM_SWIPE_LEFT, nowMs);
                    palmTrailLen = 0;
                }
            }
        }
    } else {
        palmTrailLen = 0;
        hasSmoothPalm = false;
    }

    // 2. Arms stretched high + sideways sway/wave
    if (bestIdx == idxRaised && bestConf >= 0.45f) {
        float sumX = 0, sumY = 0, sumW = 0;
        for (int maxRows = 3; maxRows <= 4 && sumW <= 0.4f; maxRows++) {
            sumX = sumY = sumW = 0.0f;
            for (int y = 0; y < maxRows; y++) {
                for (int x = 0; x < 8; x++) {
                    float fg = featBuf[y * 8 + x];
                    if (fg <= 0.0f) continue;
                    sumX += (x + 0.5f) * fg;
                    sumY += (y + 0.5f) * fg;
                    sumW += fg;
                }
            }
        }
        if (sumW > 0.4f) {
            float rx = sumX / sumW;
            float ry = sumY / sumW;
            if (!hasSmoothRaised) {
                smoothRaisedX = rx;
                smoothRaisedY = ry;
                hasSmoothRaised = true;
            } else {
                smoothRaisedX += (rx - smoothRaisedX) * 0.5f;
                smoothRaisedY += (ry - smoothRaisedY) * 0.5f;
            }
            uint8_t keep = 0;
            for (uint8_t k = 0; k < raisedTrailLen; k++) {
                if (nowMs - raisedTrail[k].tMs <= 950) raisedTrail[keep++] = raisedTrail[k];
            }
            if (keep >= kTrailCap) {
                memmove(raisedTrail, raisedTrail + 1, sizeof(TrailPt) * (kTrailCap - 1));
                keep = kTrailCap - 1;
            }
            raisedTrail[keep++] = { smoothRaisedX, smoothRaisedY, nowMs };
            raisedTrailLen = keep;

            if (nowMs >= motionCooldownUntilMs && raisedTrailLen >= 5) {
                float firstX = raisedTrail[0].x;
                float lastX = raisedTrail[raisedTrailLen - 1].x;
                float minX = firstX, maxX = firstX;
                for (uint8_t k = 1; k < raisedTrailLen; k++) {
                    if (raisedTrail[k].x < minX) minX = raisedTrail[k].x;
                    if (raisedTrail[k].x > maxX) maxX = raisedTrail[k].x;
                }
                float span = maxX - minX;
                float dx = lastX - firstX;
                bool isWave = (span >= 1.4f) &&
                    ((fabsf(maxX - firstX) >= 0.9f && fabsf(lastX - maxX) >= 0.9f) ||
                     (fabsf(firstX - minX) >= 0.9f && fabsf(lastX - minX) >= 0.9f));
                if (isWave) {
                    triggerMotion(TOFMotionEvent::RAISED_WAVE, nowMs);
                    raisedTrailLen = 0;
                } else if (fabsf(dx) >= 1.4f) {
                    triggerMotion(dx > 0.0f ? TOFMotionEvent::RAISED_SWAY_RIGHT : TOFMotionEvent::RAISED_SWAY_LEFT, nowMs);
                    raisedTrailLen = 0;
                }
            }
        }
    } else {
        raisedTrailLen = 0;
        hasSmoothRaised = false;
    }

    // 3. Jump — strictly when pose is PERSON and NOT raised (prevents raised-arm mix-up!)
    if (bestIdx == idxPerson && bestConf >= 0.45f && pRaised < 0.30f) {
        float sumY = 0.0f, sumW = 0.0f;
        int fgCells = 0;
        for (int y = 0; y < 8; y++) {
            for (int x = 0; x < 8; x++) {
                float fg = featBuf[y * 8 + x];
                if (fg <= 0.0f) continue;
                sumY += (y + 0.5f) * fg;
                sumW += fg;
                fgCells++;
            }
        }
        if (fgCells >= 4 && sumW > 0.0f) {
            float meanY = sumY / sumW;
            uint8_t keep = 0;
            for (uint8_t k = 0; k < bodyTrailLen; k++) {
                if (nowMs - bodyTrail[k].tMs <= 900) bodyTrail[keep++] = bodyTrail[k];
            }
            if (keep >= kTrailCap) {
                memmove(bodyTrail, bodyTrail + 1, sizeof(HeightPt) * (kTrailCap - 1));
                keep = kTrailCap - 1;
            }
            bodyTrail[keep++] = { meanY, nowMs };
            bodyTrailLen = keep;

            if (nowMs >= motionCooldownUntilMs && bodyTrailLen >= 5) {
                HeightPt first = bodyTrail[0];
                HeightPt last = bodyTrail[bodyTrailLen - 1];
                HeightPt peak = first;
                for (uint8_t k = 1; k < bodyTrailLen; k++) {
                    if (bodyTrail[k].y < peak.y) peak = bodyTrail[k];
                }
                float rose = first.y - peak.y;
                float returned = last.y - peak.y;
                bool peakMid = (peak.tMs - first.tMs >= 70) && (last.tMs - peak.tMs >= 70);
                if (rose >= 0.65f && returned >= rose * 0.5f && peakMid) {
                    triggerMotion(TOFMotionEvent::JUMP, nowMs);
                    bodyTrailLen = 0;
                }
            }
        }
    } else {
        bodyTrailLen = 0;
    }
}

void TOFGestureEngine::update() {
    if (!sensor || !sensor->isActive()) {
        return;
    }

    readOrientedFrame();

    if (!bgReady) {
        for (int i = 0; i < 64; i++) {
            float clean = sanitizeDepth(rawDepth[i], rawStatus[i]);
            calibBuf[calibCount][i] = (uint16_t)clean;
        }
        calibCount++;
        if (calibCount >= kCalibFrames) {
            finalizeCalibration();
        } else {
            portENTER_CRITICAL(&mux);
            snapshot.bgReady = false;
            snapshot.calibProgress = calibCount;
            snapshot.calibTarget = kCalibFrames;
            snapshot.label = "CAL BG";
            for (int i = 0; i < 64; i++) {
                snapshot.cleanDepth[i] = (uint16_t)sanitizeDepth(rawDepth[i], rawStatus[i]);
                snapshot.cellFlags[i] = 0;
            }
            portEXIT_CRITICAL(&mux);
            return;
        }
    }

    uint32_t nowMs = millis();
    float dt = (lastUpdateMs > 0) ? ((float)(nowMs - lastUpdateMs) / 1000.0f) : (1.0f / 15.0f);
    if (dt < 0.005f) dt = 0.005f;
    if (dt > 0.5f) dt = 0.5f;
    lastUpdateMs = nowMs;

    stepDynamicBackground(dt);

    const int64_t t0 = esp_timer_get_time();
    buildFeatures(rawDepth, bgMm, rawStatus, kBgThresholdMm, featBuf);
    Prediction pred = predictFromFeatures(featBuf);
    const uint32_t inferUs = (uint32_t)(esp_timer_get_time() - t0);

    // Smooth probabilities with EMA
    if (!hasProbEma) {
        for (int c = 0; c < kNumClasses; c++) probEma[c] = pred.probs[c];
        hasProbEma = true;
    } else {
        for (int c = 0; c < kNumClasses; c++) {
            probEma[c] += (pred.probs[c] - probEma[c]) * kProbEmaAlpha;
        }
    }
    int best = 0;
    for (int c = 1; c < kNumClasses; c++) {
        if (probEma[c] > probEma[best]) best = c;
    }

    stepMovementGestures(best, probEma[best], nowMs);

    // Publish thread-safe snapshot for DisplayTask
    TOFGestureSnapshot next{};
    next.bgReady = true;
    next.calibProgress = kCalibFrames;
    next.calibTarget = kCalibFrames;
    next.labelIndex = (int8_t)best;
    next.label = kLabels[best];
    next.confidence = probEma[best];
    for (int c = 0; c < kNumClasses; c++) next.probs[c] = probEma[c];

    if (lastMotion != TOFMotionEvent::NONE && nowMs < motionUntilMs) {
        next.activeMotion = lastMotion;
        next.motionLabel = motionEventName(lastMotion);
        next.motionRemainingMs = motionUntilMs - nowMs;
    } else {
        next.activeMotion = TOFMotionEvent::NONE;
        next.motionLabel = "";
        next.motionRemainingMs = 0;
    }

    next.inferUs = inferUs;
    next.hasPalmPoint = hasSmoothPalm;
    next.palmX = smoothPalmX;
    next.palmY = smoothPalmY;
    next.hasRaisedPoint = hasSmoothRaised;
    next.raisedX = smoothRaisedX;
    next.raisedY = smoothRaisedY;

    uint8_t fgCnt = 0, movCnt = 0, absCnt = 0;
    for (int i = 0; i < 64; i++) {
        float clean = sanitizeDepth(rawDepth[i], rawStatus[i]);
        next.cleanDepth[i] = (uint16_t)clean;
        uint8_t fl = 0;
        if (featBuf[i] > 0.0f) {
            fl |= kCellFlagFg;
            fgCnt++;
        }
        if (cellMoving[i]) {
            fl |= kCellFlagMoving;
            movCnt++;
        }
        if (cellAbsorbing[i]) {
            fl |= kCellFlagAbsorbing;
            absCnt++;
        }
        next.cellFlags[i] = fl;
    }
    next.fgCount = fgCnt;
    next.movingCount = movCnt;
    next.absorbingCount = absCnt;

    portENTER_CRITICAL(&mux);
    snapshot = next;
    portEXIT_CRITICAL(&mux);

    // Log pose changes + periodic inference latency
    static int lastLoggedLabel = -1;
    static uint32_t lastPerfLogMs = 0;
    if (best != lastLoggedLabel || (nowMs - lastPerfLogMs) >= 5000) {
        lastLoggedLabel = best;
        lastPerfLogMs = nowMs;
        log_i("TOFGesture: %s (%d%%) fg=%u infer=%uus",
              next.label, (int)(next.confidence * 100.0f), (unsigned)fgCnt, (unsigned)inferUs);
    }
}

TOFGestureSnapshot TOFGestureEngine::getSnapshot() const {
    TOFGestureSnapshot copy;
    portENTER_CRITICAL(&mux);
    copy = snapshot;
    portEXIT_CRITICAL(&mux);
    return copy;
}
