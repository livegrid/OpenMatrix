#pragma once

#include <Arduino.h>
#include <time.h>

#include "StateManager.h"

// Keeps wall-clock time in sync over NTP and works out the local timezone.
//
// - SNTP starts once WiFi is up (pool.ntp.org, time.google.com,
//   time.cloudflare.com) and resyncs hourly.
// - With settings.clock.autoTimezone on, the device asks an IP geolocation
//   service over WiFi for its IANA zone (e.g. "Europe/Berlin") and maps it to
//   a POSIX rule from the bundled tz table, so DST switches happen locally.
// - setenv("TZ")/tzset and localtime_r share a mutex: the display, web and
//   clock tasks all read local time.
class TimeService {
 public:
  static TimeService& getInstance();

  // Applies the saved timezone and starts ClockTask.
  void begin(StateManager* stateManager);

  // True once SNTP has set the clock (or the RTC kept a valid time across a
  // soft reset).
  bool isSynced() const;

  // Thread-safe localtime. Returns false until the time is valid.
  bool getLocalTime(struct tm& out, time_t* epochOut = nullptr);

  // Applies settings.clock.posix to libc. Call after changing timezone.
  void applyTimezone();

  // Ask ClockTask to run IP timezone detection again.
  void requestTimezoneDetect();

  // Sets a manual timezone by IANA name. Returns false for unknown names.
  bool setTimezoneByName(const char* ianaName);

  // Looks up a POSIX TZ rule for an IANA name in the bundled table.
  static const char* lookupPosix(const char* ianaName);
  // Builds a fixed-offset POSIX rule, e.g. 19800 s -> "<+0530>-5:30".
  static String posixFromOffset(int32_t offsetSeconds);

  // Copy of the active IANA zone, safe to call from any task.
  String currentTimezone();

  // Status for the web UI.
  void statusJson(String& out);

  // For the web UI's timezone picker.
  static size_t timezoneCount();
  static const char* timezoneName(size_t index);

  enum class DetectState : uint8_t { IDLE = 0, RUNNING, OK, FAILED };
  DetectState detectState() const { return _detectState; }

 private:
  TimeService() = default;
  static void taskEntry(void* param);
  void taskLoop();
  bool detectTimezone();
  bool queryIpApi(String& zone, int32_t& offset);
  bool queryWorldTimeApi(String& zone, int32_t& offset);
  void applyPosixLocked(const char* posix);
  void setZoneLocked(const String& name, const String& posix);
  static void onSntpSync(struct timeval* tv);

  StateManager* _state = nullptr;
  SemaphoreHandle_t _tzMutex = nullptr;
  volatile bool _sntpStarted = false;
  volatile bool _synced = false;
  volatile bool _detectRequested = false;
  volatile DetectState _detectState = DetectState::IDLE;
  volatile time_t _lastSync = 0;
  String _detectSource;
};
