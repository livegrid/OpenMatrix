#include "AutoBrightness.h"
#include "I2CMutex.h"

AutoBrightness::AutoBrightness(Matrix* matrix, uint16_t minLux, uint16_t maxLux, uint8_t minBrightness, uint8_t maxBrightness)
  : matrix(matrix), sensorWorking(false), lux(0), minLux(minLux), maxLux(maxLux), minBrightness(minBrightness), maxBrightness(maxBrightness) {
}

void AutoBrightness::init() {
  i2cLock();
  sensorWorking = BH1750.begin(BH1750_TO_GROUND);
  if (!sensorWorking) {
    log_e("No BH1750 sensor found!");           
  }
  else {
    log_i("conversion time: %dms\n", BH1750.getMtregTime());
    BH1750.start(); 
  }
  i2cUnlock();
}

void AutoBrightness::updateSensorValues() {
  i2cLock();
  if (sensorWorking && (BH1750.hasValue() == true)) {
    lux = BH1750.getLux();
    log_v("lux: %.2f", lux);
  }
  BH1750.start(); 
  i2cUnlock();
}

float AutoBrightness::getLux() {
  return sensorWorking ? lux : 0;
}

uint8_t AutoBrightness::matrixBrightness(uint8_t curve) {
  if (curve >= AB_CURVE_COUNT) curve = AB_CURVE_MEDIUM;
  // Floor scale and ramp exponent per curve. Medium reproduces the original
  // linear lux -> brightness map exactly.
  static const float kFloorScale[AB_CURVE_COUNT] = {0.6f, 1.0f, 1.3f};
  static const float kExponent[AB_CURVE_COUNT] = {2.0f, 1.0f, 0.5f};

  const float floorF = minBrightness * kFloorScale[curve];
  const uint8_t floorB = (uint8_t)constrain(floorF, 1.0f, (float)maxBrightness);
  if (!sensorWorking) {
    return floorB;
  }
  float t = (lux - minLux) / float(maxLux - minLux);
  t = constrain(t, 0.0f, 1.0f);
  if (curve != AB_CURVE_MEDIUM) t = powf(t, kExponent[curve]);
  return uint8_t(floorB + (maxBrightness - floorB) * t + 0.5f);
}