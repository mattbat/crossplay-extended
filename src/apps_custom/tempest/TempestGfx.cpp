#include "TempestGfx.h"

#include <cmath>
#include <cstdlib>
#include <cstring>

namespace tempest {

namespace {

inline int imin(const int a, const int b) { return a < b ? a : b; }
inline int imax(const int a, const int b) { return a > b ? a : b; }
inline float fclampf(const float v, const float lo, const float hi) { return v < lo ? lo : (v > hi ? hi : v); }
inline float strokeOffset(const int t) { return (t & 1) ? 0.5f : 1.0f; }

inline uint8_t packByte(const uint8_t grey) {
  const uint8_t g = grey & 0x03u;
  return static_cast<uint8_t>((g << 6) | (g << 4) | (g << 2) | g);
}

bool rrSpan(const int row, const int x, const int y, const int w, const int h, int r, int& x0, int& x1) {
  if (w <= 0 || h <= 0) return false;
  const float yc = row + 0.5f;
  if (yc < y || yc >= y + h) return false;
  if (r > w / 2) r = w / 2;
  if (r > h / 2) r = h / 2;
  float dy = 0.0f;
  if (r > 0) {
    if (yc < y + r) {
      dy = (y + r) - yc;
    } else if (yc > y + h - r) {
      dy = yc - (y + h - r);
    }
  }
  float inset = 0.0f;
  if (dy > 0.0f) {
    inset = r - std::sqrt(std::fmax(0.0f, static_cast<float>(r) * r - dy * dy));
  }
  x0 = static_cast<int>(std::ceil(x + inset - 0.5f));
  x1 = static_cast<int>(std::floor(x + w - inset + 0.5f));
  return x1 > x0;
}

const TGlyph* glyphFor(const TFont& font, const uint32_t cp) {
  const TGlyph* g = findGlyph(font, cp);
  if (!g) g = findGlyph(font, 63);  // '?'
  if (!g) g = findGlyph(font, 32);  // ' '
  return g;
}

void putLE16(uint8_t* p, const uint16_t v) {
  p[0] = static_cast<uint8_t>(v & 0xFFu);
  p[1] = static_cast<uint8_t>((v >> 8) & 0xFFu);
}

void putLE32(uint8_t* p, const uint32_t v) {
  p[0] = static_cast<uint8_t>(v & 0xFFu);
  p[1] = static_cast<uint8_t>((v >> 8) & 0xFFu);
  p[2] = static_cast<uint8_t>((v >> 16) & 0xFFu);
  p[3] = static_cast<uint8_t>((v >> 24) & 0xFFu);
}

}  // namespace

void TempestGfx::begin(uint8_t* buffer) { fb = buffer; }

void TempestGfx::clear(const uint8_t grey) {
  if (!fb) return;
  std::memset(fb, packByte(grey), kFbBytes);
}

void TempestGfx::pixel(const int x, const int y, const uint8_t grey) {
  if (!fb || x < 0 || y < 0 || x >= kPanelWidth || y >= kPanelHeight) return;
  const int idx = y * kPanelWidth + x;
  uint8_t& byte = fb[idx >> 2];
  const int shift = 6 - ((idx & 3) * 2);
  byte = static_cast<uint8_t>((byte & ~(0x03u << shift)) | ((grey & 0x03u) << shift));
}

uint8_t TempestGfx::get(const int x, const int y) const {
  if (!fb || x < 0 || y < 0 || x >= kPanelWidth || y >= kPanelHeight) return COL_PAPER;
  const int idx = y * kPanelWidth + x;
  const int shift = 6 - ((idx & 3) * 2);
  return static_cast<uint8_t>((fb[idx >> 2] >> shift) & 0x03u);
}

void TempestGfx::span(const int y, int x0, int x1, const uint8_t grey) {
  if (!fb || y < 0 || y >= kPanelHeight) return;
  x0 = imax(x0, 0);
  x1 = imin(x1, kPanelWidth);
  if (x0 >= x1) return;
  while (x0 < x1 && (x0 & 3) != 0) {
    pixel(x0++, y, grey);
  }
  while (x1 > x0 && (x1 & 3) != 0) {
    pixel(--x1, y, grey);
  }
  if (x0 < x1) {
    const int base = (y * kPanelWidth + x0) >> 2;
    std::memset(&fb[base], packByte(grey), static_cast<size_t>((x1 - x0) >> 2));
  }
}

void TempestGfx::hline(const int x, const int y, const int len, const uint8_t grey) {
  if (len > 0) span(y, x, x + len, grey);
}

void TempestGfx::vline(const int x, const int y, const int len, const uint8_t grey) {
  for (int i = 0; i < len; ++i) pixel(x, y + i, grey);
}

void TempestGfx::thinLine(int x0, int y0, const int x1, const int y1, const uint8_t grey) {
  const int dx = std::abs(x1 - x0);
  const int sx = x0 < x1 ? 1 : -1;
  const int dy = -std::abs(y1 - y0);
  const int sy = y0 < y1 ? 1 : -1;
  int err = dx + dy;
  for (;;) {
    pixel(x0, y0, grey);
    if (x0 == x1 && y0 == y1) break;
    const int e2 = 2 * err;
    if (e2 >= dy) {
      err += dy;
      x0 += sx;
    }
    if (e2 <= dx) {
      err += dx;
      y0 += sy;
    }
  }
}

void TempestGfx::capsule(const float ax, const float ay, const float bx, const float by, const float t,
                         const uint8_t grey, const Cap cap) {
  const float r = t * 0.5f;
  const float dx = bx - ax;
  const float dy = by - ay;
  float len = std::sqrt(dx * dx + dy * dy);
  const float pad = r * 1.5f + 1.0f;
  const int x0 = imax(0, static_cast<int>(std::floor(std::fmin(ax, bx) - pad)));
  const int x1 = imin(kPanelWidth - 1, static_cast<int>(std::ceil(std::fmax(ax, bx) + pad)));
  const int y0 = imax(0, static_cast<int>(std::floor(std::fmin(ay, by) - pad)));
  const int y1 = imin(kPanelHeight - 1, static_cast<int>(std::ceil(std::fmax(ay, by) + pad)));
  float ux = 1.0f;
  float uy = 0.0f;
  if (len > 1e-6f) {
    ux = dx / len;
    uy = dy / len;
  } else {
    len = 0.0f;
  }
  const float ext = (cap == Cap::Square) ? r : 0.0f;
  const float r2 = r * r;
  for (int y = y0; y <= y1; ++y) {
    const float py = y + 0.5f - ay;
    for (int x = x0; x <= x1; ++x) {
      const float px = x + 0.5f - ax;
      bool in = false;
      if (cap == Cap::Round) {
        const float s = fclampf(px * ux + py * uy, 0.0f, len);
        const float qx = px - ux * s;
        const float qy = py - uy * s;
        in = qx * qx + qy * qy < r2;
      } else {
        const float along = px * ux + py * uy;
        const float perp = std::fabs(px * uy - py * ux);
        in = perp < r && along >= -ext && along < len + ext;
      }
      if (in) pixel(x, y, grey);
    }
  }
}

void TempestGfx::disc(const float cx, const float cy, const float r, const uint8_t grey) {
  const int x0 = imax(0, static_cast<int>(std::floor(cx - r - 1.0f)));
  const int x1 = imin(kPanelWidth - 1, static_cast<int>(std::ceil(cx + r + 1.0f)));
  const int y0 = imax(0, static_cast<int>(std::floor(cy - r - 1.0f)));
  const int y1 = imin(kPanelHeight - 1, static_cast<int>(std::ceil(cy + r + 1.0f)));
  const float r2 = r * r;
  for (int y = y0; y <= y1; ++y) {
    for (int x = x0; x <= x1; ++x) {
      const float px = x + 0.5f - cx;
      const float py = y + 0.5f - cy;
      if (px * px + py * py < r2) pixel(x, y, grey);
    }
  }
}

void TempestGfx::line(const int x0, const int y0, const int x1, const int y1, const int t, const uint8_t grey,
                      const Cap cap) {
  if (t <= 1) {
    thinLine(x0, y0, x1, y1, grey);
    return;
  }
  const Pt p[2] = {{static_cast<float>(x0), static_cast<float>(y0)}, {static_cast<float>(x1), static_cast<float>(y1)}};
  polyline(p, 2, t, grey, cap);
}

void TempestGfx::polyline(const Pt* pts, const int n, const int t, const uint8_t grey, const Cap cap) {
  if (!pts || n <= 0) return;
  if (t <= 1) {
    if (n == 1) {
      const int ix = static_cast<int>(std::lround(pts[0].x));
      const int iy = static_cast<int>(std::lround(pts[0].y));
      thinLine(ix, iy, ix, iy, grey);
    }
    for (int i = 0; i + 1 < n; ++i) {
      thinLine(static_cast<int>(std::lround(pts[i].x)), static_cast<int>(std::lround(pts[i].y)),
               static_cast<int>(std::lround(pts[i + 1].x)), static_cast<int>(std::lround(pts[i + 1].y)), grey);
    }
    return;
  }
  const float o = strokeOffset(t);
  const float r = t * 0.5f;
  if (n == 1) {
    disc(pts[0].x + o, pts[0].y + o, r, grey);
    return;
  }
  for (int i = 0; i + 1 < n; ++i) {
    float ax = pts[i].x + o;
    float ay = pts[i].y + o;
    float bx = pts[i + 1].x + o;
    float by = pts[i + 1].y + o;
    if (cap == Cap::Round) {
      capsule(ax, ay, bx, by, static_cast<float>(t), grey, Cap::Round);
      continue;
    }
    const float dx = bx - ax;
    const float dy = by - ay;
    const float len = std::sqrt(dx * dx + dy * dy);
    float ux = 1.0f;
    float uy = 0.0f;
    if (len > 1e-6f) {
      ux = dx / len;
      uy = dy / len;
    }
    const float e = (cap == Cap::Square) ? r : 0.5f;
    if (i == 0) {
      ax -= ux * e;
      ay -= uy * e;
    }
    if (i == n - 2) {
      bx += ux * e;
      by += uy * e;
    }
    capsule(ax, ay, bx, by, static_cast<float>(t), grey, Cap::Butt);
    if (i + 2 < n) disc(pts[i + 1].x + o, pts[i + 1].y + o, r, grey);
  }
}

void TempestGfx::dashedPolyline(const Pt* pts, const int n, int t, const uint8_t grey, const float dash,
                                const float gap, float phase) {
  if (!pts || n < 2 || dash <= 0.0f) return;
  if (gap <= 0.0f) {
    polyline(pts, n, t, grey, Cap::Butt);
    return;
  }
  if (t < 1) t = 1;
  const float o = strokeOffset(t);
  const float period = dash + gap;
  phase = std::fmod(phase, period);
  if (phase < 0.0f) phase += period;
  bool inDash = phase < dash;
  float remain = inDash ? dash - phase : period - phase;
  for (int i = 0; i + 1 < n; ++i) {
    const float ax = pts[i].x + o;
    const float ay = pts[i].y + o;
    const float dx = pts[i + 1].x + o - ax;
    const float dy = pts[i + 1].y + o - ay;
    const float len = std::sqrt(dx * dx + dy * dy);
    if (len < 1e-6f) continue;
    const float ux = dx / len;
    const float uy = dy / len;
    float pos = 0.0f;
    while (pos < len - 1e-6f) {
      const float step = std::fmin(remain, len - pos);
      if (inDash) {
        if (t == 1) {
          for (float s = pos; s < pos + step; s += 0.5f) {
            pixel(static_cast<int>(std::floor(ax + ux * s)), static_cast<int>(std::floor(ay + uy * s)), grey);
          }
        } else {
          capsule(ax + ux * pos, ay + uy * pos, ax + ux * (pos + step), ay + uy * (pos + step), static_cast<float>(t),
                  grey, Cap::Butt);
        }
      }
      pos += step;
      remain -= step;
      if (remain <= 1e-6f) {
        inDash = !inDash;
        remain = inDash ? dash : gap;
      }
    }
    if (inDash && i + 2 < n && t >= 3) {
      disc(ax + dx, ay + dy, t * 0.5f, grey);
    }
  }
}

void TempestGfx::dashedLine(const int x0, const int y0, const int x1, const int y1, const int t, const uint8_t grey,
                            const float dash, const float gap) {
  const Pt p[2] = {{static_cast<float>(x0), static_cast<float>(y0)}, {static_cast<float>(x1), static_cast<float>(y1)}};
  dashedPolyline(p, 2, t, grey, dash, gap);
}

void TempestGfx::fillRect(const int x, const int y, const int w, const int h, const uint8_t grey) {
  if (w <= 0 || h <= 0) return;
  const int y0 = imax(y, 0);
  const int y1 = imin(y + h, kPanelHeight);
  for (int yy = y0; yy < y1; ++yy) span(yy, x, x + w, grey);
}

void TempestGfx::rect(const int x, const int y, const int w, const int h, const uint8_t grey, const int t) {
  if (w <= 0 || h <= 0 || t <= 0) return;
  if (2 * t >= w || 2 * t >= h) {
    fillRect(x, y, w, h, grey);
    return;
  }
  fillRect(x, y, w, t, grey);
  fillRect(x, y + h - t, w, t, grey);
  fillRect(x, y + t, t, h - 2 * t, grey);
  fillRect(x + w - t, y + t, t, h - 2 * t, grey);
}

void TempestGfx::fillRoundRect(const int x, const int y, const int w, const int h, const int r, const uint8_t grey) {
  const int y0 = imax(y, 0);
  const int y1 = imin(y + h, kPanelHeight);
  for (int row = y0; row < y1; ++row) {
    int a = 0;
    int b = 0;
    if (rrSpan(row, x, y, w, h, r, a, b)) span(row, a, b, grey);
  }
}

void TempestGfx::roundRect(const int x, const int y, const int w, const int h, const int r, const uint8_t grey,
                           const int t) {
  if (t <= 0) return;
  const int y0 = imax(y, 0);
  const int y1 = imin(y + h, kPanelHeight);
  const int ir = imax(0, imin(r, imin(w, h) / 2) - t);
  for (int row = y0; row < y1; ++row) {
    int a = 0;
    int b = 0;
    int c = 0;
    int d = 0;
    if (!rrSpan(row, x, y, w, h, r, a, b)) continue;
    if (rrSpan(row, x + t, y + t, w - 2 * t, h - 2 * t, ir, c, d)) {
      span(row, a, c, grey);
      span(row, d, b, grey);
    } else {
      span(row, a, b, grey);
    }
  }
}

void TempestGfx::fillCircle(const int cx, const int cy, const int r, const uint8_t grey) {
  if (r < 0) return;
  for (int dy = -r; dy <= r; ++dy) {
    const int s = r * r + r - dy * dy;
    if (s < 0) continue;
    int dx = static_cast<int>(std::sqrt(static_cast<float>(s)));
    while ((dx + 1) * (dx + 1) <= s) ++dx;
    while (dx * dx > s) --dx;
    span(cy + dy, cx - dx, cx + dx + 1, grey);
  }
}

void TempestGfx::circle(const int cx, const int cy, const int r, const uint8_t grey, const int t) {
  if (r < 0 || t <= 0) return;
  const float ro = r + t * 0.5f;
  float ri = r - t * 0.5f;
  if (ri < 0.0f) ri = 0.0f;
  const int R = static_cast<int>(std::ceil(ro));
  for (int dy = -R; dy <= R; ++dy) {
    for (int dx = -R; dx <= R; ++dx) {
      const float d2 = static_cast<float>(dx * dx + dy * dy);
      if (d2 < ro * ro && (ri <= 0.0f || d2 >= ri * ri)) pixel(cx + dx, cy + dy, grey);
    }
  }
}

void TempestGfx::fillPolygon(const Pt* pts, const int n, const uint8_t grey) {
  if (!pts || n < 3) return;
  float ymin = pts[0].y;
  float ymax = pts[0].y;
  for (int i = 1; i < n; ++i) {
    ymin = std::fmin(ymin, pts[i].y);
    ymax = std::fmax(ymax, pts[i].y);
  }
  const int y0 = imax(0, static_cast<int>(std::floor(ymin)));
  const int y1 = imin(kPanelHeight - 1, static_cast<int>(std::ceil(ymax)));
  constexpr int kMaxX = 32;
  float xs[kMaxX];
  for (int y = y0; y <= y1; ++y) {
    const float yc = y + 0.5f;
    int k = 0;
    for (int i = 0; i < n; ++i) {
      const Pt& a = pts[i];
      const Pt& b = pts[(i + 1) % n];
      if ((a.y <= yc) == (b.y <= yc)) continue;
      if (k < kMaxX) xs[k++] = a.x + (yc - a.y) * (b.x - a.x) / (b.y - a.y);
    }
    for (int i = 1; i < k; ++i) {
      const float v = xs[i];
      int j = i - 1;
      while (j >= 0 && xs[j] > v) {
        xs[j + 1] = xs[j];
        --j;
      }
      xs[j + 1] = v;
    }
    for (int i = 0; i + 1 < k; i += 2) {
      span(y, static_cast<int>(std::ceil(xs[i] - 0.5f)), static_cast<int>(std::ceil(xs[i + 1] - 0.5f)), grey);
    }
  }
}

void TempestGfx::fillTriangle(const float x0, const float y0, const float x1, const float y1, const float x2,
                              const float y2, const uint8_t grey) {
  const Pt p[3] = {{x0, y0}, {x1, y1}, {x2, y2}};
  fillPolygon(p, 3, grey);
}

// ---- UTF-8 & Text ----

uint32_t utf8Next(const char*& p) {
  const auto* s = reinterpret_cast<const uint8_t*>(p);
  if (!*s) return 0;
  uint32_t c = *s;
  int extra = 0;
  uint32_t minv = 0;
  if (c < 0x80u) {
    ++p;
    return c;
  } else if ((c & 0xE0u) == 0xC0u) {
    c &= 0x1Fu;
    extra = 1;
    minv = 0x80u;
  } else if ((c & 0xF0u) == 0xE0u) {
    c &= 0x0Fu;
    extra = 2;
    minv = 0x800u;
  } else if ((c & 0xF8u) == 0xF0u) {
    c &= 0x07u;
    extra = 3;
    minv = 0x10000u;
  } else {
    ++p;
    return 0xFFFDu;
  }
  ++s;
  for (int i = 0; i < extra; ++i) {
    if ((s[i] & 0xC0u) != 0x80u) {
      p = reinterpret_cast<const char*>(s + i);
      return 0xFFFDu;
    }
    c = (c << 6) | (s[i] & 0x3Fu);
  }
  p = reinterpret_cast<const char*>(s + extra);
  if (c < minv || c > 0x10FFFFu || (c >= 0xD800u && c <= 0xDFFFu)) return 0xFFFDu;
  return c;
}

const TGlyph* findGlyph(const TFont& font, const uint32_t cp) {
  for (uint32_t i = 0; i < font.intervalCount; ++i) {
    const TInterval& iv = font.intervals[i];
    if (cp >= iv.first && cp <= iv.last) return &font.glyph[iv.offset + (cp - iv.first)];
    if (cp < iv.first) break;
  }
  return nullptr;
}

TextSize measureText(const TFont& font, const char* s, const int ls) {
  TextSize m = {0, font.ascender, -font.descender, 0, 0};
  if (!s) return m;
  int n = 0;
  while (*s) {
    const uint32_t cp = utf8Next(s);
    const TGlyph* g = glyphFor(font, cp);
    m.width += g ? g->advanceX : font.advanceY / 4;
    if (g && g->height > 0) {
      m.inkAscent = imax(m.inkAscent, g->top);
      m.inkDescent = imax(m.inkDescent, static_cast<int>(g->height) - g->top);
    }
    ++n;
  }
  if (n > 1) m.width += ls * (n - 1);
  return m;
}

int TempestGfx::drawText(int x, const int y, const char* s, const TFont& font, uint8_t grey, const Align align,
                         const int ls) {
  if (!s || !fb) return 0;
  const TextSize m = measureText(font, s, ls);
  if (align == Align::Center) {
    x -= m.width / 2;
  } else if (align == Align::Right) {
    x -= m.width;
  }
  grey &= 0x03u;
  int pen = x;
  while (*s) {
    const uint32_t cp = utf8Next(s);
    const TGlyph* g = glyphFor(font, cp);
    if (!g) {
      pen += font.advanceY / 4 + ls;
      continue;
    }
    const int stride = (g->width + 3) >> 2;
    const uint8_t* bm = font.bitmap + g->dataOffset;
    const int gx = pen + g->left;
    const int gy = y - g->top;
    for (int r = 0; r < g->height; ++r) {
      const int py = gy + r;
      if (py < 0 || py >= kPanelHeight) continue;
      const uint8_t* row = bm + r * stride;
      for (int c = 0; c < g->width; ++c) {
        const int px = gx + c;
        if (px < 0 || px >= kPanelWidth) continue;
        const int a = (row[c >> 2] >> ((c & 3) * 2)) & 0x03;
        if (a == 0) continue;
        if (a == 3) {
          pixel(px, py, grey);
          continue;
        }
        const int bg = get(px, py);
        const int out = (bg * (3 - a) + static_cast<int>(grey) * a + 1) / 3;
        pixel(px, py, static_cast<uint8_t>(out));
      }
    }
    pen += g->advanceX + ls;
  }
  return m.width;
}

// ---- Rotated 480x800 2bpp Sleep BMP Encoder ----

void writeSleepBmpHeader(uint8_t out[kSleepBmpHeaderBytes]) {
  std::memset(out, 0, kSleepBmpHeaderBytes);
  // BITMAPFILEHEADER (14 bytes)
  out[0] = 'B';
  out[1] = 'M';
  putLE32(out + 2, static_cast<uint32_t>(kSleepBmpTotalBytes));
  putLE32(out + 10, static_cast<uint32_t>(kSleepBmpHeaderBytes));
  // BITMAPINFOHEADER (40 bytes)
  putLE32(out + 14, 40u);
  putLE32(out + 18, static_cast<uint32_t>(kSleepBmpWidth));
  // Negative height = top-down scanline order.
  putLE32(out + 22, static_cast<uint32_t>(-kSleepBmpHeight));
  putLE16(out + 26, 1u);  // planes
  putLE16(out + 28, 2u);  // 2 bpp (4 native grayscale levels)
  putLE32(out + 30, 0u);  // BI_RGB
  putLE32(out + 34, static_cast<uint32_t>(kSleepBmpHeight * kSleepBmpRowBytes));
  putLE32(out + 38, 2835u);  // 72 dpi
  putLE32(out + 42, 2835u);
  putLE32(out + 46, 4u);  // colors used
  putLE32(out + 50, 4u);  // colors important
  // Palette (4 BGRA entries, 16 bytes): 0=black, 1=dark gray (85), 2=light gray (170), 3=white (255).
  static constexpr uint8_t kPal[4] = {0, 85, 170, 255};
  for (int i = 0; i < 4; ++i) {
    out[54 + i * 4 + 0] = kPal[i];
    out[54 + i * 4 + 1] = kPal[i];
    out[54 + i * 4 + 2] = kPal[i];
    out[54 + i * 4 + 3] = 0;
  }
}

void encodeSleepBmpRow(const TempestGfx& g, const LandscapeDir dir, const int bmpY, uint8_t outRow[kSleepBmpRowBytes]) {
  std::memset(outRow, 0, kSleepBmpRowBytes);
  // SleepActivity renders in Portrait (480x800), mapping (px, py) -> physical (py, 479 - px).
  // LandscapeCCW maps (lx, ly) -> physical (lx, ly)         => lx = py,       ly = 479 - px.
  // LandscapeCW  maps (lx, ly) -> physical (799-lx, 479-ly) => lx = 799 - py, ly = px.
  const int lx = (dir == LandscapeDir::CCW) ? bmpY : (kPanelWidth - 1 - bmpY);
  for (int px = 0; px < kSleepBmpWidth; ++px) {
    const int ly = (dir == LandscapeDir::CCW) ? (kPanelHeight - 1 - px) : px;
    const uint8_t v = g.get(lx, ly) & 0x03u;
    const int shift = 6 - ((px & 3) * 2);
    outRow[px >> 2] |= static_cast<uint8_t>(v << shift);
  }
}

}  // namespace tempest
