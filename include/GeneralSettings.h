#pragma once

// Firmware version. Bumping this and merging to `main` automatically builds
// 78x78 & 64x64 releases, syncs Private-OpenMatrix, and updates the Web
// Installer and docs site via GitHub Actions. See docs/RELEASING.md.
#define FIRMWARE_VERSION_MAJOR 2
#define FIRMWARE_VERSION_MINOR 4
#define FIRMWARE_VERSION_PATCH 2

// Livegrid model. Uncomment at most one (or override via -DPANEL_* build flag).
// PANEL_AURA:     192x64 HUB75 on OMatrix, built-in VL53L8CX
// PANEL_UPCYCLED: MBI5153 upcycled panels on UMatrix
// PANEL_ORIGINAL: 64x64 HUB75 on OMatrix (same as leaving both AURA & UPCYCLED unset)
#if !defined(PANEL_AURA) && !defined(PANEL_UPCYCLED) && !defined(PANEL_ORIGINAL)
// #define PANEL_AURA 1
#define PANEL_UPCYCLED 1
#endif

#if (defined(PANEL_AURA) + defined(PANEL_UPCYCLED) + defined(PANEL_ORIGINAL)) > 1
#error Define only one of PANEL_AURA, PANEL_UPCYCLED, or PANEL_ORIGINAL
#endif

#define RUN_DEMO 1

#define AQUARIUM_ENABLED 1
#define SCD40_ENABLED 1
#define ADXL345_ENABLED 1
#define BH1750_ENABLED 1
#define TOUCH_ENABLED 1
#ifdef PANEL_AURA
#define VL53L8CX_ENABLED 1
#define TOF_DEBUG_VIEW 1  // 8x8 distance heatmap instead of the current mode
#endif

#define WIFI_ENABLED 1

#ifdef VL53L8CX_ENABLED
#define TOF_PWREN_PIN_1 2          // Power enable pin for TOF sensor
#define TOF_SENSOR_1_ADDRESS 0x29  // I2C address
#endif

#define STATE_SAVE_INTERVAL 30  //in minutes
#define MATRIX_REFRESH_INTERVAL 300000  //in ms