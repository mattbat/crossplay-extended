#pragma once

#include <cstdint>

namespace tempest {

// Portable 2-bit antialiased bitmap font (4 alpha levels: 0=transparent, 3=opaque).
// Row-major, 4 pixels per byte (LSB-first: pixel c in bits (c & 3) * 2).
struct TGlyph {
  uint8_t width;
  uint8_t height;
  uint8_t advanceX;
  int16_t left;
  int16_t top;
  uint32_t dataOffset;
};

struct TInterval {
  uint32_t first;
  uint32_t last;
  uint32_t offset;
};

struct TFont {
  const uint8_t* bitmap;
  const TGlyph* glyph;
  const TInterval* intervals;
  uint32_t intervalCount;
  uint8_t advanceY;
  int16_t ascender;
  int16_t descender;
};

}  // namespace tempest
