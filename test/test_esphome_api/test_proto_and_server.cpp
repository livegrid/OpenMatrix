#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

#include <cassert>
#include <cmath>
#include <cstring>
#include <iostream>
#include <string>
#include <vector>

#include "ESPHomeProto.h"
#include "ESPHomeServer.h"

using namespace esphome_api;

namespace {

int connectLocalhost(uint16_t port) {
  int fd = ::socket(AF_INET, SOCK_STREAM, 0);
  assert(fd >= 0);
  sockaddr_in addr{};
  addr.sin_family = AF_INET;
  addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  addr.sin_port = htons(port);
  int rc = ::connect(fd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr));
  assert(rc == 0);
  return fd;
}

void sendAll(int fd, const std::vector<uint8_t>& bytes) {
  size_t off = 0;
  while (off < bytes.size()) {
    ssize_t n = ::send(fd, bytes.data() + off, bytes.size() - off, 0);
    assert(n > 0);
    off += static_cast<size_t>(n);
  }
}

bool recvOneFrame(int fd, ESPHomeServer& srv, uint32_t& nowMs, uint32_t& msgType,
                  std::vector<uint8_t>& outPayload,
                  std::vector<uint8_t>& rxAcc) {
  for (int iter = 0; iter < 100; ++iter) {
    uint32_t parsedType = 0;
    const uint8_t* ptr = nullptr;
    size_t plen = 0;
    size_t consumed = 0;
    auto res =
        parseFrame(rxAcc.data(), rxAcc.size(), parsedType, ptr, plen, consumed);
    if (res == FrameParseResult::OK) {
      msgType = parsedType;
      outPayload.assign(ptr, ptr + plen);
      rxAcc.erase(rxAcc.begin(), rxAcc.begin() + consumed);
      return true;
    }
    assert(res == FrameParseResult::INCOMPLETE);
    srv.loop(nowMs);
    uint8_t tmp[512];
    ssize_t n = ::recv(fd, tmp, sizeof(tmp), MSG_DONTWAIT);
    if (n > 0) {
      rxAcc.insert(rxAcc.end(), tmp, tmp + n);
    } else {
      usleep(1000);
      nowMs += 1;
    }
  }
  return false;
}

class TestBackend : public ESPHomeBackend {
 public:
  ESPHomeDeviceMetadata meta;
  ESPHomeSnapshot snap;
  std::vector<std::string> effects = {"Noise", "Snake", "Flock",
                                      "Game of Life", "LSystem"};
  std::vector<std::string> images = {"Hut.gif", "Underwater.gif"};
  int demoTriggers = 0;
  int restartTriggers = 0;
  size_t lastClientCount = 0;

  TestBackend() {
    meta.name = "livegrid-a1b2c3";
    meta.friendlyName = "Livegrid";
    meta.macAddress = "AA:BB:CC:DD:EE:FF";
    meta.model = "Livegrid 78x78";
    meta.manufacturer = "Livegrid";
    meta.projectName = "Livegrid.OpenMatrix 78x78";
    meta.projectVersion = "2.4.2";
    meta.esphomeVersion = "2025.5.0";
    meta.compilationTime = "Dec 16 2026";
    meta.webserverPort = 80;
    meta.luxSupported = true;

    snap.power = true;
    snap.brightness = 128;
    snap.autobrightness = true;
    snap.darkAutoPower = false;
    snap.showTextOnUpdate = false;
    snap.modeName = "Aquarium";
    snap.effectName = "Noise";
    snap.imageName = "Hut.gif";
    snap.textPayload = "Hello";
    snap.textSize = "Medium";
    snap.hasTemperature = true;
    snap.temperatureC = 22.5f;
    snap.hasHumidity = true;
    snap.humidityPct = 45.0f;
    snap.hasCo2 = true;
    snap.co2Ppm = 650;
    snap.hasLux = true;
    snap.lux = 180.0f;
  }

  ESPHomeDeviceMetadata getMetadata() override { return meta; }
  ESPHomeSnapshot getSnapshot() override { return snap; }
  std::vector<std::string> getEffectNames() override { return effects; }
  std::vector<std::string> getImageNames() override { return images; }

  void setLight(bool hasState, bool state, bool hasBrightness,
                uint8_t brightness, bool hasEffect,
                const std::string& effect) override {
    if (hasState) snap.power = state;
    if (hasBrightness) {
      snap.brightness = brightness;
      snap.autobrightness = false;
    }
    if (hasEffect) {
      if (effect == "Aquarium" || effect == "Image" || effect == "Text" ||
          effect == "DMX") {
        snap.modeName = effect;
      } else {
        snap.modeName = "Effect";
        snap.effectName = effect;
      }
    }
  }
  void setMode(const std::string& modeName) override {
    snap.modeName = modeName;
  }
  void setEffect(const std::string& effectName) override {
    snap.modeName = "Effect";
    snap.effectName = effectName;
  }
  void setImage(const std::string& imageName) override {
    snap.modeName = "Image";
    snap.imageName = imageName;
  }
  void setText(const std::string& text) override {
    snap.textPayload = text;
    if (snap.showTextOnUpdate) snap.modeName = "Text";
  }
  void setTextSize(const std::string& sizeName) override {
    snap.textSize = sizeName;
  }
  void setAutoBrightness(bool enabled) override {
    snap.autobrightness = enabled;
  }
  void setDarkAutoPower(bool enabled) override {
    snap.darkAutoPower = enabled;
  }
  void setShowTextOnUpdate(bool enabled) override {
    snap.showTextOnUpdate = enabled;
  }
  void triggerAquariumDemo() override { ++demoTriggers; }
  void triggerRestart() override { ++restartTriggers; }
  void onClientCountChanged(size_t count) override { lastClientCount = count; }
};

void testFrameCodec() {
  // Multi-byte varint length (> 127 bytes) + round-trip
  std::vector<uint8_t> bigPayload(200, 0x5A);
  std::vector<uint8_t> framed;
  encodeFrame(MSG_TEXT_STATE_RESPONSE, bigPayload, framed);

  // Incomplete slice
  uint32_t msgType = 0;
  const uint8_t* ptr = nullptr;
  size_t plen = 0;
  size_t consumed = 0;
  assert(parseFrame(framed.data(), 2, msgType, ptr, plen, consumed) ==
         FrameParseResult::INCOMPLETE);
  assert(parseFrame(framed.data(), framed.size() - 1, msgType, ptr, plen,
                    consumed) == FrameParseResult::INCOMPLETE);

  // Complete parse
  assert(parseFrame(framed.data(), framed.size(), msgType, ptr, plen,
                    consumed) == FrameParseResult::OK);
  assert(msgType == MSG_TEXT_STATE_RESPONSE);
  assert(plen == 200);
  assert(consumed == framed.size());
  assert(std::memcmp(ptr, bigPayload.data(), 200) == 0);

  // Invalid preamble (Noise 0x01)
  uint8_t noisePreamble[] = {0x01, 0x00, 0x01};
  assert(parseFrame(noisePreamble, sizeof(noisePreamble), msgType, ptr, plen,
                    consumed) == FrameParseResult::PROTOCOL_ERROR);

  // Oversized varint (>4 bytes)
  uint8_t badVarint[] = {0x00, 0x80, 0x80, 0x80, 0x80, 0x01, 0x01};
  assert(parseFrame(badVarint, sizeof(badVarint), msgType, ptr, plen,
                    consumed) == FrameParseResult::PROTOCOL_ERROR);

  // Oversized frame length (> MAX_INCOMING_FRAME_SIZE)
  std::vector<uint8_t> hugePayload(MAX_INCOMING_FRAME_SIZE + 10, 0x01);
  std::vector<uint8_t> hugeFramed;
  encodeFrame(1, hugePayload, hugeFramed);
  assert(parseFrame(hugeFramed.data(), hugeFramed.size(), msgType, ptr, plen,
                    consumed) == FrameParseResult::PROTOCOL_ERROR);
}

void testProtoCodec() {
  ProtoWriter w;
  w.writeStringField(1, "hello");
  w.writeInt32Field(2, -42);
  w.writeFixed32Field(3, 0x12345678u);
  w.writeFloatField(4, 23.75f);
  uint32_t packed[] = {1, 3, 150};
  w.writePackedVarintField(5, packed, 3);
  w.writeBoolField(6, true);

  ProtoReader r(w.data().data(), w.data().size());
  uint32_t field = 0;
  uint8_t wire = 0;
  std::string s;
  uint64_t uv = 0;
  uint32_t f32 = 0;
  float fl = 0.0f;
  bool b = false;

  assert(r.nextField(field, wire) && field == 1 && wire == WIRE_LENGTH_DELIMITED);
  assert(r.readString(s) && s == "hello");
  assert(r.nextField(field, wire) && field == 2 && wire == WIRE_VARINT);
  assert(r.readVarint(uv) && static_cast<int32_t>(uv) == -42);
  assert(r.nextField(field, wire) && field == 3 && wire == WIRE_32BIT);
  assert(r.readFixed32(f32) && f32 == 0x12345678u);
  assert(r.nextField(field, wire) && field == 4 && wire == WIRE_32BIT);
  assert(r.readFloat(fl) && std::fabs(fl - 23.75f) < 1e-6f);
  assert(r.nextField(field, wire) && field == 5 && wire == WIRE_LENGTH_DELIMITED);
  assert(r.skipField(wire));
  assert(r.nextField(field, wire) && field == 6 && wire == WIRE_VARINT);
  assert(r.readBool(b) && b == true);
  assert(!r.nextField(field, wire) && !r.hasError());

  // Command decode tests
  ProtoWriter cw;
  cw.writeFixed32Field(1, fnv1a32("display"), true);
  cw.writeBoolField(2, true);
  cw.writeBoolField(3, false);
  cw.writeBoolField(4, true);
  cw.writeFloatField(5, 0.75f);
  cw.writeBoolField(18, true);
  cw.writeStringField(19, "Flock");
  LightCommandMsg lcmd;
  assert(decodeLightCommand(cw.data().data(), cw.data().size(), lcmd));
  assert(lcmd.key == fnv1a32("display"));
  assert(lcmd.hasState && !lcmd.state);
  assert(lcmd.hasBrightness && std::fabs(lcmd.brightness - 0.75f) < 1e-6f);
  assert(lcmd.hasEffect && lcmd.effect == "Flock");
}

void testServerHandshakeAndFlow() {
  TestBackend backend;
  ESPHomeServer srv(&backend);
  srv.setStatePollIntervalMs(10);
  srv.setSensorPushIntervalMs(5000);
  assert(srv.begin(0));
  uint16_t port = srv.getBoundPort();
  assert(port > 0);

  uint32_t nowMs = 1000;
  int fd = connectLocalhost(port);
  srv.loop(nowMs);
  assert(srv.getConnectedClientCount() == 1);

  // Send HelloRequest + AuthRequest back-to-back
  ProtoWriter hw;
  hw.writeStringField(1, "TestClient");
  hw.writeUint32Field(2, 1);
  hw.writeUint32Field(3, 10);
  std::vector<uint8_t> tx;
  encodeFrame(MSG_HELLO_REQUEST, hw.data(), tx);
  ProtoWriter aw;
  aw.writeStringField(1, "");
  encodeFrame(MSG_AUTH_REQUEST, aw.data(), tx);
  sendAll(fd, tx);

  std::vector<uint8_t> rxAcc, payload;
  uint32_t mt = 0;

  assert(recvOneFrame(fd, srv, nowMs, mt, payload, rxAcc));
  assert(mt == MSG_HELLO_RESPONSE);
  assert(backend.lastClientCount == 1);

  assert(recvOneFrame(fd, srv, nowMs, mt, payload, rxAcc));
  assert(mt == MSG_AUTH_RESPONSE);

  // DeviceInfoRequest
  tx.clear();
  encodeFrame(MSG_DEVICE_INFO_REQUEST, nullptr, 0, tx);
  sendAll(fd, tx);
  assert(recvOneFrame(fd, srv, nowMs, mt, payload, rxAcc));
  assert(mt == MSG_DEVICE_INFO_RESPONSE);

  // ListEntitiesRequest -> expect 15 entities + ListEntitiesDone
  tx.clear();
  encodeFrame(MSG_LIST_ENTITIES_REQUEST, nullptr, 0, tx);
  sendAll(fd, tx);
  int entityCount = 0;
  bool gotDone = false;
  for (int i = 0; i < 30; ++i) {
    assert(recvOneFrame(fd, srv, nowMs, mt, payload, rxAcc));
    if (mt == MSG_LIST_ENTITIES_DONE_RESPONSE) {
      gotDone = true;
      break;
    }
    ++entityCount;
  }
  assert(gotDone && entityCount == 15);

  // SubscribeStatesRequest -> expect 13 initial state frames
  tx.clear();
  encodeFrame(MSG_SUBSCRIBE_STATES_REQUEST, nullptr, 0, tx);
  sendAll(fd, tx);
  for (int i = 0; i < 13; ++i) {
    assert(recvOneFrame(fd, srv, nowMs, mt, payload, rxAcc));
  }

  // Send LightCommandRequest (brightness 50% -> disables autobrightness)
  ProtoWriter lcw;
  lcw.writeFixed32Field(1, fnv1a32("display"), true);
  lcw.writeBoolField(2, true);
  lcw.writeBoolField(3, true);
  lcw.writeBoolField(4, true);
  lcw.writeFloatField(5, 0.5f);
  lcw.writeBoolField(18, true);
  lcw.writeStringField(19, "Snake");
  tx.clear();
  encodeFrame(MSG_LIGHT_COMMAND_REQUEST, lcw.data(), tx);
  sendAll(fd, tx);

  // Should receive LightStateResponse, SelectStateResponse(Mode), SelectStateResponse(Effect), SwitchStateResponse(AutoBrightness)
  bool sawLight = false, sawSwitch = false;
  for (int i = 0; i < 4; ++i) {
    assert(recvOneFrame(fd, srv, nowMs, mt, payload, rxAcc));
    if (mt == MSG_LIGHT_STATE_RESPONSE) sawLight = true;
    if (mt == MSG_SWITCH_STATE_RESPONSE) sawSwitch = true;
  }
  assert(sawLight && sawSwitch);
  assert(backend.snap.brightness == 128);
  assert(!backend.snap.autobrightness);
  assert(backend.snap.modeName == "Effect");
  assert(backend.snap.effectName == "Snake");

  // Button command
  ProtoWriter bcw;
  bcw.writeFixed32Field(1, fnv1a32("aquarium_demo"), true);
  tx.clear();
  encodeFrame(MSG_BUTTON_COMMAND_REQUEST, bcw.data(), tx);
  sendAll(fd, tx);
  nowMs += 20;
  srv.loop(nowMs);
  assert(backend.demoTriggers == 1);

  // Sensor throttling: small delta (<0.1C) or before 5000ms should NOT push
  backend.snap.temperatureC = 22.9f;
  nowMs += 1000;
  srv.loop(nowMs);
  uint8_t probe[16];
  assert(::recv(fd, probe, sizeof(probe), MSG_DONTWAIT) < 0);

  // After 5000ms elapsed with >=0.1C delta -> pushes SensorStateResponse
  nowMs += 4500;
  assert(recvOneFrame(fd, srv, nowMs, mt, payload, rxAcc));
  assert(mt == MSG_SENSOR_STATE_RESPONSE);

  // Keepalive: idle 60s -> PingRequest
  nowMs += 60000;
  assert(recvOneFrame(fd, srv, nowMs, mt, payload, rxAcc));
  assert(mt == MSG_PING_REQUEST);

  // Do not reply for 30s -> client disconnected
  nowMs += 30001;
  srv.loop(nowMs);
  assert(srv.getConnectedClientCount() == 0);
  assert(backend.lastClientCount == 0);
  ::close(fd);

  // Handshake timeout check
  int fd2 = connectLocalhost(port);
  srv.loop(nowMs);
  assert(srv.getConnectedClientCount() == 1);
  nowMs += 10001;
  srv.loop(nowMs);
  assert(srv.getConnectedClientCount() == 0);
  ::close(fd2);

  // Graceful DisconnectRequest -> DisconnectResponse
  int fd3 = connectLocalhost(port);
  srv.loop(nowMs);
  tx.clear();
  encodeFrame(MSG_HELLO_REQUEST, hw.data(), tx);
  encodeFrame(MSG_DISCONNECT_REQUEST, nullptr, 0, tx);
  sendAll(fd3, tx);
  assert(recvOneFrame(fd3, srv, nowMs, mt, payload, rxAcc));
  assert(mt == MSG_HELLO_RESPONSE);
  assert(recvOneFrame(fd3, srv, nowMs, mt, payload, rxAcc));
  assert(mt == MSG_DISCONNECT_RESPONSE);
  srv.loop(nowMs);
  assert(srv.getConnectedClientCount() == 0);
  ::close(fd3);

  srv.stop();
  assert(!srv.isRunning());
}

}  // namespace

int main() {
  testFrameCodec();
  testProtoCodec();
  testServerHandshakeAndFlow();
  std::cout << "All ESPHomeProto & ESPHomeServer unit tests passed!" << std::endl;
  return 0;
}
