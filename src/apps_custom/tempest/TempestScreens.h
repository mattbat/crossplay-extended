#pragma once

// Portable 800x480 Tempest screens: Live (with Alert band or 24h chart),
// Overnight summary, Charge me, Error, and first-run Setup prompt.

#include "TempestCore.h"
#include "TempestData.h"
#include "TempestGfx.h"

namespace tempest {

void drawLive(TempestGfx& g, const WeatherData& d, const ScreenStatus& st);
void drawOvernight(TempestGfx& g, const WeatherData& d, const ScreenStatus& st, OvernightTitles titles);
void drawChargeMe(TempestGfx& g, const ScreenStatus& st);
void drawError(TempestGfx& g, const char* reason, const ScreenStatus& st);
void drawSetupNeeded(TempestGfx& g, const ScreenStatus& st);

// Test/diagnostic hooks (verify zero NaN/inf text rendered).
int screenTextAnomalies();
const char* screenLastAnomaly();
void screenTextAnomaliesReset();

}  // namespace tempest
