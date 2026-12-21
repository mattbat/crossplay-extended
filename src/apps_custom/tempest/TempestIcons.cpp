#include "TempestIcons.h"

#include <cmath>

namespace tempest {

namespace {

constexpr float kPi = 3.14159265358979f;
constexpr int kCloudMax = 96;
Pt gCloud[kCloudMax];
int gCloudN = 0;

inline int R(const float v) { return static_cast<int>(std::lround(v)); }

void appendArc(const Pt p0, const Pt p1, float r) {
  const float dx = p1.x - p0.x;
  const float dy = p1.y - p0.y;
  const float d = std::sqrt(dx * dx + dy * dy) * 0.5f;
  if (r < d) r = d;
  const float h = std::sqrt(r * r - d * d);
  const Pt mid = {(p0.x + p1.x) * 0.5f, (p0.y + p1.y) * 0.5f};
  const Pt u = {-dy / (2.0f * d), dx / (2.0f * d)};
  float best = kPi;
  float bestA0 = std::atan2(p0.y - mid.y, p0.x - mid.x);
  Pt bc = mid;
  for (int s = -1; s <= 1; s += 2) {
    const Pt c = {mid.x + s * h * u.x, mid.y + s * h * u.y};
    const float a0 = std::atan2(p0.y - c.y, p0.x - c.x);
    const float a1 = std::atan2(p1.y - c.y, p1.x - c.x);
    float delta = a1 - a0;
    while (delta < 0.0f) delta += 2.0f * kPi;
    while (delta >= 2.0f * kPi) delta -= 2.0f * kPi;
    if (delta <= kPi + 1e-3f) {
      best = delta;
      bestA0 = a0;
      bc = c;
      break;
    }
  }
  int segs = static_cast<int>(std::ceil(best / (kPi / 12.0f)));
  if (segs < 2) segs = 2;
  for (int i = 1; i <= segs && gCloudN < kCloudMax; ++i) {
    const float a = bestA0 + best * i / segs;
    gCloud[gCloudN++] = {bc.x + r * std::cos(a), bc.y + r * std::sin(a)};
  }
}

void buildCloud() {
  if (gCloudN) return;
  gCloud[gCloudN++] = {-40.0f, 20.0f};
  appendArc({-40.0f, 20.0f}, {-40.0f, -20.0f}, 20.0f);
  appendArc({-40.0f, -20.0f}, {12.0f, -30.0f}, 28.0f);
  appendArc({12.0f, -30.0f}, {40.0f, -8.0f}, 18.0f);
  appendArc({40.0f, -8.0f}, {40.0f, 20.0f}, 14.0f);
}

enum class Precip : uint8_t { None, Rain, Snow, Sleet, Thunder };

void sunOrMoon(TempestGfx& g, const bool night, const float cx, const float cy, const float r, const int sw,
               const uint8_t bg) {
  if (night) {
    drawMoon(g, R(cx), R(cy), R(r), COL_K, bg);
  } else {
    drawSun(g, R(cx), R(cy), R(r), sw, COL_PAPER);
  }
}

void smallPrecip(TempestGfx& g, const Precip p, const float cx, const float cy, const float sc, const int sw) {
  const int tw = sw + 1;
  switch (p) {
    case Precip::Rain:
      for (int i = 0; i < 3; ++i) {
        const float x = cx + (i - 1) * 22.0f * sc;
        g.line(R(x + 4.0f * sc), R(cy - 12.0f * sc), R(x - 5.0f * sc), R(cy + 12.0f * sc), tw, COL_K);
      }
      break;
    case Precip::Snow:
      drawSnowflake(g, R(cx - 16.0f * sc), R(cy), R(10.0f * sc), tw, COL_K);
      drawSnowflake(g, R(cx + 16.0f * sc), R(cy), R(10.0f * sc), tw, COL_K);
      break;
    case Precip::Sleet:
      g.line(R(cx - 18.0f * sc + 4.0f * sc), R(cy - 12.0f * sc), R(cx - 18.0f * sc - 5.0f * sc), R(cy + 12.0f * sc), tw,
             COL_K);
      drawSnowflake(g, R(cx + 14.0f * sc), R(cy), R(10.0f * sc), tw, COL_K);
      break;
    case Precip::Thunder:
      drawBolt(g, cx - 6.0f * sc, cy, 2.0f * sc, COL_K);
      g.line(R(cx + 26.0f * sc + 4.0f * sc), R(cy - 12.0f * sc), R(cx + 26.0f * sc - 5.0f * sc), R(cy + 12.0f * sc), tw,
             COL_K);
      g.line(R(cx + 12.0f * sc + 4.0f * sc), R(cy - 12.0f * sc), R(cx + 12.0f * sc - 5.0f * sc), R(cy + 12.0f * sc), tw,
             COL_K);
      break;
    case Precip::None:
      break;
  }
}

void partly(TempestGfx& g, const bool night, const Precip p, const int cx, const int cy, const float sc,
            const uint8_t bg) {
  const int sw = iconStroke(sc);
  if (p == Precip::None) {
    sunOrMoon(g, night, cx - 18.0f * sc, cy - 18.0f * sc, 18.0f * sc, sw, bg);
    drawCloud(g, cx + 6.0f * sc, cy + 8.0f * sc, sc * 0.85f, COL_PAPER, sw);
  } else {
    sunOrMoon(g, night, cx - 28.0f * sc, cy - 32.0f * sc, (night ? 22.0f : 16.0f) * sc, sw, bg);
    drawCloud(g, cx + 14.0f * sc, cy - 6.0f * sc, sc * 0.78f, COL_PAPER, sw);
    smallPrecip(g, p, cx + 12.0f * sc, cy + 31.0f * sc, sc, sw);
  }
}

void rainy(TempestGfx& g, const int cx, const int cy, const float sc) {
  const int sw = iconStroke(sc);
  drawCloud(g, static_cast<float>(cx), cy - 8.0f * sc, sc, COL_M, sw);
  drawDrops(g, cx, R(cy + 22.0f * sc), sc, COL_K, 3);
}

void snowy(TempestGfx& g, const int cx, const int cy, const float sc) {
  const int sw = iconStroke(sc);
  drawCloud(g, static_cast<float>(cx), cy - 10.0f * sc, sc, COL_XL, sw);
  const int r = R(7.0f * sc);
  drawSnowflake(g, R(cx - 22.0f * sc), R(cy + 30.0f * sc), r, sw, COL_K);
  drawSnowflake(g, cx, R(cy + 40.0f * sc), r, sw, COL_K);
  drawSnowflake(g, R(cx + 22.0f * sc), R(cy + 30.0f * sc), r, sw, COL_K);
}

void sleety(TempestGfx& g, const int cx, const int cy, const float sc) {
  const int sw = iconStroke(sc);
  drawCloud(g, static_cast<float>(cx), cy - 10.0f * sc, sc, COL_M, sw);
  g.line(R(cx - 22.0f * sc), R(cy + 24.0f * sc), R(cx - 30.0f * sc), R(cy + 42.0f * sc), sw, COL_K);
  drawSnowflake(g, cx, R(cy + 36.0f * sc), R(7.0f * sc), sw, COL_K);
  g.line(R(cx + 22.0f * sc), R(cy + 24.0f * sc), R(cx + 14.0f * sc), R(cy + 42.0f * sc), sw, COL_K);
}

void stormy(TempestGfx& g, const int cx, const int cy, const float sc) {
  drawCloud(g, static_cast<float>(cx), cy - 8.0f * sc, sc, COL_M, iconStroke(sc));
  drawBolt(g, cx + 2.0f * sc, cy + 30.0f * sc, 2.2f * sc, COL_K);
}

void foggy(TempestGfx& g, const int cx, const int cy, const float sc) {
  const int sw = iconStroke(sc);
  drawCloud(g, static_cast<float>(cx), cy - 20.0f * sc, sc * 0.85f, COL_XL, sw);
  static constexpr float kHalf[3] = {46.0f, 34.0f, 42.0f};
  static constexpr float kDx[3] = {0.0f, 6.0f, -4.0f};
  for (int i = 0; i < 3; ++i) {
    const int y = R(cy + (14.0f + i * 14.0f) * sc);
    g.line(R(cx + (kDx[i] - kHalf[i]) * sc), y, R(cx + (kDx[i] + kHalf[i]) * sc), y, sw, COL_K);
  }
}

void windLine(TempestGfx& g, const float x0, const float x1, const float y, const float curlR, const bool up,
              const int sw) {
  Pt p[24];
  int n = 0;
  p[n++] = {x0, y};
  const float cxm = x1;
  const float cym = up ? y - curlR : y + curlR;
  for (int i = 0; i <= 14; ++i) {
    const float t = i / 14.0f;
    const float a = up ? (kPi / 2.0f - t * (kPi * 1.45f)) : (-kPi / 2.0f + t * (kPi * 1.45f));
    p[n++] = {cxm + curlR * std::cos(a), cym + curlR * std::sin(a)};
  }
  g.polyline(p, n, sw, COL_K, Cap::Round);
}

void windy(TempestGfx& g, const int cx, const int cy, const float sc) {
  const int sw = iconStroke(sc);
  windLine(g, cx - 46.0f * sc, cx + 20.0f * sc, cy - 16.0f * sc, 9.0f * sc, true, sw);
  g.line(R(cx - 52.0f * sc), R(cy + 4.0f * sc), R(cx + 40.0f * sc), R(cy + 4.0f * sc), sw, COL_K);
  windLine(g, cx - 30.0f * sc, cx + 14.0f * sc, cy + 24.0f * sc, 8.0f * sc, false, sw);
}

}  // namespace

int iconStroke(const float scale) {
  const int s = static_cast<int>(std::lround(3.0f * scale));
  return s < 2 ? 2 : s;
}

void drawCloud(TempestGfx& g, const float cx, const float cy, const float scale, const uint8_t fill, const int stroke,
               const uint8_t ink) {
  buildCloud();
  Pt p[kCloudMax + 1];
  for (int i = 0; i < gCloudN; ++i) {
    p[i] = {cx + gCloud[i].x * scale, cy + gCloud[i].y * scale};
  }
  g.fillPolygon(p, gCloudN, fill);
  p[gCloudN] = p[0];
  g.polyline(p, gCloudN + 1, stroke, ink, Cap::Round);
}

void drawSun(TempestGfx& g, const int cx, const int cy, const int r, const int stroke, const uint8_t fill,
             const uint8_t ink) {
  g.fillCircle(cx, cy, r + stroke / 2, ink);
  const int ri = r - (stroke + 1) / 2;
  if (ri > 0) g.fillCircle(cx, cy, ri, fill);
  for (int i = 0; i < 8; ++i) {
    const float a = i * kPi / 4.0f;
    const float r1 = r * 1.4f;
    const float r2 = r * 1.85f;
    g.line(R(cx + r1 * std::cos(a)), R(cy + r1 * std::sin(a)), R(cx + r2 * std::cos(a)), R(cy + r2 * std::sin(a)),
           stroke, ink, Cap::Round);
  }
}

void drawBolt(TempestGfx& g, const float cx, const float cy, const float scale, const uint8_t grey) {
  static constexpr Pt kBolt[7] = {{1, -10}, {-6, 1}, {-1, 1}, {-3, 10}, {6, -2}, {1, -2}, {3, -10}};
  Pt p[7];
  for (int i = 0; i < 7; ++i) p[i] = {cx + kBolt[i].x * scale, cy + kBolt[i].y * scale};
  g.fillPolygon(p, 7, grey);
}

void drawMoon(TempestGfx& g, const int cx, const int cy, const int r, const uint8_t fg, const uint8_t bg) {
  g.fillCircle(cx, cy, r, fg);
  g.fillCircle(cx + R(r * 0.45f), cy - R(r * 0.3f), R(r * 0.85f), bg);
}

void drawBattery(TempestGfx& g, const int x, const int y, int percent, const uint8_t grey) {
  if (percent < 0) percent = 0;
  if (percent > 100) percent = 100;
  g.roundRect(x, y, 32, 16, 2, grey, 2);
  g.fillRect(x + 32, y + 5, 3, 6, grey);
  const int w = (26 * percent + 50) / 100;
  if (w > 0) g.fillRect(x + 3, y + 3, w, 10, grey);
}

void drawDrops(TempestGfx& g, const int cx, const int cy, const float scale, const uint8_t grey, const int n) {
  const int sw = iconStroke(scale);
  for (int i = 0; i < n; ++i) {
    const float off = (i - (n - 1) * 0.5f) * 22.0f * scale;
    const int x = R(cx + off);
    g.line(x, cy, R(x - 8.0f * scale), R(cy + 18.0f * scale), sw, grey, Cap::Round);
  }
}

void drawSnowflake(TempestGfx& g, const int cx, const int cy, const int r, const int stroke, const uint8_t grey) {
  for (int i = 0; i < 3; ++i) {
    const float a = i * kPi / 3.0f + kPi / 2.0f;
    const int dx = R(r * std::cos(a));
    const int dy = R(r * std::sin(a));
    g.line(cx - dx, cy - dy, cx + dx, cy + dy, stroke, grey, Cap::Round);
  }
}

void drawIcon(TempestGfx& g, const IconKey key, const int cx, const int cy, float scale, const uint8_t bg) {
  if (scale < 0.1f) scale = 0.1f;
  const int sw = iconStroke(scale);
  switch (key) {
    case ICON_CLEAR_DAY:
      drawSun(g, cx, cy, R(22.0f * scale), sw, COL_PAPER);
      break;
    case ICON_CLEAR_NIGHT:
      drawMoon(g, R(cx - 4.0f * scale), R(cy + 2.0f * scale), R(30.0f * scale), COL_K, bg);
      break;
    case ICON_PARTLY_DAY:
      partly(g, false, Precip::None, cx, cy, scale, bg);
      break;
    case ICON_PARTLY_NIGHT:
      partly(g, true, Precip::None, cx, cy, scale, bg);
      break;
    case ICON_CLOUDY:
      drawCloud(g, static_cast<float>(cx), static_cast<float>(cy), scale, COL_XL, sw);
      break;
    case ICON_RAINY:
      rainy(g, cx, cy, scale);
      break;
    case ICON_POSSIBLY_RAINY_DAY:
      partly(g, false, Precip::Rain, cx, cy, scale, bg);
      break;
    case ICON_POSSIBLY_RAINY_NIGHT:
      partly(g, true, Precip::Rain, cx, cy, scale, bg);
      break;
    case ICON_THUNDERSTORM:
      stormy(g, cx, cy, scale);
      break;
    case ICON_POSSIBLY_THUNDER_DAY:
      partly(g, false, Precip::Thunder, cx, cy, scale, bg);
      break;
    case ICON_POSSIBLY_THUNDER_NIGHT:
      partly(g, true, Precip::Thunder, cx, cy, scale, bg);
      break;
    case ICON_SNOW:
      snowy(g, cx, cy, scale);
      break;
    case ICON_POSSIBLY_SNOW_DAY:
      partly(g, false, Precip::Snow, cx, cy, scale, bg);
      break;
    case ICON_POSSIBLY_SNOW_NIGHT:
      partly(g, true, Precip::Snow, cx, cy, scale, bg);
      break;
    case ICON_SLEET:
      sleety(g, cx, cy, scale);
      break;
    case ICON_POSSIBLY_SLEET_DAY:
      partly(g, false, Precip::Sleet, cx, cy, scale, bg);
      break;
    case ICON_POSSIBLY_SLEET_NIGHT:
      partly(g, true, Precip::Sleet, cx, cy, scale, bg);
      break;
    case ICON_FOGGY:
      foggy(g, cx, cy, scale);
      break;
    case ICON_WINDY:
      windy(g, cx, cy, scale);
      break;
    case ICON_UNKNOWN:
    default:
      drawCloud(g, static_cast<float>(cx), static_cast<float>(cy), scale, COL_XL, sw);
      break;
  }
}

}  // namespace tempest
