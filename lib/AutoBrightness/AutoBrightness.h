#ifndef AUTOBRIGHTNESS_H
#define AUTOBRIGHTNESS_H

#include <hp_BH1750.h> 
#include "Matrix.h"

// How hard auto brightness leans at a given light level.
//   Low:    dimmer overall, lower floor, slow ramp (t^2)
//   Medium: the original linear map
//   High:   brighter overall, higher floor, fast ramp (sqrt t)
enum AutoBrightnessCurve : uint8_t {
  AB_CURVE_LOW = 0,
  AB_CURVE_MEDIUM,
  AB_CURVE_HIGH,
  AB_CURVE_COUNT
};

class AutoBrightness {
private:
  hp_BH1750 BH1750;
  Matrix* matrix;
  uint16_t minLux;
  uint16_t maxLux;
  uint8_t minBrightness;
  uint8_t maxBrightness;
  float lux;
  bool sensorWorking;

public:
    AutoBrightness(Matrix* matrix, uint16_t minLux = 30, uint16_t maxLux = 600, uint8_t minBrightness = 30, uint8_t maxBrightness = 255);

    void init();
    void updateSensorValues();
    float getLux();
    uint8_t matrixBrightness(uint8_t curve = AB_CURVE_MEDIUM);
};

#endif