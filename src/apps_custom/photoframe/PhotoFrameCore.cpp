#include "PhotoFrameCore.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace photoframe {

namespace {

bool endsWithIgnoreCase(std::string_view s, std::string_view suffix) {
  if (s.size() < suffix.size()) return false;
  const size_t offset = s.size() - suffix.size();
  for (size_t i = 0; i < suffix.size(); ++i) {
    if (std::tolower(static_cast<unsigned char>(s[offset + i])) !=
        std::tolower(static_cast<unsigned char>(suffix[i]))) {
      return false;
    }
  }
  return true;
}

uint16_t readLE16(const uint8_t* p) { return static_cast<uint16_t>(p[0]) | (static_cast<uint16_t>(p[1]) << 8); }

uint32_t readLE32(const uint8_t* p) {
  return static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8) | (static_cast<uint32_t>(p[2]) << 16) |
         (static_cast<uint32_t>(p[3]) << 24);
}

uint32_t xorshift32(uint32_t& state) {
  uint32_t x = state == 0 ? 0x6D2B79F5u : state;
  x ^= x << 13;
  x ^= x >> 17;
  x ^= x << 5;
  state = x;
  return x;
}

bool parseUint32(std::string_view sv, uint32_t& out) {
  if (sv.empty()) return false;
  uint64_t acc = 0;
  for (char c : sv) {
    if (c < '0' || c > '9') return false;
    acc = acc * 10u + static_cast<uint64_t>(c - '0');
    if (acc > 0xFFFFFFFFULL) return false;
  }
  out = static_cast<uint32_t>(acc);
  return true;
}

bool parseInt64(std::string_view sv, int64_t& out) {
  if (sv.empty()) return false;
  size_t i = 0;
  bool neg = false;
  if (sv[0] == '-') {
    neg = true;
    i = 1;
    if (i >= sv.size()) return false;
  }
  uint64_t acc = 0;
  for (; i < sv.size(); ++i) {
    const char c = sv[i];
    if (c < '0' || c > '9') return false;
    if (acc > 922337203685477580ULL) return false;
    acc = acc * 10u + static_cast<uint64_t>(c - '0');
  }
  out = neg ? -static_cast<int64_t>(acc) : static_cast<int64_t>(acc);
  return true;
}

bool equalsIgnoreCase(std::string_view a, std::string_view b) {
  if (a.size() != b.size()) return false;
  for (size_t i = 0; i < a.size(); ++i) {
    if (std::tolower(static_cast<unsigned char>(a[i])) != std::tolower(static_cast<unsigned char>(b[i]))) {
      return false;
    }
  }
  return true;
}

}  // namespace

const char* intervalLabel(const uint32_t seconds) {
  switch (seconds) {
    case 0:
      return "Off";
    case 60:
      return "1 min";
    case 300:
      return "5 min";
    case 900:
      return "15 min";
    case 1800:
      return "30 min";
    case 3600:
      return "1 hr";
    case 10800:
      return "3 hr";
    case 21600:
      return "6 hr";
    case 43200:
      return "12 hr";
    case 86400:
      return "Daily";
    default:
      if (seconds < 60) return "<1 min";
      if (seconds < 3600) return "Custom min";
      return "Custom hr";
  }
}

uint32_t nextInterval(const uint32_t current) {
  for (size_t i = 0; i < kIntervalCount; ++i) {
    if (kIntervals[i] > current) return kIntervals[i];
  }
  return kIntervals[0];
}

uint32_t prevInterval(const uint32_t current) {
  for (size_t i = kIntervalCount; i > 0; --i) {
    if (kIntervals[i - 1] < current) return kIntervals[i - 1];
  }
  return kIntervals[kIntervalCount - 1];
}

uint32_t clampSleepInterval(const uint32_t seconds) {
  if (seconds == 0) return 0;
  if (seconds < kMinSleepWakeSeconds) return kMinSleepWakeSeconds;
  if (seconds > kMaxSleepWakeSeconds) return kMaxSleepWakeSeconds;
  return seconds;
}

const char* orderLabel(const Order order) { return order == Order::Shuffle ? "Shuffle" : "Sequential"; }

const char* orientationLabel(const Orientation orientation) {
  switch (orientation) {
    case Orientation::Portrait:
      return "Portrait";
    case Orientation::LandscapeCCW:
      return "Landscape";
    case Orientation::PortraitFlipped:
      return "Portrait 180";
    case Orientation::LandscapeCW:
      return "Landscape 180";
  }
  return "Portrait";
}

Orientation nextOrientation(const Orientation current) {
  const uint8_t next = (static_cast<uint8_t>(current) + 1u) % 4u;
  return static_cast<Orientation>(next);
}

bool isValidFolderName(const std::string_view name) {
  if (name.empty() || name.size() > kMaxFolderNameLen) return false;
  if (name[0] == '.' || name[0] == ' ' || name.back() == ' ') return false;
  for (const char c : name) {
    const unsigned char uc = static_cast<unsigned char>(c);
    if (uc < 0x20 || uc > 0x7E) return false;
    if (c == '/' || c == '\\' || c == ':' || c == '*' || c == '?' || c == '"' || c == '<' || c == '>' || c == '|') {
      return false;
    }
  }
  return name.find("..") == std::string_view::npos;
}

std::string sanitizeFolderName(const std::string_view raw) {
  std::string out;
  out.reserve(std::min(raw.size(), kMaxFolderNameLen));
  bool lastSpace = false;
  for (const char c : raw) {
    const unsigned char uc = static_cast<unsigned char>(c);
    if (std::isalnum(uc) || c == '-' || c == '_') {
      out.push_back(c);
      lastSpace = false;
    } else if (c == ' ' && !out.empty() && !lastSpace) {
      out.push_back(' ');
      lastSpace = true;
    }
    if (out.size() >= kMaxFolderNameLen) break;
  }
  while (!out.empty() && out.back() == ' ') out.pop_back();
  if (!isValidFolderName(out)) return {};
  return out;
}

bool isSafeFileName(const std::string_view name) {
  if (name.empty() || name.size() > 128) return false;
  if (name[0] == '.') return false;
  if (name.find('/') != std::string_view::npos || name.find('\\') != std::string_view::npos) return false;
  if (name.find("..") != std::string_view::npos) return false;
  for (const char c : name) {
    if (static_cast<unsigned char>(c) < 0x20) return false;
  }
  return true;
}

bool isBmpFile(const std::string_view name) { return isSafeFileName(name) && endsWithIgnoreCase(name, ".bmp"); }

bool isPhotoFile(const std::string_view name) {
  if (!isSafeFileName(name)) return false;
  if (endsWithIgnoreCase(name, ".part") || endsWithIgnoreCase(name, ".tmp")) return false;
  return endsWithIgnoreCase(name, ".bmp") || endsWithIgnoreCase(name, ".jpg") || endsWithIgnoreCase(name, ".jpeg") ||
         endsWithIgnoreCase(name, ".png");
}

std::string displayName(const std::string_view filename) {
  std::string_view stem = filename;
  const size_t dot = stem.rfind('.');
  if (dot != std::string_view::npos && dot > 0) {
    stem = stem.substr(0, dot);
  }
  std::string out;
  out.reserve(stem.size());
  for (const char c : stem) {
    out.push_back((c == '_' || c == '-') ? ' ' : c);
  }
  return out;
}

std::string folderPath(const std::string_view folder) {
  if (folder.empty() || !isValidFolderName(folder)) return std::string(kRootDir);
  std::string out;
  out.reserve(sizeof(kRootDir) + folder.size() + 1);
  out.append(kRootDir);
  out.push_back('/');
  out.append(folder.data(), folder.size());
  return out;
}

std::string photoPath(const std::string_view folder, const std::string_view filename) {
  if (!isSafeFileName(filename)) return {};
  std::string dir = folderPath(folder);
  dir.push_back('/');
  dir.append(filename.data(), filename.size());
  return dir;
}

std::string thumbsDirPath(const std::string_view folder) {
  std::string dir = folderPath(folder);
  dir.push_back('/');
  dir.append(kThumbsDirName);
  return dir;
}

BmpHeaderInfo inspectBmpHeader(const uint8_t* header, const size_t headerLen, const uint32_t actualSize) {
  BmpHeaderInfo info;
  if (header == nullptr || headerLen < 54) return info;
  if (header[0] != 0x42 || header[1] != 0x4D) return info;

  const uint32_t declaredSize = readLE32(header + 2);
  const uint32_t dataOffset = readLE32(header + 10);
  const uint32_t dibSize = readLE32(header + 14);
  if (dibSize < 40 || dataOffset < 14u + dibSize) return info;

  const int32_t width = static_cast<int32_t>(readLE32(header + 18));
  const int32_t rawHeight = static_cast<int32_t>(readLE32(header + 22));
  if (width <= 0 || width > 2048 || rawHeight == 0 || rawHeight == INT32_MIN) return info;
  const int32_t height = rawHeight < 0 ? -rawHeight : rawHeight;
  if (height > 3072) return info;

  const uint16_t planes = readLE16(header + 26);
  const uint16_t bpp = readLE16(header + 28);
  const uint32_t comp = readLE32(header + 30);
  if (planes != 1) return info;
  const bool bppOk = bpp == 1 || bpp == 2 || bpp == 4 || bpp == 8 || bpp == 24 || bpp == 32;
  if (!bppOk) return info;
  if (!(comp == 0 || (bpp == 32 && comp == 3))) return info;

  const uint64_t rowBytes = (static_cast<uint64_t>(width) * bpp + 31u) / 32u * 4u;
  const uint64_t minSize = static_cast<uint64_t>(dataOffset) + rowBytes * static_cast<uint64_t>(height);
  if (declaredSize < minSize || declaredSize > kMaxUploadBytes) return info;
  if (actualSize > 0 && actualSize != declaredSize) return info;

  info.valid = true;
  info.width = width;
  info.height = height;
  info.bpp = bpp;
  info.declaredSize = declaredSize;
  return info;
}

std::string nextUploadName(const std::vector<std::string>& existingNames) {
  for (int slot = 1; slot <= 9999; ++slot) {
    char candidate[16];
    std::snprintf(candidate, sizeof(candidate), "p%04d.bmp", slot);
    bool taken = false;
    for (const auto& existing : existingNames) {
      if (equalsIgnoreCase(existing, candidate)) {
        taken = true;
        break;
      }
    }
    if (!taken) return std::string(candidate);
  }
  return {};
}

int findPhotoIndex(const std::vector<std::string>& photos, const std::string_view currentPhoto) {
  if (currentPhoto.empty()) return -1;
  for (size_t i = 0; i < photos.size(); ++i) {
    if (equalsIgnoreCase(photos[i], currentPhoto)) return static_cast<int>(i);
  }
  return -1;
}

int pickNextIndex(const int count, const int currentIndex, const Order order, uint32_t& shuffleSeed) {
  if (count <= 0) return -1;
  if (count == 1) return 0;

  if (order == Order::Sequential) {
    if (currentIndex < 0 || currentIndex >= count) return 0;
    return (currentIndex + 1) % count;
  }

  // Shuffle: never immediately repeat currentIndex when count > 1.
  const uint32_t r = xorshift32(shuffleSeed);
  if (currentIndex < 0 || currentIndex >= count) {
    return static_cast<int>(r % static_cast<uint32_t>(count));
  }
  int pick = static_cast<int>(r % static_cast<uint32_t>(count - 1));
  if (pick >= currentIndex) ++pick;
  return pick;
}

int pickPrevIndex(const int count, const int currentIndex) {
  if (count <= 0) return -1;
  if (count == 1) return 0;
  if (currentIndex <= 0 || currentIndex >= count) return count - 1;
  return currentIndex - 1;
}

SleepDecision decideSleepWake(const Config& config, const int64_t nowEpoch, const bool timerFired) {
  SleepDecision d;
  if (!config.sleepRotation || config.intervalSeconds == 0) {
    return d;
  }
  const uint32_t interval = clampSleepInterval(config.intervalSeconds);
  if (timerFired) {
    d.rotateNow = true;
    d.nextWakeSeconds = interval;
    return d;
  }
  if (nowEpoch > 0 && config.lastRotatedEpoch > 0 && nowEpoch >= config.lastRotatedEpoch) {
    const int64_t elapsed = nowEpoch - config.lastRotatedEpoch;
    if (elapsed >= static_cast<int64_t>(interval)) {
      d.rotateNow = true;
      d.nextWakeSeconds = interval;
      return d;
    }
    const uint32_t remaining = static_cast<uint32_t>(static_cast<int64_t>(interval) - elapsed);
    d.rotateNow = false;
    d.nextWakeSeconds = std::max(kMinSleepWakeSeconds, remaining);
    return d;
  }
  // No trusted wall clock (or first sleep after enabling): keep the currently
  // pinned photo on the glass and wake after one interval to advance it.
  d.rotateNow = false;
  d.nextWakeSeconds = interval;
  return d;
}

uint32_t combineWakeSeconds(const uint32_t a, const uint32_t b) {
  if (a == 0) return b;
  if (b == 0) return a;
  return std::min(a, b);
}

std::string encodeConfig(const Config& config) {
  std::string out;
  out.reserve(256);
  char line[96];

  out += "folder=";
  if (isValidFolderName(config.folder)) out += config.folder;
  out += '\n';

  out += "current=";
  if (isSafeFileName(config.currentPhoto)) out += config.currentPhoto;
  out += '\n';

  std::snprintf(line, sizeof(line), "interval=%lu\n", static_cast<unsigned long>(config.intervalSeconds));
  out += line;
  std::snprintf(line, sizeof(line), "order=%u\n", static_cast<unsigned>(config.order));
  out += line;
  std::snprintf(line, sizeof(line), "orientation=%u\n", static_cast<unsigned>(config.orientation));
  out += line;
  std::snprintf(line, sizeof(line), "sleep_rotation=%u\n", config.sleepRotation ? 1u : 0u);
  out += line;
  std::snprintf(line, sizeof(line), "awake_slideshow=%u\n", config.awakeSlideshow ? 1u : 0u);
  out += line;
  std::snprintf(line, sizeof(line), "seed=%lu\n", static_cast<unsigned long>(config.shuffleSeed));
  out += line;
  std::snprintf(line, sizeof(line), "last_epoch=%lld\n", static_cast<long long>(config.lastRotatedEpoch));
  out += line;
  return out;
}

bool decodeConfig(const std::string_view text, Config& out) {
  Config parsed;
  bool sawAny = false;
  size_t pos = 0;
  while (pos < text.size()) {
    size_t end = text.find('\n', pos);
    if (end == std::string_view::npos) end = text.size();
    std::string_view line = text.substr(pos, end - pos);
    if (!line.empty() && line.back() == '\r') line.remove_suffix(1);
    pos = end + 1;

    const size_t eq = line.find('=');
    if (eq == std::string_view::npos || eq == 0) continue;
    const std::string_view key = line.substr(0, eq);
    const std::string_view val = line.substr(eq + 1);

    if (key == "folder") {
      if (isValidFolderName(val)) parsed.folder.assign(val.data(), val.size());
      sawAny = true;
    } else if (key == "current") {
      if (isSafeFileName(val)) parsed.currentPhoto.assign(val.data(), val.size());
      sawAny = true;
    } else if (key == "interval") {
      uint32_t v = 0;
      if (parseUint32(val, v)) {
        parsed.intervalSeconds = v;
        sawAny = true;
      }
    } else if (key == "order") {
      uint32_t v = 0;
      if (parseUint32(val, v) && v <= 1u) {
        parsed.order = static_cast<Order>(v);
        sawAny = true;
      }
    } else if (key == "orientation") {
      uint32_t v = 0;
      if (parseUint32(val, v) && v <= 3u) {
        parsed.orientation = static_cast<Orientation>(v);
        sawAny = true;
      }
    } else if (key == "sleep_rotation") {
      uint32_t v = 0;
      if (parseUint32(val, v)) {
        parsed.sleepRotation = v != 0;
        sawAny = true;
      }
    } else if (key == "awake_slideshow") {
      uint32_t v = 0;
      if (parseUint32(val, v)) {
        parsed.awakeSlideshow = v != 0;
        sawAny = true;
      }
    } else if (key == "seed") {
      uint32_t v = 0;
      if (parseUint32(val, v) && v != 0) {
        parsed.shuffleSeed = v;
        sawAny = true;
      }
    } else if (key == "last_epoch") {
      int64_t v = 0;
      if (parseInt64(val, v) && v >= 0) {
        parsed.lastRotatedEpoch = v;
        sawAny = true;
      }
    }
  }
  if (!sawAny) return false;
  out = std::move(parsed);
  return true;
}

}  // namespace photoframe
