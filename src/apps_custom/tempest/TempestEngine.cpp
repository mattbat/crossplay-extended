#include "TempestEngine.h"

#include <Arduino.h>
#include <HalStorage.h>
#include <Logging.h>
#include <Memory.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>

#include "../../CrossPointSettings.h"
#include "../../apps_local/ClockFloor.h"
#include "../../apps_local/rss/RssFetch.h"
#include "TempestParse.h"
#include "TempestScreens.h"

#if !defined(SIMULATOR)
#include <BatteryMonitor.h>
#include <TrustedTime.h>
#include <WiFi.h>

#include "../../DevMode.h"
#include "../../WifiCredentialStore.h"
#endif

namespace tempest {
namespace engine {

namespace {

constexpr const char* kTag = "TEMPEST";
constexpr uint32_t kJoinTimeoutMs = 12000;
constexpr size_t kMaxForecastBytes = 96 * 1024;
constexpr size_t kMaxSmallJsonBytes = 32 * 1024;

// RAII timezone guard so Tempest POSIX TZ never clobbers system TZ.
class ScopedTz {
 public:
  explicit ScopedTz(const char* tzPosix) {
    const char* cur = std::getenv("TZ");
    if (cur) {
      hadPrev_ = true;
      prev_ = cur;
    }
    applyTimezone(tzPosix);
  }
  ~ScopedTz() {
#ifdef _WIN32
    if (hadPrev_) {
      _putenv_s("TZ", prev_.c_str());
    } else {
      _putenv_s("TZ", "");
    }
    _tzset();
#else
    if (hadPrev_) {
      setenv("TZ", prev_.c_str(), 1);
    } else {
      unsetenv("TZ");
    }
    tzset();
#endif
  }

 private:
  bool hadPrev_ = false;
  std::string prev_;
};

#if !defined(SIMULATOR)
class HeadlessRadioLease {
 public:
  HeadlessRadioLease() {
    if (WiFi.status() == WL_CONNECTED) {
      held_ = true;
      return;
    }
    if (devmode::holdsRadio()) {
      LOG_INF(kTag, "Developer Mode holds radio; skipping headless wake fetch");
      return;
    }
    WIFI_STORE.loadFromFile();
    const std::string ssid = WIFI_STORE.getLastConnectedSsid();
    if (ssid.empty()) {
      LOG_INF(kTag, "No saved Wi-Fi SSID for headless wake");
      return;
    }
    const auto cred = WIFI_STORE.findCredential(ssid);
    if (!cred.has_value()) {
      LOG_INF(kTag, "Saved Wi-Fi credential missing");
      return;
    }

    devmode::pause();
    yieldedDev_ = true;
    WiFi.mode(WIFI_STA);
    WiFi.begin(ssid.c_str(), cred->password.empty() ? nullptr : cred->password.c_str());
    broughtUp_ = true;

    const unsigned long deadline = millis() + kJoinTimeoutMs;
    while (static_cast<long>(deadline - millis()) > 0) {
      if (WiFi.status() == WL_CONNECTED) {
        LOG_INF(kTag, "Headless joined '%s'", ssid.c_str());
        held_ = true;
        return;
      }
      delay(100);
    }
    LOG_ERR(kTag, "Headless Wi-Fi join timed out");
  }

  ~HeadlessRadioLease() {
    if (broughtUp_) {
      if (WiFi.status() == WL_CONNECTED) WiFi.disconnect(true);
      WiFi.mode(WIFI_OFF);
    }
    if (yieldedDev_) {
      devmode::resume();
    }
  }

  bool held() const { return held_; }

 private:
  bool held_ = false;
  bool broughtUp_ = false;
  bool yieldedDev_ = false;
};
#else
class HeadlessRadioLease {
 public:
  bool held() const { return true; }
};
#endif

FetchResult makeResult(const FetchStatus s, const char* what, const int httpCode = 0,
                       const ParseStatus ps = ParseStatus::Ok) {
  FetchResult r;
  r.status = s;
  r.httpCode = httpCode;
  r.parse = ps;
  std::snprintf(r.what, sizeof(r.what), "%s", what ? what : "");
  return r;
}

FetchResult getStringOnce(const char* url, const char* what, const size_t maxBytes, std::string& out,
                          const std::function<bool()>& poll) {
  char safe[200];
  redactUrl(url, safe, sizeof(safe));
  LOG_INF(kTag, "GET %s", safe);

  out.clear();
  bool overLimit = false;
  const rss::FetchOutcome outcome = rss::fetchStreaming(
      url,
      [&out, &overLimit, maxBytes](const uint8_t* data, const size_t len) {
        if (out.size() + len > maxBytes) {
          overLimit = true;
          return false;
        }
        out.append(reinterpret_cast<const char*>(data), len);
        return true;
      },
      poll);

  if (outcome.aborted) {
    return makeResult(FetchStatus::ErrHttp, what, -2);
  }
  if (!outcome.complete || overLimit) {
    return makeResult(FetchStatus::ErrHttp, what, outcome.status > 0 ? outcome.status : -1);
  }
  return makeResult(FetchStatus::Ok, what, outcome.status);
}

template <class Fn>
FetchResult getWithRetry(const char* url, const char* what, Fn&& runOnce, const std::function<bool()>& poll) {
  FetchResult r = runOnce();
  if (r.status != FetchStatus::Ok && fetchShouldRetry(r)) {
    if (poll && poll()) return r;
    LOG_INF(kTag, "Retrying %s (status=%d http=%d)", what, static_cast<int>(r.status), r.httpCode);
    delay(400);
    if (poll && poll()) return r;
    r = runOnce();
  }
  return r;
}

bool renderScreenToSleep(const Config& cfg, const std::function<void(TempestGfx&)>& drawFn) {
  auto buf = makeUniqueNoThrow<uint8_t[]>(kFbBytes);
  if (!buf) {
    LOG_ERR(kTag, "OOM allocating %u byte Tempest canvas", static_cast<unsigned>(kFbBytes));
    return false;
  }
  TempestGfx g;
  g.begin(buf.get());
  {
    ScopedTz tzGuard(cfg.tz.c_str());
    drawFn(g);
  }
  return writeSleepBmp(g, cfg.orientation, /*configureSleepSettings=*/true);
}

}  // namespace

int64_t nowEpoch() {
  const int64_t now = static_cast<int64_t>(std::time(nullptr));
  return clockfloor::trusted(now) ? now : 0;
}

int readBatteryPercent() {
#if defined(SIMULATOR)
  return 85;
#else
  static const BatteryMonitor battery;
  uint16_t pct = 0;
  if (!battery.readPercentageChecked(pct)) return -1;
  if (pct == 0 && battery.readMillivolts() == 0) return -1;
  return static_cast<int>(pct);
#endif
}

float readBatteryVolts() {
#if defined(SIMULATOR)
  return 4.05f;
#else
  static const BatteryMonitor battery;
  const uint16_t mv = battery.readMillivolts();
  return mv > 0 ? (static_cast<float>(mv) / 1000.0f) : 0.0f;
#endif
}

bool syncTime(const uint32_t timeoutMs) {
#if defined(SIMULATOR)
  (void)timeoutMs;
  return nowEpoch() > 0;
#else
  if (WiFi.status() != WL_CONNECTED) return nowEpoch() > 0;
  return trustedtime::syncNow(timeoutMs) || nowEpoch() > 0;
#endif
}

bool loadConfig(Config& out) {
  if (!Storage.exists(kConfigPath)) return false;
  std::string text;
  if (!Storage.readFileToString(kTag, kConfigPath, 2048, text)) return false;
  return decodeConfig(text, out);
}

bool saveConfig(const Config& cfg) {
  Storage.ensureDirectoryExists("/.crosspoint");
  const std::string encoded = encodeConfig(cfg);
  const std::string tmp = std::string(kConfigPath) + ".tmp";
  {
    HalFile file;
    if (!Storage.openFileForWrite(kTag, tmp.c_str(), file)) return false;
    if (file.write(encoded.data(), encoded.size()) != encoded.size()) {
      file.close();
      Storage.remove(tmp.c_str());
      return false;
    }
    file.flush();
  }
  if (!Storage.replaceFile(tmp.c_str(), kConfigPath)) {
    Storage.remove(tmp.c_str());
    LOG_ERR(kTag, "Failed to save %s", kConfigPath);
    return false;
  }
  return true;
}

bool loadCache(WeatherData& out) {
  if (!Storage.exists(kCachePath)) return false;
  auto blob = makeUniqueNoThrow<CacheBlob>();
  if (!blob) {
    LOG_ERR(kTag, "OOM loading Tempest cache");
    return false;
  }
  HalFile file;
  if (!Storage.openFileForRead(kTag, kCachePath, file)) return false;
  if (file.read(reinterpret_cast<uint8_t*>(blob.get()), sizeof(CacheBlob)) != static_cast<int>(sizeof(CacheBlob))) {
    return false;
  }
  return unpackCacheBlob(*blob, out);
}

bool saveCache(const WeatherData& data) {
  Storage.ensureDirectoryExists("/.crosspoint");
  auto blob = makeUniqueNoThrow<CacheBlob>();
  if (!blob) {
    LOG_ERR(kTag, "OOM saving Tempest cache");
    return false;
  }
  packCacheBlob(data, *blob);
  const std::string tmp = std::string(kCachePath) + ".tmp";
  {
    HalFile file;
    if (!Storage.openFileForWrite(kTag, tmp.c_str(), file)) return false;
    if (file.write(reinterpret_cast<const uint8_t*>(blob.get()), sizeof(CacheBlob)) != sizeof(CacheBlob)) {
      file.close();
      Storage.remove(tmp.c_str());
      return false;
    }
    file.flush();
  }
  if (!Storage.replaceFile(tmp.c_str(), kCachePath)) {
    Storage.remove(tmp.c_str());
    LOG_ERR(kTag, "Failed to save %s", kCachePath);
    return false;
  }
  return true;
}

FetchResult fetchAll(Config& cfg, WeatherData& out, const OvernightTitles titles, const std::function<bool()>& poll) {
  if (!cfg.isConfigured()) {
    return makeResult(FetchStatus::ErrConfig, "station");
  }

  int64_t now = nowEpoch();
  if (now <= 0) {
    syncTime(5000);
    now = nowEpoch();
  }

  weatherDataInit(out);
  char url[320];
  std::string body;

  // 1. better_forecast
  tempestUrlForecast(url, sizeof(url), cfg.token.c_str(), cfg.stationId);
  FetchResult r = getWithRetry(
      url, "forecast",
      [&] {
        FetchResult gr = getStringOnce(url, "forecast", kMaxForecastBytes, body, poll);
        if (gr.status != FetchStatus::Ok) return gr;
        const ParseStatus ps = parseBetterForecast(body.data(), body.size(), out);
        if (ps != ParseStatus::Ok) return makeResult(FetchStatus::ErrParse, "forecast", gr.httpCode, ps);
        return gr;
      },
      poll);
  if (r.status != FetchStatus::Ok) return r;

  // If device clock was still missing, adopt forecast's own observation timestamp.
  if (now <= 0 && out.cur.time > 0) now = static_cast<int64_t>(out.cur.time);

  // 2. observations/station
  tempestUrlStationObs(url, sizeof(url), cfg.token.c_str(), cfg.stationId);
  r = getWithRetry(
      url, "obs",
      [&] {
        FetchResult gr = getStringOnce(url, "obs", kMaxSmallJsonBytes, body, poll);
        if (gr.status != FetchStatus::Ok) return gr;
        const ParseStatus ps = parseStationObs(body.data(), body.size(), out);
        if (ps != ParseStatus::Ok) return makeResult(FetchStatus::ErrParse, "obs", gr.httpCode, ps);
        return gr;
      },
      poll);
  if (r.status != FetchStatus::Ok) return r;

  // 3. Auto-discover ST deviceId once if not configured yet.
  if (cfg.deviceId == 0) {
    tempestUrlStations(url, sizeof(url), cfg.token.c_str());
    uint32_t discovered = 0;
    r = getWithRetry(
        url, "stations",
        [&] {
          FetchResult gr = getStringOnce(url, "stations", kMaxSmallJsonBytes, body, poll);
          if (gr.status != FetchStatus::Ok) return gr;
          const ParseStatus ps = parseStations(body.data(), body.size(), cfg.stationId, discovered);
          if (ps != ParseStatus::Ok) return makeResult(FetchStatus::ErrParse, "stations", gr.httpCode, ps);
          return gr;
        },
        poll);
    if (r.status != FetchStatus::Ok) return r;
    if (discovered == 0) return makeResult(FetchStatus::ErrConfig, "device");
    cfg.deviceId = discovered;
    saveConfig(cfg);
  }

  // 4. Stream-parse 24h device history row by row (constant RAM!).
  if (now > 0 && cfg.deviceId != 0) {
    HistoryPlan hp;
    {
      ScopedTz tzGuard(cfg.tz.c_str());
      hp = planHistory(now, titles, out.pressureOffsetMb);
    }
    tempestUrlDeviceHistory(url, sizeof(url), cfg.token.c_str(), cfg.deviceId, hp.timeStart, hp.timeEnd);
    r = getWithRetry(
        url, "history",
        [&] {
          char safe[200];
          redactUrl(url, safe, sizeof(safe));
          LOG_INF(kTag, "GET %s (stream)", safe);
          auto parser = makeUniqueNoThrow<HistoryStreamParser>(hp.window);
          if (!parser) return makeResult(FetchStatus::ErrParse, "history", 0, ParseStatus::ErrJson);
          const rss::FetchOutcome outcome = rss::fetchStreaming(
              url, [&](const uint8_t* data, const size_t len) { return parser->feed(data, len); }, poll);
          if (outcome.aborted) return makeResult(FetchStatus::ErrHttp, "history", -2);
          if (!outcome.complete && !outcome.stopped) {
            return makeResult(FetchStatus::ErrHttp, "history", outcome.status > 0 ? outcome.status : -1);
          }
          const ParseStatus ps = parser->finish(out);
          if (ps != ParseStatus::Ok) return makeResult(FetchStatus::ErrParse, "history", outcome.status, ps);
          return makeResult(FetchStatus::Ok, "history", outcome.status);
        },
        poll);
    // History is helpful for charts, but don't discard valid live forecast if history momentarily fails.
    if (r.status != FetchStatus::Ok) {
      LOG_ERR(kTag, "History fetch failed (status=%d http=%d); keeping forecast+obs", static_cast<int>(r.status),
              r.httpCode);
    }
  }

  out.fetchedEpoch = now > 0 ? static_cast<uint32_t>(now) : out.cur.time;
  return makeResult(FetchStatus::Ok, "all");
}

void applySleepSettings() {
  bool changed = false;
  if (SETTINGS.sleepScreen != CrossPointSettings::SLEEP_SCREEN_MODE::CUSTOM) {
    SETTINGS.sleepScreen = CrossPointSettings::SLEEP_SCREEN_MODE::CUSTOM;
    changed = true;
  }
  if (SETTINGS.quickResumeSleepScreen == CrossPointSettings::QUICK_RESUME_SLEEP_SCREEN::QUICK_RESUME_AFTER_TIMEOUT) {
    SETTINGS.quickResumeSleepScreen = CrossPointSettings::QUICK_RESUME_SLEEP_SCREEN::QUICK_RESUME_NEVER;
    changed = true;
  }
  if (changed) {
    SETTINGS.saveToFile();
  }
}

bool writeSleepBmp(const TempestGfx& g, const LandscapeDir dir, const bool configureSleepSettings) {
  uint8_t header[kSleepBmpHeaderBytes];
  writeSleepBmpHeader(header);

  uint8_t rowBuf[kSleepBmpRowBytes];
  Storage.remove(kSleepBmpPartPath);
  {
    HalFile dst;
    if (!Storage.openFileForWrite(kTag, kSleepBmpPartPath, dst)) {
      LOG_ERR(kTag, "Failed to open %s", kSleepBmpPartPath);
      return false;
    }
    if (dst.write(header, sizeof(header)) != sizeof(header)) {
      dst.close();
      Storage.remove(kSleepBmpPartPath);
      return false;
    }
    for (int y = 0; y < kSleepBmpHeight; ++y) {
      encodeSleepBmpRow(g, dir, y, rowBuf);
      if (dst.write(rowBuf, sizeof(rowBuf)) != sizeof(rowBuf)) {
        dst.close();
        Storage.remove(kSleepBmpPartPath);
        return false;
      }
    }
    dst.flush();
    dst.close();
  }

  Storage.remove(kSleepBmpPath);
  if (!Storage.rename(kSleepBmpPartPath, kSleepBmpPath)) {
    Storage.remove(kSleepBmpPartPath);
    LOG_ERR(kTag, "Failed to commit %s", kSleepBmpPath);
    return false;
  }
  if (configureSleepSettings) applySleepSettings();
  LOG_INF(kTag, "Wrote %s (%u bytes)", kSleepBmpPath, static_cast<unsigned>(kSleepBmpTotalBytes));
  return true;
}

bool renderAndPinLive(const Config& cfg, const WeatherData& data, const ScreenStatus& st) {
  return renderScreenToSleep(cfg, [&](TempestGfx& g) { drawLive(g, data, st); });
}

bool renderAndPinOvernight(const Config& cfg, const WeatherData& data, const ScreenStatus& st,
                           const OvernightTitles titles) {
  return renderScreenToSleep(cfg, [&](TempestGfx& g) { drawOvernight(g, data, st, titles); });
}

bool renderAndPinChargeMe(const Config& cfg, const ScreenStatus& st) {
  return renderScreenToSleep(cfg, [&](TempestGfx& g) { drawChargeMe(g, st); });
}

bool renderAndPinError(const Config& cfg, const char* reason, const ScreenStatus& st) {
  return renderScreenToSleep(cfg, [&](TempestGfx& g) { drawError(g, reason, st); });
}

// ---- Deep-sleep timer hooks ----

uint32_t resleepSeconds() {
  Config cfg;
  if (!loadConfig(cfg) || !cfg.sleepDisplay || !cfg.isConfigured()) return 0;
  if (cfg.chargeMeMode) return kChargeSleepSeconds;
  const int64_t now = nowEpoch();
  if (now > 0 && cfg.nextWakeEpoch > now) {
    return sleepSecondsUntil(cfg.nextWakeEpoch, now, kMinSleepWakeSeconds);
  }
  return static_cast<uint32_t>(clampIntervalMin(cfg.intervalMin)) * 60u;
}

bool onTimerWake(uint32_t& nextWakeSeconds) {
  nextWakeSeconds = 0;
  Config cfg;
  if (!loadConfig(cfg) || !cfg.sleepDisplay || !cfg.isConfigured()) return false;

  // Read battery BEFORE touching Wi-Fi so radio sag does not distort the reading.
  const int battPct = readBatteryPercent();
  const float battV = readBatteryVolts();

  int64_t now = nowEpoch();
  ScheduleInput sin{};
  sin.timeValid = now > 0;
  sin.nowEpoch = now;
  sin.reason = WakeReason::Timer;
  sin.battPercent = battPct;
  sin.chargeMeMode = cfg.chargeMeMode;
  sin.chargeMeShown = cfg.chargeMeShown;
  sin.intervalMin = cfg.intervalMin;
  sin.quietEnabled = cfg.quietEnabled;
  sin.quietStartHour = cfg.quietStartHour;
  sin.quietEndHour = cfg.quietEndHour;

  Plan plan;
  {
    ScopedTz tzGuard(cfg.tz.c_str());
    plan = planWake(sin);
  }

  if (plan.action == PlanAction::ChargeMe) {
    cfg.chargeMeMode = plan.chargeMeMode;
    cfg.chargeMeShown = plan.chargeMeShown;
    cfg.nextWakeEpoch = plan.wakeEpoch;
    saveConfig(cfg);
    nextWakeSeconds = plan.sleepSeconds;
    if (!plan.drawChargeMe) return false;
    ScreenStatus st{};
    st.nowEpoch = now;
    st.batteryPercent = battPct;
    st.batteryVolts = battV;
    st.lastGoodEpoch = cfg.lastGoodEpoch;
    st.label = cfg.label.c_str();
    st.quietEndHour = cfg.quietEndHour;
    return renderAndPinChargeMe(cfg, st);
  }

  if (plan.action == PlanAction::SleepOnly) {
    cfg.chargeMeMode = plan.chargeMeMode;
    cfg.chargeMeShown = plan.chargeMeShown;
    cfg.nextWakeEpoch = plan.wakeEpoch;
    saveConfig(cfg);
    nextWakeSeconds = plan.sleepSeconds;
    return false;
  }

  // Need network (either NeedTime, Live, or Overnight).
  HeadlessRadioLease radio;
  bool fetchedOk = false;
  FetchResult fetchRes{};
  auto data = makeUniqueNoThrow<WeatherData>();
  if (!data) {
    nextWakeSeconds = static_cast<uint32_t>(clampIntervalMin(cfg.intervalMin)) * 60u;
    return false;
  }
  weatherDataInit(*data);

  if (radio.held()) {
    if (now <= 0) {
      syncTime(6000);
      now = nowEpoch();
      sin.timeValid = now > 0;
      sin.nowEpoch = now;
      ScopedTz tzGuard(cfg.tz.c_str());
      plan = planWake(sin);
    }
    if (plan.action == PlanAction::SleepOnly) {
      cfg.chargeMeMode = plan.chargeMeMode;
      cfg.chargeMeShown = plan.chargeMeShown;
      cfg.nextWakeEpoch = plan.wakeEpoch;
      saveConfig(cfg);
      nextWakeSeconds = plan.sleepSeconds;
      return false;
    }
    fetchRes = fetchAll(cfg, *data, plan.titles);
    fetchedOk = (fetchRes.status == FetchStatus::Ok);
  } else {
    fetchRes = makeResult(FetchStatus::ErrWifi, "wifi");
  }

  const int64_t endNow = nowEpoch() > 0 ? nowEpoch() : (now > 0 ? now : static_cast<int64_t>(data->fetchedEpoch));
  if (endNow > 0 && plan.wakeEpoch == 0) {
    sin.timeValid = true;
    sin.nowEpoch = endNow;
    ScopedTz tzGuard(cfg.tz.c_str());
    plan = planWake(sin);
  }

  cfg.chargeMeMode = plan.chargeMeMode;
  cfg.chargeMeShown = plan.chargeMeShown;
  if (fetchedOk) {
    cfg.lastGoodEpoch = endNow > 0 ? endNow : static_cast<int64_t>(data->fetchedEpoch);
    saveCache(*data);
  }
  cfg.nextWakeEpoch = plan.wakeEpoch;
  saveConfig(cfg);

  nextWakeSeconds = (plan.wakeEpoch > 0 && endNow > 0)
                        ? sleepSecondsUntil(plan.wakeEpoch, endNow, kMinSleepWakeSeconds)
                        : (plan.sleepSeconds > 0 ? plan.sleepSeconds
                                                 : static_cast<uint32_t>(clampIntervalMin(cfg.intervalMin)) * 60u);

  ScreenStatus st{};
  st.nowEpoch = endNow;
  st.batteryPercent = battPct;
  st.batteryVolts = battV;
  st.label = cfg.label.c_str();
  st.quietEndHour = cfg.quietEndHour;

  if (fetchedOk) {
    st.offline = false;
    st.lastGoodEpoch = cfg.lastGoodEpoch;
    if (plan.action == PlanAction::Overnight) {
      return renderAndPinOvernight(cfg, *data, st, plan.titles);
    }
    return renderAndPinLive(cfg, *data, st);
  }

  // Fetch failed: render OFFLINE with cached data if available, otherwise Error screen.
  if (loadCache(*data) && data->valid) {
    st.offline = true;
    st.lastGoodEpoch = cfg.lastGoodEpoch > 0 ? cfg.lastGoodEpoch : static_cast<int64_t>(data->fetchedEpoch);
    if (plan.action == PlanAction::Overnight) {
      return renderAndPinOvernight(cfg, *data, st, plan.titles);
    }
    return renderAndPinLive(cfg, *data, st);
  }

  char reason[96];
  describeFetchResult(fetchRes, reason, sizeof(reason));
  return renderAndPinError(cfg, reason, st);
}

uint32_t onSleep(bool& repaintNeeded, const bool unattended) {
  repaintNeeded = false;
  Config cfg;
  if (!loadConfig(cfg) || !cfg.sleepDisplay || !cfg.isConfigured()) return 0;

  if (unattended) {
    // Already handled during onTimerWake(); just return the saved alarm.
    return resleepSeconds();
  }

  const int64_t now = nowEpoch();
  if (now <= 0) {
    return static_cast<uint32_t>(clampIntervalMin(cfg.intervalMin)) * 60u;
  }

  ScheduleInput sin{};
  sin.timeValid = true;
  sin.nowEpoch = now;
  sin.reason = WakeReason::User;
  sin.battPercent = readBatteryPercent();
  sin.chargeMeMode = cfg.chargeMeMode;
  sin.chargeMeShown = cfg.chargeMeShown;
  sin.intervalMin = cfg.intervalMin;
  sin.quietEnabled = cfg.quietEnabled;
  sin.quietStartHour = cfg.quietStartHour;
  sin.quietEndHour = cfg.quietEndHour;

  Plan plan;
  {
    ScopedTz tzGuard(cfg.tz.c_str());
    plan = planWake(sin);
  }
  cfg.nextWakeEpoch = plan.wakeEpoch;
  saveConfig(cfg);
  return plan.sleepSeconds;
}

}  // namespace engine
}  // namespace tempest
