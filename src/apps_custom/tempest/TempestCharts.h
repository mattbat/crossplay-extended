#pragma once

// Portable chart math and drawing helpers for the 800x480 Tempest screens.

#include <cstddef>
#include <cstdint>

#include "TempestGfx.h"

namespace tempest {

constexpr int kChartMaxPoints = 32;

struct ChartRect {
  int x;
  int y;
  int w;
  int h;
};

struct AxisRange {
  float min;
  float max;
  bool valid;
};

bool dataMinMax(const float* v, int n, float* lo, float* hi);
AxisRange rangeFromMinMax(float lo, float hi, float step = 5.0f, float pad = 3.0f);
AxisRange autoRange(const float* v, int n, float step = 5.0f, float pad = 3.0f);
float gridStepFor(const AxisRange& r);
int gridValues(const AxisRange& r, float step, float* out, int maxOut);

float mapX(int i, int n, int x, int w);
float mapY(float v, float vmin, float vmax, int y, int h);
int hiLoIndex(const float* v, int n, bool wantMax, int endMargin = 2);

int barHeight(float v, float scaleMax, int h, int minHeight = 3);
void barSlot(int i, int n, int x, int w, int gap, int* bx, int* bw);

void formatHourLabel(char* buf, size_t n, int hour24);
void formatDegrees(char* buf, size_t n, float v);

struct LineStyle {
  int thickness = 3;
  uint8_t grey = COL_K;
  bool dashed = false;
  float dash = 10.0f;
  float gap = 7.0f;
};

void drawLineSeries(TempestGfx& g, const float* v, int n, const ChartRect& r, const AxisRange& ax, const LineStyle& st);
bool seriesPoint(const float* v, int n, int i, const ChartRect& r, const AxisRange& ax, float* px, float* py);
void drawGrid(TempestGfx& g, const ChartRect& r, const AxisRange& ax, const TFont& font, float step = 0.0f,
              uint8_t lineGrey = COL_L, uint8_t textGrey = COL_K);
void drawNowLine(TempestGfx& g, int x, int y0, int y1, int thickness = 2, uint8_t grey = COL_K);
void drawProbBars(TempestGfx& g, const float* pct, int n, const ChartRect& r, uint8_t grey = COL_K, int gap = 4);
void knockoutText(TempestGfx& g, int x, int y, const char* s, const TFont& font, Align a, int pad = 3,
                  uint8_t bg = COL_PAPER);

}  // namespace tempest
