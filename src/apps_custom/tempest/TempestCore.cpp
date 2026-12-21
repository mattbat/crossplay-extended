#include "TempestCore.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>

namespace tempest {

namespace {

int64_t localAt(const struct tm& ref, const int dayOffset, const int hour, const int min) {
  struct tm t = ref;
  t.tm_mday += dayOffset;
  t.tm_hour = hour;
  t.tm_min = min;
  t.tm_sec = 0;
  t.tm_isdst = -1;
  return static_cast<int64_t>(std::mktime(&t));
}

int strikes3h(const WeatherData& d) {
  if (d.have & HAVE_OBS) return d.cur.strikes3h;
  int s = 0;
  if (d.have & HAVE_HISTORY) {
    for (int i = kHistBuckets - 3; i < kHistBuckets; ++i) {
      s += d.hist[i].strikes;
    }
  }
  return s;
}

std::string_view trimView(std::string_view sv) {
  while (!sv.empty() && (sv.front() == ' ' || sv.front() == '\t' || sv.front() == '\r' || sv.front() == '\n')) {
    sv.remove_prefix(1);
  }
  while (!sv.empty() && (sv.back() == ' ' || sv.back() == '\t' || sv.back() == '\r' || sv.back() == '\n')) {
    sv.remove_suffix(1);
  }
  return sv;
}

bool parseUint32(std::string_view sv, uint32_t& out) {
  if (sv.empty()) return false;
  uint64_t acc = 0;
  for (char c : sv) {
    if (c < '0' || c > '9') return false;
    acc = acc * 10u + static_cast<uint64_t>(c - '0');
    if (acc > 0xFFFFFFFFULL) return false;
  }
  out = static_cast<uint32_t>(acc);
  return true;
}

bool parseInt64(std::string_view sv, int64_t& out) {
  if (sv.empty()) return false;
  size_t i = 0;
  bool neg = false;
  if (sv[0] == '-') {
    neg = true;
    i = 1;
    if (i >= sv.size()) return false;
  }
  uint64_t acc = 0;
  for (; i < sv.size(); ++i) {
    const char c = sv[i];
    if (c < '0' || c > '9') return false;
    if (acc > 922337203685477580ULL) return false;
    acc = acc * 10u + static_cast<uint64_t>(c - '0');
  }
  out = neg ? -static_cast<int64_t>(acc) : static_cast<int64_t>(acc);
  return true;
}

bool parseBoolVal(std::string_view sv) {
  return sv == "1" || sv == "true" || sv == "TRUE" || sv == "yes" || sv == "on";
}

}  // namespace

void weatherDataInit(WeatherData& d) {
  std::memset(&d, 0, sizeof(d));
  CurrentConditions& c = d.cur;
  c.tempF = c.feelsLikeF = c.windMph = c.gustMph = c.dewPointF = c.pressureInHg = NAN;
  c.rainTodayIn = c.rainYesterdayIn = c.rainRateInHr = c.rainLastHourIn = NAN;
  c.uv = c.lastStrikeMi = c.stationBatteryV = NAN;
  for (HistBucket& b : d.hist) {
    b.tempF = b.windMph = b.gustMph = b.humidityPct = b.pressureInHg = NAN;
  }
  DaySummary& s = d.today;
  s.highF = s.lowF = s.rainIn = s.peakGustMph = s.lastTempF = s.lastWindMph = s.lastHumidityPct = NAN;
  d.pressureOffsetMb = NAN;
}

// ---- Unit conversions ----

float cToF(const float c) { return c * 9.0f / 5.0f + 32.0f; }
float msToMph(const float ms) { return ms * 2.2369363f; }
float mmToIn(const float mm) { return mm / 25.4f; }
float mbToInHg(const float mb) { return mb * 0.0295300f; }
float kmToMi(const float km) { return km * 0.6213712f; }

const char* degToCompass(const float deg) {
  static constexpr const char* kDirs[16] = {
      "N", "NNE", "NE", "ENE", "E", "ESE", "SE", "SSE", "S", "SSW", "SW", "WSW", "W", "WNW", "NW", "NNW",
  };
  if (std::isnan(deg)) return "--";
  float d = std::fmod(deg, 360.0f);
  if (d < 0.0f) d += 360.0f;
  const int i = static_cast<int>((d + 11.25f) / 22.5f) % 16;
  return kDirs[i];
}

void stationBatteryText(const float v, char* buf, const size_t n) {
  if (std::isnan(v)) {
    std::snprintf(buf, n, "--");
  } else if (v >= kStationBattOkV) {
    std::snprintf(buf, n, "OK");
  } else {
    std::snprintf(buf, n, "LOW %.2f V", static_cast<double>(v));
  }
}

// ---- Local time helpers ----

void applyTimezone(const char* tzPosix) {
  const char* tz = (tzPosix && *tzPosix) ? tzPosix : kDefaultTz;
#ifdef _WIN32
  _putenv_s("TZ", tz);
  _tzset();
#else
  setenv("TZ", tz, 1);
  tzset();
#endif
}

bool localTm(const int64_t epoch, struct tm* out) {
  if (!out) return false;
  const time_t t = static_cast<time_t>(epoch);
  struct tm* p = std::localtime(&t);
  if (!p) {
    std::memset(out, 0, sizeof(*out));
    return false;
  }
  *out = *p;
  return true;
}

const char* dowName(const int wday) {
  static constexpr const char* kNames[7] = {"Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat"};
  return kNames[((wday % 7) + 7) % 7];
}

const char* monName(const int mon) {
  static constexpr const char* kNames[12] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun",
                                             "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
  return kNames[((mon % 12) + 12) % 12];
}

void fmtClock(char* buf, const size_t n, const int64_t epoch) {
  struct tm t;
  if (epoch <= 0 || !localTm(epoch, &t)) {
    std::snprintf(buf, n, "--");
    return;
  }
  int h = t.tm_hour % 12;
  if (h == 0) h = 12;
  std::snprintf(buf, n, "%d:%02d %s", h, t.tm_min, t.tm_hour < 12 ? "AM" : "PM");
}

void fmtClockShort(char* buf, const size_t n, const int64_t epoch) {
  struct tm t;
  if (epoch <= 0 || !localTm(epoch, &t)) {
    std::snprintf(buf, n, "--");
    return;
  }
  int h = t.tm_hour % 12;
  if (h == 0) h = 12;
  std::snprintf(buf, n, "%d:%02d", h, t.tm_min);
}

void fmtDate(char* buf, const size_t n, const int64_t epoch) {
  struct tm t;
  if (epoch <= 0 || !localTm(epoch, &t)) {
    std::snprintf(buf, n, "--");
    return;
  }
  std::snprintf(buf, n, "%s, %s %d", dowName(t.tm_wday), monName(t.tm_mon), t.tm_mday);
}

bool sameLocalDate(const int64_t a, const int64_t b) {
  struct tm x;
  struct tm y;
  if (!localTm(a, &x) || !localTm(b, &y)) return false;
  return x.tm_year == y.tm_year && x.tm_yday == y.tm_yday;
}

void upperAscii(char* s) {
  for (; s && *s; ++s) {
    if (*s >= 'a' && *s <= 'z') *s = static_cast<char>(*s - 32);
  }
}

int localDayKey(const int64_t epoch) {
  struct tm t;
  if (!localTm(epoch, &t)) return 0;
  return (t.tm_year + 1900) * 10000 + (t.tm_mon + 1) * 100 + t.tm_mday;
}

int64_t localMidnight(const int64_t epoch, const int dayOffset) {
  struct tm t;
  if (!localTm(epoch, &t)) return epoch;
  return localAt(t, dayOffset, 0, 0);
}

// ---- Alert priority picker ----

Alert pickAlert(const WeatherData& d) {
  Alert a;

  // 1. Lightning in the last 3 h.
  const int n = strikes3h(d);
  if (n > 0) {
    a.kind = AlertKind::Lightning;
    std::snprintf(a.headline, sizeof(a.headline), "%d lightning strike%s", n, n == 1 ? "" : "s");
    if (std::isfinite(d.cur.lastStrikeMi) && d.cur.lastStrikeMi >= 0.0f) {
      std::snprintf(a.sub, sizeof(a.sub), "in the last 3 hours \xC2\xB7 nearest %d mi",
                    static_cast<int>(std::lround(d.cur.lastStrikeMi)));
    } else {
      std::snprintf(a.sub, sizeof(a.sub), "in the last 3 hours");
    }
    return a;
  }

  // 2. Raining now.
  const float rate = d.cur.rainRateInHr;
  if (std::isfinite(rate) && rate > 0.0f) {
    a.kind = AlertKind::Raining;
    std::snprintf(a.headline, sizeof(a.headline), "Raining %.2f in/hr", static_cast<double>(rate));
    const float today = std::isfinite(d.cur.rainTodayIn) ? d.cur.rainTodayIn : (d.today.valid ? d.today.rainIn : NAN);
    if (std::isfinite(today)) {
      std::snprintf(a.sub, sizeof(a.sub), "%.2f in so far today", static_cast<double>(today));
    }
    return a;
  }

  // 3. High UV.
  const float uv = d.cur.uv;
  if (std::isfinite(uv) && uv >= kAlertUvMin) {
    a.kind = AlertKind::UV;
    const int u = static_cast<int>(std::lround(uv));
    std::snprintf(a.headline, sizeof(a.headline), "UV %d \xC2\xB7 %s", u,
                  u >= 11 ? "extreme" : (u >= 8 ? "very high" : "high"));
    std::snprintf(a.sub, sizeof(a.sub), "limit time in the sun");
    return a;
  }

  return a;
}

// ---- URLs & fetch status ----

int tempestUrlForecast(char* b, const size_t n, const char* token, const uint32_t stationId) {
  return std::snprintf(b, n,
                       "%s/better_forecast?station_id=%lu&units_temp=f&units_wind=mph&units_pressure=inhg"
                       "&units_precip=in&units_distance=mi&token=%s",
                       kTempestBaseUrl, static_cast<unsigned long>(stationId), token ? token : "");
}

int tempestUrlStationObs(char* b, const size_t n, const char* token, const uint32_t stationId) {
  return std::snprintf(b, n, "%s/observations/station/%lu?token=%s", kTempestBaseUrl,
                       static_cast<unsigned long>(stationId), token ? token : "");
}

int tempestUrlStations(char* b, const size_t n, const char* token) {
  return std::snprintf(b, n, "%s/stations?token=%s", kTempestBaseUrl, token ? token : "");
}

int tempestUrlDeviceHistory(char* b, const size_t n, const char* token, const uint32_t deviceId,
                            const int64_t timeStart, const int64_t timeEnd) {
  return std::snprintf(b, n, "%s/observations/device/%lu?time_start=%lld&time_end=%lld&token=%s", kTempestBaseUrl,
                       static_cast<unsigned long>(deviceId), static_cast<long long>(timeStart),
                       static_cast<long long>(timeEnd), token ? token : "");
}

void redactUrl(const char* url, char* out, const size_t n) {
  if (!n) return;
  if (!url) {
    out[0] = '\0';
    return;
  }
  const char* p = std::strstr(url, "token=");
  if (!p) {
    std::snprintf(out, n, "%s", url);
    return;
  }
  p += 6;
  const char* end = std::strchr(p, '&');
  std::snprintf(out, n, "%.*sREDACTED%s", static_cast<int>(p - url), url, end ? end : "");
}

void describeFetchResult(const FetchResult& r, char* buf, const size_t n) {
  switch (r.status) {
    case FetchStatus::Ok:
      std::snprintf(buf, n, "OK");
      break;
    case FetchStatus::ErrConfig:
      std::snprintf(buf, n, "Settings missing (station id or token)");
      break;
    case FetchStatus::ErrWifi:
      std::snprintf(buf, n, "Wi-Fi failed");
      break;
    case FetchStatus::ErrHttp:
      if (r.httpCode > 0) {
        std::snprintf(buf, n, "Tempest API error: HTTP %d (%s)", r.httpCode, r.what);
      } else {
        std::snprintf(buf, n, "Tempest unreachable: error %d (%s)", r.httpCode, r.what);
      }
      break;
    case FetchStatus::ErrParse:
      std::snprintf(buf, n, "Tempest data error: %s (%s)",
                    r.parse == ParseStatus::ErrApi
                        ? "API status"
                        : (r.parse == ParseStatus::ErrStructure ? "unexpected reply" : "bad JSON"),
                    r.what);
      break;
  }
}

bool fetchShouldRetry(const FetchResult& r) {
  switch (r.status) {
    case FetchStatus::Ok:
    case FetchStatus::ErrConfig:
      return false;
    case FetchStatus::ErrWifi:
      return true;
    case FetchStatus::ErrHttp:
      return r.httpCode <= 0 || r.httpCode >= 500 || r.httpCode == 408 || r.httpCode == 429;
    case FetchStatus::ErrParse:
      return r.parse == ParseStatus::ErrJson;
  }
  return false;
}

// ---- History window ----

HistoryPlan planHistory(const int64_t now, const OvernightTitles titles, const float offsetMb) {
  HistoryPlan h;
  const bool yest = titles == OvernightTitles::YesterdayToday;
  const int64_t today0 = localMidnight(now, 0);
  h.timeEnd = now;
  h.timeStart = now - 24 * 3600 - 300;
  if (yest) {
    const int64_t y0 = localMidnight(now, -1);
    if (y0 < h.timeStart) h.timeStart = y0;
    h.window.dayStart = y0;
    h.window.dayEnd = today0;
  } else {
    h.window.dayStart = today0;
    h.window.dayEnd = localMidnight(now, 1);
  }
  h.window.now = now;
  h.window.pressureOffsetMb = std::isnan(offsetMb) ? 0.0f : offsetMb;
  return h;
}

// ---- Schedule planner ----

uint32_t sleepSecondsUntil(const int64_t wakeEpoch, const int64_t nowEpoch, const uint32_t minSeconds) {
  int64_t d = wakeEpoch - nowEpoch;
  if (d < static_cast<int64_t>(minSeconds)) d = static_cast<int64_t>(minSeconds);
  if (d > static_cast<int64_t>(kMaxSleepWakeSeconds)) d = static_cast<int64_t>(kMaxSleepWakeSeconds);
  return static_cast<uint32_t>(d);
}

Plan planWake(const ScheduleInput& in) {
  Plan p;
  p.chargeMeMode = in.chargeMeMode;
  p.chargeMeShown = in.chargeMeShown;

  // Battery hysteresis (needs no clock, no Wi-Fi).
  bool recovered = false;
  if (in.battPercent >= 0 && in.battPercent <= 100) {
    if (!in.chargeMeMode && in.battPercent <= kBattLowPct) {
      p.chargeMeMode = true;
      p.chargeMeShown = false;
    } else if (in.chargeMeMode && in.battPercent >= kBattRecoverPct) {
      p.chargeMeMode = false;
      p.chargeMeShown = false;
      recovered = true;
    }
  }
  if (p.chargeMeMode) {
    p.action = PlanAction::ChargeMe;
    p.drawChargeMe = !p.chargeMeShown;
    p.chargeMeShown = true;
    p.sleepSeconds = kChargeSleepSeconds;
    p.wakeEpoch = in.timeValid ? in.nowEpoch + static_cast<int64_t>(p.sleepSeconds) : 0;
    return p;
  }

  if (!in.timeValid) {
    p.action = PlanAction::NeedTime;
    return p;
  }

  const int intervalMin = clampIntervalMin(in.intervalMin);
  const int quietStartHour = clampHour(in.quietStartHour, kDefaultQuietStartHour);
  const int quietEndHour = clampHour(in.quietEndHour, kDefaultQuietEndHour);
  const bool quietActive = in.quietEnabled && (quietStartHour != quietEndHour);

  struct tm eff;
  if (!localTm(in.nowEpoch + kSchedDriftPadS, &eff)) {
    p.action = PlanAction::Live;
    p.sleepSeconds = static_cast<uint32_t>(intervalMin) * 60u;
    p.wakeEpoch = in.nowEpoch + static_cast<int64_t>(p.sleepSeconds);
    return p;
  }
  eff.tm_min = (eff.tm_min / intervalMin) * intervalMin;
  eff.tm_sec = 0;

  const int m = eff.tm_hour * 60 + eff.tm_min;
  const int quietStart = quietStartHour * 60;
  const int quietEnd = quietEndHour * 60;
  const bool userWake = in.reason != WakeReason::Timer || recovered;

  bool inQuiet = false;
  if (quietActive) {
    if (quietStart > quietEnd) {
      inQuiet = (m >= quietStart || m < quietEnd);
    } else {
      inQuiet = (m >= quietStart && m < quietEnd);
    }
  }

  if (!inQuiet) {
    p.action = PlanAction::Live;
  } else if (m == quietStart && in.reason == WakeReason::Timer) {
    p.action = PlanAction::Overnight;
    p.titles = OvernightTitles::TodayTomorrow;
  } else if (userWake) {
    p.action = PlanAction::Overnight;
    p.titles =
        (quietStart > quietEnd && m < quietEnd) ? OvernightTitles::YesterdayToday : OvernightTitles::TodayTomorrow;
  } else {
    p.action = PlanAction::SleepOnly;
  }

  // Next wake (DST-safe via mktime).
  if (!quietActive) {
    const int nextMin = m + intervalMin;
    if (nextMin >= 24 * 60) {
      p.wakeEpoch = localAt(eff, 1, (nextMin - 24 * 60) / 60, (nextMin - 24 * 60) % 60);
    } else {
      p.wakeEpoch = localAt(eff, 0, nextMin / 60, nextMin % 60);
    }
  } else if (quietStart > quietEnd) {
    if (m < quietEnd) {
      p.wakeEpoch = localAt(eff, 0, quietEndHour, 0);
    } else if (m < quietStart) {
      int n = m + intervalMin;
      if (n > quietStart) n = quietStart;
      p.wakeEpoch = localAt(eff, 0, n / 60, n % 60);
    } else {
      p.wakeEpoch = localAt(eff, 1, quietEndHour, 0);
    }
  } else {
    if (m >= quietStart && m < quietEnd) {
      p.wakeEpoch = localAt(eff, 0, quietEndHour, 0);
    } else {
      int n = m + intervalMin;
      if (m < quietStart && n > quietStart) n = quietStart;
      if (n >= 24 * 60) {
        p.wakeEpoch = localAt(eff, 1, (n - 24 * 60) / 60, (n - 24 * 60) % 60);
      } else {
        p.wakeEpoch = localAt(eff, 0, n / 60, n % 60);
      }
    }
  }

  p.sleepSeconds = sleepSecondsUntil(p.wakeEpoch, in.nowEpoch, kMinSleepWakeSeconds);
  return p;
}

// ---- Config & cache serialization ----

int clampIntervalMin(const int m) {
  if (m <= 15) return 15;
  if (m <= 30) return 30;
  return 60;
}

int clampHour(const int h, const int fallback) {
  if (h < 0 || h > 23) return fallback;
  return h;
}

std::string sanitizeSingleLine(std::string_view raw, const size_t maxLen) {
  raw = trimView(raw);
  std::string out;
  out.reserve(std::min(raw.size(), maxLen));
  for (char c : raw) {
    if (out.size() >= maxLen) break;
    if (c == '\r' || c == '\n') continue;
    if (static_cast<unsigned char>(c) < 0x20u) continue;
    out.push_back(c);
  }
  return out;
}

std::string encodeConfig(const Config& cfg) {
  std::string out;
  out.reserve(384);
  out += "version=1\n";
  out += "token=" + sanitizeSingleLine(cfg.token, 96) + "\n";
  out += "station_id=" + std::to_string(cfg.stationId) + "\n";
  out += "device_id=" + std::to_string(cfg.deviceId) + "\n";
  out += "label=" + sanitizeSingleLine(cfg.label, kLabelLen - 1) + "\n";
  out += "tz=" + sanitizeSingleLine(cfg.tz, 64) + "\n";
  out += "interval_min=" + std::to_string(clampIntervalMin(cfg.intervalMin)) + "\n";
  out += "quiet_enabled=" + std::string(cfg.quietEnabled ? "1" : "0") + "\n";
  out += "quiet_start=" + std::to_string(clampHour(cfg.quietStartHour, kDefaultQuietStartHour)) + "\n";
  out += "quiet_end=" + std::to_string(clampHour(cfg.quietEndHour, kDefaultQuietEndHour)) + "\n";
  out += "sleep_display=" + std::string(cfg.sleepDisplay ? "1" : "0") + "\n";
  out += "awake_refresh=" + std::string(cfg.awakeRefresh ? "1" : "0") + "\n";
  out += "orientation=" + std::string(cfg.orientation == LandscapeDir::CW ? "1" : "0") + "\n";
  out += "charge_me_mode=" + std::string(cfg.chargeMeMode ? "1" : "0") + "\n";
  out += "charge_me_shown=" + std::string(cfg.chargeMeShown ? "1" : "0") + "\n";
  out += "last_good_epoch=" + std::to_string(cfg.lastGoodEpoch) + "\n";
  out += "next_wake_epoch=" + std::to_string(cfg.nextWakeEpoch) + "\n";
  return out;
}

bool decodeConfig(std::string_view text, Config& out) {
  Config parsed;
  bool sawAny = false;
  size_t pos = 0;
  while (pos < text.size()) {
    size_t nl = text.find('\n', pos);
    if (nl == std::string_view::npos) nl = text.size();
    std::string_view line = trimView(text.substr(pos, nl - pos));
    pos = nl + 1;
    if (line.empty() || line[0] == '#') continue;
    const size_t eq = line.find('=');
    if (eq == std::string_view::npos) continue;
    const std::string_view key = trimView(line.substr(0, eq));
    const std::string_view val = trimView(line.substr(eq + 1));
    sawAny = true;

    uint32_t u32 = 0;
    int64_t i64 = 0;
    if (key == "token") {
      parsed.token = sanitizeSingleLine(val, 96);
    } else if (key == "station_id" && parseUint32(val, u32)) {
      parsed.stationId = u32;
    } else if (key == "device_id" && parseUint32(val, u32)) {
      parsed.deviceId = u32;
    } else if (key == "label") {
      const std::string clean = sanitizeSingleLine(val, kLabelLen - 1);
      if (!clean.empty()) parsed.label = clean;
    } else if (key == "tz") {
      const std::string clean = sanitizeSingleLine(val, 64);
      if (!clean.empty()) parsed.tz = clean;
    } else if (key == "interval_min" && parseInt64(val, i64)) {
      parsed.intervalMin = clampIntervalMin(static_cast<int>(i64));
    } else if (key == "quiet_enabled") {
      parsed.quietEnabled = parseBoolVal(val);
    } else if (key == "quiet_start" && parseInt64(val, i64)) {
      parsed.quietStartHour = clampHour(static_cast<int>(i64), kDefaultQuietStartHour);
    } else if (key == "quiet_end" && parseInt64(val, i64)) {
      parsed.quietEndHour = clampHour(static_cast<int>(i64), kDefaultQuietEndHour);
    } else if (key == "sleep_display") {
      parsed.sleepDisplay = parseBoolVal(val);
    } else if (key == "awake_refresh") {
      parsed.awakeRefresh = parseBoolVal(val);
    } else if (key == "orientation") {
      parsed.orientation = (val == "1" || val == "cw" || val == "CW") ? LandscapeDir::CW : LandscapeDir::CCW;
    } else if (key == "charge_me_mode") {
      parsed.chargeMeMode = parseBoolVal(val);
    } else if (key == "charge_me_shown") {
      parsed.chargeMeShown = parseBoolVal(val);
    } else if (key == "last_good_epoch" && parseInt64(val, i64) && i64 >= 0) {
      parsed.lastGoodEpoch = i64;
    } else if (key == "next_wake_epoch" && parseInt64(val, i64) && i64 >= 0) {
      parsed.nextWakeEpoch = i64;
    }
  }
  if (!sawAny) return false;
  out = parsed;
  return true;
}

uint32_t checksumBytes(const uint8_t* data, const size_t len) {
  uint32_t h = 2166136261u;
  for (size_t i = 0; i < len; ++i) {
    h ^= data[i];
    h *= 16777619u;
  }
  return h;
}

void packCacheBlob(const WeatherData& data, CacheBlob& out) {
  std::memset(&out, 0, sizeof(out));
  out.magic = kCacheMagic;
  out.version = kCacheVersion;
  out.data = data;
  out.checksum = checksumBytes(reinterpret_cast<const uint8_t*>(&out.data), sizeof(out.data));
}

bool unpackCacheBlob(const CacheBlob& blob, WeatherData& out) {
  if (blob.magic != kCacheMagic || blob.version != kCacheVersion) return false;
  const uint32_t expected = checksumBytes(reinterpret_cast<const uint8_t*>(&blob.data), sizeof(blob.data));
  if (blob.checksum != expected) return false;
  if (!blob.data.valid) return false;
  out = blob.data;
  return true;
}

}  // namespace tempest
