#pragma once

// Freestanding, zero-allocation Tempest REST JSON parsers.
// Parses better_forecast, observations/station, stations, and streams
// observations/device history row-by-row with constant memory.

#include <cstddef>
#include <cstdint>

#include "TempestCore.h"
#include "TempestData.h"

namespace tempest {

IconKey iconFromKey(const char* key);
const char* iconKeyName(IconKey k);

ParseStatus parseBetterForecast(const char* json, size_t len, WeatherData& out);
ParseStatus parseStationObs(const char* json, size_t len, WeatherData& out);
ParseStatus parseStations(const char* json, size_t len, uint32_t stationId, uint32_t& deviceId);

// Folds obs_st rows into 24 hourly buckets and a local DaySummary.
class HistoryFolder {
 public:
  explicit HistoryFolder(const HistoryWindow& w);
  void addValues(int64_t epoch, bool hWind, float wind, bool hGust, float gust, bool hPres, float pres, bool hTemp,
                 float temp, bool hRh, float rh, bool hRain, float rain, bool hStr, float strikes, bool hBatt,
                 float batt);
  void finish(WeatherData& out) const;

 private:
  struct Acc {
    float t;
    float w;
    float h;
    float p;
    float rain;
    float gust;
    uint16_t n;
    uint16_t tn;
    uint16_t wn;
    uint16_t hn;
    uint16_t pn;
    uint16_t strikes;
  };

  HistoryWindow w_;
  int64_t base_;
  Acc acc_[kHistBuckets];

  bool dayAny_;
  float hiC_;
  float loC_;
  float rainMm_;
  float gustMs_;
  uint16_t strikes_;
  int64_t hiT_;
  int64_t loT_;
  int64_t gustT_;
  int64_t lastT_;
  float lastC_;
  float lastWind_;
  float lastRH_;
  float battV_;
  int64_t battT_;
  uint32_t rows_;
};

// Incremental byte-stream parser for /observations/device/<id>.
// Keeps memory O(1) even for multi-hundred-KB 1-minute history responses.
class HistoryStreamParser {
 public:
  explicit HistoryStreamParser(const HistoryWindow& w);

  // Feed next chunk of HTTP body bytes. Returns false on fatal parse error.
  bool feed(const uint8_t* data, size_t len);

  // Finalize after EOF and populate `out` on ParseStatus::Ok.
  ParseStatus finish(WeatherData& out);

 private:
  enum class State : uint8_t {
    SeekObs,
    SeekColon,
    SeekArray,
    BetweenRows,
    InRow,
    Done,
    Error,
  };

  bool parseRowBuf();

  HistoryFolder folder_;
  State state_ = State::SeekObs;
  ParseStatus err_ = ParseStatus::Ok;
  int matchPos_ = 0;
  bool inStr_ = false;
  bool esc_ = false;
  int rowDepth_ = 0;
  char rowBuf_[384] = {};
  size_t rowLen_ = 0;
};

ParseStatus parseDeviceHistory(const char* json, size_t len, const HistoryWindow& w, WeatherData& out);

}  // namespace tempest
