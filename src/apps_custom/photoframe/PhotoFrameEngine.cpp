#include "PhotoFrameEngine.h"

#include <HalStorage.h>
#include <Logging.h>
#include <Memory.h>

#include <algorithm>
#include <cstring>
#include <ctime>

#include "../../CrossPointSettings.h"
#include "../../apps_local/ClockFloor.h"

namespace photoframe {
namespace engine {

namespace {

constexpr size_t kCopyBufBytes = 2048;

bool copyFileAtomic(const std::string& srcPath, const std::string& partPath, const std::string& dstPath) {
  auto buf = makeUniqueNoThrow<uint8_t[]>(kCopyBufBytes);
  if (!buf) {
    LOG_ERR("PFRAME", "OOM: copy buffer");
    return false;
  }

  HalFile src;
  if (!Storage.openFileForRead("PFRAME", srcPath, src)) {
    return false;
  }
  const size_t totalBytes = src.size();
  if (totalBytes < 54 || totalBytes > kMaxUploadBytes) {
    LOG_ERR("PFRAME", "Unexpected BMP size for %s: %u", srcPath.c_str(), static_cast<unsigned>(totalBytes));
    return false;
  }

  // Validate header before touching /sleep.bmp so a corrupt file never replaces it.
  uint8_t hdr[54] = {};
  if (src.read(hdr, sizeof(hdr)) != static_cast<int>(sizeof(hdr))) {
    LOG_ERR("PFRAME", "Short header read: %s", srcPath.c_str());
    return false;
  }
  const BmpHeaderInfo info = inspectBmpHeader(hdr, sizeof(hdr), static_cast<uint32_t>(totalBytes));
  if (!info.valid) {
    LOG_ERR("PFRAME", "Invalid BMP header: %s", srcPath.c_str());
    return false;
  }
  if (!src.seek(0)) {
    return false;
  }

  Storage.remove(partPath.c_str());
  {
    HalFile dst;
    if (!Storage.openFileForWrite("PFRAME", partPath, dst)) {
      return false;
    }
    size_t written = 0;
    while (written < totalBytes) {
      const size_t want = std::min(kCopyBufBytes, totalBytes - written);
      const int got = src.read(buf.get(), want);
      if (got <= 0) {
        dst.close();
        Storage.remove(partPath.c_str());
        LOG_ERR("PFRAME", "Short read copying %s", srcPath.c_str());
        return false;
      }
      if (dst.write(buf.get(), static_cast<size_t>(got)) != static_cast<size_t>(got)) {
        dst.close();
        Storage.remove(partPath.c_str());
        LOG_ERR("PFRAME", "Write failed copying to %s", partPath.c_str());
        return false;
      }
      written += static_cast<size_t>(got);
    }
    // Close explicitly before rename.
    dst.close();
  }

  Storage.remove(dstPath.c_str());
  if (!Storage.rename(partPath.c_str(), dstPath.c_str())) {
    Storage.remove(partPath.c_str());
    LOG_ERR("PFRAME", "Rename %s -> %s failed", partPath.c_str(), dstPath.c_str());
    return false;
  }
  return true;
}

bool advanceAndPin(Config& config) {
  std::vector<std::string> photos;
  listPhotos(config.folder, photos, /*bmpOnly=*/true);
  if (photos.empty() && !config.folder.empty()) {
    // Active folder was emptied or removed: fall back to root /photos.
    listPhotos("", photos, /*bmpOnly=*/true);
    if (!photos.empty()) config.folder.clear();
  }
  if (photos.empty()) {
    LOG_INF("PFRAME", "No BMP photos available for sleep rotation");
    return false;
  }

  const int curIdx = findPhotoIndex(photos, config.currentPhoto);
  const int nextIdx = pickNextIndex(static_cast<int>(photos.size()), curIdx, config.order, config.shuffleSeed);
  if (nextIdx < 0 || nextIdx >= static_cast<int>(photos.size())) return false;

  const std::string& nextName = photos[static_cast<size_t>(nextIdx)];
  const std::string fullPath = photoPath(config.folder, nextName);
  if (!pinBmpToSleepScreen(fullPath, /*configureSleepSettings=*/true)) {
    return false;
  }

  config.currentPhoto = nextName;
  const int64_t now = nowEpoch();
  if (now > 0) config.lastRotatedEpoch = now;
  saveConfig(config);
  LOG_INF("PFRAME", "Sleep frame rotated -> %s", fullPath.c_str());
  return true;
}

}  // namespace

int64_t nowEpoch() {
  const int64_t now = static_cast<int64_t>(std::time(nullptr));
  return clockfloor::trusted(now) ? now : 0;
}

bool loadConfig(Config& out) {
  if (!Storage.exists(kConfigPath)) return false;
  std::string data;
  if (!Storage.readFileToString("PFRAME", kConfigPath, 1024, data)) return false;
  return decodeConfig(data, out);
}

bool saveConfig(const Config& config) {
  Storage.ensureDirectoryExists("/.crosspoint");
  const std::string encoded = encodeConfig(config);
  if (!Storage.writeFile(kConfigPath, String(encoded.c_str()))) {
    LOG_ERR("PFRAME", "Failed to save %s", kConfigPath);
    return false;
  }
  return true;
}

bool ensureFolderExists(const std::string_view folder) {
  if (!Storage.exists(kRootDir) && !Storage.mkdir(kRootDir)) {
    LOG_ERR("PFRAME", "Failed to create %s", kRootDir);
    return false;
  }
  if (folder.empty()) return true;
  if (!isValidFolderName(folder)) return false;
  const std::string path = folderPath(folder);
  if (!Storage.exists(path.c_str()) && !Storage.mkdir(path.c_str())) {
    LOG_ERR("PFRAME", "Failed to create %s", path.c_str());
    return false;
  }
  return true;
}

void listFolders(std::vector<std::string>& out) {
  out.clear();
  auto dir = Storage.open(kRootDir);
  if (!dir || !dir.isDirectory()) return;

  auto nameBuf = makeUniqueNoThrow<char[]>(160);
  if (!nameBuf) {
    LOG_ERR("PFRAME", "OOM: folder name buffer");
    return;
  }
  for (auto entry = dir.openNextFile(); entry; entry = dir.openNextFile()) {
    if (!entry.isDirectory()) continue;
    entry.getName(nameBuf.get(), 160);
    if (isValidFolderName(nameBuf.get())) {
      out.emplace_back(nameBuf.get());
    }
  }
  std::sort(out.begin(), out.end());
}

void listPhotos(const std::string_view folder, std::vector<std::string>& out, const bool bmpOnly) {
  out.clear();
  const std::string dirPath = folderPath(folder);
  auto dir = Storage.open(dirPath.c_str());
  if (!dir || !dir.isDirectory()) return;

  auto nameBuf = makeUniqueNoThrow<char[]>(192);
  if (!nameBuf) {
    LOG_ERR("PFRAME", "OOM: photo name buffer");
    return;
  }
  for (auto entry = dir.openNextFile(); entry; entry = dir.openNextFile()) {
    if (entry.isDirectory()) continue;
    entry.getName(nameBuf.get(), 192);
    const std::string_view sv(nameBuf.get());
    if (bmpOnly ? isBmpFile(sv) : isPhotoFile(sv)) {
      out.emplace_back(sv);
    }
  }
  std::sort(out.begin(), out.end());
}

void sweepPartFiles(const std::string_view dirPath) {
  std::string path(dirPath);
  auto dir = Storage.open(path.c_str());
  if (!dir || !dir.isDirectory()) return;

  auto nameBuf = makeUniqueNoThrow<char[]>(192);
  if (!nameBuf) return;

  std::vector<std::string> stale;
  for (auto entry = dir.openNextFile(); entry; entry = dir.openNextFile()) {
    if (entry.isDirectory()) continue;
    entry.getName(nameBuf.get(), 192);
    const std::string_view sv(nameBuf.get());
    if (sv.size() > 5 && sv.substr(sv.size() - 5) == ".part") {
      stale.emplace_back(path + "/" + std::string(sv));
    }
  }
  dir.close();

  for (const auto& f : stale) {
    Storage.remove(f.c_str());
  }
}

void applySleepSettings() {
  bool changed = false;
  if (SETTINGS.sleepScreen != CrossPointSettings::SLEEP_SCREEN_MODE::CUSTOM) {
    SETTINGS.sleepScreen = CrossPointSettings::SLEEP_SCREEN_MODE::CUSTOM;
    changed = true;
  }
  if (SETTINGS.quickResumeSleepScreen ==
      CrossPointSettings::QUICK_RESUME_SLEEP_SCREEN::QUICK_RESUME_AFTER_TIMEOUT) {
    SETTINGS.quickResumeSleepScreen = CrossPointSettings::QUICK_RESUME_SLEEP_SCREEN::QUICK_RESUME_NEVER;
    changed = true;
  }
  if (changed) {
    SETTINGS.saveToFile();
  }
}

bool pinBmpToSleepScreen(const std::string& fullPhotoPath, const bool configureSleepSettings) {
  if (!copyFileAtomic(fullPhotoPath, kSleepBmpPartPath, kSleepBmpPath)) {
    return false;
  }
  if (configureSleepSettings) {
    applySleepSettings();
  }
  return true;
}

bool deletePhoto(const std::string_view folder, const std::string_view filename) {
  const std::string path = photoPath(folder, filename);
  if (path.empty()) return false;
  const bool removed = Storage.remove(path.c_str());
  const std::string thumb = thumbsDirPath(folder) + "/" + std::string(filename) + ".thb";
  if (Storage.exists(thumb.c_str())) {
    Storage.remove(thumb.c_str());
  }
  return removed;
}

uint32_t resleepSeconds() {
  Config config;
  if (!loadConfig(config) || !config.sleepRotation || config.intervalSeconds == 0) {
    return 0;
  }
  const SleepDecision d = decideSleepWake(config, nowEpoch(), /*timerFired=*/false);
  return d.nextWakeSeconds;
}

bool onTimerWake(uint32_t& nextWakeSeconds) {
  nextWakeSeconds = 0;
  Config config;
  if (!loadConfig(config) || !config.sleepRotation || config.intervalSeconds == 0) {
    return false;
  }
  const SleepDecision d = decideSleepWake(config, nowEpoch(), /*timerFired=*/true);
  nextWakeSeconds = d.nextWakeSeconds;
  if (!d.rotateNow) return false;
  return advanceAndPin(config);
}

uint32_t onSleep(bool& repaintNeeded, const bool unattended) {
  repaintNeeded = false;
  Config config;
  if (!loadConfig(config) || !config.sleepRotation || config.intervalSeconds == 0) {
    return 0;
  }
  if (unattended) {
    // Already rotated during onTimerWake(); just re-arm the next wake interval.
    return clampSleepInterval(config.intervalSeconds);
  }
  const SleepDecision d = decideSleepWake(config, nowEpoch(), /*timerFired=*/false);
  if (d.rotateNow && advanceAndPin(config)) {
    repaintNeeded = true;
  }
  return d.nextWakeSeconds;
}

}  // namespace engine
}  // namespace photoframe
