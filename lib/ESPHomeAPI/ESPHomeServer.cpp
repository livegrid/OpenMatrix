#include "ESPHomeServer.h"

#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <errno.h>

#ifdef ESP32
#include <Arduino.h>
#include <fcntl.h>
#include <lwip/sockets.h>
#include <lwip/netdb.h>
#else
#include <arpa/inet.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

namespace esphome_api {

namespace {

bool setNonBlocking(int fd) {
  int flags = fcntl(fd, F_GETFL, 0);
  if (flags < 0) {
    return false;
  }
  return fcntl(fd, F_SETFL, flags | O_NONBLOCK) == 0;
}

void closeSocket(int fd) {
  if (fd >= 0) {
#ifdef ESP32
    lwip_close(fd);
#else
    ::close(fd);
#endif
  }
}

bool isWouldBlock(int err) {
  return err == EAGAIN || err == EWOULDBLOCK || err == EINTR;
}

std::string computeLightEffect(const ESPHomeSnapshot& snap) {
  if (snap.modeName == "Effect") {
    return snap.effectName;
  }
  return snap.modeName;
}

}  // namespace

ESPHomeServer::ESPHomeServer(ESPHomeBackend* backend)
    : backend_(backend),
      keyDisplay_(fnv1a32("display")),
      keyMode_(fnv1a32("mode")),
      keyEffect_(fnv1a32("effect")),
      keyImage_(fnv1a32("image")),
      keyDisplayText_(fnv1a32("display_text")),
      keyTextSize_(fnv1a32("text_size")),
      keyAutoBrightness_(fnv1a32("auto_brightness")),
      keyDarkAutoPower_(fnv1a32("dark_auto_power")),
      keyShowTextAuto_(fnv1a32("show_text_automatically")),
      keyTemperature_(fnv1a32("temperature")),
      keyHumidity_(fnv1a32("humidity")),
      keyCo2_(fnv1a32("co2")),
      keyAmbientLight_(fnv1a32("ambient_light")),
      keyAquariumDemo_(fnv1a32("aquarium_demo")),
      keyRestart_(fnv1a32("restart")) {}

ESPHomeServer::~ESPHomeServer() {
  stop();
}

uint32_t ESPHomeServer::monotonicMs() {
#ifdef ESP32
  return static_cast<uint32_t>(millis());
#else
  using namespace std::chrono;
  static const auto start = steady_clock::now();
  return static_cast<uint32_t>(
      duration_cast<milliseconds>(steady_clock::now() - start).count());
#endif
}

bool ESPHomeServer::begin(uint16_t port) {
  if (listenFd_ >= 0) {
    return true;
  }
  int fd = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
  if (fd < 0) {
    return false;
  }

  int reuse = 1;
  setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &reuse, sizeof(reuse));

  if (!setNonBlocking(fd)) {
    closeSocket(fd);
    return false;
  }

  sockaddr_in addr{};
  addr.sin_family = AF_INET;
  addr.sin_addr.s_addr = htonl(INADDR_ANY);
  addr.sin_port = htons(port);

  if (bind(fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) < 0) {
    closeSocket(fd);
    return false;
  }

  if (listen(fd, static_cast<int>(MAX_CLIENTS)) < 0) {
    closeSocket(fd);
    return false;
  }

  sockaddr_in bound{};
  socklen_t boundLen = sizeof(bound);
  if (getsockname(fd, reinterpret_cast<sockaddr*>(&bound), &boundLen) == 0) {
    boundPort_ = ntohs(bound.sin_port);
  } else {
    boundPort_ = port;
  }

  listenFd_ = fd;
  lastStatePollMs_ = monotonicMs();
  forceStatePoll_ = false;
  return true;
}

void ESPHomeServer::stop() {
  ProtoWriter w;
  w.writeUint32Field(1, 0);  // DISCONNECT_REASON_UNSPECIFIED
  for (auto& c : clients_) {
    if (c.fd >= 0) {
      if (c.helloComplete) {
        queueFrame(c, MSG_DISCONNECT_REQUEST, w);
        flushTx(c);
      }
      closeClient(c);
    }
  }
  if (listenFd_ >= 0) {
    closeSocket(listenFd_);
    listenFd_ = -1;
  }
  boundPort_ = 0;
  notifyClientCountIfChanged();
}

size_t ESPHomeServer::getConnectedClientCount() const {
  size_t count = 0;
  for (const auto& c : clients_) {
    if (c.fd >= 0) {
      ++count;
    }
  }
  return count;
}

size_t ESPHomeServer::getActiveSessionCount() const {
  size_t count = 0;
  for (const auto& c : clients_) {
    if (c.fd >= 0 && c.helloComplete) {
      ++count;
    }
  }
  return count;
}

void ESPHomeServer::notifyClientCountIfChanged() {
  size_t active = getActiveSessionCount();
  if (active != lastReportedActiveCount_) {
    lastReportedActiveCount_ = active;
    if (backend_) {
      backend_->onClientCountChanged(active);
    }
  }
}

void ESPHomeServer::loop() {
  loop(monotonicMs());
}

void ESPHomeServer::loop(uint32_t nowMs) {
  if (listenFd_ < 0) {
    return;
  }

  acceptClients(nowMs);

  for (auto& c : clients_) {
    if (c.fd >= 0) {
      serviceClient(c, nowMs);
    }
  }

  if (forceStatePoll_ || (nowMs - lastStatePollMs_ >= statePollIntervalMs_)) {
    lastStatePollMs_ = nowMs;
    forceStatePoll_ = false;
    pushStateDiffs(nowMs);
  }

  notifyClientCountIfChanged();
}

void ESPHomeServer::acceptClients(uint32_t nowMs) {
  for (;;) {
    sockaddr_in peer{};
    socklen_t peerLen = sizeof(peer);
    int clientFd =
        accept(listenFd_, reinterpret_cast<sockaddr*>(&peer), &peerLen);
    if (clientFd < 0) {
      break;
    }

    int nodelay = 1;
    setsockopt(clientFd, IPPROTO_TCP, TCP_NODELAY, &nodelay, sizeof(nodelay));
    if (!setNonBlocking(clientFd)) {
      closeSocket(clientFd);
      continue;
    }

    ClientSlot* slot = nullptr;
    for (auto& c : clients_) {
      if (c.fd < 0) {
        slot = &c;
        break;
      }
    }
    if (!slot) {
      // Evict oldest unsubscribed client if all slots are occupied.
      ClientSlot* oldestUnsub = nullptr;
      for (auto& c : clients_) {
        if (!c.subscribed &&
            (!oldestUnsub ||
             static_cast<int32_t>(c.connectedAtMs - oldestUnsub->connectedAtMs) < 0)) {
          oldestUnsub = &c;
        }
      }
      if (oldestUnsub) {
        closeClient(*oldestUnsub);
        slot = oldestUnsub;
      } else {
        closeSocket(clientFd);
        continue;
      }
    }

    slot->fd = clientFd;
    slot->connectedAtMs = nowMs;
    slot->lastRxMs = nowMs;
    slot->lastPingSentMs = nowMs;
    slot->lastSensorPushMs = nowMs;
    slot->helloComplete = false;
    slot->subscribed = false;
    slot->pingPending = false;
    slot->closeAfterFlush = false;
    slot->rxBuf.clear();
    slot->txBuf.clear();
    slot->lastSent = ESPHomeSnapshot{};
  }
}

void ESPHomeServer::closeClient(ClientSlot& c) {
  if (c.fd >= 0) {
    closeSocket(c.fd);
    c.fd = -1;
  }
  c.helloComplete = false;
  c.subscribed = false;
  c.pingPending = false;
  c.closeAfterFlush = false;
  std::vector<uint8_t>().swap(c.rxBuf);
  std::vector<uint8_t>().swap(c.txBuf);
}

bool ESPHomeServer::queueFrame(ClientSlot& c, uint32_t msgType,
                               const ProtoWriter& writer) {
  if (c.fd < 0) {
    return false;
  }
  const auto& payload = writer.data();
  size_t estimatedSize = 10 + payload.size();
  if (c.txBuf.size() + estimatedSize > MAX_TX_BUFFER) {
    closeClient(c);
    return false;
  }
  encodeFrame(msgType, payload, c.txBuf);
  flushTx(c);
  return c.fd >= 0;
}

bool ESPHomeServer::queueEmptyFrame(ClientSlot& c, uint32_t msgType) {
  if (c.fd < 0) {
    return false;
  }
  if (c.txBuf.size() + 10 > MAX_TX_BUFFER) {
    closeClient(c);
    return false;
  }
  encodeFrame(msgType, nullptr, 0, c.txBuf);
  flushTx(c);
  return c.fd >= 0;
}

void ESPHomeServer::flushTx(ClientSlot& c) {
  while (c.fd >= 0 && !c.txBuf.empty()) {
    int flags = 0;
#ifdef MSG_NOSIGNAL
    flags |= MSG_NOSIGNAL;
#endif
    ssize_t n = send(c.fd, c.txBuf.data(), c.txBuf.size(), flags);
    if (n > 0) {
      c.txBuf.erase(c.txBuf.begin(), c.txBuf.begin() + n);
    } else if (n < 0 && isWouldBlock(errno)) {
      break;
    } else {
      closeClient(c);
      return;
    }
  }
  if (c.fd >= 0 && c.closeAfterFlush && c.txBuf.empty()) {
    closeClient(c);
  }
}

void ESPHomeServer::serviceClient(ClientSlot& c, uint32_t nowMs) {
  flushTx(c);
  if (c.fd < 0) {
    return;
  }

  uint8_t tmp[512];
  for (;;) {
    ssize_t n = recv(c.fd, tmp, sizeof(tmp), 0);
    if (n > 0) {
      if (c.rxBuf.size() + static_cast<size_t>(n) > MAX_RX_BUFFER) {
        closeClient(c);
        return;
      }
      c.rxBuf.insert(c.rxBuf.end(), tmp, tmp + n);
      c.lastRxMs = nowMs;
      c.pingPending = false;
    } else if (n == 0) {
      closeClient(c);
      return;
    } else {
      if (isWouldBlock(errno)) {
        break;
      }
      closeClient(c);
      return;
    }
  }

  while (c.fd >= 0 && !c.rxBuf.empty()) {
    uint32_t msgType = 0;
    const uint8_t* payload = nullptr;
    size_t payloadLen = 0;
    size_t consumed = 0;

    FrameParseResult res = parseFrame(c.rxBuf.data(), c.rxBuf.size(), msgType,
                                      payload, payloadLen, consumed);
    if (res == FrameParseResult::INCOMPLETE) {
      break;
    }
    if (res == FrameParseResult::PROTOCOL_ERROR) {
      closeClient(c);
      return;
    }

    handleFrame(c, msgType, payload, payloadLen, nowMs);
    if (c.fd < 0) {
      return;
    }
    c.rxBuf.erase(c.rxBuf.begin(), c.rxBuf.begin() + consumed);
  }

  if (c.fd < 0) {
    return;
  }

  // Handshake timeout if client never sent HelloRequest.
  if (!c.helloComplete &&
      (nowMs - c.connectedAtMs >= HANDSHAKE_TIMEOUT_MS)) {
    closeClient(c);
    return;
  }

  // Keepalive ping/timeout checks.
  if (c.helloComplete) {
    uint32_t idleMs = nowMs - c.lastRxMs;
    if (!c.pingPending && idleMs >= KEEPALIVE_IDLE_MS) {
      c.pingPending = true;
      c.lastPingSentMs = nowMs;
      queueEmptyFrame(c, MSG_PING_REQUEST);
    } else if (c.pingPending &&
               (nowMs - c.lastPingSentMs >= KEEPALIVE_TIMEOUT_MS)) {
      closeClient(c);
      return;
    }
  }
}

void ESPHomeServer::handleFrame(ClientSlot& c, uint32_t msgType,
                                const uint8_t* payload, size_t len,
                                uint32_t nowMs) {
  if (!c.helloComplete && msgType != MSG_HELLO_REQUEST &&
      msgType != MSG_DISCONNECT_REQUEST && msgType != MSG_PING_REQUEST) {
    closeClient(c);
    return;
  }

  switch (msgType) {
    case MSG_HELLO_REQUEST:
      handleHello(c, payload, len);
      break;
    case MSG_AUTH_REQUEST:
      handleAuth(c);
      break;
    case MSG_PING_REQUEST:
      queueEmptyFrame(c, MSG_PING_RESPONSE);
      break;
    case MSG_PING_RESPONSE:
      c.pingPending = false;
      break;
    case MSG_DISCONNECT_REQUEST:
      c.closeAfterFlush = true;
      queueEmptyFrame(c, MSG_DISCONNECT_RESPONSE);
      break;
    case MSG_DISCONNECT_RESPONSE:
      closeClient(c);
      break;
    case MSG_DEVICE_INFO_REQUEST:
      handleDeviceInfo(c);
      break;
    case MSG_LIST_ENTITIES_REQUEST:
      handleListEntities(c);
      break;
    case MSG_SUBSCRIBE_STATES_REQUEST:
      handleSubscribeStates(c, nowMs);
      break;
    case MSG_LIGHT_COMMAND_REQUEST:
      handleLightCommand(payload, len);
      break;
    case MSG_SWITCH_COMMAND_REQUEST:
      handleSwitchCommand(payload, len);
      break;
    case MSG_SELECT_COMMAND_REQUEST:
      handleSelectCommand(payload, len);
      break;
    case MSG_TEXT_COMMAND_REQUEST:
      handleTextCommand(payload, len);
      break;
    case MSG_BUTTON_COMMAND_REQUEST:
      handleButtonCommand(payload, len);
      break;
    case MSG_SUBSCRIBE_LOGS_REQUEST:
    case MSG_SUBSCRIBE_HA_SERVICES_REQUEST:
    case MSG_SUBSCRIBE_HA_STATES_REQUEST:
    default:
      // Safely ignore unsupported optional subscriptions/messages.
      break;
  }
}

void ESPHomeServer::handleHello(ClientSlot& c, const uint8_t* payload,
                                size_t len) {
  HelloRequestMsg req;
  if (!decodeHelloRequest(payload, len, req)) {
    closeClient(c);
    return;
  }

  ESPHomeDeviceMetadata meta =
      backend_ ? backend_->getMetadata() : ESPHomeDeviceMetadata{};
  ProtoWriter w;
  std::string serverInfo = "OpenMatrix";
  if (!meta.projectVersion.empty()) {
    serverInfo += " " + meta.projectVersion;
  }
  encodeHelloResponse(w, 1, 10, serverInfo, meta.name);
  if (queueFrame(c, MSG_HELLO_RESPONSE, w)) {
    c.helloComplete = true;
  }
}

void ESPHomeServer::handleAuth(ClientSlot& c) {
  ProtoWriter w;
  encodeAuthResponse(w, false);
  queueFrame(c, MSG_AUTH_RESPONSE, w);
}

void ESPHomeServer::handleDeviceInfo(ClientSlot& c) {
  ESPHomeDeviceMetadata meta =
      backend_ ? backend_->getMetadata() : ESPHomeDeviceMetadata{};

  DeviceInfoMsg info;
  info.usesPassword = false;
  info.name = meta.name;
  info.macAddress = meta.macAddress;
  info.esphomeVersion =
      meta.esphomeVersion.empty() ? "2025.5.0" : meta.esphomeVersion;
  info.compilationTime = meta.compilationTime;
  info.model = meta.model;
  info.projectName = meta.projectName;
  info.projectVersion = meta.projectVersion;
  info.webserverPort = meta.webserverPort;
  info.manufacturer =
      meta.manufacturer.empty() ? "Livegrid" : meta.manufacturer;
  info.friendlyName =
      meta.friendlyName.empty() ? meta.name : meta.friendlyName;

  ProtoWriter w;
  encodeDeviceInfoResponse(w, info);
  queueFrame(c, MSG_DEVICE_INFO_RESPONSE, w);
}

void ESPHomeServer::handleListEntities(ClientSlot& c) {
  if (!backend_) {
    queueEmptyFrame(c, MSG_LIST_ENTITIES_DONE_RESPONSE);
    return;
  }

  ESPHomeDeviceMetadata meta = backend_->getMetadata();
  std::vector<std::string> effects = backend_->getEffectNames();
  std::vector<std::string> images = backend_->getImageNames();

  ProtoWriter w;

  // 1. Light: Display (power + brightness + mode/effect selector)
  {
    std::vector<std::string> lightEffects;
    lightEffects.reserve(effects.size() + 4);
    lightEffects.push_back("Aquarium");
    for (const auto& eff : effects) {
      lightEffects.push_back(eff);
    }
    lightEffects.push_back("Image");
    lightEffects.push_back("Text");
    lightEffects.push_back("DMX");

    std::vector<uint32_t> colorModes = {COLOR_MODE_BRIGHTNESS};
    encodeListEntitiesLight(w, keyDisplay_, "display", "Display",
                            "mdi:led-strip-variant", colorModes, lightEffects);
    if (!queueFrame(c, MSG_LIST_ENTITIES_LIGHT_RESPONSE, w)) return;
  }

  // 2. Select: Mode
  {
    std::vector<std::string> modes = {"Aquarium", "Effect", "Image", "Text",
                                      "DMX"};
    encodeListEntitiesSelect(w, keyMode_, "mode", "Mode",
                             "mdi:television-play", modes);
    if (!queueFrame(c, MSG_LIST_ENTITIES_SELECT_RESPONSE, w)) return;
  }

  // 3. Select: Effect
  if (!effects.empty()) {
    encodeListEntitiesSelect(w, keyEffect_, "effect", "Effect", "mdi:sparkles",
                             effects);
    if (!queueFrame(c, MSG_LIST_ENTITIES_SELECT_RESPONSE, w)) return;
  }

  // 4. Select: Image (when GIF files exist)
  if (!images.empty()) {
    encodeListEntitiesSelect(w, keyImage_, "image", "Image", "mdi:image",
                             images);
    if (!queueFrame(c, MSG_LIST_ENTITIES_SELECT_RESPONSE, w)) return;
  }

  // 5. Text: Display Text
  encodeListEntitiesText(w, keyDisplayText_, "display_text", "Display Text",
                         "mdi:message-text", 0, 255, TEXT_MODE_TEXT);
  if (!queueFrame(c, MSG_LIST_ENTITIES_TEXT_RESPONSE, w)) return;

  // 6. Select: Text Size
  {
    std::vector<std::string> sizes = {"Small", "Medium", "Large"};
    encodeListEntitiesSelect(w, keyTextSize_, "text_size", "Text Size",
                             "mdi:format-size", sizes, ENTITY_CATEGORY_CONFIG);
    if (!queueFrame(c, MSG_LIST_ENTITIES_SELECT_RESPONSE, w)) return;
  }

  // 7 & 8. Switches (lux-dependent)
  if (meta.luxSupported) {
    encodeListEntitiesSwitch(w, keyAutoBrightness_, "auto_brightness",
                             "Auto Brightness", "mdi:brightness-auto");
    if (!queueFrame(c, MSG_LIST_ENTITIES_SWITCH_RESPONSE, w)) return;

    encodeListEntitiesSwitch(w, keyDarkAutoPower_, "dark_auto_power",
                             "Dark Auto Power", "mdi:weather-night", "",
                             ENTITY_CATEGORY_CONFIG);
    if (!queueFrame(c, MSG_LIST_ENTITIES_SWITCH_RESPONSE, w)) return;
  }

  // 9. Switch: Show Text Automatically
  encodeListEntitiesSwitch(w, keyShowTextAuto_, "show_text_automatically",
                           "Show Text Automatically",
                           "mdi:text-box-check-outline", "",
                           ENTITY_CATEGORY_CONFIG);
  if (!queueFrame(c, MSG_LIST_ENTITIES_SWITCH_RESPONSE, w)) return;

  // 10. Sensor: Temperature
  encodeListEntitiesSensor(w, keyTemperature_, "temperature", "Temperature", "",
                           "\xC2\xB0" "C", 1, "temperature",
                           STATE_CLASS_MEASUREMENT);
  if (!queueFrame(c, MSG_LIST_ENTITIES_SENSOR_RESPONSE, w)) return;

  // 11. Sensor: Humidity
  encodeListEntitiesSensor(w, keyHumidity_, "humidity", "Humidity", "", "%", 0,
                           "humidity", STATE_CLASS_MEASUREMENT);
  if (!queueFrame(c, MSG_LIST_ENTITIES_SENSOR_RESPONSE, w)) return;

  // 12. Sensor: CO2
  encodeListEntitiesSensor(w, keyCo2_, "co2", "CO2", "", "ppm", 0,
                           "carbon_dioxide", STATE_CLASS_MEASUREMENT);
  if (!queueFrame(c, MSG_LIST_ENTITIES_SENSOR_RESPONSE, w)) return;

  // 13. Sensor: Ambient Light (lux-dependent)
  if (meta.luxSupported) {
    encodeListEntitiesSensor(w, keyAmbientLight_, "ambient_light",
                             "Ambient Light", "", "lx", 1, "illuminance",
                             STATE_CLASS_MEASUREMENT);
    if (!queueFrame(c, MSG_LIST_ENTITIES_SENSOR_RESPONSE, w)) return;
  }

  // 14. Button: Aquarium Demo
  encodeListEntitiesButton(w, keyAquariumDemo_, "aquarium_demo",
                           "Aquarium Demo", "mdi:fish");
  if (!queueFrame(c, MSG_LIST_ENTITIES_BUTTON_RESPONSE, w)) return;

  // 15. Button: Restart
  encodeListEntitiesButton(w, keyRestart_, "restart", "Restart", "", "restart",
                           ENTITY_CATEGORY_CONFIG);
  if (!queueFrame(c, MSG_LIST_ENTITIES_BUTTON_RESPONSE, w)) return;

  queueEmptyFrame(c, MSG_LIST_ENTITIES_DONE_RESPONSE);
}

void ESPHomeServer::handleSubscribeStates(ClientSlot& c, uint32_t nowMs) {
  c.subscribed = true;
  if (!backend_) {
    return;
  }
  ESPHomeDeviceMetadata meta = backend_->getMetadata();
  ESPHomeSnapshot snap = backend_->getSnapshot();
  bool hasImages = !backend_->getImageNames().empty();
  sendAllStates(c, meta, snap, hasImages, nowMs);
}

void ESPHomeServer::sendAllStates(ClientSlot& c,
                                  const ESPHomeDeviceMetadata& meta,
                                  const ESPHomeSnapshot& snap, bool hasImages,
                                  uint32_t nowMs) {
  ProtoWriter w;

  encodeLightState(w, keyDisplay_, snap.power,
                   static_cast<float>(snap.brightness) / 255.0f,
                   COLOR_MODE_BRIGHTNESS, computeLightEffect(snap));
  if (!queueFrame(c, MSG_LIGHT_STATE_RESPONSE, w)) return;

  encodeSelectState(w, keyMode_, snap.modeName, snap.modeName.empty());
  if (!queueFrame(c, MSG_SELECT_STATE_RESPONSE, w)) return;

  encodeSelectState(w, keyEffect_, snap.effectName, snap.effectName.empty());
  if (!queueFrame(c, MSG_SELECT_STATE_RESPONSE, w)) return;

  if (hasImages) {
    encodeSelectState(w, keyImage_, snap.imageName, snap.imageName.empty());
    if (!queueFrame(c, MSG_SELECT_STATE_RESPONSE, w)) return;
  }

  encodeTextState(w, keyDisplayText_, snap.textPayload, false);
  if (!queueFrame(c, MSG_TEXT_STATE_RESPONSE, w)) return;

  encodeSelectState(w, keyTextSize_, snap.textSize, snap.textSize.empty());
  if (!queueFrame(c, MSG_SELECT_STATE_RESPONSE, w)) return;

  if (meta.luxSupported) {
    encodeSwitchState(w, keyAutoBrightness_, snap.autobrightness);
    if (!queueFrame(c, MSG_SWITCH_STATE_RESPONSE, w)) return;

    encodeSwitchState(w, keyDarkAutoPower_, snap.darkAutoPower);
    if (!queueFrame(c, MSG_SWITCH_STATE_RESPONSE, w)) return;
  }

  encodeSwitchState(w, keyShowTextAuto_, snap.showTextOnUpdate);
  if (!queueFrame(c, MSG_SWITCH_STATE_RESPONSE, w)) return;

  encodeSensorState(w, keyTemperature_, snap.temperatureC, !snap.hasTemperature);
  if (!queueFrame(c, MSG_SENSOR_STATE_RESPONSE, w)) return;

  encodeSensorState(w, keyHumidity_, snap.humidityPct, !snap.hasHumidity);
  if (!queueFrame(c, MSG_SENSOR_STATE_RESPONSE, w)) return;

  encodeSensorState(w, keyCo2_, static_cast<float>(snap.co2Ppm), !snap.hasCo2);
  if (!queueFrame(c, MSG_SENSOR_STATE_RESPONSE, w)) return;

  if (meta.luxSupported) {
    encodeSensorState(w, keyAmbientLight_, snap.lux, !snap.hasLux);
    if (!queueFrame(c, MSG_SENSOR_STATE_RESPONSE, w)) return;
  }

  c.lastSent = snap;
  c.lastSensorPushMs = nowMs;
}

void ESPHomeServer::pushStateDiffs(uint32_t nowMs) {
  if (!backend_) {
    return;
  }
  bool anySubscribed = false;
  for (const auto& c : clients_) {
    if (c.fd >= 0 && c.subscribed) {
      anySubscribed = true;
      break;
    }
  }
  if (!anySubscribed) {
    return;
  }

  ESPHomeDeviceMetadata meta = backend_->getMetadata();
  ESPHomeSnapshot snap = backend_->getSnapshot();
  bool hasImages = !backend_->getImageNames().empty();
  std::string lightEffect = computeLightEffect(snap);

  ProtoWriter w;

  for (auto& c : clients_) {
    if (c.fd < 0 || !c.subscribed) {
      continue;
    }
    ESPHomeSnapshot& prev = c.lastSent;
    std::string prevLightEffect = computeLightEffect(prev);

    if (snap.power != prev.power || snap.brightness != prev.brightness ||
        lightEffect != prevLightEffect) {
      encodeLightState(w, keyDisplay_, snap.power,
                       static_cast<float>(snap.brightness) / 255.0f,
                       COLOR_MODE_BRIGHTNESS, lightEffect);
      if (!queueFrame(c, MSG_LIGHT_STATE_RESPONSE, w)) continue;
      prev.power = snap.power;
      prev.brightness = snap.brightness;
    }

    if (snap.modeName != prev.modeName) {
      encodeSelectState(w, keyMode_, snap.modeName, snap.modeName.empty());
      if (!queueFrame(c, MSG_SELECT_STATE_RESPONSE, w)) continue;
      prev.modeName = snap.modeName;
    }

    if (snap.effectName != prev.effectName) {
      encodeSelectState(w, keyEffect_, snap.effectName, snap.effectName.empty());
      if (!queueFrame(c, MSG_SELECT_STATE_RESPONSE, w)) continue;
      prev.effectName = snap.effectName;
    }

    if (hasImages && snap.imageName != prev.imageName) {
      encodeSelectState(w, keyImage_, snap.imageName, snap.imageName.empty());
      if (!queueFrame(c, MSG_SELECT_STATE_RESPONSE, w)) continue;
      prev.imageName = snap.imageName;
    }

    if (snap.textPayload != prev.textPayload) {
      encodeTextState(w, keyDisplayText_, snap.textPayload, false);
      if (!queueFrame(c, MSG_TEXT_STATE_RESPONSE, w)) continue;
      prev.textPayload = snap.textPayload;
    }

    if (snap.textSize != prev.textSize) {
      encodeSelectState(w, keyTextSize_, snap.textSize, snap.textSize.empty());
      if (!queueFrame(c, MSG_SELECT_STATE_RESPONSE, w)) continue;
      prev.textSize = snap.textSize;
    }

    if (meta.luxSupported && snap.autobrightness != prev.autobrightness) {
      encodeSwitchState(w, keyAutoBrightness_, snap.autobrightness);
      if (!queueFrame(c, MSG_SWITCH_STATE_RESPONSE, w)) continue;
      prev.autobrightness = snap.autobrightness;
    }

    if (meta.luxSupported && snap.darkAutoPower != prev.darkAutoPower) {
      encodeSwitchState(w, keyDarkAutoPower_, snap.darkAutoPower);
      if (!queueFrame(c, MSG_SWITCH_STATE_RESPONSE, w)) continue;
      prev.darkAutoPower = snap.darkAutoPower;
    }

    if (snap.showTextOnUpdate != prev.showTextOnUpdate) {
      encodeSwitchState(w, keyShowTextAuto_, snap.showTextOnUpdate);
      if (!queueFrame(c, MSG_SWITCH_STATE_RESPONSE, w)) continue;
      prev.showTextOnUpdate = snap.showTextOnUpdate;
    }

    const bool sensorWindowElapsed =
        (nowMs - c.lastSensorPushMs >= sensorPushIntervalMs_);
    bool pushedSensor = false;

    if (snap.hasTemperature != prev.hasTemperature ||
        (sensorWindowElapsed && snap.hasTemperature &&
         std::fabs(snap.temperatureC - prev.temperatureC) >= 0.1f)) {
      encodeSensorState(w, keyTemperature_, snap.temperatureC,
                        !snap.hasTemperature);
      if (!queueFrame(c, MSG_SENSOR_STATE_RESPONSE, w)) continue;
      prev.hasTemperature = snap.hasTemperature;
      prev.temperatureC = snap.temperatureC;
      pushedSensor = true;
    }

    if (snap.hasHumidity != prev.hasHumidity ||
        (sensorWindowElapsed && snap.hasHumidity &&
         std::fabs(snap.humidityPct - prev.humidityPct) >= 1.0f)) {
      encodeSensorState(w, keyHumidity_, snap.humidityPct, !snap.hasHumidity);
      if (!queueFrame(c, MSG_SENSOR_STATE_RESPONSE, w)) continue;
      prev.hasHumidity = snap.hasHumidity;
      prev.humidityPct = snap.humidityPct;
      pushedSensor = true;
    }

    if (snap.hasCo2 != prev.hasCo2 ||
        (sensorWindowElapsed && snap.hasCo2 &&
         std::abs(snap.co2Ppm - prev.co2Ppm) >= 5)) {
      encodeSensorState(w, keyCo2_, static_cast<float>(snap.co2Ppm),
                        !snap.hasCo2);
      if (!queueFrame(c, MSG_SENSOR_STATE_RESPONSE, w)) continue;
      prev.hasCo2 = snap.hasCo2;
      prev.co2Ppm = snap.co2Ppm;
      pushedSensor = true;
    }

    if (meta.luxSupported &&
        (snap.hasLux != prev.hasLux ||
         (sensorWindowElapsed && snap.hasLux &&
          std::fabs(snap.lux - prev.lux) >= 1.0f))) {
      encodeSensorState(w, keyAmbientLight_, snap.lux, !snap.hasLux);
      if (!queueFrame(c, MSG_SENSOR_STATE_RESPONSE, w)) continue;
      prev.hasLux = snap.hasLux;
      prev.lux = snap.lux;
      pushedSensor = true;
    }

    if (pushedSensor) {
      c.lastSensorPushMs = nowMs;
    }
  }
}

void ESPHomeServer::handleLightCommand(const uint8_t* payload, size_t len) {
  if (!backend_) return;
  LightCommandMsg cmd;
  if (!decodeLightCommand(payload, len, cmd) || cmd.key != keyDisplay_) {
    return;
  }

  uint8_t bri255 = 0;
  if (cmd.hasBrightness) {
    float clamped = cmd.brightness;
    if (clamped < 0.0f) clamped = 0.0f;
    if (clamped > 1.0f) clamped = 1.0f;
    bri255 = static_cast<uint8_t>(std::lround(clamped * 255.0f));
  }

  backend_->setLight(cmd.hasState, cmd.state, cmd.hasBrightness, bri255,
                     cmd.hasEffect, cmd.effect);
  forceStatePoll_ = true;
}

void ESPHomeServer::handleSwitchCommand(const uint8_t* payload, size_t len) {
  if (!backend_) return;
  SwitchCommandMsg cmd;
  if (!decodeSwitchCommand(payload, len, cmd)) {
    return;
  }
  if (cmd.key == keyAutoBrightness_) {
    backend_->setAutoBrightness(cmd.state);
  } else if (cmd.key == keyDarkAutoPower_) {
    backend_->setDarkAutoPower(cmd.state);
  } else if (cmd.key == keyShowTextAuto_) {
    backend_->setShowTextOnUpdate(cmd.state);
  }
  forceStatePoll_ = true;
}

void ESPHomeServer::handleSelectCommand(const uint8_t* payload, size_t len) {
  if (!backend_) return;
  SelectCommandMsg cmd;
  if (!decodeSelectCommand(payload, len, cmd)) {
    return;
  }
  if (cmd.key == keyMode_) {
    backend_->setMode(cmd.state);
  } else if (cmd.key == keyEffect_) {
    backend_->setEffect(cmd.state);
  } else if (cmd.key == keyImage_) {
    backend_->setImage(cmd.state);
  } else if (cmd.key == keyTextSize_) {
    backend_->setTextSize(cmd.state);
  }
  forceStatePoll_ = true;
}

void ESPHomeServer::handleTextCommand(const uint8_t* payload, size_t len) {
  if (!backend_) return;
  TextCommandMsg cmd;
  if (!decodeTextCommand(payload, len, cmd)) {
    return;
  }
  if (cmd.key == keyDisplayText_) {
    backend_->setText(cmd.state);
  }
  forceStatePoll_ = true;
}

void ESPHomeServer::handleButtonCommand(const uint8_t* payload, size_t len) {
  if (!backend_) return;
  ButtonCommandMsg cmd;
  if (!decodeButtonCommand(payload, len, cmd)) {
    return;
  }
  if (cmd.key == keyAquariumDemo_) {
    backend_->triggerAquariumDemo();
  } else if (cmd.key == keyRestart_) {
    backend_->triggerRestart();
  }
  forceStatePoll_ = true;
}

}  // namespace esphome_api
