#include "TempestCharts.h"

#include <cmath>
#include <cstdio>

namespace tempest {

namespace {

bool nextRun(const float* v, const int n, const int from, int* start, int* len) {
  int i = from;
  while (i < n && !std::isfinite(v[i])) ++i;
  if (i >= n) return false;
  int j = i;
  while (j < n && std::isfinite(v[j])) ++j;
  *start = i;
  *len = j - i;
  return true;
}

}  // namespace

bool dataMinMax(const float* v, const int n, float* lo, float* hi) {
  bool any = false;
  float a = 0.0f;
  float b = 0.0f;
  for (int i = 0; v && i < n; ++i) {
    if (!std::isfinite(v[i])) continue;
    if (!any) {
      a = b = v[i];
      any = true;
    } else {
      if (v[i] < a) a = v[i];
      if (v[i] > b) b = v[i];
    }
  }
  if (any) {
    *lo = a;
    *hi = b;
  }
  return any;
}

AxisRange rangeFromMinMax(float lo, float hi, float step, const float pad) {
  if (step <= 0.0f) step = 1.0f;
  if (!std::isfinite(lo) || !std::isfinite(hi)) return {0.0f, 2.0f * step, false};
  if (hi < lo) {
    const float t = lo;
    lo = hi;
    hi = t;
  }
  const float mn = std::floor((lo - pad) / step) * step;
  float mx = std::ceil((hi + pad) / step) * step;
  if (mx - mn < step) mx = mn + step;
  return {mn, mx, true};
}

AxisRange autoRange(const float* v, const int n, const float step, const float pad) {
  float lo = 0.0f;
  float hi = 0.0f;
  if (!dataMinMax(v, n, &lo, &hi)) return rangeFromMinMax(NAN, NAN, step, pad);
  return rangeFromMinMax(lo, hi, step, pad);
}

float gridStepFor(const AxisRange& r) { return (r.max - r.min) > 20.0f ? 10.0f : 5.0f; }

int gridValues(const AxisRange& r, const float step, float* out, const int maxOut) {
  if (step <= 0.0f || !(r.max > r.min)) return 0;
  int n = 0;
  float v = std::ceil(r.min / step) * step;
  if (v <= r.min) v += step;
  for (; v < r.max && n < maxOut; v += step) out[n++] = v;
  return n;
}

float mapX(const int i, const int n, const int x, const int w) {
  if (n <= 1) return static_cast<float>(x);
  return x + static_cast<float>(i) / static_cast<float>(n - 1) * w;
}

float mapY(const float v, const float vmin, const float vmax, const int y, const int h) {
  const float t = (vmax > vmin) ? (v - vmin) / (vmax - vmin) : 0.5f;
  float py = y + h - t * h;
  if (py < y) py = static_cast<float>(y);
  if (py > y + h) py = static_cast<float>(y + h);
  return py;
}

int hiLoIndex(const float* v, const int n, const bool wantMax, const int endMargin) {
  int idx = -1;
  for (int i = 0; v && i < n; ++i) {
    if (!std::isfinite(v[i])) continue;
    if (idx < 0 || (wantMax ? v[i] > v[idx] : v[i] < v[idx])) idx = i;
  }
  if (idx < 0) return -1;
  if (idx < endMargin || idx >= n - endMargin) return -1;
  return idx;
}

int barHeight(const float v, const float scaleMax, const int h, const int minHeight) {
  if (!std::isfinite(v) || v <= 0.0f || !(scaleMax > 0.0f) || h <= 0) return 0;
  int px = static_cast<int>(std::lround(v / scaleMax * h));
  if (px < minHeight) px = minHeight;
  if (px > h) px = h;
  return px;
}

void barSlot(const int i, int n, const int x, const int w, const int gap, int* bx, int* bw) {
  if (n < 1) n = 1;
  const int x0 = static_cast<int>(std::lround(x + static_cast<float>(i) * w / n + gap * 0.5f));
  int x1 = static_cast<int>(std::lround(x + static_cast<float>(i + 1) * w / n - gap * 0.5f));
  if (x1 <= x0) x1 = x0 + 1;
  *bx = x0;
  *bw = x1 - x0;
}

void formatHourLabel(char* buf, const size_t n, const int hour24) {
  const int h = ((hour24 % 24) + 24) % 24;
  std::snprintf(buf, n, "%d %s", h % 12 == 0 ? 12 : h % 12, h < 12 ? "AM" : "PM");
}

void formatDegrees(char* buf, const size_t n, const float v) {
  const int r = static_cast<int>(std::lround(v));
  std::snprintf(buf, n, "%d\xC2\xB0", r);
}

bool seriesPoint(const float* v, const int n, const int i, const ChartRect& r, const AxisRange& ax, float* px,
                 float* py) {
  if (!v || i < 0 || i >= n || !std::isfinite(v[i])) return false;
  *px = mapX(i, n, r.x, r.w);
  *py = mapY(v[i], ax.min, ax.max, r.y, r.h);
  return true;
}

void drawLineSeries(TempestGfx& g, const float* v, const int n, const ChartRect& r, const AxisRange& ax,
                    const LineStyle& st) {
  if (!v || n <= 0) return;
  const int total = n > kChartMaxPoints ? kChartMaxPoints : n;
  int from = 0;
  int start = 0;
  int len = 0;
  while (from < total && nextRun(v, total, from, &start, &len)) {
    from = start + len;
    Pt pts[kChartMaxPoints];
    for (int k = 0; k < len; ++k) {
      float px = 0.0f;
      float py = 0.0f;
      seriesPoint(v, n, start + k, r, ax, &px, &py);
      pts[k] = {px, py};
    }
    if (len == 1) {
      const int rad = st.thickness / 2;
      g.fillCircle(static_cast<int>(std::lround(pts[0].x)), static_cast<int>(std::lround(pts[0].y)), rad < 1 ? 1 : rad,
                   st.grey);
      continue;
    }
    if (st.dashed) {
      g.dashedPolyline(pts, len, st.thickness, st.grey, st.dash, st.gap);
    } else {
      g.polyline(pts, len, st.thickness, st.grey, Cap::Round);
    }
  }
}

void drawGrid(TempestGfx& g, const ChartRect& r, const AxisRange& ax, const TFont& font, float step,
              const uint8_t lineGrey, const uint8_t textGrey) {
  if (step <= 0.0f) step = gridStepFor(ax);
  float vals[24];
  const int cnt = gridValues(ax, step, vals, 24);
  const int half = measureText(font, "0").inkAscent / 2;
  for (int i = 0; i < cnt; ++i) {
    const int y = static_cast<int>(std::lround(mapY(vals[i], ax.min, ax.max, r.y, r.h)));
    g.hline(r.x, y, r.w, lineGrey);
    char t[16];
    formatDegrees(t, sizeof(t), vals[i]);
    g.drawText(r.x - 6, y + half, t, font, textGrey, Align::Right);
  }
}

void knockoutText(TempestGfx& g, const int x, const int y, const char* s, const TFont& font, const Align a,
                  const int pad, const uint8_t bg) {
  const TextSize ts = measureText(font, s);
  const int left = (a == Align::Center) ? (x - ts.width / 2) : (a == Align::Right ? (x - ts.width) : x);
  g.fillRect(left - pad, y - ts.inkAscent - pad, ts.width + 2 * pad, ts.inkAscent + ts.inkDescent + 2 * pad, bg);
}

void drawNowLine(TempestGfx& g, const int x, const int y0, const int y1, const int thickness, const uint8_t grey) {
  g.line(x, y0, x, y1, thickness, grey, Cap::Butt);
}

void drawProbBars(TempestGfx& g, const float* pct, const int n, const ChartRect& r, const uint8_t grey, const int gap) {
  if (!pct || n <= 0) return;
  for (int i = 0; i < n; ++i) {
    const int h = barHeight(pct[i], 100.0f, r.h, 5);
    if (h <= 0) continue;
    int bx = 0;
    int bw = 0;
    barSlot(i, n, r.x, r.w, gap, &bx, &bw);
    g.fillRect(bx, r.y + r.h - h, bw, h, COL_PAPER);
    g.rect(bx, r.y + r.h - h, bw, h, grey, 2);
  }
}

}  // namespace tempest
