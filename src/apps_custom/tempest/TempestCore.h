#pragma once

// Freestanding Tempest Weather Display core: unit conversions, time formatting,
// URL builders, history planning, alert priority, wake scheduling, config
// encode/decode, and binary WeatherData cache serialization.

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

#include "TempestData.h"

namespace tempest {

// ---- Unit conversions ----
float cToF(float c);
float msToMph(float ms);
float mmToIn(float mm);
float mbToInHg(float mb);
float kmToMi(float km);
const char* degToCompass(float deg);
void stationBatteryText(float volts, char* buf, size_t n);

// ---- Local time helpers (use process TZ set via applyTimezone) ----
void applyTimezone(const char* tzPosix);
bool localTm(int64_t epoch, struct tm* out);
const char* dowName(int wday);
const char* monName(int mon);
void fmtClock(char* buf, size_t n, int64_t epoch);       // "2:05 PM"
void fmtClockShort(char* buf, size_t n, int64_t epoch);  // "6:58"
void fmtDate(char* buf, size_t n, int64_t epoch);        // "Sat, Nov 21"
bool sameLocalDate(int64_t a, int64_t b);
void upperAscii(char* s);
int localDayKey(int64_t epoch);                       // yyyymmdd
int64_t localMidnight(int64_t epoch, int dayOffset);  // local 00:00 of (day + dayOffset)

// ---- Alert priority picker (Lightning > Raining > UV >= 6) ----
enum class AlertKind : uint8_t { None = 0, Lightning, Raining, UV };

struct Alert {
  AlertKind kind = AlertKind::None;
  char headline[64] = "";
  char sub[64] = "";
};

Alert pickAlert(const WeatherData& d);

// ---- Tempest URLs & fetch status ----
constexpr char kTempestBaseUrl[] = "https://swd.weatherflow.com/swd/rest";

int tempestUrlForecast(char* buf, size_t n, const char* token, uint32_t stationId);
int tempestUrlStationObs(char* buf, size_t n, const char* token, uint32_t stationId);
int tempestUrlStations(char* buf, size_t n, const char* token);
int tempestUrlDeviceHistory(char* buf, size_t n, const char* token, uint32_t deviceId, int64_t timeStart,
                            int64_t timeEnd);
void redactUrl(const char* url, char* out, size_t n);

enum class ParseStatus : uint8_t {
  Ok = 0,
  ErrJson = 1,
  ErrApi = 2,
  ErrStructure = 3,
};

enum class FetchStatus : uint8_t {
  Ok = 0,
  ErrConfig,
  ErrWifi,
  ErrHttp,
  ErrParse,
};

struct FetchResult {
  FetchStatus status = FetchStatus::Ok;
  int httpCode = 0;
  ParseStatus parse = ParseStatus::Ok;
  char what[16] = "";
};

void describeFetchResult(const FetchResult& r, char* buf, size_t n);
bool fetchShouldRetry(const FetchResult& r);

// ---- History window planning ----
struct HistoryWindow {
  int64_t now = 0;
  int64_t dayStart = 0;
  int64_t dayEnd = 0;
  float pressureOffsetMb = 0.0f;
};

struct HistoryPlan {
  int64_t timeStart = 0;
  int64_t timeEnd = 0;
  HistoryWindow window;
};

HistoryPlan planHistory(int64_t now, OvernightTitles titles, float pressureOffsetMb);

// ---- Wake schedule planner ----
enum class WakeReason : uint8_t { Timer = 0, User = 1 };

enum class PlanAction : uint8_t {
  Live = 0,
  Overnight,
  ChargeMe,
  SleepOnly,
  NeedTime,
};

constexpr int kSchedDriftPadS = 45;
constexpr uint32_t kMinSleepWakeSeconds = 60u;
constexpr uint32_t kMaxSleepWakeSeconds = 24u * 3600u;

struct ScheduleInput {
  bool timeValid = false;
  int64_t nowEpoch = 0;
  WakeReason reason = WakeReason::User;
  int battPercent = -1;  // -1 = unknown (ignored)
  bool chargeMeMode = false;
  bool chargeMeShown = false;
  int intervalMin = kDefaultIntervalMin;
  bool quietEnabled = true;
  int quietStartHour = kDefaultQuietStartHour;
  int quietEndHour = kDefaultQuietEndHour;
};

struct Plan {
  PlanAction action = PlanAction::SleepOnly;
  OvernightTitles titles = OvernightTitles::TodayTomorrow;
  bool drawChargeMe = false;
  bool chargeMeMode = false;
  bool chargeMeShown = false;
  int64_t wakeEpoch = 0;
  uint32_t sleepSeconds = 0;
};

Plan planWake(const ScheduleInput& in);
uint32_t sleepSecondsUntil(int64_t wakeEpoch, int64_t nowEpoch, uint32_t minSeconds = kMinSleepWakeSeconds);

// ---- Config & cache serialization ----
int clampIntervalMin(int m);
int clampHour(int h, int fallback);
std::string sanitizeSingleLine(std::string_view raw, size_t maxLen);
std::string encodeConfig(const Config& cfg);
bool decodeConfig(std::string_view text, Config& out);

// Fixed-size binary cache (magic + version + checksum + WeatherData POD).
constexpr uint32_t kCacheMagic = 0x544D5053u;  // "TMPS"
constexpr uint32_t kCacheVersion = 1u;

struct CacheBlob {
  uint32_t magic;
  uint32_t version;
  uint32_t checksum;
  uint32_t reserved;
  WeatherData data;
};

uint32_t checksumBytes(const uint8_t* data, size_t len);
void packCacheBlob(const WeatherData& data, CacheBlob& out);
bool unpackCacheBlob(const CacheBlob& blob, WeatherData& out);

}  // namespace tempest
