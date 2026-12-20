#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "PhotoFrameCore.h"

// SD storage, sleep-screen pinning, and deep-sleep timer rotation engine for
// Photo Frame. Compiles cleanly on both ESP32 and Simulator builds.

namespace photoframe {
namespace engine {

// Persistent config under /.crosspoint/photoframe.cfg.
bool loadConfig(Config& out);
bool saveConfig(const Config& config);

// Ensures /photos (and an optional subfolder) exists on the SD card.
bool ensureFolderExists(std::string_view folder);

// Lists sorted valid subfolder names directly under /photos (excludes hidden dirs).
void listFolders(std::vector<std::string>& out);

// Lists sorted valid photo filenames inside /photos or /photos/<folder>.
// If bmpOnly is true, returns only .bmp files (the format SleepActivity renders
// at 1:1 native speed with zero decode memory overhead).
void listPhotos(std::string_view folder, std::vector<std::string>& out, bool bmpOnly = false);

// Removes stale *.part files left by interrupted copies or uploads.
void sweepPartFiles(std::string_view dirPath);

// Copies a BMP file atomically to /sleep.bmp (via /sleep.bmp.part + rename) and
// optionally configures SETTINGS so the sleep screen displays it.
bool pinBmpToSleepScreen(const std::string& fullPhotoPath, bool configureSleepSettings);

// Updates SETTINGS so /sleep.bmp is shown on sleep (including idle timeout sleep).
void applySleepSettings();

// Deletes a photo and its cached thumbnail if present.
bool deletePhoto(std::string_view folder, std::string_view filename);

// Returns current trusted epoch seconds, or 0 if RTC has not been synced yet.
int64_t nowEpoch();

// --- Deep-sleep timer hooks (called by src/main.cpp alongside live::engine) ---

// Fast, zero-radio remaining timer seconds for ghost-wake / USB-boot re-arming.
uint32_t resleepSeconds();

// Called on HalGPIO::WakeupReason::Timer. If Photo Frame rotation is enabled and
// a photo is available, advances to the next photo, copies it to /sleep.bmp,
// saves state, sets nextWakeSeconds, and returns true (caller then repaints the
// sleep screen unattended with frontlight off and returns to deep sleep).
bool onTimerWake(uint32_t& nextWakeSeconds);

// Called inside enterDeepSleep() right after the sleep screen renders.
// Returns seconds to arm the RTC wake timer (0 = do not arm).
// If a rotation was due on an attended sleep, updates /sleep.bmp and sets
// repaintNeeded = true so enterDeepSleep repaints before sleeping.
uint32_t onSleep(bool& repaintNeeded, bool unattended = false);

}  // namespace engine
}  // namespace photoframe
