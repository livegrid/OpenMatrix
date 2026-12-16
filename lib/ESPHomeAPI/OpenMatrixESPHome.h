#pragma once

#include "GeneralSettings.h"

#if defined(ESP32) && defined(WIFI_ENABLED)

#include <atomic>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

#include "AutoBrightness.h"
#include "ESPHomeServer.h"
#include "EffectManager.h"
#include "SCD40.h"
#include "StateManager.h"

class OpenMatrixESPHome : public esphome_api::ESPHomeBackend {
 public:
  using StateNotifyCallback =
      std::function<void(bool lightChanged, bool autoBrightnessChanged)>;

  OpenMatrixESPHome(StateManager* stateManager, EffectManager* effectManager,
                    SCD40* scd40, AutoBrightness* autoBrightness = nullptr);
  ~OpenMatrixESPHome() override;

  bool begin();
  void stop();
  void loop();
  void setStateNotifyCallback(StateNotifyCallback cb) {
    stateNotifyCb_ = std::move(cb);
  }

  bool consumePendingDemoStart();
  static bool hasActiveClients();

  static String getHostname();
  static String getMacPlain();
  static String getMacColon();
  static String getFriendlyName(StateManager* stateManager);
  static String getModelName();
  static String getProjectName();
  static String getFirmwareVersion();
  static String normalizeImageName(const String& rawName);

  static bool registerMdnsService(StateManager* stateManager);
  static bool updateMdnsFriendlyName(StateManager* stateManager);

  // esphome_api::ESPHomeBackend overrides
  esphome_api::ESPHomeDeviceMetadata getMetadata() override;
  esphome_api::ESPHomeSnapshot getSnapshot() override;
  std::vector<std::string> getEffectNames() override;
  std::vector<std::string> getImageNames() override;

  void setLight(bool hasState, bool state, bool hasBrightness,
                uint8_t brightness, bool hasEffect,
                const std::string& effect) override;
  void setMode(const std::string& modeName) override;
  void setEffect(const std::string& effectName) override;
  void setImage(const std::string& imageName) override;
  void setText(const std::string& text) override;
  void setTextSize(const std::string& sizeName) override;
  void setAutoBrightness(bool enabled) override;
  void setDarkAutoPower(bool enabled) override;
  void setShowTextOnUpdate(bool enabled) override;
  void triggerAquariumDemo() override;
  void triggerRestart() override;
  void onClientCountChanged(size_t count) override;

 private:
  StateManager* stateManager_;
  EffectManager* effectManager_;
  SCD40* scd40_;
  AutoBrightness* autoBrightness_;
  esphome_api::ESPHomeServer server_;
  StateNotifyCallback stateNotifyCb_;

  std::atomic<bool> pendingDemoStart_{false};
  std::atomic<bool> pendingRestart_{false};
  uint32_t pendingRestartAtMs_ = 0;

  std::vector<std::string> cachedImages_;
  uint32_t lastImageScanMs_ = 0;

  static std::atomic<size_t> activeClientCount_;

  std::vector<std::string> scanImageNames();
};

#endif  // defined(ESP32) && defined(WIFI_ENABLED)
