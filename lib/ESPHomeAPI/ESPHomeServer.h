#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "ESPHomeProto.h"

namespace esphome_api {

struct ESPHomeDeviceMetadata {
  std::string name;           // mDNS hostname (e.g. "livegrid-a1b2c3")
  std::string friendlyName;   // Human-friendly name (e.g. "Livegrid")
  std::string macAddress;     // Uppercase colon-separated MAC
  std::string model;          // Hardware model (e.g. "Livegrid 78x78")
  std::string manufacturer;   // "Livegrid"
  std::string projectName;    // Dot-notation (e.g. "Livegrid.OpenMatrix 78x78")
  std::string projectVersion; // Firmware version (e.g. "2.4.2")
  std::string esphomeVersion; // Compatible ESPHome version (e.g. "2025.5.0")
  std::string compilationTime;
  uint32_t webserverPort = 80;
  bool luxSupported = true;
};

struct ESPHomeSnapshot {
  bool power = true;
  uint8_t brightness = 100;
  bool autobrightness = true;
  bool darkAutoPower = false;
  bool showTextOnUpdate = false;
  std::string modeName = "Aquarium";
  std::string effectName = "Noise";
  std::string imageName;
  std::string textPayload;
  std::string textSize = "Medium";

  bool hasTemperature = false;
  float temperatureC = 0.0f;
  bool hasHumidity = false;
  float humidityPct = 0.0f;
  bool hasCo2 = false;
  int32_t co2Ppm = 0;
  bool hasLux = false;
  float lux = 0.0f;
};

class ESPHomeBackend {
 public:
  virtual ~ESPHomeBackend() = default;

  virtual ESPHomeDeviceMetadata getMetadata() = 0;
  virtual ESPHomeSnapshot getSnapshot() = 0;
  virtual std::vector<std::string> getEffectNames() = 0;
  virtual std::vector<std::string> getImageNames() = 0;

  virtual void setLight(bool hasState, bool state, bool hasBrightness,
                        uint8_t brightness, bool hasEffect,
                        const std::string& effect) = 0;
  virtual void setMode(const std::string& modeName) = 0;
  virtual void setEffect(const std::string& effectName) = 0;
  virtual void setImage(const std::string& imageName) = 0;
  virtual void setText(const std::string& text) = 0;
  virtual void setTextSize(const std::string& sizeName) = 0;
  virtual void setAutoBrightness(bool enabled) = 0;
  virtual void setDarkAutoPower(bool enabled) = 0;
  virtual void setShowTextOnUpdate(bool enabled) = 0;
  virtual void triggerAquariumDemo() = 0;
  virtual void triggerRestart() = 0;
  virtual void onClientCountChanged(size_t count) = 0;
};

class ESPHomeServer {
 public:
  static constexpr uint16_t DEFAULT_PORT = 6053;
  static constexpr size_t MAX_CLIENTS = 3;
  static constexpr size_t MAX_RX_BUFFER = 2048;
  static constexpr size_t MAX_TX_BUFFER = 8192;
  static constexpr uint32_t HANDSHAKE_TIMEOUT_MS = 10000;
  static constexpr uint32_t KEEPALIVE_IDLE_MS = 60000;
  static constexpr uint32_t KEEPALIVE_TIMEOUT_MS = 30000;
  static constexpr uint32_t DEFAULT_STATE_POLL_MS = 250;
  static constexpr uint32_t DEFAULT_SENSOR_PUSH_MS = 5000;

  explicit ESPHomeServer(ESPHomeBackend* backend);
  ~ESPHomeServer();

  ESPHomeServer(const ESPHomeServer&) = delete;
  ESPHomeServer& operator=(const ESPHomeServer&) = delete;

  bool begin(uint16_t port = DEFAULT_PORT);
  void stop();
  void loop();
  void loop(uint32_t nowMs);

  bool isRunning() const { return listenFd_ >= 0; }
  uint16_t getBoundPort() const { return boundPort_; }
  size_t getConnectedClientCount() const;
  size_t getActiveSessionCount() const;

  void setStatePollIntervalMs(uint32_t ms) { statePollIntervalMs_ = ms; }
  void setSensorPushIntervalMs(uint32_t ms) { sensorPushIntervalMs_ = ms; }

 private:
  struct ClientSlot {
    int fd = -1;
    uint32_t connectedAtMs = 0;
    uint32_t lastRxMs = 0;
    uint32_t lastPingSentMs = 0;
    uint32_t lastSensorPushMs = 0;
    bool helloComplete = false;
    bool subscribed = false;
    bool pingPending = false;
    bool closeAfterFlush = false;
    std::vector<uint8_t> rxBuf;
    std::vector<uint8_t> txBuf;
    ESPHomeSnapshot lastSent;
  };

  ESPHomeBackend* backend_;
  int listenFd_ = -1;
  uint16_t boundPort_ = 0;
  ClientSlot clients_[MAX_CLIENTS];

  uint32_t statePollIntervalMs_ = DEFAULT_STATE_POLL_MS;
  uint32_t sensorPushIntervalMs_ = DEFAULT_SENSOR_PUSH_MS;
  uint32_t lastStatePollMs_ = 0;
  bool forceStatePoll_ = false;
  size_t lastReportedActiveCount_ = 0;

  // Entity keys (deterministic FNV-1a hashes of object_id).
  uint32_t keyDisplay_;
  uint32_t keyMode_;
  uint32_t keyEffect_;
  uint32_t keyImage_;
  uint32_t keyDisplayText_;
  uint32_t keyTextSize_;
  uint32_t keyAutoBrightness_;
  uint32_t keyDarkAutoPower_;
  uint32_t keyShowTextAuto_;
  uint32_t keyTemperature_;
  uint32_t keyHumidity_;
  uint32_t keyCo2_;
  uint32_t keyAmbientLight_;
  uint32_t keyAquariumDemo_;
  uint32_t keyRestart_;

  static uint32_t monotonicMs();
  void acceptClients(uint32_t nowMs);
  void serviceClient(ClientSlot& c, uint32_t nowMs);
  void closeClient(ClientSlot& c);
  bool queueFrame(ClientSlot& c, uint32_t msgType, const ProtoWriter& writer);
  bool queueEmptyFrame(ClientSlot& c, uint32_t msgType);
  void flushTx(ClientSlot& c);

  void handleFrame(ClientSlot& c, uint32_t msgType, const uint8_t* payload,
                   size_t len, uint32_t nowMs);
  void handleHello(ClientSlot& c, const uint8_t* payload, size_t len);
  void handleAuth(ClientSlot& c);
  void handleDeviceInfo(ClientSlot& c);
  void handleListEntities(ClientSlot& c);
  void handleSubscribeStates(ClientSlot& c, uint32_t nowMs);
  void handleLightCommand(const uint8_t* payload, size_t len);
  void handleSwitchCommand(const uint8_t* payload, size_t len);
  void handleSelectCommand(const uint8_t* payload, size_t len);
  void handleTextCommand(const uint8_t* payload, size_t len);
  void handleButtonCommand(const uint8_t* payload, size_t len);

  void sendAllStates(ClientSlot& c, const ESPHomeDeviceMetadata& meta,
                     const ESPHomeSnapshot& snap, bool hasImages,
                     uint32_t nowMs);
  void pushStateDiffs(uint32_t nowMs);
  void notifyClientCountIfChanged();
};

}  // namespace esphome_api
