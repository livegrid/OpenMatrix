#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace esphome_api {

// Plaintext ESPHome frame constants (matches aioesphomeapi plain_text.py).
constexpr uint8_t FRAME_PREAMBLE_PLAINTEXT = 0x00;
constexpr size_t MAX_VARUINT_BYTES = 4;
constexpr size_t MAX_INCOMING_FRAME_SIZE = 1024;

// ESPHome Native API message IDs from esphome/components/api/api.proto.
enum MessageType : uint32_t {
  MSG_HELLO_REQUEST = 1,
  MSG_HELLO_RESPONSE = 2,
  MSG_AUTH_REQUEST = 3,
  MSG_AUTH_RESPONSE = 4,
  MSG_DISCONNECT_REQUEST = 5,
  MSG_DISCONNECT_RESPONSE = 6,
  MSG_PING_REQUEST = 7,
  MSG_PING_RESPONSE = 8,
  MSG_DEVICE_INFO_REQUEST = 9,
  MSG_DEVICE_INFO_RESPONSE = 10,
  MSG_LIST_ENTITIES_REQUEST = 11,
  MSG_LIST_ENTITIES_LIGHT_RESPONSE = 15,
  MSG_LIST_ENTITIES_SENSOR_RESPONSE = 16,
  MSG_LIST_ENTITIES_SWITCH_RESPONSE = 17,
  MSG_LIST_ENTITIES_DONE_RESPONSE = 19,
  MSG_SUBSCRIBE_STATES_REQUEST = 20,
  MSG_LIGHT_STATE_RESPONSE = 24,
  MSG_SENSOR_STATE_RESPONSE = 25,
  MSG_SWITCH_STATE_RESPONSE = 26,
  MSG_SUBSCRIBE_LOGS_REQUEST = 28,
  MSG_LIGHT_COMMAND_REQUEST = 32,
  MSG_SWITCH_COMMAND_REQUEST = 33,
  MSG_SUBSCRIBE_HA_SERVICES_REQUEST = 34,
  MSG_SUBSCRIBE_HA_STATES_REQUEST = 38,
  MSG_LIST_ENTITIES_SELECT_RESPONSE = 52,
  MSG_SELECT_STATE_RESPONSE = 53,
  MSG_SELECT_COMMAND_REQUEST = 54,
  MSG_LIST_ENTITIES_BUTTON_RESPONSE = 61,
  MSG_BUTTON_COMMAND_REQUEST = 62,
  MSG_LIST_ENTITIES_TEXT_RESPONSE = 97,
  MSG_TEXT_STATE_RESPONSE = 98,
  MSG_TEXT_COMMAND_REQUEST = 99,
};

enum EntityCategory : uint32_t {
  ENTITY_CATEGORY_NONE = 0,
  ENTITY_CATEGORY_CONFIG = 1,
  ENTITY_CATEGORY_DIAGNOSTIC = 2,
};

enum ColorMode : uint32_t {
  COLOR_MODE_UNKNOWN = 0,
  COLOR_MODE_ON_OFF = 1,
  COLOR_MODE_LEGACY_BRIGHTNESS = 2,
  COLOR_MODE_BRIGHTNESS = 3,
};

enum SensorStateClass : uint32_t {
  STATE_CLASS_NONE = 0,
  STATE_CLASS_MEASUREMENT = 1,
  STATE_CLASS_TOTAL_INCREASING = 2,
  STATE_CLASS_TOTAL = 3,
  STATE_CLASS_MEASUREMENT_ANGLE = 4,
};

enum TextMode : uint32_t {
  TEXT_MODE_TEXT = 0,
  TEXT_MODE_PASSWORD = 1,
};

enum WireType : uint8_t {
  WIRE_VARINT = 0,
  WIRE_64BIT = 1,
  WIRE_LENGTH_DELIMITED = 2,
  WIRE_32BIT = 5,
};

enum class FrameParseResult {
  OK,
  INCOMPLETE,
  PROTOCOL_ERROR,
};

uint32_t fnv1a32(const char* str);

// Appends a framed plaintext packet to `out`.
void encodeFrame(uint32_t msgType, const uint8_t* payload, size_t len,
                 std::vector<uint8_t>& out);

inline void encodeFrame(uint32_t msgType, const std::vector<uint8_t>& payload,
                        std::vector<uint8_t>& out) {
  encodeFrame(msgType, payload.data(), payload.size(), out);
}

// Attempts to parse one plaintext frame from `data[0..len)`.
// On OK, sets `msgType`, `payload`, `payloadLen`, and `bytesConsumed`.
FrameParseResult parseFrame(const uint8_t* data, size_t len, uint32_t& msgType,
                            const uint8_t*& payload, size_t& payloadLen,
                            size_t& bytesConsumed);

class ProtoWriter {
 public:
  void clear() { buf_.clear(); }
  const std::vector<uint8_t>& data() const { return buf_; }
  std::vector<uint8_t>& buffer() { return buf_; }

  void writeVarint(uint64_t v);
  void writeTag(uint32_t fieldNum, uint8_t wireType);
  void writeUint32Field(uint32_t fieldNum, uint32_t v, bool force = false);
  void writeInt32Field(uint32_t fieldNum, int32_t v, bool force = false);
  void writeBoolField(uint32_t fieldNum, bool v, bool force = false);
  void writeFixed32Field(uint32_t fieldNum, uint32_t v, bool force = true);
  void writeFloatField(uint32_t fieldNum, float v, bool force = false);
  void writeStringField(uint32_t fieldNum, const std::string& s);
  void writeStringField(uint32_t fieldNum, const char* s);
  void writePackedVarintField(uint32_t fieldNum, const uint32_t* vals,
                              size_t count);

 private:
  std::vector<uint8_t> buf_;
};

class ProtoReader {
 public:
  ProtoReader(const uint8_t* data, size_t len)
      : data_(data), len_(len), pos_(0), error_(false) {}

  bool hasError() const { return error_; }
  bool eof() const { return pos_ >= len_; }

  bool nextField(uint32_t& fieldNum, uint8_t& wireType);
  bool readVarint(uint64_t& out);
  bool readUint32(uint32_t& out);
  bool readBool(bool& out);
  bool readFixed32(uint32_t& out);
  bool readFloat(float& out);
  bool readString(std::string& out);
  bool skipField(uint8_t wireType);

 private:
  const uint8_t* data_;
  size_t len_;
  size_t pos_;
  bool error_;
};

// Decoded incoming requests.
struct HelloRequestMsg {
  std::string clientInfo;
  uint32_t apiVersionMajor = 0;
  uint32_t apiVersionMinor = 0;
};

struct LightCommandMsg {
  uint32_t key = 0;
  bool hasState = false;
  bool state = false;
  bool hasBrightness = false;
  float brightness = 0.0f;
  bool hasEffect = false;
  std::string effect;
};

struct SwitchCommandMsg {
  uint32_t key = 0;
  bool state = false;
};

struct SelectCommandMsg {
  uint32_t key = 0;
  std::string state;
};

struct TextCommandMsg {
  uint32_t key = 0;
  std::string state;
};

struct ButtonCommandMsg {
  uint32_t key = 0;
};

bool decodeHelloRequest(const uint8_t* data, size_t len, HelloRequestMsg& out);
bool decodeLightCommand(const uint8_t* data, size_t len, LightCommandMsg& out);
bool decodeSwitchCommand(const uint8_t* data, size_t len, SwitchCommandMsg& out);
bool decodeSelectCommand(const uint8_t* data, size_t len, SelectCommandMsg& out);
bool decodeTextCommand(const uint8_t* data, size_t len, TextCommandMsg& out);
bool decodeButtonCommand(const uint8_t* data, size_t len, ButtonCommandMsg& out);

// Outgoing response encoders (encode payload into `writer`).
void encodeHelloResponse(ProtoWriter& w, uint32_t major, uint32_t minor,
                         const std::string& serverInfo,
                         const std::string& name);

void encodeAuthResponse(ProtoWriter& w, bool invalidPassword = false);

struct DeviceInfoMsg {
  bool usesPassword = false;
  std::string name;
  std::string macAddress;
  std::string esphomeVersion;
  std::string compilationTime;
  std::string model;
  std::string projectName;
  std::string projectVersion;
  uint32_t webserverPort = 0;
  std::string manufacturer;
  std::string friendlyName;
};

void encodeDeviceInfoResponse(ProtoWriter& w, const DeviceInfoMsg& info);

void encodeListEntitiesLight(ProtoWriter& w, uint32_t key,
                             const std::string& objectId,
                             const std::string& name,
                             const std::string& icon,
                             const std::vector<uint32_t>& supportedColorModes,
                             const std::vector<std::string>& effects,
                             EntityCategory category = ENTITY_CATEGORY_NONE);

void encodeLightState(ProtoWriter& w, uint32_t key, bool state,
                      float brightness, uint32_t colorMode,
                      const std::string& effect);

void encodeListEntitiesSensor(ProtoWriter& w, uint32_t key,
                              const std::string& objectId,
                              const std::string& name,
                              const std::string& icon,
                              const std::string& unitOfMeasurement,
                              int32_t accuracyDecimals,
                              const std::string& deviceClass,
                              SensorStateClass stateClass,
                              EntityCategory category = ENTITY_CATEGORY_NONE);

void encodeSensorState(ProtoWriter& w, uint32_t key, float state,
                       bool missingState);

void encodeListEntitiesSwitch(ProtoWriter& w, uint32_t key,
                              const std::string& objectId,
                              const std::string& name,
                              const std::string& icon,
                              const std::string& deviceClass = "",
                              EntityCategory category = ENTITY_CATEGORY_NONE);

void encodeSwitchState(ProtoWriter& w, uint32_t key, bool state,
                       bool missingState = false);

void encodeListEntitiesSelect(ProtoWriter& w, uint32_t key,
                              const std::string& objectId,
                              const std::string& name,
                              const std::string& icon,
                              const std::vector<std::string>& options,
                              EntityCategory category = ENTITY_CATEGORY_NONE);

void encodeSelectState(ProtoWriter& w, uint32_t key, const std::string& state,
                       bool missingState = false);

void encodeListEntitiesText(ProtoWriter& w, uint32_t key,
                            const std::string& objectId,
                            const std::string& name,
                            const std::string& icon,
                            uint32_t minLength, uint32_t maxLength,
                            TextMode mode = TEXT_MODE_TEXT,
                            EntityCategory category = ENTITY_CATEGORY_NONE);

void encodeTextState(ProtoWriter& w, uint32_t key, const std::string& state,
                     bool missingState = false);

void encodeListEntitiesButton(ProtoWriter& w, uint32_t key,
                              const std::string& objectId,
                              const std::string& name,
                              const std::string& icon,
                              const std::string& deviceClass = "",
                              EntityCategory category = ENTITY_CATEGORY_NONE);

}  // namespace esphome_api
