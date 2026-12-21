#include <cmath>
#include <cstdio>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

#include "../../src/apps_custom/tempest/TempestCharts.h"
#include "../../src/apps_custom/tempest/TempestCore.h"
#include "../../src/apps_custom/tempest/TempestData.h"
#include "../../src/apps_custom/tempest/TempestGfx.h"
#include "../../src/apps_custom/tempest/TempestIcons.h"
#include "../../src/apps_custom/tempest/TempestParse.h"
#include "../../src/apps_custom/tempest/TempestScreens.h"

namespace {

int gChecks = 0;
int gFails = 0;

void check(const bool cond, const char* msg) {
  ++gChecks;
  if (!cond) {
    ++gFails;
    std::fprintf(stderr, "FAIL: %s\n", msg);
  }
}

bool near(const float a, const float b, const float eps = 0.05f) { return std::isfinite(a) && std::fabs(a - b) <= eps; }

void testUnitsAndUrls() {
  check(near(tempest::cToF(0.0f), 32.0f), "0 C == 32 F");
  check(near(tempest::cToF(20.0f), 68.0f), "20 C == 68 F");
  check(near(tempest::msToMph(10.0f), 22.37f), "10 m/s -> mph");
  check(near(tempest::mmToIn(25.4f), 1.0f), "25.4 mm == 1 in");
  check(near(tempest::mbToInHg(1013.25f), 29.92f), "1013.25 mb -> inHg");
  check(near(tempest::kmToMi(10.0f), 6.21f), "10 km -> mi");
  check(std::strcmp(tempest::degToCompass(0.0f), "N") == 0, "0 deg == N");
  check(std::strcmp(tempest::degToCompass(180.0f), "S") == 0, "180 deg == S");
  check(std::strcmp(tempest::degToCompass(NAN), "--") == 0, "NAN compass == --");

  char url[256];
  char safe[256];
  tempest::tempestUrlForecast(url, sizeof(url), "secret-tok-123", 55555u);
  tempest::redactUrl(url, safe, sizeof(safe));
  check(std::strstr(safe, "secret-tok-123") == nullptr, "redactUrl hides token");
  check(std::strstr(safe, "token=REDACTED") != nullptr, "redactUrl writes REDACTED");
}

void testParsers() {
  static constexpr char kForecastJson[] = R"({
    "status": {"status_code": 0, "status_message": "SUCCESS"},
    "units": {"units_temp":"f","units_wind":"mph","units_pressure":"inhg","units_precip":"in","units_distance":"mi"},
    "current_conditions": {
      "time": 1763751600,
      "air_temperature": 62.5,
      "feels_like": 61.0,
      "conditions": "Partly Cloudy",
      "icon": "partly-cloudy-day",
      "wind_avg": 8.2,
      "wind_gust": 14.5,
      "wind_direction": 210,
      "relative_humidity": 54,
      "dew_point": 45.2,
      "sea_level_pressure": 30.08,
      "pressure_trend": "rising",
      "uv": 3.4,
      "solar_radiation": 420,
      "precip_probability": 15
    },
    "forecast": {
      "hourly": [
        {"time": 1763755200, "air_temperature": 64.0, "wind_gust": 15.0, "precip": 0.0, "precip_probability": 10, "icon": "partly-cloudy-day"},
        {"time": 1763758800, "air_temperature": 65.5, "wind_gust": 16.0, "precip": 0.02, "precip_probability": 40, "icon": "possibly-rainy-day"}
      ],
      "daily": [
        {"day_start_local": 1763704800, "air_temp_high": 68.0, "air_temp_low": 46.0, "icon": "partly-cloudy-day", "conditions": "Partly Cloudy", "precip_probability": 20, "sunrise": 1763729400, "sunset": 1763765400},
        {"day_start_local": 1763791200, "air_temp_high": 59.0, "air_temp_low": 41.0, "icon": "rainy", "conditions": "Rain Likely", "precip_probability": 75, "sunrise": 1763815860, "sunset": 1763851740}
      ]
    }
  })";

  tempest::WeatherData d;
  tempest::weatherDataInit(d);
  check(tempest::parseBetterForecast(kForecastJson, std::strlen(kForecastJson), d) == tempest::ParseStatus::Ok,
        "parseBetterForecast ok");
  check(d.valid && (d.have & tempest::HAVE_FORECAST), "forecast bit set");
  check(near(d.cur.tempF, 62.5f), "tempF parsed");
  check(d.cur.icon == tempest::ICON_PARTLY_DAY, "icon parsed");
  check(d.cur.pressureTrend == tempest::TREND_RISING, "pressure trend rising");
  check(d.hourlyCount == 2 && d.dailyCount == 2, "hourly and daily counts");
  check(d.hourly[1].precipProbPct == 40, "hourly precip prob");

  static constexpr char kObsJson[] = R"({
    "status": {"status_code": 0},
    "obs": [{
      "timestamp": 1763751600,
      "sea_level_pressure": 1018.5,
      "station_pressure": 990.5,
      "precip": 0.1,
      "precip_accum_last_1hr": 2.54,
      "precip_accum_local_day": 5.08,
      "precip_accum_local_yesterday": 1.27,
      "lightning_strike_count_last_1hr": 2,
      "lightning_strike_count_last_3hr": 7,
      "lightning_strike_last_distance": 16.09344,
      "lightning_strike_last_epoch": 1763751000
    }]
  })";
  check(tempest::parseStationObs(kObsJson, std::strlen(kObsJson), d) == tempest::ParseStatus::Ok, "parseStationObs ok");
  check(near(d.cur.rainTodayIn, 0.20f, 0.01f), "rain today mm->in");
  check(near(d.cur.rainRateInHr, 0.236f, 0.01f), "rain rate mm/min->in/hr");
  check(d.cur.strikes3h == 7 && near(d.cur.lastStrikeMi, 10.0f, 0.1f), "lightning strikes + distance");
  check(near(d.pressureOffsetMb, 28.0f, 0.1f), "pressure offset computed");

  static constexpr char kStationsJson[] = R"({
    "status": {"status_code": 0},
    "stations": [
      {"station_id": 100, "devices": [{"device_id": 111, "device_type": "HB"}]},
      {"station_id": 200, "devices": [{"device_id": 222, "device_type": "HB"}, {"device_id": 333444, "device_type": "ST"}]}
    ]
  })";
  uint32_t devId = 0;
  check(tempest::parseStations(kStationsJson, std::strlen(kStationsJson), 200u, devId) == tempest::ParseStatus::Ok &&
            devId == 333444u,
        "parseStations finds ST device");

  // Chunked streaming history test (7-byte chunks!).
  static constexpr char kHistJson[] = R"({
    "status": {"status_code": 0},
    "type": "obs_st",
    "obs": [
      [1763748000, 1.0, 2.0, 4.0, 180, 3, 990.0, 15.0, 60, 0, 1.0, 100, 1.27, 1, 0, 0, 2.75, 1],
      [1763751000, 1.0, 3.0, 6.0, 180, 3, 991.0, 20.0, 50, 0, 2.0, 200, 1.27, 1, 0, 2, 2.78, 1]
    ]
  })";
  tempest::HistoryWindow hw{};
  hw.now = 1763751600;
  hw.dayStart = 1763704800;
  hw.dayEnd = 1763791200;
  hw.pressureOffsetMb = 28.0f;

  tempest::HistoryStreamParser sp(hw);
  const size_t hlen = std::strlen(kHistJson);
  for (size_t pos = 0; pos < hlen; pos += 7) {
    const size_t chunk = (pos + 7 <= hlen) ? 7 : (hlen - pos);
    check(sp.feed(reinterpret_cast<const uint8_t*>(kHistJson + pos), chunk), "history feed chunk");
  }
  check(sp.finish(d) == tempest::ParseStatus::Ok, "history finish ok");
  check((d.have & tempest::HAVE_HISTORY) != 0, "HAVE_HISTORY set");
  check(d.today.valid && near(d.today.highF, 68.0f, 0.2f) && near(d.today.lowF, 59.0f, 0.2f), "day high/low");
  check(near(d.today.rainIn, 0.10f, 0.01f), "day rain sum");
  check(near(d.cur.stationBatteryV, 2.78f, 0.01f), "newest station battery V");
}

void testAlerts() {
  tempest::WeatherData d;
  tempest::weatherDataInit(d);
  d.have = tempest::HAVE_FORECAST | tempest::HAVE_OBS;
  d.cur.strikes3h = 0;
  d.cur.rainRateInHr = 0.0f;
  d.cur.uv = 4.0f;
  check(tempest::pickAlert(d).kind == tempest::AlertKind::None, "calm => no alert");

  d.cur.uv = 8.4f;
  auto a = tempest::pickAlert(d);
  check(a.kind == tempest::AlertKind::UV && std::strstr(a.headline, "very high") != nullptr, "UV 8 => very high");

  d.cur.rainRateInHr = 0.24f;
  d.cur.rainTodayIn = 0.65f;
  a = tempest::pickAlert(d);
  check(a.kind == tempest::AlertKind::Raining, "Rain overrides UV");

  d.cur.strikes3h = 12;
  d.cur.lastStrikeMi = 4.2f;
  a = tempest::pickAlert(d);
  check(a.kind == tempest::AlertKind::Lightning && std::strstr(a.headline, "12 lightning") != nullptr,
        "Lightning overrides Rain");
}

void testSchedule() {
  tempest::applyTimezone("CST6CDT,M3.2.0,M11.1.0");

  // 2025-11-21 14:00:00 CST (UTC-6) = 1763755200
  tempest::ScheduleInput sin{};
  sin.timeValid = true;
  sin.nowEpoch = 1763755200;
  sin.reason = tempest::WakeReason::Timer;
  sin.battPercent = 80;
  auto p = tempest::planWake(sin);
  check(p.action == tempest::PlanAction::Live, "2 PM timer -> Live");
  check(p.sleepSeconds == 1800, "2 PM -> next slot 1800s");

  // 22:00:00 CST = 1763784000
  sin.nowEpoch = 1763784000;
  p = tempest::planWake(sin);
  check(p.action == tempest::PlanAction::Overnight && p.titles == tempest::OvernightTitles::TodayTomorrow,
        "10 PM timer -> Overnight TodayTomorrow");
  check(p.sleepSeconds == 7 * 3600, "10 PM -> wake at 5 AM (7h)");

  // 02:00:00 CST (after midnight) timer wake -> SleepOnly; user wake -> Overnight YesterdayToday
  sin.nowEpoch = 1763798400;
  sin.reason = tempest::WakeReason::Timer;
  p = tempest::planWake(sin);
  check(p.action == tempest::PlanAction::SleepOnly, "2 AM timer -> SleepOnly");
  check(p.sleepSeconds == 3 * 3600, "2 AM -> wake at 5 AM (3h)");

  sin.reason = tempest::WakeReason::User;
  p = tempest::planWake(sin);
  check(p.action == tempest::PlanAction::Overnight && p.titles == tempest::OvernightTitles::YesterdayToday,
        "2 AM user wake -> Overnight YesterdayToday");

  // Battery low hysteresis
  sin.nowEpoch = 1763755200;
  sin.reason = tempest::WakeReason::Timer;
  sin.battPercent = 8;
  p = tempest::planWake(sin);
  check(p.action == tempest::PlanAction::ChargeMe && p.drawChargeMe && p.chargeMeMode && p.chargeMeShown,
        "low batt -> draw ChargeMe");

  sin.chargeMeMode = true;
  sin.chargeMeShown = true;
  sin.battPercent = 15;  // still below recover (20%)
  p = tempest::planWake(sin);
  check(p.action == tempest::PlanAction::ChargeMe && !p.drawChargeMe, "hysteresis stays in ChargeMe without redraw");

  sin.battPercent = 25;
  p = tempest::planWake(sin);
  check(p.action == tempest::PlanAction::Live && !p.chargeMeMode, "recovered >= 20% -> Live");
}

void testConfigAndCache() {
  tempest::Config cfg;
  cfg.token = "abc-123-tok";
  cfg.stationId = 98765u;
  cfg.deviceId = 43210u;
  cfg.label = "MY STATION";
  cfg.tz = "EST5EDT,M3.2.0,M11.1.0";
  cfg.intervalMin = 15;
  cfg.quietEnabled = true;
  cfg.quietStartHour = 23;
  cfg.quietEndHour = 6;
  cfg.sleepDisplay = true;
  cfg.awakeRefresh = true;
  cfg.orientation = tempest::LandscapeDir::CW;
  cfg.lastGoodEpoch = 1763755200;
  cfg.nextWakeEpoch = 1763756100;

  const std::string encoded = tempest::encodeConfig(cfg);
  tempest::Config out;
  check(tempest::decodeConfig(encoded, out), "decodeConfig succeeds");
  check(out.token == cfg.token && out.stationId == cfg.stationId && out.deviceId == cfg.deviceId, "config ids match");
  check(out.label == cfg.label && out.tz == cfg.tz && out.intervalMin == 15, "config display fields match");
  check(out.quietStartHour == 23 && out.quietEndHour == 6 && out.sleepDisplay && out.awakeRefresh,
        "config flags match");
  check(out.orientation == tempest::LandscapeDir::CW && out.lastGoodEpoch == cfg.lastGoodEpoch, "config orient+epoch");

  tempest::WeatherData d;
  tempest::weatherDataInit(d);
  d.valid = true;
  d.have = tempest::HAVE_FORECAST;
  d.cur.tempF = 71.5f;
  tempest::CacheBlob blob;
  tempest::packCacheBlob(d, blob);
  tempest::WeatherData d2;
  check(tempest::unpackCacheBlob(blob, d2) && near(d2.cur.tempF, 71.5f), "cache blob round-trip");
  blob.data.cur.tempF = 99.0f;
  check(!tempest::unpackCacheBlob(blob, d2), "corrupted cache blob rejected");
}

void testGfxAndScreens() {
  tempest::applyTimezone("CST6CDT,M3.2.0,M11.1.0");
  auto fb = std::make_unique<uint8_t[]>(tempest::kFbBytes);
  tempest::TempestGfx g;
  g.begin(fb.get());
  g.clear(tempest::COL_PAPER);
  check(g.get(0, 0) == tempest::COL_PAPER && g.get(799, 479) == tempest::COL_PAPER, "clear fills paper");

  // Rotation verification for Sleep BMP (CCW and CW).
  g.pixel(0, 0, tempest::COL_K);
  g.pixel(799, 0, tempest::COL_M);
  uint8_t hdr[tempest::kSleepBmpHeaderBytes];
  tempest::writeSleepBmpHeader(hdr);
  check(hdr[0] == 'B' && hdr[1] == 'M', "BMP magic");

  uint8_t row[tempest::kSleepBmpRowBytes];
  // Portrait sleep screen maps (px, py) -> physical (py, 479 - px).
  // CCW (phy = (lx, ly)): (0,0) -> (px=479, py=0), (799,0) -> (px=479, py=799).
  tempest::encodeSleepBmpRow(g, tempest::LandscapeDir::CCW, 0, row);
  check((row[479 >> 2] & 3) == tempest::COL_K, "CCW rotation maps (0,0) -> (px=479,py=0)");
  tempest::encodeSleepBmpRow(g, tempest::LandscapeDir::CCW, 799, row);
  check((row[479 >> 2] & 3) == tempest::COL_M, "CCW rotation maps (799,0) -> (px=479,py=799)");
  // CW (phy = (799-lx, 479-ly)): (0,0) -> (px=0, py=799), (799,0) -> (px=0, py=0).
  tempest::encodeSleepBmpRow(g, tempest::LandscapeDir::CW, 799, row);
  check(((row[0] >> 6) & 3) == tempest::COL_K, "CW rotation maps (0,0) -> (px=0,py=799)");
  tempest::encodeSleepBmpRow(g, tempest::LandscapeDir::CW, 0, row);
  check(((row[0] >> 6) & 3) == tempest::COL_M, "CW rotation maps (799,0) -> (px=0,py=0)");

  // Render all screens with synthetic data and assert zero NaN/inf anomalies.
  tempest::WeatherData d;
  tempest::weatherDataInit(d);
  d.valid = true;
  d.have = tempest::HAVE_FORECAST | tempest::HAVE_OBS | tempest::HAVE_HISTORY;
  d.fetchedEpoch = 1763755200;
  d.cur.time = 1763755200;
  d.cur.tempF = 72.0f;
  d.cur.windMph = 9.0f;
  d.cur.rainTodayIn = 0.12f;
  d.cur.humidityPct = 58;
  d.cur.icon = tempest::ICON_PARTLY_DAY;
  std::snprintf(d.cur.conditions, sizeof(d.cur.conditions), "Partly Cloudy");
  d.histStartEpoch = 1763755200 - 23 * 3600;
  for (int i = 0; i < tempest::kHistBuckets; ++i) {
    d.hist[i].valid = true;
    d.hist[i].tempF = 60.0f + static_cast<float>(i) * 0.5f;
    d.hist[i].rainIn = (i == 20) ? 0.08f : 0.0f;
  }
  d.today.valid = true;
  d.today.highF = 74.0f;
  d.today.lowF = 52.0f;
  d.today.rainIn = 0.12f;
  d.hourlyCount = 36;
  for (int i = 0; i < d.hourlyCount; ++i) {
    d.hourly[i].time = 1763755200u + static_cast<uint32_t>((i + 1) * 3600);
    d.hourly[i].tempF = 72.0f - static_cast<float>(i % 12);
    d.hourly[i].precipProbPct = static_cast<uint8_t>((i % 6 == 0) ? 45 : 10);
  }
  d.dailyCount = 2;
  d.daily[0].dayStart = 1763704800;
  d.daily[0].highF = 74.0f;
  d.daily[0].lowF = 52.0f;
  d.daily[0].sunrise = 1763729400;
  d.daily[1].dayStart = 1763791200;
  d.daily[1].highF = 66.0f;
  d.daily[1].lowF = 44.0f;
  d.daily[1].icon = tempest::ICON_RAINY;
  d.daily[1].sunrise = 1763815860;
  std::snprintf(d.daily[1].conditions, sizeof(d.daily[1].conditions), "Rain Likely");

  tempest::ScreenStatus st{};
  st.nowEpoch = 1763755200;
  st.lastGoodEpoch = 1763755200;
  st.batteryPercent = 82;
  st.batteryVolts = 4.02f;

  tempest::screenTextAnomaliesReset();
  tempest::drawLive(g, d, st);
  st.offline = true;
  tempest::drawLive(g, d, st);
  st.offline = false;
  d.cur.strikes3h = 5;
  d.cur.lastStrikeMi = 3.0f;
  tempest::drawLive(g, d, st);
  d.cur.strikes3h = 0;
  tempest::drawOvernight(g, d, st, tempest::OvernightTitles::TodayTomorrow);
  tempest::drawOvernight(g, d, st, tempest::OvernightTitles::YesterdayToday);
  tempest::drawChargeMe(g, st);
  tempest::drawError(g, "Tempest API error: HTTP 503 (forecast)", st);
  tempest::drawSetupNeeded(g, st);
  check(tempest::screenTextAnomalies() == 0, "zero NaN/inf text anomalies across all screens");
}

}  // namespace

int main() {
  testUnitsAndUrls();
  testParsers();
  testAlerts();
  testSchedule();
  testConfigAndCache();
  testGfxAndScreens();
  std::printf("tempest host-tests: %d checks, %d failed\n", gChecks, gFails);
  return gFails == 0 ? 0 : 1;
}
