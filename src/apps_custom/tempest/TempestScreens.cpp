#include "TempestScreens.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>

#include "TempestCharts.h"
#include "TempestIcons.h"
#include "fonts/TempestFonts.h"

#define T_MID_DOT "\xC2\xB7"
#define T_SEP "  \xC2\xB7  "

namespace tempest {

namespace {

int gAnomalies = 0;
char gLastAnomaly[64] = "";

bool hasBadToken(const char* s) {
  while (*s) {
    if (!((*s >= 'a' && *s <= 'z') || (*s >= 'A' && *s <= 'Z'))) {
      ++s;
      continue;
    }
    char w[10];
    int n = 0;
    while ((*s >= 'a' && *s <= 'z') || (*s >= 'A' && *s <= 'Z')) {
      if (n < 9) w[n++] = static_cast<char>((*s >= 'A' && *s <= 'Z') ? *s + 32 : *s);
      ++s;
    }
    w[n < 9 ? n : 9] = '\0';
    if (n == 3 && (std::strcmp(w, "nan") == 0 || std::strcmp(w, "inf") == 0)) return true;
    if (n == 8 && std::strncmp(w, "infinity", 8) == 0) return true;
  }
  return false;
}

const char* clean(const char* s) {
  if (!s) return "--";
  if (hasBadToken(s)) {
    ++gAnomalies;
    std::snprintf(gLastAnomaly, sizeof(gLastAnomaly), "%s", s);
    return "--";
  }
  return s;
}

int txt(TempestGfx& g, const int x, const int y, const char* s, const TFont& f, const uint8_t grey,
        const Align a = Align::Left, const int ls = 0) {
  return g.drawText(x, y, clean(s), f, grey, a, ls);
}

int tw(const TFont& f, const char* s, const int ls = 0) { return measureText(f, clean(s), ls).width; }

void ellipsize(char* out, const size_t n, const char* s, const TFont& f, const int maxW, const int ls = 0) {
  std::snprintf(out, n, "%s", clean(s));
  if (measureText(f, out, ls).width <= maxW) return;
  size_t len = std::strlen(out);
  while (len > 0) {
    --len;
    while (len > 0 && (static_cast<uint8_t>(out[len]) & 0xC0u) == 0x80u) --len;
    char tmp[96];
    std::snprintf(tmp, sizeof(tmp), "%.*s...", static_cast<int>(len), out);
    if (measureText(f, tmp, ls).width <= maxW || len == 0) {
      std::snprintf(out, n, "%s", tmp);
      return;
    }
  }
}

const TFont& fitFont(const char* s, const TFont* const* fonts, const int nf, const int maxW, const int ls = 0) {
  for (int i = 0; i < nf; ++i) {
    if (tw(*fonts[i], s, ls) <= maxW) return *fonts[i];
  }
  return *fonts[nf - 1];
}

int txtFit(TempestGfx& g, const int x, const int y, const char* s, const TFont* const* fonts, const int nf,
           const int maxW, const uint8_t grey, const Align a = Align::Left, const int ls = 0) {
  const TFont& f = fitFont(s, fonts, nf, maxW, ls);
  char buf[128];
  ellipsize(buf, sizeof(buf), s, f, maxW, ls);
  return g.drawText(x, y, buf, f, grey, a, ls);
}

void fTemp(char* b, const size_t n, const float v) {
  if (!std::isfinite(v)) {
    std::snprintf(b, n, "--");
  } else {
    formatDegrees(b, n, v);
  }
}

void fInt(char* b, const size_t n, const float v) {
  if (!std::isfinite(v)) {
    std::snprintf(b, n, "--");
  } else {
    std::snprintf(b, n, "%d", static_cast<int>(std::lround(v)));
  }
}

void fFix(char* b, const size_t n, const float v, const int dec) {
  if (!std::isfinite(v)) {
    std::snprintf(b, n, "--");
  } else {
    std::snprintf(b, n, "%.*f", dec, static_cast<double>(v));
  }
}

bool isDash(const char* s) { return s[0] == '-' && s[1] == '-'; }

void trimCopy(char* dst, const size_t n, const char* src) {
  std::snprintf(dst, n, "%s", src ? src : "");
  size_t l = std::strlen(dst);
  while (l > 0 && dst[l - 1] == ' ') dst[--l] = '\0';
}

void rule(TempestGfx& g, const int y, const int thickness = 2) {
  g.fillRect(20, y - 1, kPanelWidth - 40, thickness, COL_K);
}

int64_t pickNow(const WeatherData& d, const ScreenStatus& st) {
  if (st.nowEpoch > 0) return st.nowEpoch;
  if (st.lastGoodEpoch > 0) return st.lastGoodEpoch;
  if (d.fetchedEpoch > 0) return d.fetchedEpoch;
  return d.cur.time;
}

int64_t pickDataEpoch(const WeatherData& d, const ScreenStatus& st, const int64_t now) {
  if (st.lastGoodEpoch > 0) return st.lastGoodEpoch;
  if (d.fetchedEpoch > 0) return d.fetchedEpoch;
  return now;
}

void drawHeaderLabel(TempestGfx& g, const int x, const int y, const int maxW, const uint8_t grey,
                     const ScreenStatus& st, const TFont& f = TAtkB18) {
  const char* lbl = (st.label && *st.label) ? st.label : kDefaultLabel;
  char buf[kLabelLen + 8];
  ellipsize(buf, sizeof(buf), lbl, f, maxW, 1);
  txt(g, x, y, buf, f, grey, Align::Left, 1);
}

void addItem(char* line, const size_t n, const char* item) {
  if (!item || !*item) return;
  if (line[0]) std::strncat(line, T_SEP, n - std::strlen(line) - 1);
  std::strncat(line, item, n - std::strlen(line) - 1);
}

void drawValueUnit(TempestGfx& g, const int right, const int baseline, const char* value, const char* unit,
                   const TFont* const* fonts, const int nf, const TFont& unitFont, const int gap, const int maxW) {
  const bool dash = isDash(value);
  const int uw = (!dash && unit && *unit) ? tw(unitFont, unit) + gap : 0;
  const TFont& f = fitFont(value, fonts, nf, maxW - uw);
  if (uw) txt(g, right, baseline, unit, unitFont, COL_K, Align::Right);
  txt(g, right - uw, baseline, value, f, COL_K, Align::Right);
}

float tCLo(const float* v) {
  float lo = 1e9f;
  for (int i = 0; i < 25; ++i) {
    if (std::isfinite(v[i]) && v[i] < lo) lo = v[i];
  }
  return lo;
}

// ---- Live screen (800x480) ----

constexpr int kChX = 36;
constexpr int kChW = 728;
constexpr int kChY = 324;
constexpr int kChH = 70;
constexpr int kChBase = 434;
constexpr int kChRh = 28;
constexpr int kChBackS = 6 * 3600;
constexpr int kChFwdS = 18 * 3600;

int liveChartX(const int64_t epoch, const int64_t nowT) {
  return kChX +
         static_cast<int>(std::lround(static_cast<double>(epoch - (nowT - kChBackS)) * kChW / (kChBackS + kChFwdS)));
}

struct SeriesPt {
  int x;
  float v;
};

void drawRuns(TempestGfx& g, const SeriesPt* p, const int n, const AxisRange& ax, const int thickness,
              const bool dashed) {
  int i = 0;
  while (i < n) {
    while (i < n && !std::isfinite(p[i].v)) ++i;
    int j = i;
    while (j < n && std::isfinite(p[j].v)) ++j;
    const int len = j - i;
    if (len == 1) {
      g.fillCircle(p[i].x, static_cast<int>(std::lround(mapY(p[i].v, ax.min, ax.max, kChY, kChH))), thickness / 2,
                   COL_K);
    } else if (len > 1) {
      Pt pts[kChartMaxPoints];
      const int m = len > kChartMaxPoints ? kChartMaxPoints : len;
      for (int k = 0; k < m; ++k) {
        pts[k] = {static_cast<float>(p[i + k].x), mapY(p[i + k].v, ax.min, ax.max, kChY, kChH)};
      }
      if (dashed) {
        g.dashedPolyline(pts, m, thickness, COL_K, 12.0f, 8.0f);
      } else {
        g.polyline(pts, m, thickness, COL_K, Cap::Round);
      }
    }
    i = j;
  }
}

void drawLiveHeader(TempestGfx& g, const ScreenStatus& st, const int64_t dataEpoch) {
  const bool batt = st.batteryPercent >= 0;
  const int right = batt ? 734 : 780;
  char clock[16];
  fmtClock(clock, sizeof(clock), dataEpoch);

  int rightLeftEdge = right;
  if (st.offline) {
    char line[48];
    std::snprintf(line, sizeof(line), "OFFLINE " T_MID_DOT " %s", clock);
    const int w = tw(TAtkB20, line);
    const int x0 = right - w - 24;
    g.fillRoundRect(x0, 6, right - x0, 32, 8, COL_K);
    txt(g, x0 + 12, 29, line, TAtkB20, COL_PAPER);
    rightLeftEdge = x0 - 12;
  } else {
    const int w = txt(g, right, 29, clock, TAtkR20, COL_K, Align::Right);
    rightLeftEdge = right - w - 12;
  }
  drawHeaderLabel(g, 20, 29, rightLeftEdge - 20, COL_K, st, TAtkB18);
  if (batt) drawBattery(g, 744, 14, st.batteryPercent);
  rule(g, 44);
}

void drawLiveTop(TempestGfx& g, const WeatherData& d) {
  const CurrentConditions& c = d.cur;
  drawIcon(g, c.icon, 78, 122, 0.96f);

  // Big temperature: 144 px bold, shrinks for negative / 3-digit values.
  char tb[16];
  if (std::isfinite(c.tempF)) {
    std::snprintf(tb, sizeof(tb), "%d\xC2\xB0", static_cast<int>(std::lround(c.tempF)));
  } else {
    std::snprintf(tb, sizeof(tb), "--");
  }
  static const TFont* const kTempFonts[] = {&TAtkB144, &TAtkB116, &TAtkB64};
  const TFont& f = fitFont(tb, kTempFonts, 3, 472 - 148);
  const int capMid = 208 - measureText(TAtkB144, "0").inkAscent / 2;
  const int base = capMid + measureText(f, "0").inkAscent / 2;
  txt(g, 148, base, tb, f, COL_K);

  // Condition text underneath.
  char cond[kCondLen + 8];
  trimCopy(cond, sizeof(cond), c.conditions);
  if (!cond[0]) std::snprintf(cond, sizeof(cond), "--");
  if (clean(cond) != cond) std::snprintf(cond, sizeof(cond), "--");
  static const TFont* const kCondFonts[] = {&TAtkB28, &TAtkB24, &TAtkB20};
  txtFit(g, 24, 258, cond, kCondFonts, 3, 452, COL_K);

  // Right-hand 3 rows: Wind, Rain today, Humidity.
  struct RowSpec {
    const char* label;
    const char* unit;
  };
  static constexpr RowSpec kRows[3] = {{"Wind", "mph"}, {"Rain today", "in"}, {"Humidity", "%"}};
  char vals[3][24];
  fInt(vals[0], sizeof(vals[0]), c.windMph);
  const float rainToday = std::isfinite(c.rainTodayIn) ? c.rainTodayIn : (d.today.valid ? d.today.rainIn : NAN);
  fFix(vals[1], sizeof(vals[1]), rainToday, 2);
  fInt(vals[2], sizeof(vals[2]),
       c.humidityPct == 0 && !(d.have & (HAVE_FORECAST | HAVE_OBS)) ? NAN : static_cast<float>(c.humidityPct));

  static const TFont* const kValFonts[] = {&TAtkB48, &TAtkB38, &TAtkB28};
  for (int i = 0; i < 3; ++i) {
    const int y = 98 + i * 70;
    txt(g, 488, y, kRows[i].label, TAtkR24, COL_K);
    const int maxW = 780 - (488 + tw(TAtkR24, kRows[i].label) + 14);
    drawValueUnit(g, 780, y + 4, vals[i], kRows[i].unit, kValFonts, 3, TAtkR24, 5, maxW);
    if (i < 2) g.hline(488, y + 22, 292, COL_L);
  }
  rule(g, 278);
}

void drawLiveChartBlock(TempestGfx& g, const WeatherData& d, const int64_t now) {
  const int64_t nowT = d.cur.time ? static_cast<int64_t>(d.cur.time) : now;
  const int64_t t0 = nowT - kChBackS;
  const int64_t t1 = nowT + kChFwdS;
  auto X = [&](const int64_t t) { return liveChartX(t, nowT); };
  const int nowX = X(nowT);
  const int rightX = X(t1);
  const bool hist = (d.have & HAVE_HISTORY) != 0 && d.histStartEpoch;

  bool anyHist = false;
  for (int j = 0; (d.have & HAVE_HISTORY) && j < kHistBuckets; ++j) {
    if (d.hist[j].valid) anyHist = true;
  }

  SeriesPt meas[kHistBuckets + 1];
  int nm = 0;
  if (hist) {
    for (int j = 0; j < kHistBuckets; ++j) {
      const int64_t s = static_cast<int64_t>(d.histStartEpoch) + static_cast<int64_t>(j) * 3600;
      const int64_t mid = (s <= nowT && nowT < s + 3600) ? (s + nowT) / 2 : (s + 1800);
      if (mid < t0 || mid >= nowT) continue;
      meas[nm++] = {X(mid), d.hist[j].valid ? d.hist[j].tempF : NAN};
    }
  }
  if (std::isfinite(d.cur.tempF)) meas[nm++] = {nowX, d.cur.tempF};

  SeriesPt fut[kChartMaxPoints];
  int nf = 0;
  if (std::isfinite(d.cur.tempF)) fut[nf++] = {nowX, d.cur.tempF};
  for (int i = 0; i < d.hourlyCount && i < kHourlyFcMax && nf < kChartMaxPoints; ++i) {
    const HourlyFc& h = d.hourly[i];
    if (static_cast<int64_t>(h.time) <= nowT || static_cast<int64_t>(h.time) > t1) continue;
    fut[nf++] = {X(h.time), h.tempF};
  }

  auto countFinite = [](const SeriesPt* p, const int n) {
    int c = 0;
    for (int i = 0; i < n; ++i) {
      if (std::isfinite(p[i].v)) ++c;
    }
    return c;
  };
  const bool anyMeas = countFinite(meas, nm) > 1;
  const bool anyFut = countFinite(fut, nf) > 1;

  float lo = 1e9f;
  float hi = -1e9f;
  for (int i = 0; i < nm; ++i) {
    if (std::isfinite(meas[i].v)) {
      if (meas[i].v < lo) lo = meas[i].v;
      if (meas[i].v > hi) hi = meas[i].v;
    }
  }
  for (int i = 0; i < nf; ++i) {
    if (std::isfinite(fut[i].v)) {
      if (fut[i].v < lo) lo = fut[i].v;
      if (fut[i].v > hi) hi = fut[i].v;
    }
  }
  const AxisRange ax{lo - 3.0f, hi + 3.0f, hi >= lo};

  // Clock-hour ticks every 3 h.
  struct Tick {
    int64_t t;
    int x;
    int hour;
  };
  Tick ticks[12];
  int nt = 0;
  for (int64_t t = (t0 + 3599) / 3600 * 3600; t <= t1 && nt < 12; t += 3600) {
    struct tm lt;
    if (!localTm(t, &lt) || lt.tm_min != 0 || lt.tm_hour % 3 != 0) continue;
    ticks[nt++] = {t, X(t), lt.tm_hour};
  }
  for (int i = 0; i < nt; ++i) {
    if (std::abs(ticks[i].x - nowX) > 4) g.vline(ticks[i].x, kChY - 8, kChBase - (kChY - 8), COL_L);
  }

  // Rain bars: solid = measured, outlined = forecast probability.
  float rain[kHistBuckets] = {0};
  float rmax = 0.05f;
  float rainTotal = 0.0f;
  if (hist) {
    for (int j = 0; j < kHistBuckets; ++j) {
      const int64_t s = static_cast<int64_t>(d.histStartEpoch) + static_cast<int64_t>(j) * 3600;
      if (s + 3600 <= t0 || s >= nowT || !d.hist[j].valid || !std::isfinite(d.hist[j].rainIn)) continue;
      rain[j] = d.hist[j].rainIn;
      if (rain[j] > rmax) rmax = rain[j];
      rainTotal += rain[j] * (s >= t0 ? 1.0f : static_cast<float>(s + 3600 - t0) / 3600.0f);
    }
    for (int j = 0; j < kHistBuckets; ++j) {
      if (rain[j] <= 0.0f) continue;
      const int64_t s = static_cast<int64_t>(d.histStartEpoch) + static_cast<int64_t>(j) * 3600;
      const int x0 = X(s < t0 ? t0 : s);
      const int x1 = X(s + 3600 > nowT ? nowT : s + 3600);
      int bx = x0 + 2;
      int bw = x1 - x0 - 4;
      if (bw < 3) {
        bx = x0;
        bw = (x1 - x0) < 3 ? 3 : (x1 - x0);
      }
      const int h = barHeight(rain[j], rmax, kChRh, 4);
      g.fillRect(bx, kChBase - h, bw, h, COL_K);
    }
  }
  for (int i = 0; i < d.hourlyCount && i < kHourlyFcMax; ++i) {
    const HourlyFc& h = d.hourly[i];
    const int64_t s = h.time;
    const int64_t e = s + 3600;
    if (e <= nowT || s >= t1) continue;
    const int x0 = X(s < nowT ? nowT : s);
    const int x1 = X(e > t1 ? t1 : e);
    const int bw = x1 - x0 - 6;
    if (bw < 4) continue;
    const int ph = barHeight(static_cast<float>(h.precipProbPct), 100.0f, kChRh, 4);
    if (ph <= 0) continue;
    g.fillRect(x0 + 3, kChBase - ph, bw, ph, COL_PAPER);
    g.rect(x0 + 3, kChBase - ph, bw, ph, COL_K, 2);
  }
  g.fillRect(kChX, kChBase - 1, kChW, 2, COL_K);

  // Temperature lines, NOW line and dot.
  if (ax.valid) {
    drawRuns(g, meas, nm, ax, 4, false);
    drawRuns(g, fut, nf, ax, 4, true);
  }
  drawNowLine(g, nowX, kChY - 10, kChBase, 2, COL_K);
  if (ax.valid && std::isfinite(d.cur.tempF)) {
    g.fillCircle(nowX, static_cast<int>(std::lround(mapY(d.cur.tempF, ax.min, ax.max, kChY, kChH))), 8, COL_K);
  }
  if (!anyMeas) {
    txt(g, kChX + (nowX - kChX) / 2, kChY + kChH / 2 + 6, anyHist ? "no data" : "no history", TAtkR18, COL_K,
        Align::Center);
  }
  if (!anyFut) {
    txt(g, nowX + (rightX - nowX) / 2, kChY + kChH / 2 + 6, "no forecast", TAtkR18, COL_K, Align::Center);
  }

  // Note when it rained in the last 6 h.
  if (anyHist && rainTotal >= 0.005f) {
    char note[48];
    std::snprintf(note, sizeof(note), "Rain, last 6 h: %.2f in", static_cast<double>(rainTotal));
    txt(g, kChX, 304, note, TAtkR18, COL_K);
  }

  // Time labels and 3 h forecast temperatures on the line.
  txt(g, nowX, 464, "NOW", TAtkB18, COL_K, Align::Center);
  for (int i = 0; i < nt; ++i) {
    const int x = ticks[i].x;
    if (std::abs(x - nowX) >= 54) {
      char lb[16];
      formatHourLabel(lb, sizeof(lb), ticks[i].hour);
      const int w = tw(TAtkR18, lb);
      int lx = x;
      if (lx < 20 + w / 2) lx = 20 + w / 2;
      if (lx > kPanelWidth - 20 - w / 2) lx = kPanelWidth - 20 - w / 2;
      txt(g, lx, 464, lb, TAtkR18, COL_K, Align::Center);
    }
    if (ticks[i].t > nowT && x - nowX >= 34 && ax.valid) {
      for (int k = 0; k < d.hourlyCount && k < kHourlyFcMax; ++k) {
        const HourlyFc& h = d.hourly[k];
        if (std::llabs(static_cast<int64_t>(h.time) - ticks[i].t) > 1800 || !std::isfinite(h.tempF)) continue;
        const int py = static_cast<int>(std::lround(mapY(h.tempF, ax.min, ax.max, kChY, kChH)));
        g.fillCircle(x, py, 4, COL_K);
        char t[16];
        formatDegrees(t, sizeof(t), h.tempF);
        const int lx = x > kChX + kChW - 26 ? kChX + kChW - 26 : x;
        knockoutText(g, lx, py - 12, t, TAtkB20, Align::Center);
        txt(g, lx, py - 12, t, TAtkB20, COL_K, Align::Center);
        break;
      }
    }
  }
}

void drawAlertBand(TempestGfx& g, const Alert& a) {
  constexpr int y = 280;
  constexpr int h = kPanelHeight - y;  // 200
  constexpr int mid = y + h / 2;       // 380
  g.fillRect(0, y, kPanelWidth, h, COL_K);
  switch (a.kind) {
    case AlertKind::Lightning:
      drawBolt(g, 64.0f, static_cast<float>(mid), 3.4f, COL_PAPER);
      break;
    case AlertKind::Raining:
      for (int i = -1; i <= 1; ++i) {
        g.line(64 + i * 26 + 8, mid - 26, 64 + i * 26 - 8, mid + 26, 6, COL_PAPER);
      }
      break;
    case AlertKind::UV:
      drawSun(g, 64, mid, 17, 4, COL_K, COL_PAPER);
      break;
    default:
      break;
  }
  static const TFont* const kHeadFonts[] = {&TAtkB38, &TAtkB28, &TAtkB24};
  static const TFont* const kSubFonts[] = {&TAtkR24, &TAtkR20, &TAtkR18};
  if (a.sub[0]) {
    txtFit(g, 122, mid - 2, a.headline, kHeadFonts, 3, 780 - 122, COL_PAPER);
    txtFit(g, 122, mid + 34, a.sub, kSubFonts, 3, 780 - 122, COL_PAPER);
  } else {
    txtFit(g, 122, mid + 14, a.headline, kHeadFonts, 3, 780 - 122, COL_PAPER);
  }
}

// ---- Overnight screen (800x480) ----

void drawNightHeader(TempestGfx& g, const ScreenStatus& st) {
  g.fillRect(0, 0, kPanelWidth, 56, COL_K);
  char next[32];
  const int qe = clampHour(st.quietEndHour, kDefaultQuietEndHour);
  int h12 = qe % 12;
  if (h12 == 0) h12 = 12;
  std::snprintf(next, sizeof(next), "Paused until %d %s", h12, qe < 12 ? "AM" : "PM");
  const int w = txt(g, 780, 36, next, TAtkB20, COL_PAPER, Align::Right);
  drawMoon(g, 780 - w - 30, 28, 11, COL_PAPER, COL_K);
  drawHeaderLabel(g, 20, 36, 780 - w - 58 - 20, COL_PAPER, st, TAtkB18);
}

void drawNightToday(TempestGfx& g, const DaySummary& s, const OvernightTitles titles) {
  txt(g, 24, 88, titles == OvernightTitles::TodayTomorrow ? "TODAY" : "YESTERDAY", TAtkB18, COL_K, Align::Left, 2);
  const bool v = s.valid;
  char hi[16];
  char lo[16];
  char rain[16];
  fTemp(hi, sizeof(hi), v ? s.highF : NAN);
  fTemp(lo, sizeof(lo), v ? s.lowF : NAN);
  fFix(rain, sizeof(rain), v ? s.rainIn : NAN, 2);
  static constexpr const char* kLabels[3] = {"High", "Low", "Rain"};
  const char* vals[3] = {hi, lo, rain};
  static const TFont* const kValFonts[] = {&TAtkB44, &TAtkB28};
  for (int i = 0; i < 3; ++i) {
    const int x = 24 + i * 108;
    txt(g, x, 114, kLabels[i], TAtkR18, COL_K);
    if (i == 2) {
      const int maxW = 370 - x;
      const TFont& f = fitFont(rain, kValFonts, 2, isDash(rain) ? maxW : (maxW - tw(TAtkR18, "in") - 5));
      const int w = txt(g, x, 160, rain, f, COL_K);
      if (!isDash(rain)) txt(g, x + w + 5, 160, "in", TAtkR18, COL_K);
    } else {
      txtFit(g, x, 160, vals[i], kValFonts, 2, 104, COL_K);
    }
  }
}

int64_t drawNightRight(TempestGfx& g, const WeatherData& d, const int64_t now, const OvernightTitles titles) {
  const int idx = titles == OvernightTitles::TodayTomorrow ? 1 : 0;
  const bool have = d.dailyCount > idx;
  const DailyFc* df = have ? &d.daily[idx] : nullptr;
  const int64_t dayRef = (have && df->dayStart) ? (static_cast<int64_t>(df->dayStart) + 12 * 3600)
                                                : (now + static_cast<int64_t>(idx) * 86400);
  struct tm dt;
  localTm(dayRef, &dt);
  char title[48];
  char dow[8];
  std::snprintf(dow, sizeof(dow), "%s", dowName(dt.tm_wday));
  upperAscii(dow);
  std::snprintf(title, sizeof(title), "%s " T_MID_DOT " %s",
                titles == OvernightTitles::TodayTomorrow ? "TOMORROW" : "TODAY", dow);
  txt(g, 398, 88, title, TAtkB18, COL_K, Align::Left, 2);

  // Hourly series for the target day (0..23 + next midnight as point 24).
  float tF[25];
  float tM[25];
  float pop[24];
  float rainM[24];
  for (int i = 0; i < 25; ++i) {
    tF[i] = NAN;
    tM[i] = NAN;
  }
  for (int i = 0; i < 24; ++i) {
    pop[i] = NAN;
    rainM[i] = NAN;
  }
  struct tm nt;
  localTm(dayRef + 86400, &nt);
  for (int i = 0; i < d.hourlyCount && i < kHourlyFcMax; ++i) {
    const HourlyFc& h = d.hourly[i];
    struct tm ht;
    if (!localTm(h.time, &ht)) continue;
    if (ht.tm_yday == dt.tm_yday && ht.tm_year == dt.tm_year) {
      tF[ht.tm_hour] = h.tempF;
      pop[ht.tm_hour] = static_cast<float>(h.precipProbPct);
    } else if (ht.tm_yday == nt.tm_yday && ht.tm_year == nt.tm_year && ht.tm_hour == 0) {
      tF[24] = h.tempF;
    }
  }
  int lastM = -1;
  if ((d.have & HAVE_HISTORY) && d.histStartEpoch) {
    for (int j = 0; j < kHistBuckets; ++j) {
      const int64_t bs = static_cast<int64_t>(d.histStartEpoch) + static_cast<int64_t>(j) * 3600;
      struct tm bt;
      if (bs + 3600 > now || !d.hist[j].valid || !localTm(bs, &bt)) continue;
      if (bt.tm_yday != dt.tm_yday || bt.tm_year != dt.tm_year) continue;
      tM[bt.tm_hour] = d.hist[j].tempF;
      rainM[bt.tm_hour] = std::isfinite(d.hist[j].rainIn) ? d.hist[j].rainIn : 0.0f;
      pop[bt.tm_hour] = NAN;
      if (bt.tm_hour > lastM) lastM = bt.tm_hour;
    }
  }
  if (lastM >= 0) {
    for (int i = 0; i <= lastM; ++i) tF[i] = NAN;
    tF[lastM] = tM[lastM];
  }
  float tC[25];
  for (int i = 0; i < 25; ++i) tC[i] = std::isfinite(tM[i]) ? tM[i] : tF[i];

  // Icon, Hi / Lo, condition.
  if (have) drawIcon(g, df->icon, 442, 138, 0.64f);
  char hi[16];
  char lo[24];
  char lt[16];
  fTemp(hi, sizeof(hi), have ? df->highF : NAN);
  fTemp(lt, sizeof(lt), have ? df->lowF : NAN);
  std::snprintf(lo, sizeof(lo), "/ %s", lt);
  struct HiLo {
    const TFont* h;
    const TFont* l;
  };
  static const HiLo kOpts[2] = {{&TAtkB64, &TAtkR38}, {&TAtkB44, &TAtkR24}};
  const HiLo* pick = &kOpts[1];
  for (const HiLo& o : kOpts) {
    if (496 + tw(*o.h, hi) + 12 + tw(*o.l, lo) <= 780) {
      pick = &o;
      break;
    }
  }
  const int hw = txt(g, 496, 160, hi, *pick->h, COL_K);
  txt(g, 496 + hw + 12, 160, lo, *pick->l, COL_K);

  char dcond[kCondLen + 1] = "";
  if (have) trimCopy(dcond, sizeof(dcond), df->conditions);
  if (clean(dcond) != dcond) std::snprintf(dcond, sizeof(dcond), "--");
  static const TFont* const kCondFonts[] = {&TAtkB24, &TAtkB20};
  txtFit(g, 398, 192, dcond[0] ? dcond : (have ? "--" : "Forecast unavailable"), kCondFonts, 2, 780 - 398, COL_K);
  rule(g, 204);

  // Full-day chart (12 AM to 12 AM).
  constexpr int cx = 68;
  constexpr int cy = 246;
  constexpr int cw = 708;
  constexpr int ch = 100;
  const float bw = static_cast<float>(cw) / 24.0f;
  AxisRange ax = autoRange(tC, 25, 5.0f, 3.0f);
  while (ax.valid && (tCLo(tC) - ax.min) / (ax.max - ax.min) * ch < 32.0f) ax.min -= 5.0f;

  const ChartRect full{cx, cy, cw, ch};
  constexpr int ry = 356;
  constexpr int rh = 42;
  for (int h = 0; h <= 24; h += 6) {
    g.vline(cx + static_cast<int>(std::lround(h * bw)), cy - 6, ry + rh - (cy - 6), COL_L);
  }
  if (ax.valid) {
    drawGrid(g, full, ax, TAtkR18, ax.max - ax.min > 30.0f ? 10.0f : 5.0f, COL_L, COL_K);
    LineStyle ms;
    ms.thickness = 4;
    drawLineSeries(g, tM, 25, full, ax, ms);
    LineStyle ls;
    ls.thickness = 4;
    ls.dashed = true;
    ls.dash = 10.0f;
    ls.gap = 7.0f;
    drawLineSeries(g, tF, 25, full, ax, ls);

    const int ih = hiLoIndex(tC, 24, true, 0);
    const int il = hiLoIndex(tC, 24, false, 0);
    for (int w = 0; w < 2; ++w) {
      const int mi = w == 0 ? ih : il;
      float px = 0.0f;
      float py = 0.0f;
      if (mi < 0 || (w == 1 && mi == ih) || !seriesPoint(tC, 25, mi, full, ax, &px, &py)) continue;
      g.fillCircle(static_cast<int>(std::lround(px)), static_cast<int>(std::lround(py)), 5, COL_K);
      char t[16];
      formatDegrees(t, sizeof(t), tC[mi]);
      int lx = static_cast<int>(std::lround(px));
      if (lx < cx + 26) lx = cx + 26;
      if (lx > cx + cw - 26) lx = cx + cw - 26;
      const int by = (w == 0) ? (static_cast<int>(std::lround(py)) - 14) : (static_cast<int>(std::lround(py)) + 26);
      knockoutText(g, lx, by, t, TAtkB24, Align::Center);
      txt(g, lx, by, t, TAtkB24, COL_K, Align::Center);
    }
  } else {
    txt(g, cx + cw / 2, cy + ch / 2 + 6, "no forecast", TAtkR20, COL_K, Align::Center);
  }

  // Rain bars.
  float rmax = 0.05f;
  for (int h = 0; h < 24; ++h) {
    if (std::isfinite(rainM[h]) && rainM[h] > rmax) rmax = rainM[h];
  }
  for (int h = 0; h < 24; ++h) {
    if (!std::isfinite(rainM[h]) || rainM[h] <= 0.0f) continue;
    const int bh = barHeight(rainM[h], rmax, rh, 4);
    g.fillRect(cx + static_cast<int>(std::lround(h * bw)) + 3, ry + rh - bh, static_cast<int>(std::lround(bw)) - 6, bh,
               COL_K);
  }
  drawProbBars(g, pop, 24, ChartRect{cx, ry, cw, rh}, COL_K, 5);
  g.hline(cx, ry + rh, cw, COL_K);

  int lastRight = -1000;
  for (int k = 0; k < 24; ++k) {
    if (!std::isfinite(pop[k]) || pop[k] < 10.0f) continue;
    char t[8];
    std::snprintf(t, sizeof(t), "%d%%", static_cast<int>(std::lround(pop[k])));
    const int w = tw(TAtkB18, t);
    const int x = cx + static_cast<int>(std::lround(k * bw + bw * 0.5f));
    if (x - w / 2 < lastRight + 4) continue;
    const int top = ry + rh - barHeight(pop[k], 100.0f, rh, 4);
    txt(g, x, top - 5, t, TAtkB18, COL_K, Align::Center);
    lastRight = x + w / 2;
  }
  txt(g, cx - 8, ry + rh, "rain", TAtkR18, COL_K, Align::Right);
  for (int h = 0; h <= 24; h += 6) {
    char lb[16];
    formatHourLabel(lb, sizeof(lb), h % 24);
    int lx = cx + static_cast<int>(std::lround(h * bw));
    const int hw2 = tw(TAtkR18, lb) / 2;
    if (lx + hw2 > kPanelWidth - 16) lx = kPanelWidth - 16 - hw2;
    txt(g, lx, 426, lb, TAtkR18, COL_K, Align::Center);
  }
  return have ? static_cast<int64_t>(df->sunrise) : 0;
}

}  // namespace

int screenTextAnomalies() { return gAnomalies; }
const char* screenLastAnomaly() { return gLastAnomaly; }
void screenTextAnomaliesReset() {
  gAnomalies = 0;
  gLastAnomaly[0] = '\0';
}

void drawLive(TempestGfx& g, const WeatherData& d, const ScreenStatus& st) {
  g.clear(COL_PAPER);
  const int64_t now = pickNow(d, st);
  const int64_t dataEpoch = pickDataEpoch(d, st, now);
  drawLiveHeader(g, st, dataEpoch);
  drawLiveTop(g, d);
  const Alert a = pickAlert(d);
  if (a.kind != AlertKind::None) {
    drawAlertBand(g, a);
  } else {
    drawLiveChartBlock(g, d, now);
  }
}

void drawOvernight(TempestGfx& g, const WeatherData& d, const ScreenStatus& st, const OvernightTitles titles) {
  g.clear(COL_PAPER);
  const int64_t now = pickNow(d, st);
  const int64_t dataEpoch = pickDataEpoch(d, st, now);
  drawNightHeader(g, st);
  drawNightToday(g, d.today, titles);
  g.fillRect(375, 68, 2, 126, COL_K);
  const int64_t sunrise = drawNightRight(g, d, now, titles);

  rule(g, 444);
  char line[96] = "";
  char item[48];
  char a[16];
  if (sunrise) {
    fmtClock(a, sizeof(a), sunrise);
    std::snprintf(item, sizeof(item), "Sunrise %s", a);
    addItem(line, sizeof(line), item);
  }
  fmtClock(a, sizeof(a), dataEpoch);
  std::snprintf(item, sizeof(item), "Last data %s", a);
  addItem(line, sizeof(line), item);
  static const TFont* const kFootFonts[] = {&TAtkR20, &TAtkR18};
  txtFit(g, kPanelWidth / 2, 470, line, kFootFonts, 2, kPanelWidth - 40, COL_K, Align::Center);
}

void drawChargeMe(TempestGfx& g, const ScreenStatus& st) {
  g.clear(COL_PAPER);
  drawHeaderLabel(g, 24, 32, kPanelWidth - 48, COL_K, st, TAtkB18);
  g.roundRect(284, 102, 216, 108, 14, COL_K, 7);
  g.fillRoundRect(504, 136, 16, 40, 4, COL_K);
  g.fillRoundRect(298, 116, 18, 80, 3, COL_K);

  txt(g, kPanelWidth / 2, 298, "Charge me", TAtkB64, COL_K, Align::Center);

  char line[96];
  if (st.batteryPercent >= 0) {
    std::snprintf(line, sizeof(line), "Battery %d%% " T_MID_DOT " weather updates paused to protect the battery",
                  st.batteryPercent);
  } else if (st.batteryVolts > 0.5f) {
    std::snprintf(line, sizeof(line), "Battery %.2f V " T_MID_DOT " weather updates paused to protect the cell",
                  static_cast<double>(st.batteryVolts));
  } else {
    std::snprintf(line, sizeof(line), "Battery low " T_MID_DOT " weather updates paused");
  }
  static const TFont* const kSubFonts[] = {&TAtkR20, &TAtkR18};
  txtFit(g, kPanelWidth / 2, 344, line, kSubFonts, 2, 740, COL_K, Align::Center);

  if (st.lastGoodEpoch > 0) {
    char date[24];
    char clock[16];
    fmtDate(date, sizeof(date), st.lastGoodEpoch);
    fmtClock(clock, sizeof(clock), st.lastGoodEpoch);
    std::snprintf(line, sizeof(line), "Last data: %s " T_MID_DOT " %s", date, clock);
  } else {
    std::snprintf(line, sizeof(line), "No weather data yet");
  }
  txt(g, kPanelWidth / 2, 392, line, TAtkR18, COL_K, Align::Center);
  txt(g, kPanelWidth / 2, 424, "Updates resume automatically once charged.", TAtkR18, COL_K, Align::Center);
}

void drawError(TempestGfx& g, const char* reason, const ScreenStatus& st) {
  g.clear(COL_PAPER);
  drawHeaderLabel(g, 24, 32, kPanelWidth - 100, COL_K, st, TAtkB18);
  if (st.batteryPercent >= 0) drawBattery(g, 744, 16, st.batteryPercent);

  drawIcon(g, ICON_CLOUDY, kPanelWidth / 2, 134, 1.05f);
  g.fillCircle(kPanelWidth / 2 + 64, 174, 22, COL_K);
  txt(g, kPanelWidth / 2 + 64, 183, "!", TAtkB24, COL_PAPER, Align::Center);

  txt(g, kPanelWidth / 2, 276, "No weather data", TAtkB44, COL_K, Align::Center);
  static const TFont* const kReasonFonts[] = {&TAtkR20, &TAtkR18};
  txtFit(g, kPanelWidth / 2, 324, reason && *reason ? reason : "Unknown error", kReasonFonts, 2, 740, COL_K,
         Align::Center);

  if (st.nowEpoch > 0) {
    char date[24];
    char clock[16];
    char line[64];
    fmtDate(date, sizeof(date), st.nowEpoch);
    fmtClock(clock, sizeof(clock), st.nowEpoch);
    std::snprintf(line, sizeof(line), "%s " T_MID_DOT " %s", date, clock);
    txt(g, kPanelWidth / 2, 368, line, TAtkR18, COL_K, Align::Center);
  }
  txt(g, kPanelWidth / 2, 412, "Tap screen for Refresh or Setup", TAtkR18, COL_K, Align::Center);
}

void drawSetupNeeded(TempestGfx& g, const ScreenStatus& st) {
  g.clear(COL_PAPER);
  drawHeaderLabel(g, 24, 32, kPanelWidth - 100, COL_K, st, TAtkB18);
  if (st.batteryPercent >= 0) drawBattery(g, 744, 16, st.batteryPercent);
  rule(g, 48);

  drawIcon(g, ICON_PARTLY_DAY, kPanelWidth / 2, 138, 1.0f);
  txt(g, kPanelWidth / 2, 244, "Tempest Weather Display", TAtkB38, COL_K, Align::Center);
  txt(g, kPanelWidth / 2, 290, "Connect your Tempest station token and ID to start.", TAtkR20, COL_K, Align::Center);
  txt(g, kPanelWidth / 2, 326, "Tap SETUP ON PHONE below, or edit /.crosspoint/tempest.cfg on SD.", TAtkR18, COL_K,
      Align::Center);

  // Drawn CTA matching the interactive button rect in TempestActivity (centered at bottom).
  constexpr int bw = 280;
  constexpr int bh = 56;
  constexpr int bx = (kPanelWidth - bw) / 2;
  constexpr int by = 376;
  g.fillRoundRect(bx, by, bw, bh, 8, COL_K);
  txt(g, kPanelWidth / 2, by + 36, "SETUP ON PHONE", TAtkB24, COL_PAPER, Align::Center);
}

}  // namespace tempest
