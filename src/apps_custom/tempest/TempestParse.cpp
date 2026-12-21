#include "TempestParse.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace tempest {

namespace {

struct IconName {
  const char* name;
  IconKey key;
};

constexpr IconName kIcons[] = {
    {"clear-day", ICON_CLEAR_DAY},
    {"clear-night", ICON_CLEAR_NIGHT},
    {"partly-cloudy-day", ICON_PARTLY_DAY},
    {"partly-cloudy-night", ICON_PARTLY_NIGHT},
    {"cloudy", ICON_CLOUDY},
    {"rainy", ICON_RAINY},
    {"possibly-rainy-day", ICON_POSSIBLY_RAINY_DAY},
    {"possibly-rainy-night", ICON_POSSIBLY_RAINY_NIGHT},
    {"thunderstorm", ICON_THUNDERSTORM},
    {"possibly-thunderstorm-day", ICON_POSSIBLY_THUNDER_DAY},
    {"possibly-thunderstorm-night", ICON_POSSIBLY_THUNDER_NIGHT},
    {"snow", ICON_SNOW},
    {"possibly-snow-day", ICON_POSSIBLY_SNOW_DAY},
    {"possibly-snow-night", ICON_POSSIBLY_SNOW_NIGHT},
    {"sleet", ICON_SLEET},
    {"possibly-sleet-day", ICON_POSSIBLY_SLEET_DAY},
    {"possibly-sleet-night", ICON_POSSIBLY_SLEET_NIGHT},
    {"foggy", ICON_FOGGY},
    {"windy", ICON_WINDY},
};

int8_t trendFrom(const char* s) {
  if (!s) return TREND_STEADY;
  if (std::strcmp(s, "rising") == 0) return TREND_RISING;
  if (std::strcmp(s, "falling") == 0) return TREND_FALLING;
  return TREND_STEADY;
}

inline bool isWs(const char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n'; }

// Lightweight zero-allocation JSON cursor.
class JsonCursor {
 public:
  JsonCursor(const char* p, const size_t len) : p_(p), end_(p + len) {}

  void skipWs() {
    while (p_ < end_ && isWs(*p_)) ++p_;
  }

  bool eof() const { return p_ >= end_; }
  char peek() const { return p_ < end_ ? *p_ : '\0'; }

  bool consume(const char ch) {
    skipWs();
    if (p_ >= end_ || *p_ != ch) return false;
    ++p_;
    return true;
  }

  bool readString(char* out, const size_t maxLen) {
    skipWs();
    if (p_ >= end_ || *p_ != '"') return false;
    ++p_;
    size_t n = 0;
    while (p_ < end_) {
      char c = *p_++;
      if (c == '"') {
        if (maxLen > 0) out[n] = '\0';
        return true;
      }
      if (c == '\\') {
        if (p_ >= end_) return false;
        const char e = *p_++;
        switch (e) {
          case '"':
          case '\\':
          case '/':
            c = e;
            break;
          case 'b':
            c = '\b';
            break;
          case 'f':
            c = '\f';
            break;
          case 'n':
            c = '\n';
            break;
          case 'r':
            c = '\r';
            break;
          case 't':
            c = '\t';
            break;
          case 'u': {
            if (end_ - p_ < 4) return false;
            unsigned code = 0;
            for (int i = 0; i < 4; ++i) {
              const char h = *p_++;
              code <<= 4;
              if (h >= '0' && h <= '9') {
                code |= static_cast<unsigned>(h - '0');
              } else if (h >= 'a' && h <= 'f') {
                code |= static_cast<unsigned>(h - 'a' + 10);
              } else if (h >= 'A' && h <= 'F') {
                code |= static_cast<unsigned>(h - 'A' + 10);
              } else {
                return false;
              }
            }
            c = (code >= 0x20 && code < 0x7F) ? static_cast<char>(code) : '?';
            break;
          }
          default:
            return false;
        }
      }
      if (maxLen > 0 && n + 1 < maxLen) out[n++] = c;
    }
    return false;
  }

  // Reads a JSON number or null. Sets `hasNum = true` on number, `false` on null.
  // Returns false on syntax error or non-number/non-null token.
  bool readOptionalDouble(double& out, bool& hasNum) {
    skipWs();
    if (p_ >= end_) return false;
    if (*p_ == 'n') {
      if (end_ - p_ >= 4 && std::memcmp(p_, "null", 4) == 0) {
        p_ += 4;
        hasNum = false;
        return true;
      }
      return false;
    }
    const char* start = p_;
    if (*p_ == '-') ++p_;
    if (p_ >= end_ || *p_ < '0' || *p_ > '9') return false;
    while (p_ < end_ && *p_ >= '0' && *p_ <= '9') ++p_;
    if (p_ < end_ && *p_ == '.') {
      ++p_;
      if (p_ >= end_ || *p_ < '0' || *p_ > '9') return false;
      while (p_ < end_ && *p_ >= '0' && *p_ <= '9') ++p_;
    }
    if (p_ < end_ && (*p_ == 'e' || *p_ == 'E')) {
      ++p_;
      if (p_ < end_ && (*p_ == '+' || *p_ == '-')) ++p_;
      if (p_ >= end_ || *p_ < '0' || *p_ > '9') return false;
      while (p_ < end_ && *p_ >= '0' && *p_ <= '9') ++p_;
    }
    const size_t n = static_cast<size_t>(p_ - start);
    if (n >= 63) return false;
    char tmp[64];
    std::memcpy(tmp, start, n);
    tmp[n] = '\0';
    char* ep = nullptr;
    const double v = std::strtod(tmp, &ep);
    if (!ep || *ep != '\0' || !std::isfinite(v)) return false;
    out = v;
    hasNum = true;
    return true;
  }

  bool readOptionalInt64(int64_t& out, bool& hasVal) {
    double d = 0.0;
    if (!readOptionalDouble(d, hasVal)) return false;
    if (hasVal) out = static_cast<int64_t>(d);
    return true;
  }

  bool readOptionalFloat(float& out, bool& hasVal) {
    double d = 0.0;
    if (!readOptionalDouble(d, hasVal)) return false;
    if (hasVal) out = static_cast<float>(d);
    return true;
  }

  bool skipValue(const int depth = 0) {
    if (depth > 32) return false;
    skipWs();
    if (p_ >= end_) return false;
    const char c = *p_;
    if (c == '"') {
      return readString(nullptr, 0);
    }
    if (c == '{') {
      ++p_;
      skipWs();
      if (p_ < end_ && *p_ == '}') {
        ++p_;
        return true;
      }
      for (;;) {
        if (!readString(nullptr, 0)) return false;
        if (!consume(':')) return false;
        if (!skipValue(depth + 1)) return false;
        skipWs();
        if (p_ < end_ && *p_ == ',') {
          ++p_;
          continue;
        }
        return consume('}');
      }
    }
    if (c == '[') {
      ++p_;
      skipWs();
      if (p_ < end_ && *p_ == ']') {
        ++p_;
        return true;
      }
      for (;;) {
        if (!skipValue(depth + 1)) return false;
        skipWs();
        if (p_ < end_ && *p_ == ',') {
          ++p_;
          continue;
        }
        return consume(']');
      }
    }
    if (c == 't') {
      if (end_ - p_ >= 4 && std::memcmp(p_, "true", 4) == 0) {
        p_ += 4;
        return true;
      }
      return false;
    }
    if (c == 'f') {
      if (end_ - p_ >= 5 && std::memcmp(p_, "false", 5) == 0) {
        p_ += 5;
        return true;
      }
      return false;
    }
    if (c == 'n') {
      if (end_ - p_ >= 4 && std::memcmp(p_, "null", 4) == 0) {
        p_ += 4;
        return true;
      }
      return false;
    }
    double dummy = 0.0;
    bool has = false;
    return readOptionalDouble(dummy, has);
  }

  template <class Fn>
  bool forEachObjectField(Fn fn) {
    if (!consume('{')) return false;
    skipWs();
    if (p_ < end_ && *p_ == '}') {
      ++p_;
      return true;
    }
    char key[64];
    for (;;) {
      if (!readString(key, sizeof(key))) return false;
      if (!consume(':')) return false;
      if (!fn(key)) return false;
      skipWs();
      if (p_ < end_ && *p_ == ',') {
        ++p_;
        continue;
      }
      return consume('}');
    }
  }

  template <class Fn>
  bool forEachArrayItem(Fn fn) {
    if (!consume('[')) return false;
    skipWs();
    if (p_ < end_ && *p_ == ']') {
      ++p_;
      return true;
    }
    int idx = 0;
    for (;;) {
      if (!fn(idx++)) return false;
      skipWs();
      if (p_ < end_ && *p_ == ',') {
        ++p_;
        continue;
      }
      return consume(']');
    }
  }

 private:
  const char* p_;
  const char* end_;
};

bool parseStatusObject(JsonCursor& cur, bool& apiError) {
  return cur.forEachObjectField([&](const char* k) {
    if (std::strcmp(k, "status_code") == 0) {
      int64_t code = 0;
      bool has = false;
      if (!cur.readOptionalInt64(code, has)) return false;
      if (has && code != 0) apiError = true;
      return true;
    }
    return cur.skipValue();
  });
}

bool readFloatField(JsonCursor& cur, float& dst) {
  float v = NAN;
  bool has = false;
  if (!cur.readOptionalFloat(v, has)) return false;
  if (has) dst = v;
  return true;
}

bool readU32Field(JsonCursor& cur, uint32_t& dst) {
  int64_t v = 0;
  bool has = false;
  if (!cur.readOptionalInt64(v, has)) return false;
  if (has && v >= 0) dst = static_cast<uint32_t>(v);
  return true;
}

bool readStrOrNull(JsonCursor& cur, char* dst, const size_t maxLen) {
  cur.skipWs();
  if (cur.peek() == 'n') return cur.skipValue();
  return cur.readString(dst, maxLen);
}

}  // namespace

IconKey iconFromKey(const char* key) {
  if (!key) return ICON_UNKNOWN;
  for (const IconName& i : kIcons) {
    if (std::strcmp(i.name, key) == 0) return i.key;
  }
  return ICON_UNKNOWN;
}

const char* iconKeyName(const IconKey k) {
  for (const IconName& i : kIcons) {
    if (i.key == k) return i.name;
  }
  return "unknown";
}

// ---- better_forecast ----

ParseStatus parseBetterForecast(const char* json, const size_t len, WeatherData& out) {
  if (!json || len == 0) return ParseStatus::ErrJson;
  JsonCursor cur(json, len);
  cur.skipWs();
  if (cur.peek() != '{') return ParseStatus::ErrJson;

  bool apiError = false;
  bool unitsBad = false;
  bool sawCurrent = false;
  bool hasFeelsLike = false;

  CurrentConditions& c = out.cur;
  const bool fillObsFallback = !(out.have & HAVE_OBS);

  const bool ok = cur.forEachObjectField([&](const char* topKey) {
    if (std::strcmp(topKey, "status") == 0) {
      return parseStatusObject(cur, apiError);
    }
    if (std::strcmp(topKey, "units") == 0) {
      cur.skipWs();
      if (cur.peek() == 'n') return cur.skipValue();
      return cur.forEachObjectField([&](const char* uk) {
        char val[24] = "";
        if (!readStrOrNull(cur, val, sizeof(val))) return false;
        if (val[0] == '\0') return true;
        if ((std::strcmp(uk, "units_temp") == 0 && std::strcmp(val, "f") != 0) ||
            (std::strcmp(uk, "units_wind") == 0 && std::strcmp(val, "mph") != 0) ||
            (std::strcmp(uk, "units_pressure") == 0 && std::strcmp(val, "inhg") != 0) ||
            (std::strcmp(uk, "units_precip") == 0 && std::strcmp(val, "in") != 0) ||
            (std::strcmp(uk, "units_distance") == 0 && std::strcmp(val, "mi") != 0)) {
          unitsBad = true;
        }
        return true;
      });
    }
    if (std::strcmp(topKey, "current_conditions") == 0) {
      cur.skipWs();
      if (cur.peek() == 'n') return cur.skipValue();
      sawCurrent = true;
      return cur.forEachObjectField([&](const char* ck) {
        if (std::strcmp(ck, "time") == 0) return readU32Field(cur, c.time);
        if (std::strcmp(ck, "air_temperature") == 0) return readFloatField(cur, c.tempF);
        if (std::strcmp(ck, "feels_like") == 0) {
          float v = NAN;
          bool has = false;
          if (!cur.readOptionalFloat(v, has)) return false;
          if (has) {
            c.feelsLikeF = v;
            hasFeelsLike = true;
          }
          return true;
        }
        if (std::strcmp(ck, "conditions") == 0) return readStrOrNull(cur, c.conditions, kCondLen);
        if (std::strcmp(ck, "icon") == 0) {
          char iconBuf[36] = "";
          if (!readStrOrNull(cur, iconBuf, sizeof(iconBuf))) return false;
          c.icon = iconFromKey(iconBuf);
          return true;
        }
        if (std::strcmp(ck, "wind_avg") == 0) return readFloatField(cur, c.windMph);
        if (std::strcmp(ck, "wind_gust") == 0) return readFloatField(cur, c.gustMph);
        if (std::strcmp(ck, "wind_direction") == 0) {
          float v = 0;
          bool has = false;
          if (!cur.readOptionalFloat(v, has)) return false;
          if (has) c.windDirDeg = static_cast<int16_t>(v);
          return true;
        }
        if (std::strcmp(ck, "relative_humidity") == 0) {
          float v = 0;
          bool has = false;
          if (!cur.readOptionalFloat(v, has)) return false;
          if (has) c.humidityPct = static_cast<uint8_t>(v);
          return true;
        }
        if (std::strcmp(ck, "dew_point") == 0) return readFloatField(cur, c.dewPointF);
        if (std::strcmp(ck, "sea_level_pressure") == 0) return readFloatField(cur, c.pressureInHg);
        if (std::strcmp(ck, "pressure_trend") == 0) {
          char tb[20] = "";
          if (!readStrOrNull(cur, tb, sizeof(tb))) return false;
          c.pressureTrend = trendFrom(tb);
          return true;
        }
        if (std::strcmp(ck, "uv") == 0) return readFloatField(cur, c.uv);
        if (std::strcmp(ck, "solar_radiation") == 0) {
          float v = 0;
          bool has = false;
          if (!cur.readOptionalFloat(v, has)) return false;
          if (has) c.solarWm2 = static_cast<int16_t>(v);
          return true;
        }
        if (std::strcmp(ck, "precip_probability") == 0) {
          float v = 0;
          bool has = false;
          if (!cur.readOptionalFloat(v, has)) return false;
          if (has) c.precipProbPct = static_cast<uint8_t>(v);
          return true;
        }
        if (fillObsFallback) {
          if (std::strcmp(ck, "precip_accum_local_day") == 0) return readFloatField(cur, c.rainTodayIn);
          if (std::strcmp(ck, "precip_accum_local_yesterday") == 0) return readFloatField(cur, c.rainYesterdayIn);
          if (std::strcmp(ck, "lightning_strike_count_last_1hr") == 0) {
            float v = 0;
            bool has = false;
            if (!cur.readOptionalFloat(v, has)) return false;
            if (has) c.strikes1h = static_cast<uint16_t>(v);
            return true;
          }
          if (std::strcmp(ck, "lightning_strike_count_last_3hr") == 0) {
            float v = 0;
            bool has = false;
            if (!cur.readOptionalFloat(v, has)) return false;
            if (has) c.strikes3h = static_cast<uint16_t>(v);
            return true;
          }
          if (std::strcmp(ck, "lightning_strike_last_distance") == 0) return readFloatField(cur, c.lastStrikeMi);
          if (std::strcmp(ck, "lightning_strike_last_epoch") == 0) return readU32Field(cur, c.lastStrikeEpoch);
        }
        return cur.skipValue();
      });
    }
    if (std::strcmp(topKey, "forecast") == 0) {
      cur.skipWs();
      if (cur.peek() == 'n') return cur.skipValue();
      return cur.forEachObjectField([&](const char* fk) {
        if (std::strcmp(fk, "hourly") == 0) {
          out.hourlyCount = 0;
          cur.skipWs();
          if (cur.peek() == 'n') return cur.skipValue();
          return cur.forEachArrayItem([&](int) {
            if (out.hourlyCount >= kHourlyFcMax) return cur.skipValue();
            HourlyFc e{};
            e.tempF = NAN;
            e.gustMph = NAN;
            bool hasTime = false;
            const bool itemOk = cur.forEachObjectField([&](const char* hk) {
              if (std::strcmp(hk, "time") == 0) {
                int64_t t = 0;
                bool has = false;
                if (!cur.readOptionalInt64(t, has)) return false;
                if (has) {
                  e.time = static_cast<uint32_t>(t);
                  hasTime = true;
                }
                return true;
              }
              if (std::strcmp(hk, "air_temperature") == 0) return readFloatField(cur, e.tempF);
              if (std::strcmp(hk, "wind_gust") == 0) return readFloatField(cur, e.gustMph);
              if (std::strcmp(hk, "precip") == 0) return readFloatField(cur, e.precipIn);
              if (std::strcmp(hk, "precip_probability") == 0) {
                float v = 0;
                bool has = false;
                if (!cur.readOptionalFloat(v, has)) return false;
                if (has) e.precipProbPct = static_cast<uint8_t>(v);
                return true;
              }
              if (std::strcmp(hk, "icon") == 0) {
                char ib[36] = "";
                if (!readStrOrNull(cur, ib, sizeof(ib))) return false;
                e.icon = iconFromKey(ib);
                return true;
              }
              return cur.skipValue();
            });
            if (!itemOk) return false;
            if (hasTime) out.hourly[out.hourlyCount++] = e;
            return true;
          });
        }
        if (std::strcmp(fk, "daily") == 0) {
          out.dailyCount = 0;
          cur.skipWs();
          if (cur.peek() == 'n') return cur.skipValue();
          return cur.forEachArrayItem([&](int) {
            if (out.dailyCount >= kDailyFcMax) return cur.skipValue();
            DailyFc e{};
            e.highF = NAN;
            e.lowF = NAN;
            bool hasDay = false;
            const bool itemOk = cur.forEachObjectField([&](const char* dk) {
              if (std::strcmp(dk, "day_start_local") == 0) {
                int64_t t = 0;
                bool has = false;
                if (!cur.readOptionalInt64(t, has)) return false;
                if (has) {
                  e.dayStart = static_cast<uint32_t>(t);
                  hasDay = true;
                }
                return true;
              }
              if (std::strcmp(dk, "air_temp_high") == 0) return readFloatField(cur, e.highF);
              if (std::strcmp(dk, "air_temp_low") == 0) return readFloatField(cur, e.lowF);
              if (std::strcmp(dk, "icon") == 0) {
                char ib[36] = "";
                if (!readStrOrNull(cur, ib, sizeof(ib))) return false;
                e.icon = iconFromKey(ib);
                return true;
              }
              if (std::strcmp(dk, "conditions") == 0) return readStrOrNull(cur, e.conditions, kCondLen);
              if (std::strcmp(dk, "precip_probability") == 0) {
                float v = 0;
                bool has = false;
                if (!cur.readOptionalFloat(v, has)) return false;
                if (has) e.precipProbPct = static_cast<uint8_t>(v);
                return true;
              }
              if (std::strcmp(dk, "sunrise") == 0) return readU32Field(cur, e.sunrise);
              if (std::strcmp(dk, "sunset") == 0) return readU32Field(cur, e.sunset);
              return cur.skipValue();
            });
            if (!itemOk) return false;
            if (hasDay) out.daily[out.dailyCount++] = e;
            return true;
          });
        }
        return cur.skipValue();
      });
    }
    return cur.skipValue();
  });

  if (!ok) return ParseStatus::ErrJson;
  if (apiError) return ParseStatus::ErrApi;
  if (!sawCurrent || unitsBad) return ParseStatus::ErrStructure;
  if (!hasFeelsLike) c.feelsLikeF = c.tempF;

  out.have |= HAVE_FORECAST;
  out.valid = true;
  return ParseStatus::Ok;
}

// ---- /observations/station/<id> (metric) ----

ParseStatus parseStationObs(const char* json, const size_t len, WeatherData& out) {
  if (!json || len == 0) return ParseStatus::ErrJson;
  JsonCursor cur(json, len);
  cur.skipWs();
  if (cur.peek() != '{') return ParseStatus::ErrJson;

  bool apiError = false;
  bool sawObs0 = false;
  float seaMb = NAN;
  float stnMb = NAN;
  bool hasYest = false;
  float yestMm = NAN;
  float yestFinalMm = NAN;
  bool hasFeels = false;

  CurrentConditions& c = out.cur;
  const bool fillFallback = !(out.have & HAVE_FORECAST);

  const bool ok = cur.forEachObjectField([&](const char* topKey) {
    if (std::strcmp(topKey, "status") == 0) {
      return parseStatusObject(cur, apiError);
    }
    if (std::strcmp(topKey, "obs") == 0) {
      cur.skipWs();
      if (cur.peek() == 'n') return cur.skipValue();
      return cur.forEachArrayItem([&](const int idx) {
        if (idx > 0) return cur.skipValue();
        cur.skipWs();
        if (cur.peek() != '{') return cur.skipValue();
        sawObs0 = true;
        return cur.forEachObjectField([&](const char* k) {
          float v = NAN;
          bool has = false;
          if (std::strcmp(k, "precip") == 0) {
            if (!cur.readOptionalFloat(v, has)) return false;
            c.rainRateInHr = has ? mmToIn(v * 60.0f) : NAN;
            return true;
          }
          if (std::strcmp(k, "precip_accum_last_1hr") == 0) {
            if (!cur.readOptionalFloat(v, has)) return false;
            c.rainLastHourIn = has ? mmToIn(v) : NAN;
            return true;
          }
          if (std::strcmp(k, "precip_accum_local_day") == 0) {
            if (!cur.readOptionalFloat(v, has)) return false;
            c.rainTodayIn = has ? mmToIn(v) : NAN;
            return true;
          }
          if (std::strcmp(k, "precip_accum_local_yesterday") == 0) {
            if (!cur.readOptionalFloat(v, has)) return false;
            if (has) {
              hasYest = true;
              yestMm = v;
            }
            return true;
          }
          if (std::strcmp(k, "precip_accum_local_yesterday_final") == 0) {
            if (!cur.readOptionalFloat(v, has)) return false;
            if (has) yestFinalMm = v;
            return true;
          }
          if (std::strcmp(k, "sea_level_pressure") == 0) {
            if (!cur.readOptionalFloat(v, has)) return false;
            if (has) {
              seaMb = v;
              if (fillFallback) c.pressureInHg = mbToInHg(v);
            }
            return true;
          }
          if (std::strcmp(k, "station_pressure") == 0) {
            if (!cur.readOptionalFloat(v, has)) return false;
            if (has) stnMb = v;
            return true;
          }
          if (std::strcmp(k, "lightning_strike_count_last_1hr") == 0) {
            if (!cur.readOptionalFloat(v, has)) return false;
            c.strikes1h = has ? static_cast<uint16_t>(v) : 0;
            return true;
          }
          if (std::strcmp(k, "lightning_strike_count_last_3hr") == 0) {
            if (!cur.readOptionalFloat(v, has)) return false;
            c.strikes3h = has ? static_cast<uint16_t>(v) : 0;
            return true;
          }
          if (std::strcmp(k, "lightning_strike_last_distance") == 0) {
            if (!cur.readOptionalFloat(v, has)) return false;
            c.lastStrikeMi = has ? kmToMi(v) : NAN;
            return true;
          }
          if (std::strcmp(k, "lightning_strike_last_epoch") == 0) {
            return readU32Field(cur, c.lastStrikeEpoch);
          }
          if (fillFallback) {
            if (std::strcmp(k, "timestamp") == 0) return readU32Field(cur, c.time);
            if (std::strcmp(k, "air_temperature") == 0) {
              if (!cur.readOptionalFloat(v, has)) return false;
              if (has) c.tempF = cToF(v);
              return true;
            }
            if (std::strcmp(k, "feels_like") == 0) {
              if (!cur.readOptionalFloat(v, has)) return false;
              if (has) {
                c.feelsLikeF = cToF(v);
                hasFeels = true;
              }
              return true;
            }
            if (std::strcmp(k, "dew_point") == 0) {
              if (!cur.readOptionalFloat(v, has)) return false;
              if (has) c.dewPointF = cToF(v);
              return true;
            }
            if (std::strcmp(k, "pressure_trend") == 0) {
              char tb[20] = "";
              if (!readStrOrNull(cur, tb, sizeof(tb))) return false;
              c.pressureTrend = trendFrom(tb);
              return true;
            }
            if (std::strcmp(k, "relative_humidity") == 0) {
              if (!cur.readOptionalFloat(v, has)) return false;
              if (has) c.humidityPct = static_cast<uint8_t>(v);
              return true;
            }
            if (std::strcmp(k, "wind_avg") == 0) {
              if (!cur.readOptionalFloat(v, has)) return false;
              if (has) c.windMph = msToMph(v);
              return true;
            }
            if (std::strcmp(k, "wind_gust") == 0) {
              if (!cur.readOptionalFloat(v, has)) return false;
              if (has) c.gustMph = msToMph(v);
              return true;
            }
            if (std::strcmp(k, "wind_direction") == 0) {
              if (!cur.readOptionalFloat(v, has)) return false;
              if (has) c.windDirDeg = static_cast<int16_t>(v);
              return true;
            }
            if (std::strcmp(k, "uv") == 0) return readFloatField(cur, c.uv);
            if (std::strcmp(k, "solar_radiation") == 0) {
              if (!cur.readOptionalFloat(v, has)) return false;
              if (has) c.solarWm2 = static_cast<int16_t>(v);
              return true;
            }
          }
          return cur.skipValue();
        });
      });
    }
    return cur.skipValue();
  });

  if (!ok) return ParseStatus::ErrJson;
  if (apiError) return ParseStatus::ErrApi;
  if (!sawObs0) return ParseStatus::ErrStructure;

  if (hasYest) {
    c.rainYesterdayIn = mmToIn(yestMm);
  } else if (std::isfinite(yestFinalMm)) {
    c.rainYesterdayIn = mmToIn(yestFinalMm);
  } else {
    c.rainYesterdayIn = NAN;
  }
  if (std::isfinite(seaMb) && std::isfinite(stnMb)) {
    out.pressureOffsetMb = seaMb - stnMb;
  }
  if (fillFallback && !hasFeels) {
    c.feelsLikeF = c.tempF;
  }

  out.have |= HAVE_OBS;
  out.valid = true;
  return ParseStatus::Ok;
}

// ---- /stations ----

ParseStatus parseStations(const char* json, const size_t len, const uint32_t stationId, uint32_t& deviceId) {
  if (!json || len == 0) return ParseStatus::ErrJson;
  JsonCursor cur(json, len);
  cur.skipWs();
  if (cur.peek() != '{') return ParseStatus::ErrJson;

  bool apiError = false;
  bool found = false;

  const bool ok = cur.forEachObjectField([&](const char* topKey) {
    if (std::strcmp(topKey, "status") == 0) {
      return parseStatusObject(cur, apiError);
    }
    if (std::strcmp(topKey, "stations") == 0) {
      cur.skipWs();
      if (cur.peek() == 'n') return cur.skipValue();
      return cur.forEachArrayItem([&](int) {
        if (found) return cur.skipValue();
        uint32_t sid = 0;
        uint32_t stDevId = 0;
        bool hasStDev = false;
        const bool sOk = cur.forEachObjectField([&](const char* sk) {
          if (std::strcmp(sk, "station_id") == 0) return readU32Field(cur, sid);
          if (std::strcmp(sk, "devices") == 0) {
            cur.skipWs();
            if (cur.peek() == 'n') return cur.skipValue();
            return cur.forEachArrayItem([&](int) {
              uint32_t did = 0;
              bool hasDid = false;
              char dtype[16] = "";
              const bool dOk = cur.forEachObjectField([&](const char* dk) {
                if (std::strcmp(dk, "device_id") == 0) {
                  int64_t v = 0;
                  bool h = false;
                  if (!cur.readOptionalInt64(v, h)) return false;
                  if (h && v > 0) {
                    did = static_cast<uint32_t>(v);
                    hasDid = true;
                  }
                  return true;
                }
                if (std::strcmp(dk, "device_type") == 0) return readStrOrNull(cur, dtype, sizeof(dtype));
                return cur.skipValue();
              });
              if (!dOk) return false;
              if (!hasStDev && hasDid && std::strcmp(dtype, "ST") == 0) {
                stDevId = did;
                hasStDev = true;
              }
              return true;
            });
          }
          return cur.skipValue();
        });
        if (!sOk) return false;
        if (hasStDev && (stationId == 0 || sid == stationId)) {
          deviceId = stDevId;
          found = true;
        }
        return true;
      });
    }
    return cur.skipValue();
  });

  if (!ok) return ParseStatus::ErrJson;
  if (apiError) return ParseStatus::ErrApi;
  return found ? ParseStatus::Ok : ParseStatus::ErrStructure;
}

// ---- HistoryFolder ----

HistoryFolder::HistoryFolder(const HistoryWindow& w) : w_(w) {
  base_ = w.now - (((w.now % 3600) + 3600) % 3600);
  std::memset(acc_, 0, sizeof(acc_));
  for (Acc& a : acc_) a.gust = -1.0f;
  dayAny_ = false;
  hiC_ = -1e9f;
  loC_ = 1e9f;
  rainMm_ = 0.0f;
  gustMs_ = -1.0f;
  strikes_ = 0;
  hiT_ = loT_ = gustT_ = 0;
  lastT_ = -1;
  lastC_ = lastWind_ = lastRH_ = NAN;
  battV_ = NAN;
  battT_ = -1;
  rows_ = 0;
}

void HistoryFolder::addValues(const int64_t t, const bool hWind, const float wind, const bool hGust, const float gust,
                              const bool hPres, const float pres, const bool hTemp, const float temp, const bool hRh,
                              const float rh, const bool hRain, const float rain, const bool hStr, const float strikes,
                              const bool hBatt, const float batt) {
  ++rows_;
  if (hBatt && t > battT_) {
    battT_ = t;
    battV_ = batt;
  }

  if (t < base_ + 3600) {
    const int64_t k = t >= base_ ? 0 : (base_ - t + 3599) / 3600;
    const int idx = kHistBuckets - 1 - static_cast<int>(k);
    if (k < kHistBuckets && idx >= 0) {
      Acc& a = acc_[idx];
      if (a.n < 65535) ++a.n;
      if (hTemp) {
        a.t += temp;
        ++a.tn;
      }
      if (hWind) {
        a.w += wind;
        ++a.wn;
      }
      if (hGust && gust > a.gust) a.gust = gust;
      if (hRh) {
        a.h += rh;
        ++a.hn;
      }
      if (hPres) {
        a.p += pres;
        ++a.pn;
      }
      if (hRain) a.rain += rain;
      if (hStr && strikes > 0.0f) a.strikes += static_cast<uint16_t>(strikes);
    }
  }

  if (w_.dayEnd > w_.dayStart && t >= w_.dayStart && t < w_.dayEnd) {
    dayAny_ = true;
    if (hTemp) {
      if (temp > hiC_ || (temp == hiC_ && t < hiT_)) {
        hiC_ = temp;
        hiT_ = t;
      }
      if (temp < loC_ || (temp == loC_ && t < loT_)) {
        loC_ = temp;
        loT_ = t;
      }
    }
    if (hRain) rainMm_ += rain;
    if (hGust && (gust > gustMs_ || (gust == gustMs_ && t < gustT_))) {
      gustMs_ = gust;
      gustT_ = t;
    }
    if (hStr && strikes > 0.0f) strikes_ += static_cast<uint16_t>(strikes);
    if (t > lastT_) {
      lastT_ = t;
      lastC_ = hTemp ? temp : NAN;
      lastWind_ = hWind ? wind : NAN;
      lastRH_ = hRh ? rh : NAN;
    }
  }
}

void HistoryFolder::finish(WeatherData& out) const {
  out.histStartEpoch = static_cast<uint32_t>(base_ - (kHistBuckets - 1) * 3600);
  for (int i = 0; i < kHistBuckets; ++i) {
    const Acc& a = acc_[i];
    HistBucket& b = out.hist[i];
    b.valid = a.n > 0;
    b.samples = a.n > 255 ? 255 : static_cast<uint8_t>(a.n);
    b.tempF = a.tn ? cToF(a.t / a.tn) : NAN;
    b.windMph = a.wn ? msToMph(a.w / a.wn) : NAN;
    b.gustMph = a.gust >= 0.0f ? msToMph(a.gust) : NAN;
    b.humidityPct = a.hn ? a.h / a.hn : NAN;
    b.pressureInHg = a.pn ? mbToInHg(a.p / a.pn + w_.pressureOffsetMb) : NAN;
    b.rainIn = mmToIn(a.rain);
    b.strikes = a.strikes;
  }

  DaySummary& s = out.today;
  s.valid = dayAny_;
  if (dayAny_) {
    const bool haveT = hiC_ > -1e8f;
    s.highF = haveT ? cToF(hiC_) : NAN;
    s.highTime = haveT ? static_cast<uint32_t>(hiT_) : 0;
    s.lowF = haveT ? cToF(loC_) : NAN;
    s.lowTime = haveT ? static_cast<uint32_t>(loT_) : 0;
    s.rainIn = mmToIn(rainMm_);
    const bool haveG = gustMs_ >= 0.0f;
    s.peakGustMph = haveG ? msToMph(gustMs_) : NAN;
    s.peakGustTime = haveG ? static_cast<uint32_t>(gustT_) : 0;
    s.strikes = strikes_;
    s.lastTime = static_cast<uint32_t>(lastT_);
    s.lastTempF = std::isnan(lastC_) ? NAN : cToF(lastC_);
    s.lastWindMph = std::isnan(lastWind_) ? NAN : msToMph(lastWind_);
    s.lastHumidityPct = lastRH_;
  } else {
    s = DaySummary{};
    s.highF = s.lowF = s.rainIn = s.peakGustMph = s.lastTempF = s.lastWindMph = s.lastHumidityPct = NAN;
  }

  if (battT_ >= 0) out.cur.stationBatteryV = battV_;
  out.have |= HAVE_HISTORY;
  out.valid = true;
}

// ---- HistoryStreamParser ----

HistoryStreamParser::HistoryStreamParser(const HistoryWindow& w) : folder_(w) {}

bool HistoryStreamParser::parseRowBuf() {
  JsonCursor cur(rowBuf_, rowLen_);
  int64_t epoch = 0;
  bool hasEpoch = false;
  float vals[17] = {};
  bool has[17] = {};
  int count = 0;

  const bool ok = cur.forEachArrayItem([&](const int idx) {
    ++count;
    if (idx == 0) {
      return cur.readOptionalInt64(epoch, hasEpoch);
    }
    if (idx < 17) {
      return cur.readOptionalFloat(vals[idx], has[idx]);
    }
    return cur.skipValue();
  });
  if (!ok) return false;
  if (count >= 17 && hasEpoch) {
    // obs_st columns: 0 epoch, 2 wind avg m/s, 3 gust m/s, 6 pressure mb, 7 temp C,
    // 8 RH %, 12 rain mm, 15 lightning count, 16 battery V.
    folder_.addValues(epoch, has[2], vals[2], has[3], vals[3], has[6], vals[6], has[7], vals[7], has[8], vals[8],
                      has[12], vals[12], has[15], vals[15], has[16], vals[16]);
  }
  return true;
}

bool HistoryStreamParser::feed(const uint8_t* data, const size_t len) {
  static constexpr char kObsTok[] = "\"obs\"";
  for (size_t i = 0; i < len; ++i) {
    const char c = static_cast<char>(data[i]);
    switch (state_) {
      case State::Done:
        return true;
      case State::Error:
        return false;

      case State::SeekObs:
        if (c == kObsTok[matchPos_]) {
          if (++matchPos_ == 5) {
            state_ = State::SeekColon;
          }
        } else {
          matchPos_ = (c == '"') ? 1 : 0;
        }
        break;

      case State::SeekColon:
        if (isWs(c)) break;
        if (c == ':') {
          state_ = State::SeekArray;
        } else {
          state_ = State::Error;
          err_ = ParseStatus::ErrStructure;
          return false;
        }
        break;

      case State::SeekArray:
        if (isWs(c)) break;
        if (c == '[') {
          state_ = State::BetweenRows;
        } else {
          // e.g. "obs": null
          state_ = State::Error;
          err_ = ParseStatus::ErrStructure;
          return false;
        }
        break;

      case State::BetweenRows:
        if (isWs(c) || c == ',') break;
        if (c == ']') {
          state_ = State::Done;
          return true;
        }
        if (c == '[') {
          rowLen_ = 0;
          rowBuf_[rowLen_++] = '[';
          rowDepth_ = 1;
          inStr_ = false;
          esc_ = false;
          state_ = State::InRow;
        } else {
          state_ = State::Error;
          err_ = ParseStatus::ErrJson;
          return false;
        }
        break;

      case State::InRow:
        if (rowLen_ + 1 >= sizeof(rowBuf_)) {
          state_ = State::Error;
          err_ = ParseStatus::ErrJson;
          return false;
        }
        rowBuf_[rowLen_++] = c;
        if (inStr_) {
          if (esc_) {
            esc_ = false;
          } else if (c == '\\') {
            esc_ = true;
          } else if (c == '"') {
            inStr_ = false;
          }
        } else {
          if (c == '"') {
            inStr_ = true;
          } else if (c == '[') {
            ++rowDepth_;
          } else if (c == ']') {
            --rowDepth_;
            if (rowDepth_ == 0) {
              rowBuf_[rowLen_] = '\0';
              if (!parseRowBuf()) {
                state_ = State::Error;
                err_ = ParseStatus::ErrJson;
                return false;
              }
              state_ = State::BetweenRows;
            }
          }
        }
        break;
    }
  }
  return true;
}

ParseStatus HistoryStreamParser::finish(WeatherData& out) {
  if (state_ == State::Error) return err_;
  if (state_ != State::Done) return ParseStatus::ErrJson;
  folder_.finish(out);
  return ParseStatus::Ok;
}

ParseStatus parseDeviceHistory(const char* json, const size_t len, const HistoryWindow& w, WeatherData& out) {
  if (!json || len == 0) return ParseStatus::ErrJson;
  HistoryStreamParser parser(w);
  parser.feed(reinterpret_cast<const uint8_t*>(json), len);
  return parser.finish(out);
}

}  // namespace tempest
