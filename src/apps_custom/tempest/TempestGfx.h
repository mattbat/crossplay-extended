#pragma once

// Portable 2-bit (4-level grayscale) 800x480 framebuffer, drawing primitives,
// and 2-bit antialiased text renderer for the Seeed reTerminal Sticky.
//
// Pixel levels match CrossPlay's native SSD1677 2bpp grayscale convention:
//   0 = black (COL_K)
//   1 = dark gray (COL_M)
//   2 = light gray (COL_L / COL_XL)
//   3 = white (COL_PAPER)
//
// Buffer size: kPanelWidth * kPanelHeight / 4 = 96,000 bytes (4 pixels per byte,
// MSB-first: x%4 == 0 in bits 7..6, x%4 == 3 in bits 1..0).

#include <cstddef>
#include <cstdint>

#include "TempestData.h"
#include "fonts/TempestFont.h"

namespace tempest {

constexpr size_t kFbBytes = static_cast<size_t>(kPanelWidth) * static_cast<size_t>(kPanelHeight) / 4u;

enum : uint8_t {
  COL_K = 0,      // black: ink, strokes, text, big numbers, solid bars, alert band
  COL_M = 1,      // dark gray: storm/rain cloud fill
  COL_L = 2,      // light gray: hairlines, gridlines
  COL_XL = 2,     // light gray fill: cloud fill
  COL_PAPER = 3,  // white background
};

enum class Align : uint8_t { Left, Center, Right };
enum class Cap : uint8_t { Butt, Square, Round };

struct Pt {
  float x;
  float y;
};

struct TextSize {
  int width;
  int ascent;
  int descent;
  int inkAscent;
  int inkDescent;
};

uint32_t utf8Next(const char*& p);
const TGlyph* findGlyph(const TFont& font, uint32_t cp);
TextSize measureText(const TFont& font, const char* utf8, int letterSpacing = 0);

class TempestGfx {
 public:
  uint8_t* fb = nullptr;

  void begin(uint8_t* buffer);
  void clear(uint8_t grey = COL_PAPER);
  void pixel(int x, int y, uint8_t grey);
  uint8_t get(int x, int y) const;

  // Lines
  void hline(int x, int y, int len, uint8_t grey);
  void vline(int x, int y, int len, uint8_t grey);
  void line(int x0, int y0, int x1, int y1, int thickness, uint8_t grey, Cap cap = Cap::Round);
  void polyline(const Pt* pts, int n, int thickness, uint8_t grey, Cap cap = Cap::Round);
  void dashedPolyline(const Pt* pts, int n, int thickness, uint8_t grey, float dash, float gap, float phase = 0.0f);
  void dashedLine(int x0, int y0, int x1, int y1, int thickness, uint8_t grey, float dash, float gap);

  // Rectangles
  void fillRect(int x, int y, int w, int h, uint8_t grey);
  void rect(int x, int y, int w, int h, uint8_t grey, int thickness = 1);
  void fillRoundRect(int x, int y, int w, int h, int r, uint8_t grey);
  void roundRect(int x, int y, int w, int h, int r, uint8_t grey, int thickness = 1);

  // Circles
  void fillCircle(int cx, int cy, int r, uint8_t grey);
  void circle(int cx, int cy, int r, uint8_t grey, int thickness = 1);

  // Polygons
  void fillPolygon(const Pt* pts, int n, uint8_t grey);
  void fillTriangle(float x0, float y0, float x1, float y1, float x2, float y2, uint8_t grey);

  // Text (baseline at y, returns advance width)
  int drawText(int x, int y, const char* utf8, const TFont& font, uint8_t grey, Align align = Align::Left,
               int letterSpacing = 0);

 private:
  void span(int y, int x0, int x1, uint8_t grey);
  void capsule(float ax, float ay, float bx, float by, float t, uint8_t grey, Cap cap);
  void disc(float cx, float cy, float r, uint8_t grey);
  void thinLine(int x0, int y0, int x1, int y1, uint8_t grey);
};

// Rotated 480x800 2bpp BMP header + row encoder for CrossPlay's /sleep.bmp.
// Total size = 70 bytes header + 800 * 120 bytes pixels = 96,070 bytes.
constexpr size_t kSleepBmpHeaderBytes = 70;
constexpr int kSleepBmpWidth = kPanelHeight;           // 480
constexpr int kSleepBmpHeight = kPanelWidth;           // 800
constexpr int kSleepBmpRowBytes = kSleepBmpWidth / 4;  // 120 (multiple of 4)
constexpr size_t kSleepBmpTotalBytes = kSleepBmpHeaderBytes + static_cast<size_t>(kSleepBmpHeight) * kSleepBmpRowBytes;

// Writes the 70-byte 2bpp native-grayscale BMP header (top-down, 480x800).
void writeSleepBmpHeader(uint8_t out[kSleepBmpHeaderBytes]);

// Encodes row `bmpY` (0..799, top-down) of the rotated 480x800 portrait sleep BMP
// from the 800x480 landscape framebuffer `g`, matching `dir` (CCW or CW).
void encodeSleepBmpRow(const TempestGfx& g, LandscapeDir dir, int bmpY, uint8_t outRow[kSleepBmpRowBytes]);

}  // namespace tempest
