#pragma once

// Portable vector weather icons (outline style, scaled around (cx, cy)).

#include <cstdint>

#include "TempestData.h"
#include "TempestGfx.h"

namespace tempest {

int iconStroke(float scale);
void drawIcon(TempestGfx& g, IconKey key, int cx, int cy, float scale, uint8_t bg = COL_PAPER);
void drawSun(TempestGfx& g, int cx, int cy, int r, int stroke, uint8_t fill = COL_PAPER, uint8_t ink = COL_K);
void drawCloud(TempestGfx& g, float cx, float cy, float scale, uint8_t fill, int stroke, uint8_t ink = COL_K);
void drawBolt(TempestGfx& g, float cx, float cy, float scale, uint8_t grey);
void drawMoon(TempestGfx& g, int cx, int cy, int r, uint8_t fg, uint8_t bg);
void drawBattery(TempestGfx& g, int x, int y, int percent, uint8_t grey = COL_K);
void drawDrops(TempestGfx& g, int cx, int cy, float scale, uint8_t grey, int n = 3);
void drawSnowflake(TempestGfx& g, int cx, int cy, int r, int stroke, uint8_t grey);

}  // namespace tempest
