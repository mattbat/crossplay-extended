#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

// Pure, freestanding Photo Frame domain logic (no Arduino/ESP32/HAL headers) so
// every rule is host-testable and reusable across the UI, HTTP uploader, and
// deep-sleep rotation engine.

namespace photoframe {

constexpr char kRootDir[] = "/photos";
constexpr char kThumbsDirName[] = ".thumbs";
constexpr char kConfigPath[] = "/.crosspoint/photoframe.cfg";
constexpr char kSleepBmpPath[] = "/sleep.bmp";
constexpr char kSleepBmpPartPath[] = "/sleep.bmp.part";

// Leave at least 12 MB free on SD before accepting uploads (matches Wallpapers).
constexpr uint64_t kCardFloorBytes = 12ULL * 1024ULL * 1024ULL;

// Largest BMP upload accepted from the phone page. A 480x800 2bpp grayscale BMP
// is 96,070 bytes; 256 KB leaves generous headroom for future larger panels while
// preventing runaway bodies from filling the card.
constexpr uint32_t kMaxUploadBytes = 256u * 1024u;

// Deep-sleep wake timer safety bounds: never wake faster than 60s (prevents
// boot-loops if a config is edited) and cap at 7 days.
constexpr uint32_t kMinSleepWakeSeconds = 60u;
constexpr uint32_t kMaxSleepWakeSeconds = 7u * 24u * 3600u;

constexpr size_t kMaxFolderNameLen = 32;

enum class Order : uint8_t {
  Sequential = 0,
  Shuffle = 1,
};

enum class Orientation : uint8_t {
  Portrait = 0,
  LandscapeCCW = 1,
  PortraitFlipped = 2,
  LandscapeCW = 3,
};

struct Config {
  std::string folder;        // Empty = root /photos; otherwise subfolder name under /photos/<folder>
  std::string currentPhoto;  // Filename within the active folder (e.g. "p0001.bmp")
  uint32_t intervalSeconds = 3600;
  Order order = Order::Sequential;
  Orientation orientation = Orientation::Portrait;
  bool sleepRotation = false;
  bool awakeSlideshow = false;
  uint32_t shuffleSeed = 1;
  int64_t lastRotatedEpoch = 0;
};

struct SleepDecision {
  bool rotateNow = false;
  uint32_t nextWakeSeconds = 0;
};

struct BmpHeaderInfo {
  bool valid = false;
  int32_t width = 0;
  int32_t height = 0;
  uint16_t bpp = 0;
  uint32_t declaredSize = 0;
};

// Supported schedule intervals in seconds (index 0 = Off / Manual).
constexpr uint32_t kIntervals[] = {
    0,      // Off (manual)
    60,     // 1 min
    300,    // 5 min
    900,    // 15 min
    1800,   // 30 min
    3600,   // 1 hr
    10800,  // 3 hr
    21600,  // 6 hr
    43200,  // 12 hr
    86400,  // Daily (24 hr)
};
constexpr size_t kIntervalCount = sizeof(kIntervals) / sizeof(kIntervals[0]);

const char* intervalLabel(uint32_t seconds);
uint32_t nextInterval(uint32_t current);
uint32_t prevInterval(uint32_t current);
uint32_t clampSleepInterval(uint32_t seconds);

const char* orderLabel(Order order);
const char* orientationLabel(Orientation orientation);
Orientation nextOrientation(Orientation current);

// Folder & filename hygiene (prevents path traversal and hidden/temp files).
bool isValidFolderName(std::string_view name);
std::string sanitizeFolderName(std::string_view raw);
bool isSafeFileName(std::string_view name);
bool isBmpFile(std::string_view name);
bool isPhotoFile(std::string_view name);
std::string displayName(std::string_view filename);

// Path builders rooted under /photos.
std::string folderPath(std::string_view folder);
std::string photoPath(std::string_view folder, std::string_view filename);
std::string thumbsDirPath(std::string_view folder);

// Validates a BMP header (first >= 54 bytes) and verifies declaredSize == actualSize
// when actualSize > 0.
BmpHeaderInfo inspectBmpHeader(const uint8_t* header, size_t headerLen, uint32_t actualSize = 0);

// Allocates the next unused "p0001.bmp".."p9999.bmp" name given existing names.
std::string nextUploadName(const std::vector<std::string>& existingNames);

// Selection helpers. `shuffleSeed` is advanced in place when order == Shuffle.
int findPhotoIndex(const std::vector<std::string>& photos, std::string_view currentPhoto);
int pickNextIndex(int count, int currentIndex, Order order, uint32_t& shuffleSeed);
int pickPrevIndex(int count, int currentIndex);

// Deep-sleep wake policy: decides whether to rotate right now and when to wake next.
SleepDecision decideSleepWake(const Config& config, int64_t nowEpoch, bool timerFired);

// Earliest nonzero wake timer between two subsystems (e.g. Live and Photo Frame).
uint32_t combineWakeSeconds(uint32_t a, uint32_t b);

// Key=value config serialization (resilient to missing/unknown fields).
std::string encodeConfig(const Config& config);
bool decodeConfig(std::string_view text, Config& out);

}  // namespace photoframe
