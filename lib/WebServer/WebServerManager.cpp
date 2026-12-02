#include "WebServerManager.h"
#include "TimeService.h"
#include "ClockOverlay.h"

WebServerManager::WebServerManager(Matrix* matrix, EffectManager* effectManager,
                                   ImageDraw* imageDraw, StateManager* stateManager,
                                   TaskManager* taskManager)
    : matrix(matrix),
      effectManager(effectManager),
      imageDraw(imageDraw),
      server(80),
      nw(&server),
      interface(&server, stateManager),
      stateManager(stateManager),
      taskManager(taskManager) {}

void WebServerManager::begin() {
  setupNetWizard();
  setupInterface();
  startServer();
  setupUniqueHostname();
}

void WebServerManager::initWiFi() {
  // Called from ServerTask after the matrix DMA buffer and aquarium objects
  // exist. Those aquarium allocations are routed to PSRAM, so internal RAM
  // stays high enough for esp_wifi_init (~30KB). Running this here keeps
  // association retries off the display core.
  log_i("[WiFi] Initializing WiFi (heap=%u, internal=%u)",
        (unsigned)ESP.getFreeHeap(),
        (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL));
  setupNetWizard();
  log_i("[WiFi] WiFi initialized (heap=%u, internal=%u)",
        (unsigned)ESP.getFreeHeap(),
        (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL));
}

void WebServerManager::setupAfterWiFi() {
  // Called from ServerTask after display is initialized
  setupInterface();
  startServer();
  setupUniqueHostname();
}

void WebServerManager::handleClient() {
  server.handleClient();
  ElegantOTA.loop();
  nw.loop();
}

void WebServerManager::setupNetWizard() {
  nw.setStrategy(NetWizardStrategy::NON_BLOCKING);

  nw.onConnectionStatus([this](NetWizardConnectionStatus status) {
    String status_str = "";
    switch (status) {
      case NetWizardConnectionStatus::DISCONNECTED:
        status_str = "Disconnected";
        break;
      case NetWizardConnectionStatus::CONNECTING:
        status_str = "Connecting";
        break;
      case NetWizardConnectionStatus::CONNECTED:
        status_str = "Connected";
        break;
      case NetWizardConnectionStatus::CONNECTION_FAILED:
        status_str = "Connection Failed";
        break;
      case NetWizardConnectionStatus::CONNECTION_LOST:
        status_str = "Connection Lost";
        break;
      case NetWizardConnectionStatus::NOT_FOUND:
        status_str = "Not Found";
        break;
      default:
        status_str = "Unknown";
    }
    log_i("[NW] Connection status changed to: %s", status_str.c_str());
    if (status == NetWizardConnectionStatus::CONNECTED) {
      log_i("[NW] Local IP: %s", WiFi.localIP().toString().c_str());
      log_i("[NW] Gateway IP: %s", WiFi.gatewayIP().toString().c_str());
      log_i("[NW] Subnet mask: %s", WiFi.subnetMask().toString().c_str());
    }
  });

  nw.onPortalState([](NetWizardPortalState state) {
    String state_str = "";
    switch (state) {
      case NetWizardPortalState::IDLE:
        state_str = "Idle";
        break;
      case NetWizardPortalState::CONNECTING_WIFI:
        state_str = "Connecting to WiFi";
        break;
      case NetWizardPortalState::WAITING_FOR_CONNECTION:
        state_str = "Waiting for Connection";
        break;
      case NetWizardPortalState::SUCCESS:
        state_str = "Success";
        break;
      case NetWizardPortalState::FAILED:
        state_str = "Failed";
        break;
      case NetWizardPortalState::TIMEOUT:
        state_str = "Timeout";
        break;
      default:
        state_str = "Unknown";
    }
    log_i("[NW] Portal state changed to: %s", state_str.c_str());
  });

  log_i("[*] Starting NetWizard");
  nw.autoConnect("LiveGrid", "");
}


void WebServerManager::setupUniqueHostname() {
  const char* baseHostname = "livegrid";
  String hostname = baseHostname;
  int suffix = 1;

  while (suffix <= 5) {  // Increase max attempts to 5
    if (MDNS.begin(hostname.c_str())) {
      log_i("Hostname set to: %s", hostname.c_str());
      MDNS.addService("http", "tcp", 80);  // Add this line
      return;
    }

    // If setting the hostname fails, increment the suffix and try again
    hostname = String(baseHostname) + String(suffix);
    suffix++;
  }

  log_w("Failed to set unique hostname after 99 attempts. Using default.");
}

void WebServerManager::setupInterface() {
  interface.begin();
  interface.onPower([this](bool state) {
    stateManager->getState()->power = state;
    stateManager->save();
    log_i("Power state changed to: %s", state ? "ON" : "OFF");
  });

  interface.onAutoBrightness([this](bool state) {
    stateManager->getState()->autobrightness = state;
    stateManager->save();
    log_i("Autobrightness state changed to: %s", state ? "ON" : "OFF");
  });

  interface.onBrightness([this](uint8_t value) {
    stateManager->getState()->brightness = value;
    stateManager->save();
    matrix->setBrightness(value);
    log_i("Brightness changed to: %d", value);
    stateManager->save();
  });

  interface.onMode([this](OpenMatrixMode mode) {
    if (mode < 4 && mode != stateManager->getState()->mode) {
      stateManager->getState()->mode = mode;
      stateManager->save();
      log_i("Mode changed to: %d", static_cast<int>(mode));
    }
  });

  interface.onEffect([this](Effects effect) {
    if (effectManager->getCurrentEffect() != (effect - 1) &&
        (effect - 1) <= effectManager->getEffectCount()) {
      effectManager->setEffect(effect - 1);
      stateManager->getState()->effects.selected = effect;
      stateManager->getState()->mode = OpenMatrixMode::EFFECT;
      stateManager->save();
      log_i("Effect changed to: %d", static_cast<int>(effect));
    }
  });
  
  interface.onEffectSettings([this](Effects effect, JsonObject settings) {
      log_i("Updating settings for effect: %d", static_cast<int>(effect));
      // effectManager->updateEffectSettings(effect - 1, settings);
      // stateManager->save();
  });
  
  interface.onImage([this](String fileName) {
    if (imageDraw->openGIF(fileName.c_str())) {
      stateManager->getState()->image.selected = fileName;
      stateManager->getState()->mode = OpenMatrixMode::IMAGE;
      stateManager->save();
      log_i("Image changed to: %s", fileName.c_str());
    } else {
      log_e("Failed to open GIF: %s", fileName.c_str());
    }
  });

  interface.onText([this](String payload, TextSize size) {
    stateManager->getState()->text.payload = payload;
    stateManager->getState()->text.size = size;
    stateManager->getState()->mode = OpenMatrixMode::TEXT;
    stateManager->save();
    log_i("Text changed to: (%d) %s", size, payload.c_str());
  });

  interface.onMqttSettings([this](
    const char* host,
    uint16_t port,
    const char* client_id,
    const char* username,
    const char* password,
    const char* co2_topic,
    const char* matrix_text_topic,
    bool show_text
  ) {
    stateManager->getState()->settings.mqtt.host = host;
    stateManager->getState()->settings.mqtt.port = port;
    stateManager->getState()->settings.mqtt.client_id = client_id;
    stateManager->getState()->settings.mqtt.username = username;
    // Preserve existing password if none provided
    if (password != nullptr && strlen(password) > 0) {
      stateManager->getState()->settings.mqtt.password = password;
    }
    stateManager->getState()->settings.mqtt.co2_topic = co2_topic;
    stateManager->getState()->settings.mqtt.matrix_text_topic = matrix_text_topic;
    stateManager->getState()->settings.mqtt.show_text = show_text;
    
    MQTTManager::getInstance().checkSettingsAndReconnect();
    stateManager->save();

    // TODO: Do something with these MQTT settings     
  });

  interface.onDmxSettings([this](
    eDmxProtocol protocol,
    eDmxMode mode,
    bool multicast,
    uint16_t start_universe,
    uint16_t start_address,
    uint16_t timeout,
    bool udp_enabled,
    uint16_t udp_port
  ) {
    stateManager->getState()->settings.edmx.protocol = protocol;
    stateManager->getState()->settings.edmx.mode = mode;
    stateManager->getState()->settings.edmx.multicast = multicast;
    stateManager->getState()->settings.edmx.start_universe = start_universe;
    stateManager->getState()->settings.edmx.start_address = start_address;
    stateManager->getState()->settings.edmx.timeout = timeout;
    stateManager->getState()->settings.edmx.udp_enabled = udp_enabled;
    stateManager->getState()->settings.edmx.udp_port = udp_port;
    stateManager->save();

    // Apply the new settings to the Edmx instance
    Edmx::getInstance().applySettings();
  });

  interface.onHomeAssistantSettings([this](
    bool show_text
  ) {
    stateManager->getState()->settings.home_assistant.show_text = show_text;
    stateManager->save();

    // TODO: Do something with these Home Assistant settings
  });

  // Scheduler settings
  interface.onSchedulerSettings([this](
    bool enableDarkAutoPower,
    float darkThresholdLux,
    float darkHysteresisLux,
    uint16_t darkStabilitySeconds
  ) {
    stateManager->getState()->settings.scheduler.enableDarkAutoPower = enableDarkAutoPower;
    stateManager->getState()->settings.scheduler.darkThresholdLux = darkThresholdLux;
    stateManager->getState()->settings.scheduler.darkHysteresisLux = darkHysteresisLux;
    stateManager->getState()->settings.scheduler.darkStabilitySeconds = darkStabilitySeconds;
    stateManager->save();
  });

  // Calibration settings
  interface.onCalibrationSettings([this](
    float temperatureOffsetC,
    float humidityOffsetPct,
    int16_t co2OffsetPpm
  ) {
    stateManager->getState()->settings.calibration.temperatureOffsetC = temperatureOffsetC;
    stateManager->getState()->settings.calibration.humidityOffsetPct = humidityOffsetPct;
    stateManager->getState()->settings.calibration.co2OffsetPpm = co2OffsetPpm;
    stateManager->save();
  });

  setupClockRoutes();

  interface.onNetworkReset([this]() {
    log_i("[*] Resetting network");
    nw.reset();
    ESP.restart();
  });

  interface.onFactoryReset([this]() {
    log_i("[*] Resetting factory settings");
    nw.reset();
    LittleFS.remove("/aquarium_state.json");
    LittleFS.remove("/state.json");
    ESP.restart();
  });
}

void WebServerManager::startServer() {
  log_i("[*] Attaching ElegantOTA");
  ElegantOTA.onStart([this]() {
    log_i("[OTA] Starting update — suspending background tasks");
    if (taskManager) {
      taskManager->suspendTask("TOFTask");
      taskManager->suspendTask("MQTTTask");
      taskManager->suspendTask("SensorTask");
      taskManager->suspendTask("TouchTask");
      taskManager->suspendTask("DebugMonitor");
    }
  });
  ElegantOTA.onEnd([this](bool success) {
    log_i("[OTA] Update finished: %s", success ? "SUCCESS" : "FAILED");
    if (!success && taskManager) {
      taskManager->resumeTask("TOFTask");
      taskManager->resumeTask("MQTTTask");
      taskManager->resumeTask("SensorTask");
      taskManager->resumeTask("TouchTask");
      taskManager->resumeTask("DebugMonitor");
    }
  });
  ElegantOTA.begin(&server);

  server.begin();

  if (nw.isConfigured()) {
    log_i("OpenMatrix is configured!");
  } else {
    log_w("OpenMatrix is not configured yet! Please connect to LiveGrid AP and setup your device.");
  }
}

// Clock -----------------------------------------------------------------
//   GET  /openmatrix/clock            live status (time, sync, timezone)
//   POST /openmatrix/settings/clock   partial update, replies with settings
//   GET  /openmatrix/clock/timezones  IANA names the firmware can map

void WebServerManager::sendClockSettings() {
  JsonDocument doc;
  const auto& c = stateManager->getState()->settings.clock;
  doc["enabled"] = c.enabled;
  doc["format24h"] = c.format24h;
  doc["outline"] = c.outline;
  doc["autoTimezone"] = c.autoTimezone;
  doc["timezone"] = c.timezone;
  doc["posix"] = c.posix;
  doc["effect"] = c.effect;
  doc["position"] = c.position;
  doc["size"] = c.size;
  doc["color"] = c.color;
  doc["layout"] = c.layout;
  doc["meridiem"] = c.meridiem;
  char hex[8];
  snprintf(hex, sizeof(hex), "#%06lX", (unsigned long)(c.customColor & 0xFFFFFF));
  doc["customColor"] = hex;
  String body;
  serializeJson(doc, body);
  server.send(200, "application/json", body);
}

void WebServerManager::setupClockRoutes() {
  server.on("/openmatrix/clock", HTTP_GET, [this]() {
    String body;
    TimeService::getInstance().statusJson(body);
    server.send(200, "application/json", body);
  });

  server.on("/openmatrix/clock/timezones", HTTP_GET, [this]() {
    // ~430 names; stream them so we never hold the whole list in RAM.
    server.setContentLength(CONTENT_LENGTH_UNKNOWN);
    server.sendHeader("Cache-Control", "max-age=86400");
    server.send(200, "application/json", "[");
    String chunk;
    chunk.reserve(1100);
    const size_t count = TimeService::timezoneCount();
    for (size_t i = 0; i < count; i++) {
      if (i) chunk += ',';
      chunk += '"';
      chunk += TimeService::timezoneName(i);
      chunk += '"';
      if (chunk.length() > 1000) {
        server.sendContent(chunk);
        chunk = "";
      }
    }
    chunk += ']';
    server.sendContent(chunk);
    server.sendContent("");
  });

  server.on("/openmatrix/settings/clock", HTTP_POST, [this]() {
    JsonDocument json;
    if (deserializeJson(json, server.arg("plain")) != DeserializationError::Ok) {
      server.send(400, "application/json", "{\"message\":\"Invalid JSON\"}");
      return;
    }
    auto& c = stateManager->getState()->settings.clock;
    TimeService& ts = TimeService::getInstance();

    // Validate the manual zone before touching anything else.
    const bool autoTz = json["autoTimezone"].is<bool>() ? json["autoTimezone"].as<bool>()
                                                        : c.autoTimezone;
    const char* zone = json["timezone"].is<const char*>() ? json["timezone"].as<const char*>()
                                                          : nullptr;
    if (!autoTz && zone && !TimeService::lookupPosix(zone)) {
      server.send(400, "application/json", "{\"message\":\"Unknown timezone\"}");
      return;
    }

    if (json["enabled"].is<bool>()) c.enabled = json["enabled"];
    if (json["format24h"].is<bool>()) c.format24h = json["format24h"];
    if (json["outline"].is<bool>()) c.outline = json["outline"];
    if (json["meridiem"].is<bool>()) c.meridiem = json["meridiem"];
    if (json["effect"].is<uint8_t>()) c.effect = min<uint8_t>(json["effect"].as<uint8_t>(), CLOCK_EFFECT_RANDOM);
    if (json["position"].is<uint8_t>()) c.position = min<uint8_t>(json["position"].as<uint8_t>(), CLOCK_POS_BOTTOM);
    if (json["size"].is<uint8_t>()) c.size = min<uint8_t>(json["size"].as<uint8_t>(), CLOCK_SIZE_XL);
    if (json["color"].is<uint8_t>()) c.color = min<uint8_t>(json["color"].as<uint8_t>(), CLOCK_COLOR_CUSTOM);
    if (json["customColor"].is<const char*>()) {
      // "#RRGGBB"
      const char* hex = json["customColor"].as<const char*>();
      if (hex[0] == '#' && strlen(hex) == 7) {
        char* end = nullptr;
        const unsigned long v = strtoul(hex + 1, &end, 16);
        if (end && *end == '\0') c.customColor = v & 0xFFFFFF;
      }
    }
    if (json["layout"].is<uint8_t>()) c.layout = min<uint8_t>(json["layout"].as<uint8_t>(), CLOCK_LAYOUT_STACKED);

    const bool wasAuto = c.autoTimezone;
    c.autoTimezone = autoTz;
    if (!autoTz && zone) {
      ts.setTimezoneByName(zone);
    }
    if (autoTz && (!wasAuto || (json["detect"] | false))) {
      ts.requestTimezoneDetect();
    }
    stateManager->save();
    log_i("[Clock] Settings updated: enabled=%d 24h=%d tz=%s (%s)", c.enabled,
          c.format24h, c.timezone.c_str(), c.autoTimezone ? "auto" : "manual");
    sendClockSettings();
  });
}
