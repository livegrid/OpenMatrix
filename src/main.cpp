#include "GeneralSettings.h"
#include "I2CMutex.h"
#include "StateManager.h"
#include "TaskManager.h"
#include <esp_heap_caps.h>

#ifdef WIFI_ENABLED
#include <Edmx.h>
#include <ElegantOTA.h>
#include <NetWizard.h>
#include <WebServer.h>

#include "MQTTManager.h"
#include "OpenMatrixESPHome.h"
#include "UI.h"
#include "WebServerManager.h"
#endif

#include <DebugMonitor.h>

#include <esp_task_wdt.h>
#include <esp_err.h>

TaskManager& taskManager = TaskManager::getInstance();

#ifdef PANEL_UPCYCLED
#include "MBI5153/UMatrix.h"
UMatrix matrix;
#else
#include "Original/OMatrix.h"
OMatrix matrix;
#endif

StateManager stateManager(STATE_SAVE_INTERVAL);

#include "SCD40.h"
SCD40 scd40;

#ifdef VL53L8CX_ENABLED
#include "TOFSensor.h"
#include "TOFVisualizer.h"
#include "TOFInteractionManager.h"
TOFSensor tofSensor(TOF_PWREN_PIN_1, TOF_SENSOR_1_ADDRESS);
TOFVisualizer tofVisualizer(&tofSensor, &matrix);
TOFInteractionManager tofInteractionManager(&tofSensor);
#endif

#include "Aquarium.h"
Aquarium aquarium(&matrix, &scd40, &stateManager);

#ifdef BH1750_ENABLED
#include "AutoBrightness.h"
#ifdef PANEL_UPCYCLED
AutoBrightness autoBrightness(&matrix, 30, 600, 100, 255);
#else
AutoBrightness autoBrightness(&matrix, 30, 600, 150, 255);
#endif
#endif

#ifdef ADXL345_ENABLED
#include "AutoRotate.h"
AutoRotate autoRotate(&matrix);
#endif

#include "EffectManager.h"
EffectManager effectManager(&matrix);

#include "ImageDraw.h"
ImageDraw imageDraw(&matrix);

#include "TextDraw.h"
TextDraw textDraw(&matrix);

#ifdef WIFI_ENABLED
WebServerManager webServerManager(&matrix, &effectManager, &imageDraw,
                                  &stateManager, &taskManager);
#ifdef BH1750_ENABLED
OpenMatrixESPHome espHome(&stateManager, &effectManager, &scd40,
                          &autoBrightness);
#else
OpenMatrixESPHome espHome(&stateManager, &effectManager, &scd40, nullptr);
#endif
#endif

#include "Edmx.h"
Edmx& dmx = Edmx::getInstance();

#include "MQTTManager.h"

#ifdef WIFI_ENABLED
// Given by DisplayTask once the matrix is initialized and the render loop is
// about to start. ServerTask waits on it so WiFi/DMX/web setup runs after the
// first frame instead of blocking the panel.
static SemaphoreHandle_t s_displayReady = nullptr;
#endif

#ifdef TOUCH_ENABLED
#include "TouchMenu.h"
TouchMenu touchMenu(&matrix, &stateManager, &webServerManager, &aquarium);
#endif

#ifndef SCD40_ENABLED
void demoTask(void* parameter) {
  for (;;) {
    // Update temperature, humidity and CO2
    State* state = stateManager.getState();
    state->environment.temperature.value = random(0, 100);
    state->environment.temperature.diff.type = DiffType::DISABLE;
    state->environment.humidity.value = random(0, 100);
    state->environment.humidity.diff.type = DiffType::DISABLE;
    state->environment.co2.value = random(0, 5000);
    state->environment.co2.diff.type = DiffType::DISABLE;

    // Randomize History
    for (int i = 0; i < 24; i++) {
      state->environment.temperature.history_24h[i] = random(0, 100);
      state->environment.humidity.history_24h[i] = random(0, 100);
      state->environment.co2.history_24h[i] = random(0, 5000);
    }

    // Delay for 1 second
    vTaskDelay(pdMS_TO_TICKS(5000));
  }
}
#endif

void displayTask(void* parameter) {
  // Start the panel immediately. WiFi association can take seconds (auth
  // retries) and used to run in setup() before this task existed, which left
  // the matrix black until the network finished.
  log_i("Initializing matrix display...");
  matrix.init();
  matrix.setBrightness(stateManager.getState()->brightness);

  const uint8_t idealFPS = 30;  // Set your desired FPS here
  const TickType_t xFrequency = pdMS_TO_TICKS(1000 / idealFPS);
  TickType_t xLastWakeTime = xTaskGetTickCount();

  // Refresh Matrix Config every 5 mins
  unsigned long lastRefreshTime = 0;
  const unsigned long refreshInterval = 300000;  // 5 mins

  static unsigned long frameCount = 0;

  uint8_t currentMode =
      99;  // make sure currentMode is not the same as OpenMatrixMode
  Effects currentEffect = Effects::NONE;
  String currentImage = "";
  int16_t lastAppliedBrightness = -1;

  auto normalizeGifName = [](const String& rawName) -> String {
    String cleaned = rawName;
    if (cleaned.startsWith("/img/")) {
      cleaned = cleaned.substring(5);
    }
    int lastSlash = cleaned.lastIndexOf('/');
    if (lastSlash >= 0) {
      cleaned = cleaned.substring(lastSlash + 1);
    }
    return cleaned;
  };

  // Initialize components
  effectManager.setEffect(stateManager.getState()->effects.selected - 1);
  currentEffect = stateManager.getState()->effects.selected;
  imageDraw.begin();
  stateManager.getState()->mode = OpenMatrixMode::AQUARIUM;

  // Route large allocations (Fish, Plants, Boids) to PSRAM so internal heap
  // stays free for WiFi, E1.31/AsyncUDP, and mDNS.
  log_i("Aquarium begin: routing heap allocs >= 64 B to PSRAM (internal free=%u)",
        (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL));
  heap_caps_malloc_extmem_enable(64);
  aquarium.begin();
  heap_caps_malloc_extmem_enable(0);  // Restore default — only explicitly large allocs go to PSRAM
  log_i("Aquarium begin done (internal free=%u)",
        (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL));

  stateManager.save();

#ifdef WIFI_ENABLED
  // Unblock ServerTask. Network init runs on core 0 while this loop draws.
  if (s_displayReady) {
    xSemaphoreGive(s_displayReady);
  }
#endif
  log_i("Display ready, entering render loop");

  esp_task_wdt_add(NULL);

  for (;;) {
    esp_task_wdt_reset();
    unsigned long currentTime = millis();

    if (stateManager.getState()->power) {
      const int64_t frameStartUs = esp_timer_get_time();
      const uint8_t desiredMode = stateManager.getState()->mode;
      if (currentMode != desiredMode) {
        if (currentMode == OpenMatrixMode::IMAGE) {
          imageDraw.closeGIF();
          currentImage = "";
        }
        currentMode = desiredMode;
        switch (currentMode) {
          case OpenMatrixMode::EFFECT: {
            Effects desiredEff = stateManager.getState()->effects.selected;
            size_t idx = (desiredEff >= 1) ? static_cast<size_t>(desiredEff - 1) : 0;
            if (idx < effectManager.getEffectCount()) {
              effectManager.setEffect(idx);
            }
            currentEffect = desiredEff;
            break;
          }
          case OpenMatrixMode::IMAGE: {
            stateManager.lock();
            String desiredImg = normalizeGifName(stateManager.getState()->image.selected);
            stateManager.unlock();
            imageDraw.openGIF(desiredImg.c_str());
            currentImage = desiredImg;
            break;
          }
          case OpenMatrixMode::TEXT: {
            stateManager.lock();
            TextSize sz = stateManager.getState()->text.size;
            String txt = stateManager.getState()->text.payload;
            stateManager.unlock();
            textDraw.setSize(sz);
            textDraw.drawText(txt);
            break;
          }
          default:
            break;
        }
      } else if (currentMode == OpenMatrixMode::EFFECT) {
        Effects desiredEff = stateManager.getState()->effects.selected;
        if (desiredEff != currentEffect) {
          size_t idx = (desiredEff >= 1) ? static_cast<size_t>(desiredEff - 1) : 0;
          if (idx < effectManager.getEffectCount()) {
            effectManager.setEffect(idx);
          }
          currentEffect = desiredEff;
        }
      } else if (currentMode == OpenMatrixMode::IMAGE) {
        stateManager.lock();
        String desiredImg = normalizeGifName(stateManager.getState()->image.selected);
        stateManager.unlock();
        if (desiredImg != currentImage) {
          imageDraw.closeGIF();
          imageDraw.openGIF(desiredImg.c_str());
          currentImage = desiredImg;
        }
      }

      if (stateManager.getState()->firstBoot && aquarium.isDemoFinished()) {
        stateManager.getState()->firstBoot = false;
        stateManager.save();
      }

      if (touchMenu.shouldStartDemo()
#ifdef WIFI_ENABLED
          || espHome.consumePendingDemoStart()
#endif
      ) {
        aquarium.startDemo();
      }

      if (touchMenu.isMenuOpen()) {
        touchMenu.displayMenu();
#if defined(VL53L8CX_ENABLED) && defined(TOF_DEBUG_VIEW)
      } else if (tofSensor.isActive()) {
        tofVisualizer.draw();
        matrix.background->display();
#endif
      } else {
        switch (stateManager.getState()->mode) {
          case OpenMatrixMode::EFFECT:
            effectManager.updateCurrentEffect();
            matrix.background->display();
            break;
          case OpenMatrixMode::IMAGE:
            imageDraw.showGIF();
            matrix.background->display();
            break;
          case OpenMatrixMode::TEXT: {
            stateManager.lock();
            TextSize sz = stateManager.getState()->text.size;
            String txt = stateManager.getState()->text.payload;
            stateManager.unlock();
            textDraw.setSize(sz);
            textDraw.drawText(txt);
            matrix.background->display();
            break;
          }
          case OpenMatrixMode::AQUARIUM:
            aquarium.update(touchMenu.showSensorData());
            aquarium.display();
            break;
          case OpenMatrixMode::DMX:
            dmx.update();
            break;
          default:
            break;
        }
      }

      static int64_t updateTimeUs = 0;
      static int64_t frameTimeUs = 0;
      const int64_t updateStartUs = esp_timer_get_time();
#ifdef PANEL_UPCYCLED
      if (currentTime - lastRefreshTime >= refreshInterval) {
        log_i("Refreshing Matrix Config");
        matrix.refreshMatrixConfig();
        lastRefreshTime = currentTime;
      } else {
        matrix.update();
      }
#else
      matrix.update();
#endif
      const int64_t frameEndUs = esp_timer_get_time();
      updateTimeUs += frameEndUs - updateStartUs;
      frameTimeUs += frameEndUs - frameStartUs;

      frameCount++;

      static unsigned long lastFramerateLogTime = 0;
      static unsigned long lastFramerateCheckTime = 0;

      if (millis() - lastFramerateLogTime >= MATRIX_REFRESH_INTERVAL) {
        unsigned long now = millis();
        float secondsElapsed = (now - lastFramerateCheckTime) / 1000.0f;
        float framerate = secondsElapsed > 0 ? (frameCount / secondsElapsed) : 0.0f;
        log_i("Framerate: %.2f, avg frame: %lu us (update: %lu us)", framerate,
              frameCount ? (unsigned long)(frameTimeUs / frameCount) : 0UL,
              frameCount ? (unsigned long)(updateTimeUs / frameCount) : 0UL);

        lastFramerateLogTime = now;
        lastFramerateCheckTime = now;
        frameCount = 0;
        updateTimeUs = 0;
        frameTimeUs = 0;
      }

      // Apply manual brightness changes when autobrightness is disabled
      if (!stateManager.getState()->autobrightness) {
        uint8_t desired = stateManager.getState()->brightness;
        if (static_cast<int16_t>(desired) != lastAppliedBrightness) {
          matrix.setBrightness(desired);
          lastAppliedBrightness = desired;
        }
      } else {
        lastAppliedBrightness = -1;
      }
    }
    else {
      matrix.clearScreen();
      matrix.update();
    }

    vTaskDelayUntil(&xLastWakeTime, xFrequency);
  }
}

#ifdef TOUCH_ENABLED
void touchTask(void* parameter) {
  const TickType_t xFrequency = pdMS_TO_TICKS(30);
  TickType_t xLastWakeTime = xTaskGetTickCount();
  for (;;) {
    touchMenu.update();
    vTaskDelayUntil(&xLastWakeTime,
                    xFrequency);  // Delay until the next interval
  }
}
#endif

#ifdef WIFI_ENABLED
void serverTask(void* parameter) {
  // Wait until the matrix and aquarium exist, then bring up the network on
  // this core. esp_wifi_init still runs after the DMA buffer allocation (that
  // was the ESP_ERR_NO_MEM case), but it no longer blocks the first frame.
  if (s_displayReady) {
    xSemaphoreTake(s_displayReady, portMAX_DELAY);
  }

  log_i("[ServerTask] Display is up. Starting WiFi (heap=%u, internal=%u)",
        (unsigned)ESP.getFreeHeap(),
        (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL));
  webServerManager.initWiFi();

  log_i("[ServerTask] Starting network services (heap=%u, internal=%u)",
        (unsigned)ESP.getFreeHeap(),
        (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL));

  // Initialize DMX after display is ready
  dmx.begin(&matrix, &stateManager);

  // Setup the web interface and start server
  webServerManager.setupAfterWiFi();
  espHome.begin();

  log_i("[ServerTask] All services started.");

  for (;;) {
    webServerManager.handleClient();
    espHome.loop();
    vTaskDelay(pdMS_TO_TICKS(10));
  }
}
#endif

void mqttTask(void* parameter) {
  MQTTManager& mqttManager = MQTTManager::getInstance();
  mqttManager.begin("192.168.1.102", 1883, &stateManager);

  // Set up a callback for incoming messages
  mqttManager.setCallback(
      [&mqttManager](char* topic, char* payload,
                     AsyncMqttClientMessageProperties properties, size_t len,
                     size_t index, size_t total) {
        mqttManager.handleIncomingMessage(topic, payload, properties, len,
                                          index, total);
      });

  const TickType_t xFrequency = pdMS_TO_TICKS(5000);  // 5 seconds
  TickType_t xLastWakeTime = xTaskGetTickCount();

  bool configPublished = false;

  for (;;) {
    if (mqttManager.isConnected()) {
      if (!configPublished) {
        // Discovery and availability handled on connect now
        configPublished = true;
      }
      float temperature =
          stateManager.getState()->environment.temperature.value;
      float humidity = stateManager.getState()->environment.humidity.value;
      int co2 = stateManager.getState()->environment.co2.value;

      mqttManager.publishSensorData(temperature, humidity, co2);
      log_v("MQTT: Sent sensor data to Home Assistant");
    } else {
      log_v("MQTT: Not connected, skipping message");
    }

    vTaskDelayUntil(&xLastWakeTime, xFrequency);
  }
}

#ifdef VL53L8CX_ENABLED
void tofTask(void* parameter) {
  // Let the rest of the system settle before bringing up TOF.
  vTaskDelay(pdMS_TO_TICKS(7000));

  log_i("TOF Task: init start (heap=%u)", (unsigned)ESP.getFreeHeap());
  if (!tofSensor.begin()) {
    log_e("TOF Task: sensor init failed");
    vTaskDelete(NULL);
    return;
  }

  log_i("TOF Task: sensor init OK (heap=%u)", (unsigned)ESP.getFreeHeap());
  tofInteractionManager.calibrateBaseline();

  const TickType_t xFrequency = pdMS_TO_TICKS(33);  // ~30 Hz poll
  TickType_t xLastWakeTime = xTaskGetTickCount();
  for (;;) {
    // Keep fresh frames available for future effect/aquarium hooks.
    if (tofSensor.update()) {
      tofInteractionManager.update();
    }
    vTaskDelayUntil(&xLastWakeTime, xFrequency);
  }
}
#endif

void sensorTask(void* parameter) {
  const TickType_t xFrequency = pdMS_TO_TICKS(1000);  // 1 second
  TickType_t xLastWakeTime = xTaskGetTickCount();
  unsigned long belowSinceMs = 0;
  bool lastScheduledOff = false;

  for (;;) {
#ifdef BH1750_ENABLED
    autoBrightness.updateSensorValues();
    if (stateManager.getState()->autobrightness) {
      matrix.setBrightness(autoBrightness.matrixBrightness());
    }

    // Dark-threshold scheduler
    if (stateManager.getState()->settings.scheduler.enableDarkAutoPower) {
      const float lux = autoBrightness.getLux();
      const float threshold = stateManager.getState()->settings.scheduler.darkThresholdLux;
      const float hysteresis = stateManager.getState()->settings.scheduler.darkHysteresisLux;
      const uint16_t stability = stateManager.getState()->settings.scheduler.darkStabilitySeconds;
      const bool isCurrentlyOff = !stateManager.getState()->power;

      const unsigned long nowMs = millis();
      const bool below = lux <= threshold;
      const bool above = lux >= (threshold + hysteresis);

      if (below) {
        if (belowSinceMs == 0) belowSinceMs = nowMs;
        if ((nowMs - belowSinceMs) >= (stability * 1000UL)) {
          if (!isCurrentlyOff) {
            stateManager.getState()->power = false; // display off only
            stateManager.save();
            lastScheduledOff = true;
          }
        }
      } else if (above) {
        belowSinceMs = 0;
        if (isCurrentlyOff && lastScheduledOff) {
          stateManager.getState()->power = true;
          stateManager.save();
          lastScheduledOff = false;
        }
      }
    }
#endif
    vTaskDelay(pdMS_TO_TICKS(5));  // 5 milliseconds delay

#ifdef ADXL345_ENABLED
    autoRotate.updateSensorValues();
#endif

    vTaskDelayUntil(&xLastWakeTime, xFrequency);
  }
}

void restartTask(void* parameter) {
  const unsigned long RESTART_INTERVAL = 23UL * 60UL * 60UL * 1000UL; // 23 hours in milliseconds
  const TickType_t xFrequency = pdMS_TO_TICKS(60000); // Check every minute
  TickType_t xLastWakeTime = xTaskGetTickCount();

  for (;;) {
    if (millis() >= RESTART_INTERVAL) {
      log_i("Scheduled restart triggered after 23 hours");
      stateManager.save(); // Save state before restart
      aquarium.saveState();
      delay(100); // Small delay to ensure state is saved
      ESP.restart();
    }
    vTaskDelayUntil(&xLastWakeTime, xFrequency);
  }
}

void setup(void) {
  log_i("\n");

  // Must exist before any task touches TwoWire (SCD40, BH1750, ADXL345, TOF).
  i2cMutexInit();

  log_i(R""""(
 _     _            ____      _     _
| |   (_)_   _____ / ___|_ __(_) __| |
| |   | \ \ / / _ \ |  _| '__| |/ _` |
| |___| |\ V /  __/ |_| | |  | | (_| |
|_____|_| \_/ \___|\____|_|  |_|\__,_|

)"""");
  log_i("----------------------------");
  log_i("Firmware Version: %u.%u.%u", FIRMWARE_VERSION_MAJOR,
        FIRMWARE_VERSION_MINOR, FIRMWARE_VERSION_PATCH);
  log_i("");

  // Watchdog timer
  esp_task_wdt_config_t config = {
      .timeout_ms = 5000,
      .idle_core_mask = 0,
      .trigger_panic = true
  };

  esp_err_t err = esp_task_wdt_init(&config);
  if (err != ESP_OK) {
    log_e("Failed to initialize task watchdog timer: %s", esp_err_to_name(err));
  }

  // Mount storage and restore state before any sensor init. SCD40's self-test
  // holds the I2C mutex for about 10 seconds, and the light/accel inits block
  // on that same mutex. Creating DisplayTask first lets the aquarium draw
  // while setup is parked on the lock.
  LittleFS.begin(true);

  stateManager.restore();
  stateManager.startPeriodicSave();

#ifdef RUN_DEMO
  if (stateManager.getState()->firstBoot) {
    aquarium.startDemo();
  }
#endif

#ifdef VL53L8CX_ENABLED
  aquarium.setTOFInteractionManager(&tofInteractionManager);
#endif

  // DisplayTask starts the aquarium immediately. ServerTask (core 0) waits
  // until that init finishes, then starts WiFi. Aquarium objects >= 64 B are
  // routed to PSRAM, which leaves enough internal RAM for esp_wifi_init.
#ifdef WIFI_ENABLED
  s_displayReady = xSemaphoreCreateBinary();
#endif
  // 192x64 HUB75 DMA sits in internal RAM, so these sizes match the budget
  // that fit the TOF sensor on the 3-display-test firmware. Steady-state
  // display use was about 6.4 KB, so 8 KB still covers the water batch.
  TaskManager::getInstance().createTask("DisplayTask", displayTask, 8192, 1, 1);

#ifdef TOUCH_ENABLED
  touchMenu.setupInterrupts();
#endif

#ifdef WIFI_ENABLED
  espHome.setStateNotifyCallback([](bool lightChanged, bool autoBrightnessChanged) {
    if (MQTTManager::getInstance().isConnected()) {
      if (lightChanged) {
        MQTTManager::getInstance().publishLightState();
      }
      if (autoBrightnessChanged) {
        MQTTManager::getInstance().publishAutoBrightnessState();
      }
    }
  });
  webServerManager.setESPHome(&espHome);
  // Internal stack: NetWizard writes WiFi credentials and esp_wifi writes PHY
  // calibration to NVS from this task. Flash writes disable the cache, and a
  // task with a PSRAM stack cannot run then (interrupt WDT reset).
  TaskManager::getInstance().createTask("ServerTask", serverTask, 8192, 1, 0, false);
#endif

#ifdef TOUCH_ENABLED
  TaskManager::getInstance().createTask("TouchTask", touchTask, 2048, 1, 0);
#endif

  // PSRAM stack is safe here: StateManager::save only flags SaveTask to write.
  TaskManager::getInstance().createTask("MQTTTask", mqttTask, 4096, 1, 0, true);

#ifdef SCD40_ENABLED
  delay(50);
  scd40.init();
#else
  TaskManager::getInstance().createTask("DemoTask", demoTask, 1024, 1, 1);
#endif

#ifdef ADXL345_ENABLED
  delay(50);
  autoRotate.init();
#endif

#ifdef BH1750_ENABLED
  delay(50);
  autoBrightness.init();
#endif

#if defined(BH1750_ENABLED) || defined(ADXL345_ENABLED)
  TaskManager::getInstance().createTask("SensorTask", sensorTask, 2048, 1, 0);
#endif

#ifdef VL53L8CX_ENABLED
  // I2C does not need an internal stack. PSRAM keeps this 7 KB off the heap
  // the DMA buffer and E1.31 task need.
  TaskManager::getInstance().createTask("TOFTask", tofTask, 7168, 1, 0, true);
#endif

  // TaskManager::getInstance().createTask("RestartTask", restartTask, 1024, 1, 0);

  // Post-init heap snapshot
  {
    const size_t internalFree = heap_caps_get_free_size(MALLOC_CAP_INTERNAL);
    const size_t internalLargest = heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL);
    const size_t psramFree = heap_caps_get_free_size(MALLOC_CAP_SPIRAM);
    const size_t psramLargest = heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM);
    log_i("Heap after init: internal free=%u largest_block=%u | PSRAM free=%u largest_block=%u",
          (unsigned)internalFree, (unsigned)internalLargest, (unsigned)psramFree, (unsigned)psramLargest);
  }

  DebugMonitor::init();
}

void loop(void) {
  vTaskDelete(NULL);  // Delete the task running the loop function
}
