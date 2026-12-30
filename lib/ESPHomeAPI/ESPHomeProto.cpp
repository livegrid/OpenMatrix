#include "ESPHomeProto.h"

#include <cstring>

namespace esphome_api {

namespace {

void appendVarint(std::vector<uint8_t>& out, uint64_t v) {
  while (v >= 0x80) {
    out.push_back(static_cast<uint8_t>((v & 0x7F) | 0x80));
    v >>= 7;
  }
  out.push_back(static_cast<uint8_t>(v));
}

enum class FrameVaruintStatus {
  OK,
  INCOMPLETE,
  PROTOCOL_ERROR,
};

FrameVaruintStatus readFrameVaruint(const uint8_t* data, size_t len,
                                    size_t& pos, uint32_t& out) {
  uint32_t result = 0;
  uint32_t bitpos = 0;
  while (pos < len) {
    uint8_t val = data[pos++];
    result |= static_cast<uint32_t>(val & 0x7F) << bitpos;
    if ((val & 0x80) == 0) {
      out = result;
      return FrameVaruintStatus::OK;
    }
    bitpos += 7;
    if (bitpos >= 7 * MAX_VARUINT_BYTES) {
      return FrameVaruintStatus::PROTOCOL_ERROR;
    }
  }
  return FrameVaruintStatus::INCOMPLETE;
}

}  // namespace

uint32_t fnv1a32(const char* str) {
  uint32_t hash = 2166136261u;
  if (str) {
    for (const unsigned char* p = reinterpret_cast<const unsigned char*>(str);
         *p != '\0'; ++p) {
      hash ^= *p;
      hash *= 16777619u;
    }
  }
  return hash == 0 ? 1u : hash;
}

void encodeFrame(uint32_t msgType, const uint8_t* payload, size_t len,
                 std::vector<uint8_t>& out) {
  out.push_back(FRAME_PREAMBLE_PLAINTEXT);
  appendVarint(out, static_cast<uint64_t>(len));
  appendVarint(out, static_cast<uint64_t>(msgType));
  if (len > 0 && payload != nullptr) {
    out.insert(out.end(), payload, payload + len);
  }
}

FrameParseResult parseFrame(const uint8_t* data, size_t len, uint32_t& msgType,
                            const uint8_t*& payload, size_t& payloadLen,
                            size_t& bytesConsumed) {
  bytesConsumed = 0;
  if (len < 3) {
    return FrameParseResult::INCOMPLETE;
  }

  size_t pos = 0;
  uint32_t preamble = 0;
  auto st = readFrameVaruint(data, len, pos, preamble);
  if (st == FrameVaruintStatus::INCOMPLETE) {
    return FrameParseResult::INCOMPLETE;
  }
  if (st == FrameVaruintStatus::PROTOCOL_ERROR ||
      preamble != FRAME_PREAMBLE_PLAINTEXT) {
    return FrameParseResult::PROTOCOL_ERROR;
  }

  uint32_t length = 0;
  st = readFrameVaruint(data, len, pos, length);
  if (st == FrameVaruintStatus::INCOMPLETE) {
    return FrameParseResult::INCOMPLETE;
  }
  if (st == FrameVaruintStatus::PROTOCOL_ERROR ||
      length > MAX_INCOMING_FRAME_SIZE) {
    return FrameParseResult::PROTOCOL_ERROR;
  }

  uint32_t type = 0;
  st = readFrameVaruint(data, len, pos, type);
  if (st == FrameVaruintStatus::INCOMPLETE) {
    return FrameParseResult::INCOMPLETE;
  }
  if (st == FrameVaruintStatus::PROTOCOL_ERROR) {
    return FrameParseResult::PROTOCOL_ERROR;
  }

  if (len - pos < length) {
    return FrameParseResult::INCOMPLETE;
  }

  msgType = type;
  payload = (length > 0) ? (data + pos) : nullptr;
  payloadLen = length;
  bytesConsumed = pos + length;
  return FrameParseResult::OK;
}

void ProtoWriter::writeVarint(uint64_t v) {
  appendVarint(buf_, v);
}

void ProtoWriter::writeTag(uint32_t fieldNum, uint8_t wireType) {
  writeVarint((static_cast<uint64_t>(fieldNum) << 3) | (wireType & 0x07u));
}

void ProtoWriter::writeUint32Field(uint32_t fieldNum, uint32_t v, bool force) {
  if (v == 0 && !force) {
    return;
  }
  writeTag(fieldNum, WIRE_VARINT);
  writeVarint(v);
}

void ProtoWriter::writeInt32Field(uint32_t fieldNum, int32_t v, bool force) {
  if (v == 0 && !force) {
    return;
  }
  writeTag(fieldNum, WIRE_VARINT);
  writeVarint(static_cast<uint64_t>(static_cast<int64_t>(v)));
}

void ProtoWriter::writeBoolField(uint32_t fieldNum, bool v, bool force) {
  if (!v && !force) {
    return;
  }
  writeTag(fieldNum, WIRE_VARINT);
  buf_.push_back(v ? 1u : 0u);
}

void ProtoWriter::writeFixed32Field(uint32_t fieldNum, uint32_t v, bool force) {
  if (v == 0 && !force) {
    return;
  }
  writeTag(fieldNum, WIRE_32BIT);
  buf_.push_back(static_cast<uint8_t>(v & 0xFFu));
  buf_.push_back(static_cast<uint8_t>((v >> 8) & 0xFFu));
  buf_.push_back(static_cast<uint8_t>((v >> 16) & 0xFFu));
  buf_.push_back(static_cast<uint8_t>((v >> 24) & 0xFFu));
}

void ProtoWriter::writeFloatField(uint32_t fieldNum, float v, bool force) {
  uint32_t bits = 0;
  static_assert(sizeof(bits) == sizeof(v), "float must be 32-bit");
  std::memcpy(&bits, &v, sizeof(bits));
  if (bits == 0 && !force) {
    return;
  }
  writeFixed32Field(fieldNum, bits, true);
}

void ProtoWriter::writeStringField(uint32_t fieldNum, const std::string& s) {
  if (s.empty()) {
    return;
  }
  writeTag(fieldNum, WIRE_LENGTH_DELIMITED);
  writeVarint(s.size());
  buf_.insert(buf_.end(), s.begin(), s.end());
}

void ProtoWriter::writeStringField(uint32_t fieldNum, const char* s) {
  if (!s || s[0] == '\0') {
    return;
  }
  size_t len = std::strlen(s);
  writeTag(fieldNum, WIRE_LENGTH_DELIMITED);
  writeVarint(len);
  const uint8_t* bytes = reinterpret_cast<const uint8_t*>(s);
  buf_.insert(buf_.end(), bytes, bytes + len);
}

void ProtoWriter::writePackedVarintField(uint32_t fieldNum,
                                         const uint32_t* vals, size_t count) {
  if (!vals || count == 0) {
    return;
  }
  std::vector<uint8_t> packed;
  packed.reserve(count * 2);
  for (size_t i = 0; i < count; ++i) {
    appendVarint(packed, vals[i]);
  }
  writeTag(fieldNum, WIRE_LENGTH_DELIMITED);
  writeVarint(packed.size());
  buf_.insert(buf_.end(), packed.begin(), packed.end());
}

bool ProtoReader::nextField(uint32_t& fieldNum, uint8_t& wireType) {
  if (error_ || pos_ >= len_) {
    return false;
  }
  uint64_t tag = 0;
  if (!readVarint(tag)) {
    return false;
  }
  uint64_t fn = tag >> 3;
  if (fn == 0 || fn > 0xFFFFFFFFULL) {
    error_ = true;
    return false;
  }
  fieldNum = static_cast<uint32_t>(fn);
  wireType = static_cast<uint8_t>(tag & 0x07u);
  return true;
}

bool ProtoReader::readVarint(uint64_t& out) {
  uint64_t result = 0;
  uint32_t shift = 0;
  while (pos_ < len_) {
    uint8_t byte = data_[pos_++];
    if (shift >= 64) {
      error_ = true;
      return false;
    }
    result |= static_cast<uint64_t>(byte & 0x7Fu) << shift;
    if ((byte & 0x80u) == 0) {
      out = result;
      return true;
    }
    shift += 7;
  }
  error_ = true;
  return false;
}

bool ProtoReader::readUint32(uint32_t& out) {
  uint64_t v = 0;
  if (!readVarint(v)) {
    return false;
  }
  out = static_cast<uint32_t>(v);
  return true;
}

bool ProtoReader::readBool(bool& out) {
  uint64_t v = 0;
  if (!readVarint(v)) {
    return false;
  }
  out = (v != 0);
  return true;
}

bool ProtoReader::readFixed32(uint32_t& out) {
  if (len_ - pos_ < 4) {
    error_ = true;
    return false;
  }
  out = static_cast<uint32_t>(data_[pos_]) |
        (static_cast<uint32_t>(data_[pos_ + 1]) << 8) |
        (static_cast<uint32_t>(data_[pos_ + 2]) << 16) |
        (static_cast<uint32_t>(data_[pos_ + 3]) << 24);
  pos_ += 4;
  return true;
}

bool ProtoReader::readFloat(float& out) {
  uint32_t bits = 0;
  if (!readFixed32(bits)) {
    return false;
  }
  std::memcpy(&out, &bits, sizeof(out));
  return true;
}

bool ProtoReader::readString(std::string& out) {
  uint64_t strLen = 0;
  if (!readVarint(strLen)) {
    return false;
  }
  if (strLen > len_ - pos_) {
    error_ = true;
    return false;
  }
  out.assign(reinterpret_cast<const char*>(data_ + pos_),
             static_cast<size_t>(strLen));
  pos_ += static_cast<size_t>(strLen);
  return true;
}

bool ProtoReader::skipField(uint8_t wireType) {
  switch (wireType) {
    case WIRE_VARINT: {
      uint64_t dummy = 0;
      return readVarint(dummy);
    }
    case WIRE_64BIT:
      if (len_ - pos_ < 8) {
        error_ = true;
        return false;
      }
      pos_ += 8;
      return true;
    case WIRE_LENGTH_DELIMITED: {
      uint64_t skipLen = 0;
      if (!readVarint(skipLen)) {
        return false;
      }
      if (skipLen > len_ - pos_) {
        error_ = true;
        return false;
      }
      pos_ += static_cast<size_t>(skipLen);
      return true;
    }
    case WIRE_32BIT:
      if (len_ - pos_ < 4) {
        error_ = true;
        return false;
      }
      pos_ += 4;
      return true;
    default:
      error_ = true;
      return false;
  }
}

bool decodeHelloRequest(const uint8_t* data, size_t len, HelloRequestMsg& out) {
  ProtoReader r(data, len);
  uint32_t field = 0;
  uint8_t wire = 0;
  while (r.nextField(field, wire)) {
    if (field == 1 && wire == WIRE_LENGTH_DELIMITED) {
      if (!r.readString(out.clientInfo)) return false;
    } else if (field == 2 && wire == WIRE_VARINT) {
      if (!r.readUint32(out.apiVersionMajor)) return false;
    } else if (field == 3 && wire == WIRE_VARINT) {
      if (!r.readUint32(out.apiVersionMinor)) return false;
    } else {
      if (!r.skipField(wire)) return false;
    }
  }
  return !r.hasError();
}

bool decodeLightCommand(const uint8_t* data, size_t len, LightCommandMsg& out) {
  ProtoReader r(data, len);
  uint32_t field = 0;
  uint8_t wire = 0;
  while (r.nextField(field, wire)) {
    if (field == 1 && wire == WIRE_32BIT) {
      if (!r.readFixed32(out.key)) return false;
    } else if (field == 2 && wire == WIRE_VARINT) {
      if (!r.readBool(out.hasState)) return false;
    } else if (field == 3 && wire == WIRE_VARINT) {
      if (!r.readBool(out.state)) return false;
    } else if (field == 4 && wire == WIRE_VARINT) {
      if (!r.readBool(out.hasBrightness)) return false;
    } else if (field == 5 && wire == WIRE_32BIT) {
      if (!r.readFloat(out.brightness)) return false;
    } else if (field == 18 && wire == WIRE_VARINT) {
      if (!r.readBool(out.hasEffect)) return false;
    } else if (field == 19 && wire == WIRE_LENGTH_DELIMITED) {
      if (!r.readString(out.effect)) return false;
    } else {
      if (!r.skipField(wire)) return false;
    }
  }
  return !r.hasError();
}

bool decodeSwitchCommand(const uint8_t* data, size_t len,
                         SwitchCommandMsg& out) {
  ProtoReader r(data, len);
  uint32_t field = 0;
  uint8_t wire = 0;
  while (r.nextField(field, wire)) {
    if (field == 1 && wire == WIRE_32BIT) {
      if (!r.readFixed32(out.key)) return false;
    } else if (field == 2 && wire == WIRE_VARINT) {
      if (!r.readBool(out.state)) return false;
    } else {
      if (!r.skipField(wire)) return false;
    }
  }
  return !r.hasError();
}

bool decodeSelectCommand(const uint8_t* data, size_t len,
                         SelectCommandMsg& out) {
  ProtoReader r(data, len);
  uint32_t field = 0;
  uint8_t wire = 0;
  while (r.nextField(field, wire)) {
    if (field == 1 && wire == WIRE_32BIT) {
      if (!r.readFixed32(out.key)) return false;
    } else if (field == 2 && wire == WIRE_LENGTH_DELIMITED) {
      if (!r.readString(out.state)) return false;
    } else {
      if (!r.skipField(wire)) return false;
    }
  }
  return !r.hasError();
}

bool decodeTextCommand(const uint8_t* data, size_t len, TextCommandMsg& out) {
  ProtoReader r(data, len);
  uint32_t field = 0;
  uint8_t wire = 0;
  while (r.nextField(field, wire)) {
    if (field == 1 && wire == WIRE_32BIT) {
      if (!r.readFixed32(out.key)) return false;
    } else if (field == 2 && wire == WIRE_LENGTH_DELIMITED) {
      if (!r.readString(out.state)) return false;
    } else {
      if (!r.skipField(wire)) return false;
    }
  }
  return !r.hasError();
}

bool decodeButtonCommand(const uint8_t* data, size_t len,
                         ButtonCommandMsg& out) {
  ProtoReader r(data, len);
  uint32_t field = 0;
  uint8_t wire = 0;
  while (r.nextField(field, wire)) {
    if (field == 1 && wire == WIRE_32BIT) {
      if (!r.readFixed32(out.key)) return false;
    } else {
      if (!r.skipField(wire)) return false;
    }
  }
  return !r.hasError();
}

void encodeHelloResponse(ProtoWriter& w, uint32_t major, uint32_t minor,
                         const std::string& serverInfo,
                         const std::string& name) {
  w.clear();
  w.writeUint32Field(1, major, true);
  w.writeUint32Field(2, minor, true);
  w.writeStringField(3, serverInfo);
  w.writeStringField(4, name);
}

void encodeAuthResponse(ProtoWriter& w, bool invalidPassword) {
  w.clear();
  w.writeBoolField(1, invalidPassword);
}

void encodeDeviceInfoResponse(ProtoWriter& w, const DeviceInfoMsg& info) {
  w.clear();
  w.writeBoolField(1, info.usesPassword);
  w.writeStringField(2, info.name);
  w.writeStringField(3, info.macAddress);
  w.writeStringField(4, info.esphomeVersion);
  w.writeStringField(5, info.compilationTime);
  w.writeStringField(6, info.model);
  w.writeStringField(8, info.projectName);
  w.writeStringField(9, info.projectVersion);
  w.writeUint32Field(10, info.webserverPort);
  w.writeStringField(12, info.manufacturer);
  w.writeStringField(13, info.friendlyName);
}

void encodeListEntitiesLight(ProtoWriter& w, uint32_t key,
                             const std::string& objectId,
                             const std::string& name,
                             const std::string& icon,
                             const std::vector<uint32_t>& supportedColorModes,
                             const std::vector<std::string>& effects,
                             EntityCategory category) {
  w.clear();
  w.writeStringField(1, objectId);
  w.writeFixed32Field(2, key, true);
  w.writeStringField(3, name);
  w.writeBoolField(5, true);  // legacy_supports_brightness
  for (const auto& eff : effects) {
    w.writeStringField(11, eff);
  }
  w.writePackedVarintField(12, supportedColorModes.data(),
                           supportedColorModes.size());
  w.writeStringField(14, icon);
  w.writeUint32Field(15, static_cast<uint32_t>(category));
}

void encodeLightState(ProtoWriter& w, uint32_t key, bool state,
                      float brightness, uint32_t colorMode,
                      const std::string& effect) {
  w.clear();
  w.writeFixed32Field(1, key, true);
  w.writeBoolField(2, state);
  w.writeFloatField(3, brightness);
  w.writeStringField(9, effect);
  w.writeUint32Field(11, colorMode);
}

void encodeListEntitiesSensor(ProtoWriter& w, uint32_t key,
                              const std::string& objectId,
                              const std::string& name,
                              const std::string& icon,
                              const std::string& unitOfMeasurement,
                              int32_t accuracyDecimals,
                              const std::string& deviceClass,
                              SensorStateClass stateClass,
                              EntityCategory category) {
  w.clear();
  w.writeStringField(1, objectId);
  w.writeFixed32Field(2, key, true);
  w.writeStringField(3, name);
  w.writeStringField(5, icon);
  w.writeStringField(6, unitOfMeasurement);
  w.writeInt32Field(7, accuracyDecimals);
  w.writeStringField(9, deviceClass);
  w.writeUint32Field(10, static_cast<uint32_t>(stateClass));
  w.writeUint32Field(13, static_cast<uint32_t>(category));
}

void encodeSensorState(ProtoWriter& w, uint32_t key, float state,
                       bool missingState) {
  w.clear();
  w.writeFixed32Field(1, key, true);
  if (!missingState) {
    w.writeFloatField(2, state);
  }
  w.writeBoolField(3, missingState);
}

void encodeListEntitiesSwitch(ProtoWriter& w, uint32_t key,
                              const std::string& objectId,
                              const std::string& name,
                              const std::string& icon,
                              const std::string& deviceClass,
                              EntityCategory category) {
  w.clear();
  w.writeStringField(1, objectId);
  w.writeFixed32Field(2, key, true);
  w.writeStringField(3, name);
  w.writeStringField(5, icon);
  w.writeUint32Field(8, static_cast<uint32_t>(category));
  w.writeStringField(9, deviceClass);
}

void encodeSwitchState(ProtoWriter& w, uint32_t key, bool state,
                       bool missingState) {
  w.clear();
  w.writeFixed32Field(1, key, true);
  w.writeBoolField(2, state);
  w.writeBoolField(4, missingState);
}

void encodeListEntitiesSelect(ProtoWriter& w, uint32_t key,
                              const std::string& objectId,
                              const std::string& name,
                              const std::string& icon,
                              const std::vector<std::string>& options,
                              EntityCategory category) {
  w.clear();
  w.writeStringField(1, objectId);
  w.writeFixed32Field(2, key, true);
  w.writeStringField(3, name);
  w.writeStringField(5, icon);
  for (const auto& opt : options) {
    w.writeStringField(6, opt);
  }
  w.writeUint32Field(8, static_cast<uint32_t>(category));
}

void encodeSelectState(ProtoWriter& w, uint32_t key, const std::string& state,
                       bool missingState) {
  w.clear();
  w.writeFixed32Field(1, key, true);
  w.writeStringField(2, state);
  w.writeBoolField(3, missingState);
}

void encodeListEntitiesText(ProtoWriter& w, uint32_t key,
                            const std::string& objectId,
                            const std::string& name,
                            const std::string& icon,
                            uint32_t minLength, uint32_t maxLength,
                            TextMode mode, EntityCategory category) {
  w.clear();
  w.writeStringField(1, objectId);
  w.writeFixed32Field(2, key, true);
  w.writeStringField(3, name);
  w.writeStringField(5, icon);
  w.writeUint32Field(7, static_cast<uint32_t>(category));
  w.writeUint32Field(8, minLength);
  w.writeUint32Field(9, maxLength);
  w.writeUint32Field(11, static_cast<uint32_t>(mode));
}

void encodeTextState(ProtoWriter& w, uint32_t key, const std::string& state,
                     bool missingState) {
  w.clear();
  w.writeFixed32Field(1, key, true);
  w.writeStringField(2, state);
  w.writeBoolField(3, missingState);
}

void encodeListEntitiesButton(ProtoWriter& w, uint32_t key,
                              const std::string& objectId,
                              const std::string& name,
                              const std::string& icon,
                              const std::string& deviceClass,
                              EntityCategory category) {
  w.clear();
  w.writeStringField(1, objectId);
  w.writeFixed32Field(2, key, true);
  w.writeStringField(3, name);
  w.writeStringField(5, icon);
  w.writeUint32Field(7, static_cast<uint32_t>(category));
  w.writeStringField(8, deviceClass);
}

}  // namespace esphome_api
