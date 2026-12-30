#include "OpenMatrixESPHome.h"

#if defined(ESP32) && defined(WIFI_ENABLED)

#include <LittleFS.h>
#include <WiFi.h>
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstring>
#include <esp_mac.h>
#include <mdns.h>

namespace {

constexpr const char* kEsphomeCompatVersion = "2025.5.0";
constexpr const char* kBoardName = "esp32-s3-devkitc-1";
constexpr uint32_t kImageScanCacheMs = 30000;

bool equalsIgnoreCase(const std::string& a, const char* b) {
  if (!b) return false;
  size_t lenB = std::strlen(b);
  if (a.size() != lenB) return false;
  for (size_t i = 0; i < lenB; ++i) {
    if (std::tolower(static_cast<unsigned char>(a[i])) !=
        std::tolower(static_cast<unsigned char>(b[i]))) {
      return false;
    }
  }
  return true;
}

const char* modeToString(OpenMatrixMode mode) {
  switch (mode) {
    case OpenMatrixMode::AQUARIUM:
      return "Aquarium";
    case OpenMatrixMode::EFFECT:
      return "Effect";
    case OpenMatrixMode::IMAGE:
      return "Image";
    case OpenMatrixMode::TEXT:
      return "Text";
    case OpenMatrixMode::DMX:
      return "DMX";
    default:
      return "Aquarium";
  }
}

const char* textSizeToString(TextSize sz) {
  switch (sz) {
    case TextSize::SMALL:
      return "Small";
    case TextSize::MEDIUM:
      return "Medium";
    case TextSize::LARGE:
      return "Large";
    default:
      return "Medium";
  }
}

void readStaMac(uint8_t mac[6]) {
  if (esp_read_mac(mac, ESP_MAC_WIFI_STA) != ESP_OK) {
    uint64_t efuse = ESP.getEfuseMac();
    for (int i = 0; i < 6; ++i) {
      mac[i] = static_cast<uint8_t>((efuse >> (8 * i)) & 0xFF);
    }
  }
}

}  // namespace

std::atomic<size_t> OpenMatrixESPHome::activeClientCount_{0};

OpenMatrixESPHome::OpenMatrixESPHome(StateManager* stateManager,
                                     EffectManager* effectManager, SCD40* scd40,
                                     AutoBrightness* autoBrightness)
    : stateManager_(stateManager),
      effectManager_(effectManager),
      scd40_(scd40),
      autoBrightness_(autoBrightness),
      server_(this) {}

OpenMatrixESPHome::~OpenMatrixESPHome() {
  stop();
}

bool OpenMatrixESPHome::begin() {
  if (server_.isRunning()) {
    return true;
  }
  bool ok = server_.begin(esphome_api::ESPHomeServer::DEFAULT_PORT);
  if (ok) {
    log_i("[ESPHome] Native API server listening on port %u (%s.local)",
          server_.getBoundPort(), getHostname().c_str());
  } else {
    log_e("[ESPHome] Failed to start Native API server on port %u",
          esphome_api::ESPHomeServer::DEFAULT_PORT);
  }
  return ok;
}

void OpenMatrixESPHome::stop() {
  server_.stop();
}

void OpenMatrixESPHome::loop() {
  server_.loop();
  if (pendingRestart_.load() &&
      static_cast<int32_t>(millis() - pendingRestartAtMs_) >= 0) {
    pendingRestart_.store(false);
    log_i("[ESPHome] Executing scheduled restart");
    server_.stop();
    delay(50);
    ESP.restart();
  }
}

bool OpenMatrixESPHome::consumePendingDemoStart() {
  return pendingDemoStart_.exchange(false);
}

bool OpenMatrixESPHome::hasActiveClients() {
  return activeClientCount_.load() > 0;
}

String OpenMatrixESPHome::getHostname() {
  uint8_t mac[6] = {0};
  readStaMac(mac);
  char buf[32];
  snprintf(buf, sizeof(buf), "livegrid-%02x%02x%02x", mac[3], mac[4], mac[5]);
  return String(buf);
}

String OpenMatrixESPHome::getMacPlain() {
  uint8_t mac[6] = {0};
  readStaMac(mac);
  char buf[16];
  snprintf(buf, sizeof(buf), "%02x%02x%02x%02x%02x%02x", mac[0], mac[1],
           mac[2], mac[3], mac[4], mac[5]);
  return String(buf);
}

String OpenMatrixESPHome::getMacColon() {
  uint8_t mac[6] = {0};
  readStaMac(mac);
  char buf[20];
  snprintf(buf, sizeof(buf), "%02X:%02X:%02X:%02X:%02X:%02X", mac[0], mac[1],
           mac[2], mac[3], mac[4], mac[5]);
  return String(buf);
}

String OpenMatrixESPHome::getFriendlyName(StateManager* stateManager) {
  if (stateManager) {
    stateManager->lock();
    String clientId = stateManager->getState()->settings.mqtt.client_id;
    stateManager->unlock();
    clientId.trim();
    if (!clientId.isEmpty() && !clientId.equalsIgnoreCase("livegrid")) {
      return clientId;
    }
  }
  return String("Livegrid");
}

String OpenMatrixESPHome::getModelName() {
#if defined(PANEL_AURA)
  return String("Livegrid Aura");
#elif defined(PANEL_UPCYCLED)
  return String("Livegrid 78x78");
#else
  return String("Livegrid 64x64");
#endif
}

String OpenMatrixESPHome::getProjectName() {
#if defined(PANEL_AURA)
  return String("Livegrid.OpenMatrix Aura");
#elif defined(PANEL_UPCYCLED)
  return String("Livegrid.OpenMatrix 78x78");
#else
  return String("Livegrid.OpenMatrix 64x64");
#endif
}

String OpenMatrixESPHome::getFirmwareVersion() {
  char buf[24];
  snprintf(buf, sizeof(buf), "%u.%u.%u", FIRMWARE_VERSION_MAJOR,
           FIRMWARE_VERSION_MINOR, FIRMWARE_VERSION_PATCH);
  return String(buf);
}

String OpenMatrixESPHome::normalizeImageName(const String& rawName) {
  String cleaned = rawName;
  if (cleaned.startsWith("/img/")) {
    cleaned = cleaned.substring(5);
  }
  int lastSlash = cleaned.lastIndexOf('/');
  if (lastSlash >= 0) {
    cleaned = cleaned.substring(lastSlash + 1);
  }
  return cleaned;
}

bool OpenMatrixESPHome::registerMdnsService(StateManager* stateManager) {
  String friendly = getFriendlyName(stateManager);
  String macPlain = getMacPlain();
  String projectName = getProjectName();
  String projectVersion = getFirmwareVersion();

  mdns_txt_item_t txt[] = {
      {const_cast<char*>("friendly_name"),
       const_cast<char*>(friendly.c_str())},
      {const_cast<char*>("version"),
       const_cast<char*>(kEsphomeCompatVersion)},
      {const_cast<char*>("mac"), const_cast<char*>(macPlain.c_str())},
      {const_cast<char*>("platform"), const_cast<char*>("ESP32")},
      {const_cast<char*>("board"), const_cast<char*>(kBoardName)},
      {const_cast<char*>("network"), const_cast<char*>("wifi")},
      {const_cast<char*>("project_name"),
       const_cast<char*>(projectName.c_str())},
      {const_cast<char*>("project_version"),
       const_cast<char*>(projectVersion.c_str())},
  };

  esp_err_t err = mdns_service_add(
      nullptr, "_esphomelib", "_tcp",
      esphome_api::ESPHomeServer::DEFAULT_PORT, txt,
      sizeof(txt) / sizeof(txt[0]));
  if (err != ESP_OK) {
    log_e("[ESPHome] mdns_service_add(_esphomelib._tcp) failed: %s",
          esp_err_to_name(err));
    return false;
  }

  log_i("[ESPHome] Registered mDNS _esphomelib._tcp (mac=%s, name=%s)",
        macPlain.c_str(), friendly.c_str());
  return true;
}

bool OpenMatrixESPHome::updateMdnsFriendlyName(StateManager* stateManager) {
  String friendly = getFriendlyName(stateManager);
  esp_err_t err = mdns_service_txt_item_set("_esphomelib", "_tcp",
                                            "friendly_name", friendly.c_str());
  if (err != ESP_OK) {
    log_w("[ESPHome] Failed updating mDNS friendly_name: %s",
          esp_err_to_name(err));
    return false;
  }
  return true;
}

esphome_api::ESPHomeDeviceMetadata OpenMatrixESPHome::getMetadata() {
  esphome_api::ESPHomeDeviceMetadata meta;
  meta.name = getHostname().c_str();
  meta.friendlyName = getFriendlyName(stateManager_).c_str();
  meta.macAddress = getMacColon().c_str();
  meta.model = getModelName().c_str();
  meta.manufacturer = "Livegrid";
  meta.projectName = getProjectName().c_str();
  meta.projectVersion = getFirmwareVersion().c_str();
  meta.esphomeVersion = kEsphomeCompatVersion;
  meta.compilationTime = __DATE__ " " __TIME__;
  meta.webserverPort = 80;
#ifdef BH1750_ENABLED
  meta.luxSupported = true;
#else
  meta.luxSupported = false;
#endif
  return meta;
}

esphome_api::ESPHomeSnapshot OpenMatrixESPHome::getSnapshot() {
  esphome_api::ESPHomeSnapshot snap;
  if (!stateManager_) {
    return snap;
  }

  stateManager_->lock();
  const State* st = stateManager_->getState();
  snap.power = st->power;
  snap.brightness = st->brightness;
  snap.autobrightness = st->autobrightness;
  snap.darkAutoPower = st->settings.scheduler.enableDarkAutoPower;
  snap.showTextOnUpdate = st->settings.home_assistant.show_text;
  snap.modeName = modeToString(st->mode);

  const uint8_t effIdx = static_cast<uint8_t>(st->effects.selected);
  if (effectManager_ && effIdx >= 1 &&
      effIdx <= effectManager_->getEffectCount()) {
    const char* name = effectManager_->getEffectName(effIdx - 1);
    snap.effectName = name ? name : "Noise";
  } else if (effectManager_ && effectManager_->getEffectCount() > 0) {
    const char* name = effectManager_->getEffectName(0);
    snap.effectName = name ? name : "Noise";
  } else {
    snap.effectName = "Noise";
  }

  snap.imageName = normalizeImageName(st->image.selected).c_str();
  snap.textPayload = st->text.payload.c_str();
  snap.textSize = textSizeToString(st->text.size);

  snap.temperatureC = st->environment.temperature.value;
  snap.humidityPct = st->environment.humidity.value;
  snap.co2Ppm = static_cast<int32_t>(st->environment.co2.value);
  stateManager_->unlock();

#ifdef SCD40_ENABLED
  const bool scdReady = scd40_ && scd40_->isFirstReadingReceived();
#else
  const bool scdReady = true;
#endif
  snap.hasTemperature = scdReady && !std::isnan(snap.temperatureC);
  snap.hasHumidity =
      scdReady && !std::isnan(snap.humidityPct) && snap.humidityPct >= 0.0f &&
      snap.humidityPct <= 100.0f;
  snap.hasCo2 = scdReady && snap.co2Ppm > 0;

#ifdef BH1750_ENABLED
  if (autoBrightness_ && autoBrightness_->isWorking()) {
    snap.hasLux = true;
    snap.lux = autoBrightness_->getLux();
  } else {
    snap.hasLux = false;
    snap.lux = 0.0f;
  }
#else
  snap.hasLux = false;
  snap.lux = 0.0f;
#endif

  return snap;
}

std::vector<std::string> OpenMatrixESPHome::getEffectNames() {
  std::vector<std::string> names;
  if (!effectManager_) {
    return names;
  }
  const size_t count = effectManager_->getEffectCount();
  names.reserve(count);
  for (size_t i = 0; i < count; ++i) {
    const char* name = effectManager_->getEffectName(i);
    if (name && name[0] != '\0') {
      names.emplace_back(name);
    }
  }
  return names;
}

std::vector<std::string> OpenMatrixESPHome::scanImageNames() {
  std::vector<std::string> images;
  File root = LittleFS.open("/img", "r");
  if (!root) {
    return images;
  }
  File file = root.openNextFile();
  while (file) {
    if (!file.isDirectory()) {
      String name = normalizeImageName(String(file.name()));
      String lower = name;
      lower.toLowerCase();
      if (lower.endsWith(".gif") && !name.isEmpty()) {
        images.emplace_back(name.c_str());
      }
    }
    file.close();
    file = root.openNextFile();
  }
  root.close();
  std::sort(images.begin(), images.end());
  return images;
}

std::vector<std::string> OpenMatrixESPHome::getImageNames() {
  uint32_t now = millis();
  if (lastImageScanMs_ == 0 || (now - lastImageScanMs_ >= kImageScanCacheMs)) {
    cachedImages_ = scanImageNames();
    lastImageScanMs_ = now == 0 ? 1 : now;
  }
  return cachedImages_;
}

void OpenMatrixESPHome::setLight(bool hasState, bool state, bool hasBrightness,
                                 uint8_t brightness, bool hasEffect,
                                 const std::string& effect) {
  if (!stateManager_) return;

  stateManager_->lock();
  State* st = stateManager_->getState();
  if (hasState) {
    st->power = state;
  }
  if (hasBrightness) {
    st->brightness = brightness;
    st->autobrightness = false;
  }
  if (hasEffect && !effect.empty()) {
    if (equalsIgnoreCase(effect, "Aquarium")) {
      st->mode = OpenMatrixMode::AQUARIUM;
    } else if (equalsIgnoreCase(effect, "Image")) {
      st->mode = OpenMatrixMode::IMAGE;
    } else if (equalsIgnoreCase(effect, "Text")) {
      st->mode = OpenMatrixMode::TEXT;
    } else if (equalsIgnoreCase(effect, "DMX")) {
      st->mode = OpenMatrixMode::DMX;
    } else if (effectManager_) {
      const size_t count = effectManager_->getEffectCount();
      for (size_t i = 0; i < count; ++i) {
        const char* effName = effectManager_->getEffectName(i);
        if (effName && equalsIgnoreCase(effect, effName)) {
          st->effects.selected = static_cast<Effects>(i + 1);
          st->mode = OpenMatrixMode::EFFECT;
          break;
        }
      }
    }
  }
  stateManager_->unlock();
  stateManager_->save();

  if (stateNotifyCb_) {
    stateNotifyCb_(true, hasBrightness);
  }
}

void OpenMatrixESPHome::setMode(const std::string& modeName) {
  if (!stateManager_) return;

  OpenMatrixMode nextMode;
  bool valid = true;
  if (equalsIgnoreCase(modeName, "Aquarium")) {
    nextMode = OpenMatrixMode::AQUARIUM;
  } else if (equalsIgnoreCase(modeName, "Effect")) {
    nextMode = OpenMatrixMode::EFFECT;
  } else if (equalsIgnoreCase(modeName, "Image")) {
    nextMode = OpenMatrixMode::IMAGE;
  } else if (equalsIgnoreCase(modeName, "Text")) {
    nextMode = OpenMatrixMode::TEXT;
  } else if (equalsIgnoreCase(modeName, "DMX")) {
    nextMode = OpenMatrixMode::DMX;
  } else {
    valid = false;
  }

  if (!valid) return;

  stateManager_->lock();
  stateManager_->getState()->mode = nextMode;
  stateManager_->unlock();
  stateManager_->save();
}

void OpenMatrixESPHome::setEffect(const std::string& effectName) {
  if (!stateManager_ || !effectManager_) return;

  const size_t count = effectManager_->getEffectCount();
  for (size_t i = 0; i < count; ++i) {
    const char* name = effectManager_->getEffectName(i);
    if (name && equalsIgnoreCase(effectName, name)) {
      stateManager_->lock();
      stateManager_->getState()->effects.selected = static_cast<Effects>(i + 1);
      stateManager_->getState()->mode = OpenMatrixMode::EFFECT;
      stateManager_->unlock();
      stateManager_->save();
      return;
    }
  }
}

void OpenMatrixESPHome::setImage(const std::string& imageName) {
  if (!stateManager_) return;
  String cleaned = normalizeImageName(String(imageName.c_str()));
  if (cleaned.isEmpty()) return;

  String fullPath = String("/img/") + cleaned;
  if (!LittleFS.exists(fullPath)) {
    log_w("[ESPHome] Requested GIF does not exist: %s", fullPath.c_str());
    return;
  }

  lastImageScanMs_ = 0;  // Refresh cached image list on next query
  stateManager_->lock();
  stateManager_->getState()->image.selected = cleaned;
  stateManager_->getState()->mode = OpenMatrixMode::IMAGE;
  stateManager_->unlock();
  stateManager_->save();
}

void OpenMatrixESPHome::setText(const std::string& text) {
  if (!stateManager_) return;
  stateManager_->lock();
  State* st = stateManager_->getState();
  st->text.payload = String(text.c_str());
  if (st->settings.home_assistant.show_text) {
    st->mode = OpenMatrixMode::TEXT;
  }
  stateManager_->unlock();
  stateManager_->save();
}

void OpenMatrixESPHome::setTextSize(const std::string& sizeName) {
  if (!stateManager_) return;
  TextSize nextSize;
  if (equalsIgnoreCase(sizeName, "Small")) {
    nextSize = TextSize::SMALL;
  } else if (equalsIgnoreCase(sizeName, "Medium")) {
    nextSize = TextSize::MEDIUM;
  } else if (equalsIgnoreCase(sizeName, "Large")) {
    nextSize = TextSize::LARGE;
  } else {
    return;
  }

  stateManager_->lock();
  stateManager_->getState()->text.size = nextSize;
  stateManager_->unlock();
  stateManager_->save();
}

void OpenMatrixESPHome::setAutoBrightness(bool enabled) {
  if (!stateManager_) return;
  stateManager_->lock();
  stateManager_->getState()->autobrightness = enabled;
  stateManager_->unlock();
  stateManager_->save();

  if (stateNotifyCb_) {
    stateNotifyCb_(false, true);
  }
}

void OpenMatrixESPHome::setDarkAutoPower(bool enabled) {
  if (!stateManager_) return;
  stateManager_->lock();
  stateManager_->getState()->settings.scheduler.enableDarkAutoPower = enabled;
  stateManager_->unlock();
  stateManager_->save();
}

void OpenMatrixESPHome::setShowTextOnUpdate(bool enabled) {
  if (!stateManager_) return;
  stateManager_->lock();
  stateManager_->getState()->settings.home_assistant.show_text = enabled;
  stateManager_->unlock();
  stateManager_->save();
}

void OpenMatrixESPHome::triggerAquariumDemo() {
  pendingDemoStart_.store(true);
}

void OpenMatrixESPHome::triggerRestart() {
  if (stateManager_) {
    stateManager_->save();
  }
  pendingRestartAtMs_ = millis() + 1200;
  pendingRestart_.store(true);
}

void OpenMatrixESPHome::onClientCountChanged(size_t count) {
  activeClientCount_.store(count);
  if (!stateManager_) return;
  stateManager_->lock();
  const bool mqttConnected =
      stateManager_->getState()->settings.mqtt.status ==
      ConnectionStatus::CONNECTED;
  stateManager_->getState()->settings.home_assistant.status =
      (count > 0 || mqttConnected) ? ConnectionStatus::CONNECTED
                                   : ConnectionStatus::DISCONNECTED;
  stateManager_->unlock();
}

#endif  // defined(ESP32) && defined(WIFI_ENABLED)
