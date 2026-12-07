#include "TimeService.h"

#include <ArduinoJson.h>
#include <HTTPClient.h>
#include <WiFi.h>
#include <esp_sntp.h>

#include "TaskManager.h"
#include "TimezoneDB.h"

namespace {

// Anything before 2024-01-01 means the RTC was never set.
constexpr time_t kValidEpoch = 1704067200;

// sntp_setservername keeps the pointers, so these must be static.
const char* const kNtpServer1 = "pool.ntp.org";
const char* const kNtpServer2 = "time.google.com";
const char* const kNtpServer3 = "time.cloudflare.com";

constexpr uint32_t kDetectRetryMinMs = 15000;
constexpr uint32_t kDetectRetryMaxMs = 10UL * 60UL * 1000UL;

const char* detectStateName(TimeService::DetectState s) {
  switch (s) {
    case TimeService::DetectState::RUNNING: return "running";
    case TimeService::DetectState::OK: return "ok";
    case TimeService::DetectState::FAILED: return "failed";
    default: return "idle";
  }
}

}  // namespace

TimeService& TimeService::getInstance() {
  static TimeService instance;
  return instance;
}

void TimeService::begin(StateManager* stateManager) {
  _state = stateManager;
  if (!_tzMutex) {
    _tzMutex = xSemaphoreCreateMutex();
  }

  // Older state files may hold a zone without a rule; rebuild it from the table.
  State* st = _state->getState();
  if (st->settings.clock.posix.isEmpty()) {
    const char* posix = lookupPosix(st->settings.clock.timezone.c_str());
    st->settings.clock.posix = posix ? posix : "UTC0";
  }
  applyTimezone();

  // HTTP over WiFi only; no flash writes, so a PSRAM stack is fine.
  TaskManager::getInstance().createTask("ClockTask", taskEntry, 6144, 1, 0, true);
}

bool TimeService::isSynced() const {
  return _synced || time(nullptr) > kValidEpoch;
}

bool TimeService::getLocalTime(struct tm& out, time_t* epochOut) {
  time_t now = time(nullptr);
  if (now <= kValidEpoch) return false;
  if (_tzMutex) xSemaphoreTake(_tzMutex, portMAX_DELAY);
  localtime_r(&now, &out);
  if (_tzMutex) xSemaphoreGive(_tzMutex);
  if (epochOut) *epochOut = now;
  return true;
}

void TimeService::applyPosixLocked(const char* posix) {
  setenv("TZ", posix, 1);
  tzset();
}

void TimeService::applyTimezone() {
  if (!_state) return;
  String posix = _state->getState()->settings.clock.posix;
  if (posix.isEmpty()) posix = "UTC0";
  if (_tzMutex) xSemaphoreTake(_tzMutex, portMAX_DELAY);
  applyPosixLocked(posix.c_str());
  if (_tzMutex) xSemaphoreGive(_tzMutex);
  log_i("[Clock] Timezone %s (%s)",
        _state->getState()->settings.clock.timezone.c_str(), posix.c_str());
}

void TimeService::requestTimezoneDetect() { _detectRequested = true; }

// Zone strings are rewritten by ClockTask while the display task may be
// reading them, so updates happen under the same mutex as tzset.
void TimeService::setZoneLocked(const String& name, const String& posix) {
  if (_tzMutex) xSemaphoreTake(_tzMutex, portMAX_DELAY);
  _state->getState()->settings.clock.timezone = name;
  _state->getState()->settings.clock.posix = posix;
  applyPosixLocked(posix.c_str());
  if (_tzMutex) xSemaphoreGive(_tzMutex);
  log_i("[Clock] Timezone %s (%s)", name.c_str(), posix.c_str());
}

String TimeService::currentTimezone() {
  if (!_state) return String();
  if (_tzMutex) xSemaphoreTake(_tzMutex, portMAX_DELAY);
  String copy = _state->getState()->settings.clock.timezone;
  if (_tzMutex) xSemaphoreGive(_tzMutex);
  return copy;
}

bool TimeService::setTimezoneByName(const char* ianaName) {
  if (!ianaName || !_state) return false;
  const char* posix = lookupPosix(ianaName);
  if (!posix) return false;
  setZoneLocked(String(ianaName), String(posix));
  return true;
}

const char* TimeService::lookupPosix(const char* ianaName) {
  if (!ianaName || !*ianaName) return nullptr;
  for (size_t i = 0; i < TIMEZONE_DB_COUNT; i++) {
    if (strcmp(TIMEZONE_DB[i].name, ianaName) == 0) {
      return TIMEZONE_DB[i].posix;
    }
  }
  return nullptr;
}

String TimeService::posixFromOffset(int32_t offsetSeconds) {
  // POSIX offsets are west-positive, so UTC+5:30 is written "-5:30".
  const char sign = offsetSeconds >= 0 ? '+' : '-';
  const int32_t absOff = offsetSeconds >= 0 ? offsetSeconds : -offsetSeconds;
  const int hours = absOff / 3600;
  const int minutes = (absOff % 3600) / 60;
  char buf[24];
  if (minutes) {
    snprintf(buf, sizeof(buf), "<%c%02d%02d>%c%d:%02d", sign, hours, minutes,
             sign == '+' ? '-' : '+', hours, minutes);
  } else {
    snprintf(buf, sizeof(buf), "<%c%02d>%c%d", sign, hours,
             sign == '+' ? '-' : '+', hours);
  }
  return String(buf);
}

size_t TimeService::timezoneCount() { return TIMEZONE_DB_COUNT; }

const char* TimeService::timezoneName(size_t index) {
  return index < TIMEZONE_DB_COUNT ? TIMEZONE_DB[index].name : nullptr;
}

void TimeService::onSntpSync(struct timeval* tv) {
  TimeService& self = getInstance();
  self._synced = true;
  self._lastSync = tv ? tv->tv_sec : time(nullptr);
  log_i("[Clock] NTP time synchronized");
}

void TimeService::taskEntry(void* param) {
  getInstance().taskLoop();
  vTaskDelete(nullptr);
}

void TimeService::taskLoop() {
  bool detectedThisBoot = false;
  uint32_t retryDelayMs = kDetectRetryMinMs;
  uint32_t nextDetectAt = 0;

  for (;;) {
    if (WiFi.status() == WL_CONNECTED) {
      if (!_sntpStarted) {
        sntp_set_time_sync_notification_cb(onSntpSync);
        String posix = _state->getState()->settings.clock.posix;
        if (posix.isEmpty()) posix = "UTC0";
        if (_tzMutex) xSemaphoreTake(_tzMutex, portMAX_DELAY);
        configTzTime(posix.c_str(), kNtpServer1, kNtpServer2, kNtpServer3);
        if (_tzMutex) xSemaphoreGive(_tzMutex);
        _sntpStarted = true;
        log_i("[Clock] SNTP started");
      }

      if (_detectRequested) {
        _detectRequested = false;
        detectedThisBoot = false;
        nextDetectAt = millis();
        retryDelayMs = kDetectRetryMinMs;
      }

      const bool autoTz = _state->getState()->settings.clock.autoTimezone;
      if (autoTz && !detectedThisBoot &&
          (int32_t)(millis() - nextDetectAt) >= 0) {
        if (detectTimezone()) {
          detectedThisBoot = true;
          retryDelayMs = kDetectRetryMinMs;
        } else {
          nextDetectAt = millis() + retryDelayMs;
          retryDelayMs = min(retryDelayMs * 2, kDetectRetryMaxMs);
        }
      }
    }

    if (!_synced && time(nullptr) > kValidEpoch) {
      _synced = true;  // RTC kept time across a soft reset
    }
    vTaskDelay(pdMS_TO_TICKS(1000));
  }
}

bool TimeService::queryIpApi(String& zone, int32_t& offset) {
  WiFiClient client;
  HTTPClient http;
  http.setTimeout(6000);
  http.setConnectTimeout(6000);
  if (!http.begin(client, "http://ip-api.com/json/?fields=status,timezone,offset")) {
    return false;
  }
  const int code = http.GET();
  bool ok = false;
  if (code == HTTP_CODE_OK) {
    JsonDocument doc;
    if (deserializeJson(doc, http.getString()) == DeserializationError::Ok &&
        doc["status"] == "success" && doc["timezone"].is<const char*>()) {
      zone = doc["timezone"].as<const char*>();
      offset = doc["offset"] | 0;
      ok = zone.length() > 0;
    }
  } else {
    log_w("[Clock] ip-api.com returned %d", code);
  }
  http.end();
  return ok;
}

bool TimeService::queryWorldTimeApi(String& zone, int32_t& offset) {
  WiFiClient client;
  HTTPClient http;
  http.setTimeout(6000);
  http.setConnectTimeout(6000);
  if (!http.begin(client, "http://worldtimeapi.org/api/ip")) {
    return false;
  }
  const int code = http.GET();
  bool ok = false;
  if (code == HTTP_CODE_OK) {
    JsonDocument filter;
    filter["timezone"] = true;
    filter["raw_offset"] = true;
    filter["dst_offset"] = true;
    JsonDocument doc;
    if (deserializeJson(doc, http.getString(),
                        DeserializationOption::Filter(filter)) ==
            DeserializationError::Ok &&
        doc["timezone"].is<const char*>()) {
      zone = doc["timezone"].as<const char*>();
      offset = (int32_t)(doc["raw_offset"] | 0) + (int32_t)(doc["dst_offset"] | 0);
      ok = zone.length() > 0;
    }
  } else {
    log_w("[Clock] worldtimeapi.org returned %d", code);
  }
  http.end();
  return ok;
}

bool TimeService::detectTimezone() {
  _detectState = DetectState::RUNNING;
  String zone;
  int32_t offset = 0;
  String source;

  if (queryIpApi(zone, offset)) {
    source = "ip-api.com";
  } else if (queryWorldTimeApi(zone, offset)) {
    source = "worldtimeapi.org";
  } else {
    log_w("[Clock] Timezone detection failed");
    _detectState = DetectState::FAILED;
    return false;
  }

  // The user may have switched to a manual zone while the request ran.
  State* st = _state->getState();
  if (!st->settings.clock.autoTimezone) {
    _detectState = DetectState::IDLE;
    return true;
  }

  const char* posix = lookupPosix(zone.c_str());
  String rule = posix ? String(posix) : posixFromOffset(offset);
  const bool changed = st->settings.clock.timezone != zone ||
                       st->settings.clock.posix != rule;
  _detectSource = source;
  _detectState = DetectState::OK;
  log_i("[Clock] Detected timezone %s via %s -> %s%s", zone.c_str(),
        source.c_str(), rule.c_str(), posix ? "" : " (fixed offset)");
  if (changed) {
    setZoneLocked(zone, rule);
    _state->save();
  }
  return true;
}

void TimeService::statusJson(String& out) {
  JsonDocument doc;
  State* st = _state ? _state->getState() : nullptr;
  struct tm tmNow;
  time_t epoch = 0;
  const bool valid = getLocalTime(tmNow, &epoch);
  doc["synced"] = isSynced();
  doc["ntpSynced"] = (bool)_synced;
  doc["wifi"] = WiFi.status() == WL_CONNECTED;
  doc["epoch"] = (uint32_t)epoch;
  doc["lastSync"] = (uint32_t)_lastSync;
  if (valid) {
    char buf[32];
    strftime(buf, sizeof(buf), "%Y-%m-%d %H:%M:%S", &tmNow);
    doc["local"] = buf;
    strftime(buf, sizeof(buf), "%Z", &tmNow);
    doc["abbrev"] = buf;
  }
  if (st) {
    doc["timezone"] = currentTimezone();
    doc["posix"] = st->settings.clock.posix;
    doc["autoTimezone"] = st->settings.clock.autoTimezone;
  }
  doc["detect"] = detectStateName(_detectState);
  doc["detectSource"] = _detectSource;
  serializeJson(doc, out);
}
