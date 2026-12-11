#include "TOFSensor.h"
#include "I2CMutex.h"
#include <stdio.h>
#if CONFIG_IDF_TARGET_ESP32S3
#include <driver/usb_serial_jtag.h>
#endif

TOFSensor::TOFSensor(uint8_t pwrenPin, uint8_t address) 
    : pwren_pin(pwrenPin), sensor_address(address), is_active(false), rotation(0) {
    // VL53L8CX object must be in internal RAM (contains hardware pointers for I2C)
    sensor = new VL53L8CX(&Wire, TOF_LPN_PIN);
    resolution = VL53L8CX_RESOLUTION_8X8;
    
    // Results buffer in internal RAM - VL53L8CX library writes via I2C/DMA
    // which may not work properly with PSRAM
    log_i("TOF: Using internal RAM for results buffer (%d bytes)", sizeof(VL53L8CX_ResultsData));
    memset(&results, 0, sizeof(VL53L8CX_ResultsData));
}

TOFSensor::~TOFSensor() {
    if (sensor && is_active) {
        sensor->stop_ranging();
    }
    delete sensor;
}

void TOFSensor::powerCycleSensor() {
    log_i("TOF: Power cycling sensor on pin %d", pwren_pin);
    digitalWrite(pwren_pin, LOW);
    delay(100);  // Keep power off longer to ensure full reset
    digitalWrite(pwren_pin, HIGH);
    delay(200);  // Wait for sensor to boot (needs ~200ms)
}

bool TOFSensor::initSensorWithRetry() {
    uint8_t status;
    
    for (uint8_t attempt = 1; attempt <= TOF_MAX_INIT_RETRIES; attempt++) {
        log_i("TOF: Init attempt %d/%d", attempt, TOF_MAX_INIT_RETRIES);
        
        // If retry, power cycle the sensor
        if (attempt > 1) {
            log_i("TOF: Retrying... power cycling sensor");
            powerCycleSensor();
            delay(200);  // Extra time after power cycle for sensor to stabilize
        }
        
        i2cLock();
        // Begin communication
        sensor->begin();
        
        // Initialize sensor
        status = sensor->init();
        if (status != VL53L8CX_STATUS_OK) {
            i2cUnlock();
            log_e("TOF: Init failed with status: %d", status);
            continue;
        }
        log_i("TOF: Init OK");
        
        // Set resolution to 8x8
        status = sensor->set_resolution(resolution);
        if (status != VL53L8CX_STATUS_OK) {
            i2cUnlock();
            log_e("TOF: Failed to set resolution");
            continue;
        }
        log_i("TOF: Resolution set to 8x8");
        
        // Set ranging frequency
        status = sensor->set_ranging_frequency_hz(TOF_RANGING_FREQUENCY);
        if (status != VL53L8CX_STATUS_OK) {
            i2cUnlock();
            log_e("TOF: Failed to set ranging frequency");
            continue;
        }
        log_i("TOF: Ranging frequency set to %d Hz", TOF_RANGING_FREQUENCY);
        
        // Start ranging
        status = sensor->start_ranging();
        if (status != VL53L8CX_STATUS_OK) {
            i2cUnlock();
            log_e("TOF: Failed to start ranging");
            continue;
        }
        log_i("TOF: Ranging started successfully!");
        i2cUnlock();
        
        return true;  // Success!
    }
    
    // All retries failed
    log_e("TOF: Sensor FAILED after all retries");
    digitalWrite(pwren_pin, LOW);  // Power off failed sensor
    return false;
}

bool TOFSensor::begin() {
    log_i("TOF: Initializing sensor...");
    
    // Set up power pin - POWER ON FIRST like the working example
    pinMode(pwren_pin, OUTPUT);
    digitalWrite(pwren_pin, HIGH);  // Power on immediately
    delay(100);  // Give sensor time to power up
    
    // Do NOT call Wire.begin() here — SCD40/BH1750/ADXL345 already own the bus.
    // Re-initializing Wire from another task corrupts active I2C sessions.
    i2cLock();
    Wire.setClock(400000);  // 400kHz: within datasheet fast-mode, reduces read latency
    i2cUnlock();
    log_i("TOF: I2C clock set to 400kHz (shared bus)");
    
    // Initialize sensor
    is_active = initSensorWithRetry();
    
    if (is_active) {
        log_i("TOF: Sensor initialized successfully");
    } else {
        log_e("TOF: Sensor initialization failed");
    }
    
    return is_active;
}

bool TOFSensor::update() {
    if (!is_active) {
        return false;
    }
    
    uint8_t NewDataReady = 0;
    i2cLock();
    uint8_t status = sensor->check_data_ready(&NewDataReady);
    if (status != VL53L8CX_STATUS_OK) {
        i2cUnlock();
        log_e("TOF: Check data ready failed");
        return false;
    }
    
    if (NewDataReady) {
        status = sensor->get_ranging_data(&results);
        i2cUnlock();
        if (status != VL53L8CX_STATUS_OK) {
            log_e("TOF: Get ranging data failed");
            return false;
        }
        return true;  // New data available
    }
    
    i2cUnlock();
    return false;  // No new data yet
}

int16_t TOFSensor::getDistance(uint8_t x, uint8_t y) {
    if (!is_active || x >= 8 || y >= 8) {
        return -1;
    }
    
    // Convert x,y to zone index
    // The sensor data is organized in a specific way
    uint8_t zone = y * 8 + (7 - x);  // Mirror x axis
    
    if (results.nb_target_detected[zone] > 0) {
        uint16_t zIdx = zone * VL53L8CX_NB_TARGET_PER_ZONE;
        uint8_t st = results.target_status[zIdx];
        int16_t dist = results.distance_mm[zIdx];
        // Filter noisy/invalid VL53L8CX status codes and ignore >3500mm tail noise
        if ((st == 5 || st == 9) && dist >= 50 && dist <= 3500) {
            return dist;
        }
    }
    
    return -1;  // No valid target detected
}

uint8_t TOFSensor::getNumZones() {
    return resolution == VL53L8CX_RESOLUTION_8X8 ? 64 : 16;
}

uint8_t TOFSensor::getZonesPerLine() {
    return resolution == VL53L8CX_RESOLUTION_8X8 ? 8 : 4;
}

void TOFSensor::streamSerialFrame() {
    if (!is_active) {
        return;
    }
#if CONFIG_IDF_TARGET_ESP32S3
    if (!usb_serial_jtag_is_connected()) {
        return;
    }
#endif

    int16_t dispDist[64];
    int8_t dispStatus[64];
    for (uint8_t i = 0; i < 64; i++) {
        dispDist[i] = 0;
        dispStatus[i] = 0;
    }

    // Match TOFVisualizer display orientation (X-mirror in getDistance + rotation)
    for (uint8_t y = 0; y < 8; y++) {
        for (uint8_t x = 0; x < 8; x++) {
            uint8_t zone = y * 8 + (7 - x);
            uint8_t px = x, py = y;
            switch (rotation) {
                case 90:  px = 7 - y; py = x;     break;
                case 180: px = 7 - x; py = 7 - y; break;
                case 270: px = y;     py = 7 - x; break;
                default:  px = x;     py = y;     break;
            }
            uint8_t outIdx = py * 8 + px;
            if (results.nb_target_detected[zone] > 0) {
                uint16_t zIdx = zone * VL53L8CX_NB_TARGET_PER_ZONE;
                int16_t d = results.distance_mm[zIdx];
                dispDist[outIdx] = (d > 0) ? d : 0;
                dispStatus[outIdx] = (int8_t)results.target_status[zIdx];
            }
        }
    }

    static char lineBuf[640];
    int pos = snprintf(lineBuf, sizeof(lineBuf), "@TOF %lu ", (unsigned long)millis());
    for (uint8_t i = 0; i < 64 && pos < (int)sizeof(lineBuf) - 16; i++) {
        pos += snprintf(lineBuf + pos, sizeof(lineBuf) - pos, i ? ",%d" : "%d", (int)dispDist[i]);
    }
    if (pos < (int)sizeof(lineBuf) - 2) {
        lineBuf[pos++] = '|';
    }
    for (uint8_t i = 0; i < 64 && pos < (int)sizeof(lineBuf) - 8; i++) {
        pos += snprintf(lineBuf + pos, sizeof(lineBuf) - pos, i ? ",%d" : "%d", (int)dispStatus[i]);
    }
    if (pos < (int)sizeof(lineBuf) - 1) {
        lineBuf[pos++] = '\n';
    }
    fwrite(lineBuf, 1, (size_t)pos, stdout);
    fflush(stdout);
}
