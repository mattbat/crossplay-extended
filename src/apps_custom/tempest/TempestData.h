#pragma once

// Portable plain structs shared by parser, screens, engine, and host tests.
// All weather values are in display units (F, mph, inHg, inches, miles) unless noted.
// Missing floating-point values are NAN; check with std::isfinite() / std::isnan().

#include <cmath>
#include <cstdint>
#include <string>

namespace tempest {

constexpr int kPanelWidth = 800;
constexpr int kPanelHeight = 480;
constexpr int kHistBuckets = 24;  // measured history, one per clock hour
constexpr int kHourlyFcMax = 72;  // hourly forecast entries kept (overnight chart needs tomorrow)
constexpr int kDailyFcMax = 6;
constexpr int kCondLen = 24;   // condition text incl. NUL ("Thunderstorms Likely" = 20)
constexpr int kLabelLen = 48;  // header location label incl. NUL

constexpr char kConfigPath[] = "/.crosspoint/tempest.cfg";
constexpr char kCachePath[] = "/.crosspoint/tempest-cache.bin";
constexpr char kSleepBmpPath[] = "/sleep.bmp";
constexpr char kSleepBmpPartPath[] = "/sleep.bmp.part";

constexpr char kDefaultLabel[] = "HIGHGARDEN - STARK ST. TEMPEST";
constexpr char kDefaultTz[] = "CST6CDT,M3.2.0,M11.1.0";
constexpr int kDefaultIntervalMin = 30;
constexpr int kDefaultQuietStartHour = 22;
constexpr int kDefaultQuietEndHour = 5;
constexpr float kStationBattOkV = 2.45f;
constexpr float kAlertUvMin = 6.0f;

// Sticky battery percentage thresholds for unattended sleep-display protection.
constexpr int kBattLowPct = 10;
constexpr int kBattRecoverPct = 20;
constexpr uint32_t kChargeSleepSeconds = 2u * 3600u;

// Tempest icon keys (better_forecast "icon" field).
enum IconKey : uint8_t {
  ICON_UNKNOWN = 0,
  ICON_CLEAR_DAY,
  ICON_CLEAR_NIGHT,
  ICON_PARTLY_DAY,
  ICON_PARTLY_NIGHT,
  ICON_CLOUDY,
  ICON_RAINY,
  ICON_POSSIBLY_RAINY_DAY,
  ICON_POSSIBLY_RAINY_NIGHT,
  ICON_THUNDERSTORM,
  ICON_POSSIBLY_THUNDER_DAY,
  ICON_POSSIBLY_THUNDER_NIGHT,
  ICON_SNOW,
  ICON_POSSIBLY_SNOW_DAY,
  ICON_POSSIBLY_SNOW_NIGHT,
  ICON_SLEET,
  ICON_POSSIBLY_SLEET_DAY,
  ICON_POSSIBLY_SLEET_NIGHT,
  ICON_FOGGY,
  ICON_WINDY
};

enum PressureTrend : int8_t { TREND_FALLING = -1, TREND_STEADY = 0, TREND_RISING = 1 };

// Bits for WeatherData::have (which parsers have contributed).
enum : uint8_t {
  HAVE_FORECAST = 1,  // current conditions + hourly + daily from better_forecast
  HAVE_OBS = 2,       // station observation (rain rate, lightning, ...)
  HAVE_HISTORY = 4    // 24 h history buckets + day summary
};

enum class LandscapeDir : uint8_t {
  CCW = 0,  // LandscapeCounterClockwise (native panel orientation)
  CW = 1,   // LandscapeClockwise (rotated 180 degrees)
};

struct Config {
  std::string token;
  uint32_t stationId = 0;
  uint32_t deviceId = 0;  // 0 = auto-discover ST device from /stations and cache
  std::string label = kDefaultLabel;
  std::string tz = kDefaultTz;
  int intervalMin = kDefaultIntervalMin;  // 15, 30, or 60
  bool quietEnabled = true;               // overnight pause (default 22:00 - 05:00)
  int quietStartHour = kDefaultQuietStartHour;
  int quietEndHour = kDefaultQuietEndHour;
  bool sleepDisplay = false;  // update /sleep.bmp via deep-sleep timer
  bool awakeRefresh = false;  // keep screen awake and refresh on schedule while open
  LandscapeDir orientation = LandscapeDir::CCW;

  // Persisted runtime state across deep-sleep resets.
  bool chargeMeMode = false;
  bool chargeMeShown = false;
  int64_t lastGoodEpoch = 0;
  int64_t nextWakeEpoch = 0;

  bool isConfigured() const { return !token.empty() && stationId != 0; }
};

struct CurrentConditions {
  uint32_t time;  // epoch of the reading
  float tempF;
  float feelsLikeF;
  char conditions[kCondLen];
  IconKey icon;
  float windMph;
  float gustMph;
  int16_t windDirDeg;
  uint8_t humidityPct;
  float dewPointF;
  float pressureInHg;    // sea level
  int8_t pressureTrend;  // PressureTrend
  float rainTodayIn;
  float rainYesterdayIn;
  float rainRateInHr;  // from last-minute accumulation x 60; 0 if dry, NAN unknown
  float rainLastHourIn;
  float uv;
  int16_t solarWm2;
  uint16_t strikes3h;
  uint16_t strikes1h;
  float lastStrikeMi;        // NAN if unknown
  uint32_t lastStrikeEpoch;  // 0 if unknown
  float stationBatteryV;     // NAN if unknown
  uint8_t precipProbPct;     // current-hour chance of rain
};

// One clock hour of measured data (bucket 23 = hour containing "now", partial).
struct HistBucket {
  bool valid;
  uint8_t samples;
  float tempF;
  float windMph;
  float gustMph;
  float humidityPct;
  float pressureInHg;
  float rainIn;
  uint16_t strikes;
};

struct HourlyFc {
  uint32_t time;
  float tempF;
  float gustMph;
  float precipIn;
  uint8_t precipProbPct;
  IconKey icon;
};

struct DailyFc {
  uint32_t dayStart;
  float highF;
  float lowF;
  IconKey icon;
  char conditions[kCondLen];
  uint8_t precipProbPct;
  uint32_t sunrise;
  uint32_t sunset;
};

// Summary of one local day from the 1-minute history.
struct DaySummary {
  bool valid;
  float highF;
  uint32_t highTime;
  float lowF;
  uint32_t lowTime;
  float rainIn;
  float peakGustMph;
  uint32_t peakGustTime;
  uint16_t strikes;
  uint32_t lastTime;
  float lastTempF;
  float lastWindMph;
  float lastHumidityPct;
};

struct WeatherData {
  bool valid;
  uint8_t have;
  uint32_t fetchedEpoch;

  CurrentConditions cur;

  uint32_t histStartEpoch;
  HistBucket hist[kHistBuckets];
  DaySummary today;

  uint8_t hourlyCount;
  HourlyFc hourly[kHourlyFcMax];
  uint8_t dailyCount;
  DailyFc daily[kDailyFcMax];

  float pressureOffsetMb;  // sea level minus station pressure from station obs (NAN unknown)
};

// Device status shown in headers/footers.
struct ScreenStatus {
  int64_t nowEpoch = 0;       // current time (UTC epoch)
  int batteryPercent = -1;    // device battery 0-100, -1 = unknown (hide icon)
  float batteryVolts = 0.0f;  // device battery volts (0 = unknown)
  bool offline = false;       // true = last fetch failed, d holds last good data
  int64_t lastGoodEpoch = 0;  // when d was fetched
  const char* label = kDefaultLabel;
  int quietEndHour = kDefaultQuietEndHour;
};

enum class OvernightTitles : uint8_t { TodayTomorrow = 0, YesterdayToday = 1 };

void weatherDataInit(WeatherData& d);

}  // namespace tempest
