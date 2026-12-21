#pragma once

// SD persistence, Tempest REST API client, rotated /sleep.bmp rendering, and
// deep-sleep timer hooks for the Seeed reTerminal Sticky Tempest Weather Display.
// Compiles cleanly on both ESP32-S3 and Desktop Simulator builds.

#include <cstdint>
#include <functional>
#include <string>

#include "TempestCore.h"
#include "TempestData.h"
#include "TempestGfx.h"

namespace tempest {
namespace engine {

// Persistent config under /.crosspoint/tempest.cfg.
bool loadConfig(Config& out);
bool saveConfig(const Config& cfg);

// Persistent WeatherData cache under /.crosspoint/tempest-cache.bin.
bool loadCache(WeatherData& out);
bool saveCache(const WeatherData& data);

// Trusted wall-clock epoch seconds (0 when RTC has not synced yet).
int64_t nowEpoch();

// Battery reading taken BEFORE Wi-Fi joins (returns -1 when unavailable).
int readBatteryPercent();
float readBatteryVolts();

// Syncs system clock via SNTP if Wi-Fi is up and time is untrusted (or forced).
bool syncTime(uint32_t timeoutMs = 6000);

// Fetches better_forecast, observations/station, (auto-discovers ST deviceId
// and persists it if cfg.deviceId == 0), and streams observations/device history.
// Requires Wi-Fi to already be connected.
// Optional `poll` is invoked periodically during HTTP reads; returning true aborts.
FetchResult fetchAll(Config& cfg, WeatherData& out, OvernightTitles titles, const std::function<bool()>& poll = {});

// Renders a Tempest framebuffer into /sleep.bmp (rotated 480x800 2bpp grayscale)
// atomically via /sleep.bmp.part + rename, and optionally configures SETTINGS so
// SleepActivity displays /sleep.bmp.
bool writeSleepBmp(const TempestGfx& g, LandscapeDir dir, bool configureSleepSettings);

// Configures SETTINGS so /sleep.bmp is shown on sleep (including idle timeout).
void applySleepSettings();

// Helper: allocates a 96 KB 2bpp canvas, renders the appropriate screen (Live,
// Overnight, ChargeMe, or Error) under cfg.tz, and writes /sleep.bmp.
bool renderAndPinLive(const Config& cfg, const WeatherData& data, const ScreenStatus& st);
bool renderAndPinOvernight(const Config& cfg, const WeatherData& data, const ScreenStatus& st, OvernightTitles titles);
bool renderAndPinChargeMe(const Config& cfg, const ScreenStatus& st);
bool renderAndPinError(const Config& cfg, const char* reason, const ScreenStatus& st);

// --- Deep-sleep timer hooks (called by src/main.cpp alongside live & photoframe) ---

// Fast, zero-radio remaining seconds for ghost-wake / USB-boot re-arming.
uint32_t resleepSeconds();

// Called on HalGPIO::WakeupReason::Timer. If Tempest Sleep Display is enabled,
// executes the scheduled fetch/render to /sleep.bmp, updates config state, sets
// nextWakeSeconds, and returns true if /sleep.bmp was updated (so main.cpp
// repaints the sleep screen unattended and goes back to deep sleep).
bool onTimerWake(uint32_t& nextWakeSeconds);

// Called inside enterDeepSleep() right after the sleep screen renders.
// Returns seconds to arm the RTC wake timer (0 = do not arm).
uint32_t onSleep(bool& repaintNeeded, bool unattended = false);

}  // namespace engine
}  // namespace tempest
