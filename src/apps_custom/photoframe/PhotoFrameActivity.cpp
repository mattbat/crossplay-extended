#include "PhotoFrameActivity.h"

#include <Arduino.h>
#include <Bitmap.h>
#include <Epub/converters/JpegToFramebufferConverter.h>
#include <Epub/converters/PngToFramebufferConverter.h>
#include <GfxRenderer.h>
#include <HalDisplay.h>
#include <HalStorage.h>
#include <Logging.h>
#include <Memory.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

#if !defined(SIMULATOR)
#include <WiFi.h>
#endif

#include "../../../lib/GfxRenderer/FontCacheManager.h"
#include "../../CrossPointSettings.h"
#include "../../activities/network/WifiSelectionActivity.h"
#include "../../apps_local/Shelf.h"
#include "../../apps_local/ui/Toybox.h"
#include "../../apps_local/ui/ToyboxFonts.h"
#include "../../components/UITheme.h"
#include "../../util/QrUtils.h"
#include "PhotoFrameEngine.h"

namespace {

constexpr int kMargin = 16;
constexpr int kHeaderH = 68;
constexpr int kHeaderRuleGap = 4;
constexpr int kHeaderRuleH = 3;
constexpr int kChromeH = kHeaderH + kHeaderRuleGap + kHeaderRuleH;
constexpr int kGap = 12;
constexpr int kActionBarH = 54;
constexpr int kFooterH = 68;
constexpr int kTileCapH = 30;

constexpr uint8_t kBayer8[64] = {
    0,  32, 8,  40, 2,  34, 10, 42, 48, 16, 56, 24, 50, 18, 58, 26, 12, 44, 4,  36, 14, 46,
    6,  38, 60, 28, 52, 20, 62, 30, 54, 22, 3,  35, 11, 43, 1,  33, 9,  41, 51, 19, 59, 27,
    49, 17, 57, 25, 15, 47, 7,  39, 13, 45, 5,  37, 63, 31, 55, 23, 61, 29, 53, 21,
};

// Thumbnail disk cache header: magic + source size + thumb dims.
constexpr uint32_t kThumbMagic = 0x50465431u;  // "PFT1"
struct ThumbDiskHeader {
  uint32_t magic;
  uint32_t sourceSize;
  int16_t w;
  int16_t h;
  int16_t ox;
  int16_t oy;
};

inline uint8_t px2(const uint8_t* data, const int x) { return (data[x >> 2] >> (6 - ((x & 3) * 2))) & 0x03; }

HalDisplay::GrayscaleMode activeGrayscaleMode(const GfxRenderer& renderer) {
  return renderer.grayscaleCapabilities(HalDisplay::GrayscaleMode::Direct).supported()
             ? HalDisplay::GrayscaleMode::Direct
             : HalDisplay::GrayscaleMode::Absolute;
}

GfxRenderer::Orientation toGfxOrientation(const photoframe::Orientation o) {
  switch (o) {
    case photoframe::Orientation::LandscapeCCW:
      return GfxRenderer::Orientation::LandscapeCounterClockwise;
    case photoframe::Orientation::PortraitFlipped:
      return GfxRenderer::Orientation::PortraitInverted;
    case photoframe::Orientation::LandscapeCW:
      return GfxRenderer::Orientation::LandscapeClockwise;
    case photoframe::Orientation::Portrait:
    default:
      return GfxRenderer::Orientation::Portrait;
  }
}

bool isSerifCut(const int fontId) {
  return fontId == toybox::kReadingFontId || fontId == toybox::kReadingBoldFontId ||
         fontId == toybox::kReadingSmallFontId || fontId == toybox::kReadingBoldSmallFontId;
}

int verticalCenterY(const int fontId, const int y, const int h) {
  const toybox::FontMetrics m = toybox::metricsFor(fontId);
  // Center the actual cap-height ink band inside [y, y+h) rather than the
  // full line box (whose leading pins big fonts to the bottom of small boxes).
  // Nudge mixed-case serif cuts 2px upward so descenders keep balanced room.
  const int descenderNudge = isSerifCut(fontId) ? 2 : 0;
  return y + (h - m.capHeight) / 2 - m.ascender + m.capTop - descenderNudge;
}

int pickBestFont(const GfxRenderer& renderer, const char* text, const int maxW, const int f0, const int f1,
                 const int f2 = 0) {
  if (!text || *text == '\0') return f0;
  if (renderer.getTextWidth(f0, text) <= maxW) return f0;
  if (f1 != 0 && renderer.getTextWidth(f1, text) <= maxW) return f1;
  if (f2 != 0) return f2;
  return f1 != 0 ? f1 : f0;
}

std::string stripHttpScheme(const std::string& url) {
  static constexpr char kPrefix[] = "http://";
  if (url.size() > sizeof(kPrefix) - 1 && url.compare(0, sizeof(kPrefix) - 1, kPrefix) == 0) {
    return url.substr(sizeof(kPrefix) - 1);
  }
  return url;
}

void drawCenteredLabelInRect(const GfxRenderer& renderer, const int fontId, const int x, const int y, const int w,
                             const int h, const char* text, const bool black) {
  if (!text || *text == '\0') return;
  const int maxW = std::max(8, w - 12);
  std::string fitted = renderer.truncatedText(fontId, text, maxW);
  const int tw = renderer.getTextWidth(fontId, fitted.c_str());
  const int tx = x + std::max(0, (w - tw) / 2);
  const int ty = verticalCenterY(fontId, y, h);
  renderer.drawText(fontId, tx, ty, fitted.c_str(), black);
}

void drawLeftLabelInRect(const GfxRenderer& renderer, const int fontId, const int x, const int y, const int w,
                         const int h, const char* text, const bool black) {
  if (!text || *text == '\0') return;
  std::string fitted = renderer.truncatedText(fontId, text, std::max(8, w));
  const int ty = verticalCenterY(fontId, y, h);
  renderer.drawText(fontId, x, ty, fitted.c_str(), black);
}

void drawRightLabelInRect(const GfxRenderer& renderer, const int fontId, const int x, const int y, const int w,
                          const int h, const char* text, const bool black) {
  if (!text || *text == '\0') return;
  std::string fitted = renderer.truncatedText(fontId, text, std::max(8, w));
  const int tw = renderer.getTextWidth(fontId, fitted.c_str());
  const int tx = x + std::max(0, w - tw);
  const int ty = verticalCenterY(fontId, y, h);
  renderer.drawText(fontId, tx, ty, fitted.c_str(), black);
}

}  // namespace

PhotoFrameActivity::~PhotoFrameActivity() { stopUploadServer(); }

std::unique_ptr<Activity> PhotoFrameActivity::create(GfxRenderer& renderer, MappedInputManager& mappedInput) {
  return makeUniqueNoThrow<PhotoFrameActivity>(renderer, mappedInput);
}

void PhotoFrameActivity::onEnter() {
  Activity::onEnter();
  RenderLock lock;
  toybox::ensureFonts(renderer);
  photoframe::engine::ensureFolderExists("");
  photoframe::engine::loadConfig(config_);
  photoframe::engine::sweepPartFiles(photoframe::folderPath(config_.folder));
  refreshLibrary();
  applyOrientationForView(View::Gallery);
  buildLayout();
  requestUpdate();
}

void PhotoFrameActivity::onExit() {
  stopUploadServer();
  renderer.setOrientation(GfxRenderer::Orientation::Portrait);
  Activity::onExit();
}

bool PhotoFrameActivity::preventAutoSleep() {
  if (view_ == View::Upload && server_.isRunning()) return true;
  if (view_ == View::Viewer && config_.awakeSlideshow && config_.intervalSeconds > 0 && photos_.size() > 1) {
    return true;
  }
  return false;
}

bool PhotoFrameActivity::skipLoopDelay() { return view_ == View::Upload && server_.isRunning(); }

uint32_t PhotoFrameActivity::surfaceMeaning() const {
  uint32_t m = 0x50460001u;
  m = (m * 33u) ^ static_cast<uint32_t>(view_);
  m = (m * 33u) ^ static_cast<uint32_t>(galleryPage_);
  m = (m * 33u) ^ static_cast<uint32_t>(folderPage_);
  m = (m * 33u) ^ (viewerOverlay_ ? 1u : 0u);
  m = (m * 33u) ^ static_cast<uint32_t>(config_.orientation);
  return m;
}

void PhotoFrameActivity::refreshLibrary() {
  photoframe::engine::listFolders(folders_);
  if (!config_.folder.empty()) {
    const bool exists = std::find(folders_.begin(), folders_.end(), config_.folder) != folders_.end();
    if (!exists) config_.folder.clear();
  }
  photoframe::engine::listPhotos(config_.folder, photos_, /*bmpOnly=*/false);
  invalidateThumbs();
  clampGalleryPage();

  const int cur = photoframe::findPhotoIndex(photos_, config_.currentPhoto);
  if (cur >= 0) {
    viewerIndex_ = cur;
  } else if (!photos_.empty()) {
    viewerIndex_ = 0;
  } else {
    viewerIndex_ = 0;
    config_.currentPhoto.clear();
  }
}

void PhotoFrameActivity::invalidateThumbs() {
  cachedThumbPage_ = -1;
  cachedThumbFolder_.clear();
  for (int i = 0; i < kPerPage; ++i) {
    thumbs_[i] = Thumb{};
  }
}

int PhotoFrameActivity::galleryPageCount() const {
  if (photos_.empty()) return 1;
  return static_cast<int>((photos_.size() + kPerPage - 1) / kPerPage);
}

void PhotoFrameActivity::clampGalleryPage() {
  const int pages = galleryPageCount();
  if (galleryPage_ < 0) galleryPage_ = 0;
  if (galleryPage_ >= pages) galleryPage_ = pages - 1;
  const int base = galleryPage_ * kPerPage;
  const int onPage = std::max(0, std::min(kPerPage, static_cast<int>(photos_.size()) - base));
  if (selectedTile_ >= onPage) selectedTile_ = std::max(0, onPage - 1);
}

void PhotoFrameActivity::applyOrientationForView(const View v) {
  if (v == View::Viewer) {
    renderer.setOrientation(toGfxOrientation(config_.orientation));
  } else {
    renderer.setOrientation(GfxRenderer::Orientation::Portrait);
  }
}

void PhotoFrameActivity::setView(const View next) {
  RenderLock lock;
  if (view_ == View::Upload && next != View::Upload) {
    stopUploadServer();
    photoframe::engine::loadConfig(config_);
    refreshLibrary();
  }
  view_ = next;
  if (next != View::Viewer) {
    viewerOverlay_ = false;
  }
  applyOrientationForView(next);
  buildLayout();
  requestUpdate();
}

void PhotoFrameActivity::openViewerAt(const int photoIndex) {
  if (photos_.empty()) return;
  const int idx = std::max(0, std::min(photoIndex, static_cast<int>(photos_.size()) - 1));
  {
    RenderLock lock;
    viewerIndex_ = idx;
    config_.currentPhoto = photos_[static_cast<size_t>(idx)];
    photoframe::engine::saveConfig(config_);
    viewerOverlay_ = false;
    lastSlideAdvanceMs_ = millis();
    toastText_.clear();
    view_ = View::Viewer;
    applyOrientationForView(View::Viewer);
    buildLayout();
  }
  requestUpdate();
}

void PhotoFrameActivity::stepPhoto(const int delta) {
  if (photos_.empty()) return;
  int nextIdx = viewerIndex_;
  if (delta > 0) {
    nextIdx = photoframe::pickNextIndex(static_cast<int>(photos_.size()), viewerIndex_, config_.order,
                                        config_.shuffleSeed);
  } else {
    nextIdx = photoframe::pickPrevIndex(static_cast<int>(photos_.size()), viewerIndex_);
  }
  if (nextIdx < 0) return;
  {
    RenderLock lock;
    viewerIndex_ = nextIdx;
    config_.currentPhoto = photos_[static_cast<size_t>(nextIdx)];
    photoframe::engine::saveConfig(config_);
    lastSlideAdvanceMs_ = millis();
    buildLayout();
  }
  requestUpdate();
}

void PhotoFrameActivity::pinCurrentToSleep(const bool showFeedback) {
  if (viewerIndex_ < 0 || viewerIndex_ >= static_cast<int>(photos_.size())) return;
  const std::string& name = photos_[static_cast<size_t>(viewerIndex_)];
  const std::string fullPath = photoframe::photoPath(config_.folder, name);
  if (!photoframe::isBmpFile(name)) {
    if (showFeedback) {
      RenderLock lock;
      toastText_ = "Upload from phone as BMP to pin to sleep";
      toastUntilMs_ = millis() + 3000;
      requestUpdate();
    }
    return;
  }
  const bool ok = photoframe::engine::pinBmpToSleepScreen(fullPath, /*configureSleepSettings=*/true);
  if (ok) {
    const int64_t now = photoframe::engine::nowEpoch();
    if (now > 0) config_.lastRotatedEpoch = now;
    photoframe::engine::saveConfig(config_);
  }
  if (showFeedback) {
    RenderLock lock;
    toastText_ = ok ? "Pinned to sleep screen" : "Failed to pin photo";
    toastUntilMs_ = millis() + 2500;
    requestUpdate();
  }
}

void PhotoFrameActivity::executeDelete() {
  if (deletePhotoIndex_ < 0 || deletePhotoIndex_ >= static_cast<int>(photos_.size())) {
    setView(View::Gallery);
    return;
  }
  const std::string doomed = photos_[static_cast<size_t>(deletePhotoIndex_)];
  photoframe::engine::deletePhoto(config_.folder, doomed);
  {
    RenderLock lock;
    if (config_.currentPhoto == doomed) {
      config_.currentPhoto.clear();
      photoframe::engine::saveConfig(config_);
    }
    deletePhotoIndex_ = -1;
    refreshLibrary();
    if (deleteReturnView_ == View::Viewer && !photos_.empty()) {
      viewerIndex_ = std::min(viewerIndex_, static_cast<int>(photos_.size()) - 1);
      config_.currentPhoto = photos_[static_cast<size_t>(viewerIndex_)];
      photoframe::engine::saveConfig(config_);
      view_ = View::Viewer;
    } else {
      view_ = View::Gallery;
    }
    viewerOverlay_ = false;
    applyOrientationForView(view_);
    buildLayout();
  }
  requestUpdate();
}

void PhotoFrameActivity::showNotice(const char* title, const char* body, const View returnView) {
  RenderLock lock;
  noticeTitle_ = title ? title : "NOTICE";
  noticeBody_ = body ? body : "";
  noticeReturnView_ = returnView;
  view_ = View::Notice;
  applyOrientationForView(View::Notice);
  buildLayout();
  requestUpdate();
}

void PhotoFrameActivity::openUpload() {
#if defined(SIMULATOR)
  startUploadServer();
#else
  if (WiFi.status() == WL_CONNECTED) {
    startUploadServer();
    return;
  }
  waitingWifi_ = true;
  WiFi.mode(WIFI_STA);
  startActivityForResult(std::make_unique<WifiSelectionActivity>(renderer, mappedInput),
                         [this](const ActivityResult& res) {
                           waitingWifi_ = false;
                           if (res.isCancelled || WiFi.status() != WL_CONNECTED) {
                             showNotice("NO WI-FI", "Connect to your home Wi-Fi to upload photos from your phone.",
                                        View::Gallery);
                             return;
                           }
                           startUploadServer();
                         });
#endif
}

void PhotoFrameActivity::startUploadServer() {
  if (!server_.start(config_.folder)) {
    showNotice("SERVER ERROR", "Could not start the local upload server. Check Wi-Fi and try again.", View::Gallery);
    return;
  }
  lastServerChangeCount_ = server_.changeCount();
  setView(View::Upload);
}

void PhotoFrameActivity::stopUploadServer() {
  if (server_.isRunning()) {
    server_.stop();
    photoframe::engine::sweepPartFiles(photoframe::folderPath(config_.folder));
  }
}

std::string PhotoFrameActivity::activeFolderLabel() const {
  return config_.folder.empty() ? "All Photos" : config_.folder;
}

std::string PhotoFrameActivity::scheduleSummary() const {
  if (config_.sleepRotation && config_.intervalSeconds > 0) {
    return std::string("Sleep: ") + photoframe::intervalLabel(config_.intervalSeconds) + "  /  " +
           photoframe::orderLabel(config_.order);
  }
  if (config_.awakeSlideshow && config_.intervalSeconds > 0) {
    return std::string("Slideshow: ") + photoframe::intervalLabel(config_.intervalSeconds) + "  /  " +
           photoframe::orderLabel(config_.order);
  }
  return "Manual mode";
}

// ============================================================================
// Thumbnail decoder + disk cache
// ============================================================================

PhotoFrameActivity::Thumb PhotoFrameActivity::decodeBmpThumb(const std::string& path, const int16_t cellW,
                                                             const int16_t cellH) const {
  Thumb t;
  HalFile file;
  if (!Storage.openFileForRead("PFRAME", path, file)) return t;
  Bitmap bmp(file);
  if (bmp.parseHeaders() != BmpReaderError::Ok) return t;

  const int sw = bmp.getWidth();
  const int sh = bmp.getHeight();
  if (sw <= 0 || sh <= 0) return t;
  const bool topDown = bmp.isTopDown();

  const float scale = std::min(static_cast<float>(cellW) / sw, static_cast<float>(cellH) / sh);
  int dw = std::max(1, std::min(static_cast<int>(cellW), static_cast<int>(sw * scale)));
  int dh = std::max(1, std::min(static_cast<int>(cellH), static_cast<int>(sh * scale)));
  t.w = static_cast<int16_t>(dw);
  t.h = static_cast<int16_t>(dh);
  t.ox = static_cast<int16_t>((cellW - dw) / 2);
  t.oy = static_cast<int16_t>((cellH - dh) / 2);

  const int bytesPerRow = (dw + 7) / 8;
  t.bits.assign(static_cast<size_t>(bytesPerRow) * static_cast<size_t>(dh), 0);

  auto data = makeUniqueNoThrow<uint8_t[]>((sw + 3) / 4);
  auto rowBuf = makeUniqueNoThrow<uint8_t[]>(bmp.getRowBytes());
  auto acc = makeUniqueNoThrow<uint32_t[]>(static_cast<size_t>(dw));
  auto cnt = makeUniqueNoThrow<uint16_t[]>(static_cast<size_t>(dw));
  if (!data || !rowBuf || !acc || !cnt) {
    LOG_ERR("PFRAME", "OOM decoding thumbnail %s", path.c_str());
    return t;
  }
  std::memset(acc.get(), 0, static_cast<size_t>(dw) * sizeof(uint32_t));
  std::memset(cnt.get(), 0, static_cast<size_t>(dw) * sizeof(uint16_t));

  auto flushRow = [&](const int dy) {
    if (dy < 0 || dy >= dh) return;
    uint8_t* outRow = t.bits.data() + static_cast<size_t>(bytesPerRow) * static_cast<size_t>(dy);
    for (int dx = 0; dx < dw; ++dx) {
      if (cnt[dx] == 0) continue;
      // Average darkness in [0..255]: level 0=black (255 ink), 3=white (0 ink).
      const uint32_t avgInk = acc[dx] / cnt[dx];
      const uint32_t threshold = (static_cast<uint32_t>(kBayer8[(dy & 7) * 8 + (dx & 7)]) * 255u) / 64u;
      if (avgInk > threshold) {
        outRow[dx >> 3] |= static_cast<uint8_t>(0x80 >> (dx & 7));
      }
    }
    std::memset(acc.get(), 0, static_cast<size_t>(dw) * sizeof(uint32_t));
    std::memset(cnt.get(), 0, static_cast<size_t>(dw) * sizeof(uint16_t));
  };

  int curDy = -1;
  for (int sy = 0; sy < sh; ++sy) {
    if (bmp.readNextRow(data.get(), rowBuf.get()) != BmpReaderError::Ok) break;
    const int srcRow = topDown ? sy : (sh - 1 - sy);
    int dy = srcRow * dh / sh;
    if (dy >= dh) dy = dh - 1;
    if (dy != curDy) {
      if (curDy >= 0) flushRow(curDy);
      curDy = dy;
    }
    for (int sx = 0; sx < sw; ++sx) {
      const int dx = sx * dw / sw;
      if (dx >= dw) continue;
      const uint8_t level = px2(data.get(), sx);  // 0=black, 1=dark gray, 2=light gray, 3=white
      acc[dx] += static_cast<uint32_t>(3u - level) * 85u;
      cnt[dx] += 1u;
    }
  }
  if (curDy >= 0) flushRow(curDy);
  t.ok = true;
  return t;
}

PhotoFrameActivity::Thumb PhotoFrameActivity::loadOrDecodeThumb(const std::string& filename, const int16_t cellW,
                                                                const int16_t cellH) const {
  if (!photoframe::isBmpFile(filename)) return Thumb{};
  const std::string srcPath = photoframe::photoPath(config_.folder, filename);

  uint32_t srcSize = 0;
  {
    HalFile src;
    if (!Storage.openFileForRead("PFRAME", srcPath, src)) return Thumb{};
    srcSize = static_cast<uint32_t>(src.size());
  }

  const std::string thumbsDir = photoframe::thumbsDirPath(config_.folder);
  const std::string cachePath = thumbsDir + "/" + filename + ".thb";

  // Try disk cache first.
  {
    HalFile cf;
    if (Storage.openFileForRead("PFRAME", cachePath, cf)) {
      ThumbDiskHeader hdr{};
      if (cf.read(reinterpret_cast<uint8_t*>(&hdr), sizeof(hdr)) == static_cast<int>(sizeof(hdr)) &&
          hdr.magic == kThumbMagic && hdr.sourceSize == srcSize && hdr.w > 0 && hdr.h > 0 && hdr.w <= cellW &&
          hdr.h <= cellH) {
        const size_t bytes = static_cast<size_t>((hdr.w + 7) / 8) * static_cast<size_t>(hdr.h);
        Thumb cached;
        cached.w = hdr.w;
        cached.h = hdr.h;
        cached.ox = static_cast<int16_t>((cellW - hdr.w) / 2);
        cached.oy = static_cast<int16_t>((cellH - hdr.h) / 2);
        cached.bits.resize(bytes);
        if (cf.read(cached.bits.data(), bytes) == static_cast<int>(bytes)) {
          cached.ok = true;
          return cached;
        }
      }
    }
  }

  Thumb decoded = decodeBmpThumb(srcPath, cellW, cellH);
  if (!decoded.ok) return decoded;

  // Persist thumbnail cache for instant future paging.
  if (!Storage.exists(thumbsDir.c_str())) Storage.mkdir(thumbsDir.c_str());
  HalFile wf;
  if (Storage.openFileForWrite("PFRAME", cachePath, wf)) {
    ThumbDiskHeader hdr{kThumbMagic, srcSize, decoded.w, decoded.h, decoded.ox, decoded.oy};
    wf.write(reinterpret_cast<const uint8_t*>(&hdr), sizeof(hdr));
    wf.write(decoded.bits.data(), decoded.bits.size());
  }
  return decoded;
}

void PhotoFrameActivity::ensureThumbsForPage() {
  if (cachedThumbPage_ == galleryPage_ && cachedThumbFolder_ == config_.folder) return;
  const int sw = renderer.getScreenWidth();
  const int sh = renderer.getScreenHeight();
  const int gridTop = kChromeH + kGap + kActionBarH + kGap;
  const int gridBottom = sh - kFooterH - kGap;
  const int cellW = (sw - kMargin * 2 - kGap) / 2 - 12;
  const int cellH = (gridBottom - gridTop - kGap) / 2 - kTileCapH - 10;

  const int base = galleryPage_ * kPerPage;
  for (int slot = 0; slot < kPerPage; ++slot) {
    const int idx = base + slot;
    if (idx < static_cast<int>(photos_.size())) {
      thumbs_[slot] = loadOrDecodeThumb(photos_[static_cast<size_t>(idx)], static_cast<int16_t>(std::max(32, cellW)),
                                        static_cast<int16_t>(std::max(32, cellH)));
    } else {
      thumbs_[slot] = Thumb{};
    }
  }
  cachedThumbPage_ = galleryPage_;
  cachedThumbFolder_ = config_.folder;
}

// ============================================================================
// Shared layout (both render() and touch hit-testing read buttons_[])
// ============================================================================

void PhotoFrameActivity::buildLayout() {
  buttonCount_ = 0;
  auto add = [&](const int x, const int y, const int w, const int h, const BtnId id, const char* label,
                 const bool filled = false) {
    if (buttonCount_ >= kMaxButtons) return;
    buttons_[buttonCount_++] = HitBtn{x, y, w, h, id, label, filled};
  };

  const int sw = renderer.getScreenWidth();
  const int sh = renderer.getScreenHeight();

  switch (view_) {
    case View::Gallery: {
      const int barY = kChromeH + kGap;
      const int btnW = (sw - kMargin * 2 - kGap * 2) / 3;
      add(kMargin, barY, btnW, kActionBarH, BtnId::OpenUpload, "+ ADD", true);
      add(kMargin + btnW + kGap, barY, btnW, kActionBarH, BtnId::OpenFolders, "FOLDERS", false);
      add(kMargin + (btnW + kGap) * 2, barY, sw - kMargin - (kMargin + (btnW + kGap) * 2), kActionBarH,
          BtnId::OpenSchedule, "SCHEDULE", false);

      if (photos_.empty()) {
        const int ctaW = std::min(340, sw - kMargin * 4);
        add((sw - ctaW) / 2, sh / 2 + 56, ctaW, 66, BtnId::OpenUpload, "ADD PHOTOS", true);
        return;
      }

      const int gridTop = barY + kActionBarH + kGap;
      const int gridBottom = sh - kFooterH - kGap;
      const int cellW = (sw - kMargin * 2 - kGap) / 2;
      const int cellH = (gridBottom - gridTop - kGap) / 2;
      const int base = galleryPage_ * kPerPage;
      static constexpr BtnId kTileIds[kPerPage] = {BtnId::Tile0, BtnId::Tile1, BtnId::Tile2, BtnId::Tile3};
      for (int slot = 0; slot < kPerPage; ++slot) {
        if (base + slot >= static_cast<int>(photos_.size())) break;
        const int col = slot % 2;
        const int row = slot / 2;
        add(kMargin + col * (cellW + kGap), gridTop + row * (cellH + kGap), cellW, cellH, kTileIds[slot], "", false);
      }

      if (galleryPageCount() > 1) {
        const int footY = sh - kFooterH + 10;
        add(kMargin, footY, 64, 48, BtnId::PrevPage, "<", false);
        add(sw - kMargin - 64, footY, 64, 48, BtnId::NextPage, ">", false);
      }
      break;
    }

    case View::Viewer: {
      if (!viewerOverlay_) return;
      const int barH = 132;
      const int barY = sh - barH - 10;
      const int innerW = sw - kMargin * 2;
      const int colW = (innerW - kGap * 2) / 3;
      const int rowH = 54;
      const int r1Y = barY + 10;
      const int r2Y = r1Y + rowH + 8;

      add(kMargin, r1Y, colW, rowH, BtnId::ViewPrev, "< PREV", false);
      add(kMargin + colW + kGap, r1Y, colW, rowH, BtnId::ViewSlideshow, config_.awakeSlideshow ? "PAUSE" : "PLAY",
          config_.awakeSlideshow);
      add(kMargin + (colW + kGap) * 2, r1Y, innerW - (colW + kGap) * 2, rowH, BtnId::ViewNext, "NEXT >", false);

      add(kMargin, r2Y, colW, rowH, BtnId::ViewRotate, "ROTATE", false);
      add(kMargin + colW + kGap, r2Y, colW, rowH, BtnId::ViewPinSleep, "SLEEP", false);
      add(kMargin + (colW + kGap) * 2, r2Y, innerW - (colW + kGap) * 2, rowH, BtnId::ViewDelete, "DELETE", false);
      break;
    }

    case View::Folders: {
      const int totalRows = static_cast<int>(folders_.size()) + 1;  // +1 for Root "All Photos"
      const int listTop = kChromeH + 18;
      const int rowH = 66;
      const int rowStep = 76;
      const int base = folderPage_ * kFoldersPerPage;
      static constexpr BtnId kRowIds[kFoldersPerPage] = {
          BtnId::FolderRow0, BtnId::FolderRow1, BtnId::FolderRow2, BtnId::FolderRow3,
          BtnId::FolderRow4, BtnId::FolderRow5, BtnId::FolderRow6,
      };
      for (int i = 0; i < kFoldersPerPage; ++i) {
        if (base + i >= totalRows) break;
        add(kMargin, listTop + i * rowStep, sw - kMargin * 2, rowH, kRowIds[i], "", false);
      }
      if (totalRows > kFoldersPerPage) {
        const int footY = sh - kFooterH + 10;
        add(kMargin, footY, 96, 48, BtnId::FolderPrevPage, "< PREV", false);
        add(sw - kMargin - 96, footY, 96, 48, BtnId::FolderNextPage, "NEXT >", false);
      }
      break;
    }

    case View::Schedule: {
      const int top = kChromeH + 18;
      const int rowH = 66;
      const int step = 76;
      const int w = sw - kMargin * 2;
      add(kMargin, top + step * 0, w, rowH, BtnId::SchedFolder, "FOLDER", false);
      add(kMargin, top + step * 1, w, rowH, BtnId::SchedInterval, "INTERVAL", false);
      add(kMargin, top + step * 2, w, rowH, BtnId::SchedOrder, "ORDER", false);
      add(kMargin, top + step * 3, w, rowH, BtnId::SchedSleepRotate, "SLEEP ROTATE", false);
      add(kMargin, top + step * 4, w, rowH, BtnId::SchedAwakeSlideshow, "SLIDESHOW", false);
      add(kMargin, top + step * 5, w, rowH, BtnId::SchedOrientation, "ORIENTATION", false);
      add(kMargin, sh - 92, w, 66, BtnId::SchedStartFrame, "START PHOTO FRAME", true);
      break;
    }

    case View::Upload: {
      const int w = (sw - kMargin * 2 - kGap) / 2;
      const int y = sh - 90;
      add(kMargin, y, w, 64, BtnId::UploadDone, "DONE", false);
      add(kMargin + w + kGap, y, sw - kMargin - (kMargin + w + kGap), 64, BtnId::UploadViewNow, "VIEW PHOTOS", true);
      break;
    }

    case View::ConfirmDelete: {
      const int w = sw - kMargin * 2;
      add(kMargin, sh - 190, w, 66, BtnId::DeleteKeep, "KEEP", true);
      add(kMargin, sh - 106, w, 66, BtnId::DeleteConfirm, "DELETE", false);
      break;
    }

    case View::Notice: {
      add(kMargin, sh - 106, sw - kMargin * 2, 66, BtnId::NoticeOk, "OK", true);
      break;
    }
  }
}

PhotoFrameActivity::BtnId PhotoFrameActivity::hitTest(const int x, const int y) const {
  for (int i = 0; i < buttonCount_; ++i) {
    const HitBtn& b = buttons_[i];
    if (x >= b.x && x < b.x + b.w && y >= b.y && y < b.y + b.h) {
      return b.id;
    }
  }
  return BtnId::None;
}

// ============================================================================
// Input loop
// ============================================================================

void PhotoFrameActivity::loop() {
  if (waitingWifi_) return;

  if (view_ == View::Upload && server_.isRunning()) {
    server_.handleClient();
    std::string showFolder;
    std::string showFile;
    if (server_.takeShowRequested(showFolder, showFile)) {
      stopUploadServer();
      {
        RenderLock lock;
        photoframe::engine::loadConfig(config_);
        config_.folder = showFolder;
        config_.currentPhoto = showFile;
        refreshLibrary();
      }
      const int idx = photoframe::findPhotoIndex(photos_, showFile);
      openViewerAt(idx >= 0 ? idx : 0);
      return;
    }
    if (server_.changeCount() != lastServerChangeCount_) {
      lastServerChangeCount_ = server_.changeCount();
      requestUpdate();
    }
  }

  // Clear expired viewer toast.
  if (view_ == View::Viewer && !toastText_.empty() && millis() >= toastUntilMs_) {
    RenderLock lock;
    toastText_.clear();
    requestUpdate();
  }

  // Awake slideshow timer.
  if (view_ == View::Viewer && config_.awakeSlideshow && config_.intervalSeconds > 0 && photos_.size() > 1) {
    const unsigned long intervalMs = static_cast<unsigned long>(config_.intervalSeconds) * 1000UL;
    if (millis() - lastSlideAdvanceMs_ >= intervalMs) {
      stepPhoto(1);
      return;
    }
  }

  switch (view_) {
    case View::Gallery:
      handleGalleryInput();
      break;
    case View::Viewer:
      handleViewerInput();
      break;
    case View::Folders:
      handleFoldersInput();
      break;
    case View::Schedule:
      handleScheduleInput();
      break;
    case View::Upload:
      handleUploadInput();
      break;
    case View::ConfirmDelete:
      handleConfirmDeleteInput();
      break;
    case View::Notice:
      handleNoticeInput();
      break;
  }
}

void PhotoFrameActivity::handleButtonAction(const BtnId id) {
  switch (id) {
    case BtnId::None:
      return;
    case BtnId::OpenUpload:
      openUpload();
      return;
    case BtnId::OpenFolders: {
      RenderLock lock;
      photoframe::engine::listFolders(folders_);
      folderPage_ = 0;
      selectedFolderRow_ = 0;
      view_ = View::Folders;
      applyOrientationForView(View::Folders);
      buildLayout();
      requestUpdate();
      return;
    }
    case BtnId::OpenSchedule:
      selectedSchedRow_ = 0;
      setView(View::Schedule);
      return;
    case BtnId::PrevPage:
      if (galleryPageCount() > 1) {
        RenderLock lock;
        galleryPage_ = (galleryPage_ + galleryPageCount() - 1) % galleryPageCount();
        clampGalleryPage();
        buildLayout();
        requestUpdate();
      }
      return;
    case BtnId::NextPage:
      if (galleryPageCount() > 1) {
        RenderLock lock;
        galleryPage_ = (galleryPage_ + 1) % galleryPageCount();
        clampGalleryPage();
        buildLayout();
        requestUpdate();
      }
      return;
    case BtnId::Tile0:
    case BtnId::Tile1:
    case BtnId::Tile2:
    case BtnId::Tile3: {
      const int slot = static_cast<int>(id) - static_cast<int>(BtnId::Tile0);
      openViewerAt(galleryPage_ * kPerPage + slot);
      return;
    }
    case BtnId::ViewPrev:
      stepPhoto(-1);
      return;
    case BtnId::ViewNext:
      stepPhoto(1);
      return;
    case BtnId::ViewSlideshow: {
      RenderLock lock;
      config_.awakeSlideshow = !config_.awakeSlideshow;
      if (config_.awakeSlideshow && config_.intervalSeconds == 0) {
        config_.intervalSeconds = 300;
      }
      photoframe::engine::saveConfig(config_);
      lastSlideAdvanceMs_ = millis();
      toastText_ = config_.awakeSlideshow
                       ? (std::string("Slideshow ON (") + photoframe::intervalLabel(config_.intervalSeconds) + ")")
                       : "Slideshow paused";
      toastUntilMs_ = millis() + 2000;
      buildLayout();
      requestUpdate();
      return;
    }
    case BtnId::ViewRotate: {
      RenderLock lock;
      config_.orientation = photoframe::nextOrientation(config_.orientation);
      photoframe::engine::saveConfig(config_);
      applyOrientationForView(View::Viewer);
      toastText_ = std::string("View: ") + photoframe::orientationLabel(config_.orientation);
      toastUntilMs_ = millis() + 1800;
      buildLayout();
      requestUpdate();
      return;
    }
    case BtnId::ViewPinSleep:
      pinCurrentToSleep(/*showFeedback=*/true);
      return;
    case BtnId::ViewDelete: {
      RenderLock lock;
      deletePhotoIndex_ = viewerIndex_;
      deleteReturnView_ = View::Viewer;
      view_ = View::ConfirmDelete;
      applyOrientationForView(View::ConfirmDelete);
      buildLayout();
      requestUpdate();
      return;
    }
    case BtnId::FolderRow0:
    case BtnId::FolderRow1:
    case BtnId::FolderRow2:
    case BtnId::FolderRow3:
    case BtnId::FolderRow4:
    case BtnId::FolderRow5:
    case BtnId::FolderRow6: {
      const int row = folderPage_ * kFoldersPerPage + (static_cast<int>(id) - static_cast<int>(BtnId::FolderRow0));
      RenderLock lock;
      if (row == 0) {
        config_.folder.clear();
      } else if (row - 1 < static_cast<int>(folders_.size())) {
        config_.folder = folders_[static_cast<size_t>(row - 1)];
      }
      galleryPage_ = 0;
      photoframe::engine::saveConfig(config_);
      refreshLibrary();
      view_ = View::Gallery;
      applyOrientationForView(View::Gallery);
      buildLayout();
      requestUpdate();
      return;
    }
    case BtnId::FolderPrevPage:
      if (folderPage_ > 0) {
        RenderLock lock;
        --folderPage_;
        buildLayout();
        requestUpdate();
      }
      return;
    case BtnId::FolderNextPage: {
      const int total = static_cast<int>(folders_.size()) + 1;
      if ((folderPage_ + 1) * kFoldersPerPage < total) {
        RenderLock lock;
        ++folderPage_;
        buildLayout();
        requestUpdate();
      }
      return;
    }
    case BtnId::SchedFolder:
      handleButtonAction(BtnId::OpenFolders);
      return;
    case BtnId::SchedInterval: {
      RenderLock lock;
      config_.intervalSeconds = photoframe::nextInterval(config_.intervalSeconds);
      photoframe::engine::saveConfig(config_);
      requestUpdate();
      return;
    }
    case BtnId::SchedOrder: {
      RenderLock lock;
      config_.order = (config_.order == photoframe::Order::Sequential) ? photoframe::Order::Shuffle
                                                                       : photoframe::Order::Sequential;
      photoframe::engine::saveConfig(config_);
      requestUpdate();
      return;
    }
    case BtnId::SchedSleepRotate: {
      bool pinNow = false;
      {
        RenderLock lock;
        config_.sleepRotation = !config_.sleepRotation;
        if (config_.sleepRotation && config_.intervalSeconds == 0) {
          config_.intervalSeconds = 3600;
        }
        photoframe::engine::saveConfig(config_);
        pinNow = config_.sleepRotation;
      }
      if (pinNow) {
        photoframe::engine::applySleepSettings();
        if (!photos_.empty()) {
          const int idx = photoframe::findPhotoIndex(photos_, config_.currentPhoto);
          const int useIdx = idx >= 0 ? idx : 0;
          if (photoframe::isBmpFile(photos_[static_cast<size_t>(useIdx)])) {
            photoframe::engine::pinBmpToSleepScreen(
                photoframe::photoPath(config_.folder, photos_[static_cast<size_t>(useIdx)]), true);
          }
        }
      }
      requestUpdate();
      return;
    }
    case BtnId::SchedAwakeSlideshow: {
      RenderLock lock;
      config_.awakeSlideshow = !config_.awakeSlideshow;
      if (config_.awakeSlideshow && config_.intervalSeconds == 0) {
        config_.intervalSeconds = 300;
      }
      photoframe::engine::saveConfig(config_);
      requestUpdate();
      return;
    }
    case BtnId::SchedOrientation: {
      RenderLock lock;
      config_.orientation = photoframe::nextOrientation(config_.orientation);
      photoframe::engine::saveConfig(config_);
      requestUpdate();
      return;
    }
    case BtnId::SchedStartFrame:
      if (photos_.empty()) {
        showNotice("NO PHOTOS", "Add at least one photo first, then start the Photo Frame.", View::Gallery);
      } else {
        const int idx = photoframe::findPhotoIndex(photos_, config_.currentPhoto);
        openViewerAt(idx >= 0 ? idx : 0);
      }
      return;
    case BtnId::UploadDone:
      setView(View::Gallery);
      return;
    case BtnId::UploadViewNow: {
      const std::string lastFile = server_.lastUploadedFile();
      const std::string lastFolder = server_.lastUploadedFolder();
      stopUploadServer();
      {
        RenderLock lock;
        photoframe::engine::loadConfig(config_);
        if (!lastFile.empty()) {
          config_.folder = lastFolder;
          config_.currentPhoto = lastFile;
        }
        refreshLibrary();
      }
      if (!photos_.empty()) {
        const int idx = photoframe::findPhotoIndex(photos_, config_.currentPhoto);
        openViewerAt(idx >= 0 ? idx : 0);
      } else {
        setView(View::Gallery);
      }
      return;
    }
    case BtnId::DeleteKeep:
      setView(deleteReturnView_);
      return;
    case BtnId::DeleteConfirm:
      executeDelete();
      return;
    case BtnId::NoticeOk:
      setView(noticeReturnView_);
      return;
  }
}

void PhotoFrameActivity::handleGalleryInput() {
  if (mappedInput.wasReleased(MappedInputManager::Button::Back)) {
    shelf::leave(renderer, mappedInput);
    return;
  }

  int tx = 0, ty = 0;
  if (mappedInput.wasScreenLongPress(tx, ty) && surfaceRevealed()) {
    const BtnId id = hitTest(tx, ty);
    if (id >= BtnId::Tile0 && id <= BtnId::Tile3) {
      const int idx = galleryPage_ * kPerPage + (static_cast<int>(id) - static_cast<int>(BtnId::Tile0));
      if (idx < static_cast<int>(photos_.size())) {
        RenderLock lock;
        deletePhotoIndex_ = idx;
        deleteReturnView_ = View::Gallery;
        view_ = View::ConfirmDelete;
        applyOrientationForView(View::ConfirmDelete);
        buildLayout();
        requestUpdate();
      }
    }
    return;
  }

  if (mappedInput.wasScreenTapped(tx, ty) && surfaceRevealed()) {
    const BtnId id = hitTest(tx, ty);
    if (mappedInput.tapWasHeldLong() && id >= BtnId::Tile0 && id <= BtnId::Tile3) {
      const int idx = galleryPage_ * kPerPage + (static_cast<int>(id) - static_cast<int>(BtnId::Tile0));
      if (idx < static_cast<int>(photos_.size())) {
        RenderLock lock;
        deletePhotoIndex_ = idx;
        deleteReturnView_ = View::Gallery;
        view_ = View::ConfirmDelete;
        applyOrientationForView(View::ConfirmDelete);
        buildLayout();
        requestUpdate();
      }
      return;
    }
    handleButtonAction(id);
    return;
  }

  if (mappedInput.wasReleased(MappedInputManager::Button::Left)) {
    handleButtonAction(BtnId::PrevPage);
  } else if (mappedInput.wasReleased(MappedInputManager::Button::Right)) {
    handleButtonAction(BtnId::NextPage);
  } else if (mappedInput.wasReleased(MappedInputManager::Button::Up)) {
    if (!photos_.empty()) {
      RenderLock lock;
      const int onPage = std::min(kPerPage, static_cast<int>(photos_.size()) - galleryPage_ * kPerPage);
      if (onPage > 0) selectedTile_ = (selectedTile_ + onPage - 1) % onPage;
      requestUpdate();
    }
  } else if (mappedInput.wasReleased(MappedInputManager::Button::Down)) {
    if (!photos_.empty()) {
      RenderLock lock;
      const int onPage = std::min(kPerPage, static_cast<int>(photos_.size()) - galleryPage_ * kPerPage);
      if (onPage > 0) selectedTile_ = (selectedTile_ + 1) % onPage;
      requestUpdate();
    }
  } else if (mappedInput.wasReleased(MappedInputManager::Button::Confirm)) {
    if (photos_.empty()) {
      openUpload();
    } else {
      openViewerAt(galleryPage_ * kPerPage + selectedTile_);
    }
  }
}

void PhotoFrameActivity::handleViewerInput() {
  if (mappedInput.wasReleased(MappedInputManager::Button::Back)) {
    setView(View::Gallery);
    return;
  }
  if (mappedInput.wasReleased(MappedInputManager::Button::Left) ||
      mappedInput.wasReleased(MappedInputManager::Button::Up)) {
    stepPhoto(-1);
    return;
  }
  if (mappedInput.wasReleased(MappedInputManager::Button::Right) ||
      mappedInput.wasReleased(MappedInputManager::Button::Down)) {
    stepPhoto(1);
    return;
  }
  if (mappedInput.wasReleased(MappedInputManager::Button::Confirm)) {
    RenderLock lock;
    viewerOverlay_ = !viewerOverlay_;
    buildLayout();
    requestUpdate();
    return;
  }

  int tx = 0, ty = 0;
  if (mappedInput.wasScreenTapped(tx, ty) && surfaceRevealed()) {
    if (viewerOverlay_) {
      const BtnId id = hitTest(tx, ty);
      if (id != BtnId::None) {
        handleButtonAction(id);
        return;
      }
      // Tap outside overlay hides it cleanly.
      RenderLock lock;
      viewerOverlay_ = false;
      buildLayout();
      requestUpdate();
      return;
    }

    const int sw = renderer.getScreenWidth();
    if (tx < sw / 4) {
      stepPhoto(-1);
    } else if (tx > (sw * 3) / 4) {
      stepPhoto(1);
    } else {
      RenderLock lock;
      viewerOverlay_ = true;
      buildLayout();
      requestUpdate();
    }
  }
}

void PhotoFrameActivity::handleFoldersInput() {
  if (mappedInput.wasReleased(MappedInputManager::Button::Back)) {
    setView(View::Gallery);
    return;
  }
  int tx = 0, ty = 0;
  if (mappedInput.wasScreenTapped(tx, ty) && surfaceRevealed()) {
    handleButtonAction(hitTest(tx, ty));
    return;
  }
  const int total = static_cast<int>(folders_.size()) + 1;
  if (mappedInput.wasReleased(MappedInputManager::Button::Up)) {
    RenderLock lock;
    selectedFolderRow_ = (selectedFolderRow_ + total - 1) % total;
    folderPage_ = selectedFolderRow_ / kFoldersPerPage;
    buildLayout();
    requestUpdate();
  } else if (mappedInput.wasReleased(MappedInputManager::Button::Down)) {
    RenderLock lock;
    selectedFolderRow_ = (selectedFolderRow_ + 1) % total;
    folderPage_ = selectedFolderRow_ / kFoldersPerPage;
    buildLayout();
    requestUpdate();
  } else if (mappedInput.wasReleased(MappedInputManager::Button::Confirm)) {
    const int rowInPage = selectedFolderRow_ % kFoldersPerPage;
    handleButtonAction(static_cast<BtnId>(static_cast<int>(BtnId::FolderRow0) + rowInPage));
  }
}

void PhotoFrameActivity::handleScheduleInput() {
  if (mappedInput.wasReleased(MappedInputManager::Button::Back)) {
    setView(View::Gallery);
    return;
  }
  int tx = 0, ty = 0;
  if (mappedInput.wasScreenTapped(tx, ty) && surfaceRevealed()) {
    handleButtonAction(hitTest(tx, ty));
    return;
  }
  static constexpr BtnId kSchedIds[7] = {
      BtnId::SchedFolder,         BtnId::SchedInterval,    BtnId::SchedOrder,      BtnId::SchedSleepRotate,
      BtnId::SchedAwakeSlideshow, BtnId::SchedOrientation, BtnId::SchedStartFrame,
  };
  if (mappedInput.wasReleased(MappedInputManager::Button::Up)) {
    RenderLock lock;
    selectedSchedRow_ = (selectedSchedRow_ + 6) % 7;
    requestUpdate();
  } else if (mappedInput.wasReleased(MappedInputManager::Button::Down)) {
    RenderLock lock;
    selectedSchedRow_ = (selectedSchedRow_ + 1) % 7;
    requestUpdate();
  } else if (mappedInput.wasReleased(MappedInputManager::Button::Confirm)) {
    handleButtonAction(kSchedIds[selectedSchedRow_]);
  }
}

void PhotoFrameActivity::handleUploadInput() {
  if (mappedInput.wasReleased(MappedInputManager::Button::Back)) {
    setView(View::Gallery);
    return;
  }
  int tx = 0, ty = 0;
  if (mappedInput.wasScreenTapped(tx, ty) && surfaceRevealed()) {
    handleButtonAction(hitTest(tx, ty));
    return;
  }
  if (mappedInput.wasReleased(MappedInputManager::Button::Confirm)) {
    handleButtonAction(BtnId::UploadViewNow);
  }
}

void PhotoFrameActivity::handleConfirmDeleteInput() {
  if (mappedInput.wasReleased(MappedInputManager::Button::Back)) {
    setView(deleteReturnView_);
    return;
  }
  int tx = 0, ty = 0;
  if (mappedInput.wasScreenTapped(tx, ty) && surfaceRevealed()) {
    handleButtonAction(hitTest(tx, ty));
  }
}

void PhotoFrameActivity::handleNoticeInput() {
  if (mappedInput.wasReleased(MappedInputManager::Button::Back) ||
      mappedInput.wasReleased(MappedInputManager::Button::Confirm)) {
    setView(noticeReturnView_);
    return;
  }
  int tx = 0, ty = 0;
  if (mappedInput.wasScreenTapped(tx, ty) && surfaceRevealed()) {
    handleButtonAction(hitTest(tx, ty));
  }
}

// ============================================================================
// Rendering
// ============================================================================

void PhotoFrameActivity::render(RenderLock&&) {
  switch (view_) {
    case View::Gallery:
      renderGallery();
      break;
    case View::Viewer:
      renderViewer();
      break;
    case View::Folders:
      renderFolders();
      break;
    case View::Schedule:
      renderSchedule();
      break;
    case View::Upload:
      renderUpload();
      break;
    case View::ConfirmDelete:
      renderConfirmDelete();
      break;
    case View::Notice:
      renderNotice();
      break;
  }
}

void PhotoFrameActivity::drawHeader(const char* title, const char* rightText) const {
  const int sw = renderer.getScreenWidth();
  renderer.fillRect(0, 0, sw, kHeaderH, true);
  renderer.fillRect(0, kHeaderH + kHeaderRuleGap, sw, kHeaderRuleH, true);

  int rightW = 0;
  if (rightText && *rightText != '\0') {
    rightW = renderer.getTextWidth(toybox::kUiFontId, rightText);
  }
  const int availTitleW = sw - kMargin * 2 - (rightW > 0 ? (rightW + 20) : 0);
  const int titleFont =
      pickBestFont(renderer, title, availTitleW, toybox::kDisplayFontId, toybox::kUiFontId, toybox::kButtonFontId);
  drawLeftLabelInRect(renderer, titleFont, kMargin, 0, availTitleW, kHeaderH, title, false);

  if (rightW > 0) {
    drawRightLabelInRect(renderer, toybox::kUiFontId, sw - kMargin - rightW, 0, rightW, kHeaderH, rightText, false);
  }
}

void PhotoFrameActivity::drawButton(const HitBtn& b, const int fontId) const {
  if (b.filled) {
    renderer.fillRect(b.x, b.y, b.w, b.h, true);
    drawCenteredLabelInRect(renderer, fontId, b.x, b.y, b.w, b.h, b.label, false);
  } else {
    renderer.fillRect(b.x, b.y, b.w, b.h, false);
    renderer.drawRect(b.x, b.y, b.w, b.h, 2, true);
    drawCenteredLabelInRect(renderer, fontId, b.x, b.y, b.w, b.h, b.label, true);
  }
}

void PhotoFrameActivity::renderGallery() {
  ensureThumbsForPage();
  const int sw = renderer.getScreenWidth();
  const int sh = renderer.getScreenHeight();
  renderer.clearScreen();

  char countBuf[16] = "";
  if (!photos_.empty()) {
    std::snprintf(countBuf, sizeof(countBuf), "%u", static_cast<unsigned>(photos_.size()));
  }
  drawHeader("PHOTO FRAME", countBuf);

  // Action bar buttons (first 3 entries in buttons_).
  for (int i = 0; i < buttonCount_; ++i) {
    const HitBtn& b = buttons_[i];
    if (b.id == BtnId::OpenUpload || b.id == BtnId::OpenFolders || b.id == BtnId::OpenSchedule) {
      drawButton(b, toybox::kButtonFontId);
    }
  }

  if (photos_.empty()) {
    const int headY = kChromeH + kActionBarH + 86;
    const int headFont =
        pickBestFont(renderer, "NO PHOTOS YET", sw - kMargin * 2, toybox::kDisplayFontId, toybox::kUiFontId);
    drawCenteredLabelInRect(renderer, headFont, kMargin, headY, sw - kMargin * 2, 48, "NO PHOTOS YET", true);

    const std::string folderLine = std::string("Folder: ") + activeFolderLabel();
    drawCenteredLabelInRect(renderer, toybox::kReadingBoldSmallFontId, kMargin, headY + 62, sw - kMargin * 2, 34,
                            folderLine.c_str(), true);

    drawCenteredLabelInRect(renderer, toybox::kReadingSmallFontId, kMargin, headY + 114, sw - kMargin * 2, 30,
                            "Scan a QR code to send", true);
    drawCenteredLabelInRect(renderer, toybox::kReadingSmallFontId, kMargin, headY + 148, sw - kMargin * 2, 30,
                            "photos from your phone.", true);

    for (int i = 0; i < buttonCount_; ++i) {
      if (buttons_[i].id == BtnId::OpenUpload && buttons_[i].y > kChromeH + kActionBarH + kGap * 2) {
        drawButton(buttons_[i], toybox::kButtonFontId);
      }
    }
    renderer.displayBuffer(HalDisplay::FAST_REFRESH);
    return;
  }

  // Draw the 2x2 thumbnail grid.
  const int base = galleryPage_ * kPerPage;
  for (int i = 0; i < buttonCount_; ++i) {
    const HitBtn& b = buttons_[i];
    if (b.id < BtnId::Tile0 || b.id > BtnId::Tile3) continue;
    const int slot = static_cast<int>(b.id) - static_cast<int>(BtnId::Tile0);
    const int idx = base + slot;
    if (idx >= static_cast<int>(photos_.size())) continue;

    const std::string& name = photos_[static_cast<size_t>(idx)];
    const bool isActive = (name == config_.currentPhoto);
    const bool isFocused = (slot == selectedTile_);

    renderer.fillRect(b.x, b.y, b.w, b.h, false);
    renderer.drawRect(b.x, b.y, b.w, b.h, isActive ? 4 : (isFocused ? 2 : 1), true);

    const int imgAreaX = b.x + 6;
    const int imgAreaY = b.y + 6;
    const int imgAreaW = b.w - 12;
    const int imgAreaH = b.h - kTileCapH - 10;

    const Thumb& th = thumbs_[slot];
    if (th.ok && !th.bits.empty()) {
      const int drawX = imgAreaX + std::max(0, (imgAreaW - th.w) / 2);
      const int drawY = imgAreaY + std::max(0, (imgAreaH - th.h) / 2);
      const int rowBytes = (th.w + 7) / 8;
      for (int y = 0; y < th.h; ++y) {
        const uint8_t* row = th.bits.data() + static_cast<size_t>(y) * static_cast<size_t>(rowBytes);
        for (int x = 0; x < th.w; ++x) {
          if ((row[x >> 3] & (0x80 >> (x & 7))) != 0) {
            renderer.drawPixel(drawX + x, drawY + y, true);
          }
        }
      }
    } else {
      drawCenteredLabelInRect(renderer, toybox::kReadingSmallFontId, imgAreaX, imgAreaY, imgAreaW, imgAreaH,
                              photoframe::displayName(name).c_str(), true);
    }

    // Caption band at bottom of tile
    const int capY = b.y + b.h - kTileCapH;
    if (isActive) {
      renderer.fillRect(b.x, capY, b.w, kTileCapH, true);
      drawCenteredLabelInRect(renderer, toybox::kReadingSmallFontId, b.x + 4, capY, b.w - 8, kTileCapH,
                              photoframe::displayName(name).c_str(), false);
    } else {
      drawCenteredLabelInRect(renderer, toybox::kReadingSmallFontId, b.x + 4, capY, b.w - 8, kTileCapH,
                              photoframe::displayName(name).c_str(), true);
    }
  }

  // Footer paging & schedule hint
  const int footY = sh - kFooterH;
  renderer.drawLine(kMargin, footY, sw - kMargin, footY, true);
  for (int i = 0; i < buttonCount_; ++i) {
    if (buttons_[i].id == BtnId::PrevPage || buttons_[i].id == BtnId::NextPage) {
      drawButton(buttons_[i], toybox::kButtonFontId);
    }
  }

  const int centerX = galleryPageCount() > 1 ? (kMargin + 72) : kMargin;
  const int centerW = galleryPageCount() > 1 ? (sw - (kMargin + 72) * 2) : (sw - kMargin * 2);
  if (galleryPageCount() > 1) {
    char pageBuf[24];
    std::snprintf(pageBuf, sizeof(pageBuf), "%d / %d", galleryPage_ + 1, galleryPageCount());
    drawCenteredLabelInRect(renderer, toybox::kReadingBoldSmallFontId, centerX, footY + 6, centerW, 28, pageBuf, true);
    const std::string summary = scheduleSummary();
    drawCenteredLabelInRect(renderer, toybox::kReadingSmallFontId, centerX, footY + 36, centerW, 26, summary.c_str(),
                            true);
  } else {
    const std::string summary = scheduleSummary();
    drawCenteredLabelInRect(renderer, toybox::kReadingSmallFontId, centerX, footY + 18, centerW, 32, summary.c_str(),
                            true);
  }

  renderer.displayBuffer(HalDisplay::FAST_REFRESH);
}

void PhotoFrameActivity::drawViewerOverlay() {
  const int sw = renderer.getScreenWidth();
  const int sh = renderer.getScreenHeight();

  if (!toastText_.empty()) {
    const int tw = std::min(sw - 32, renderer.getTextWidth(toybox::kReadingBoldSmallFontId, toastText_.c_str()) + 36);
    const int tx = (sw - tw) / 2;
    const int ty = 14;
    renderer.fillRect(tx, ty, tw, 44, true);
    drawCenteredLabelInRect(renderer, toybox::kReadingBoldSmallFontId, tx, ty, tw, 44, toastText_.c_str(), false);
  }

  if (!viewerOverlay_) return;

  // Top photo info pill
  char topBuf[64];
  const std::string label =
      (viewerIndex_ >= 0 && viewerIndex_ < static_cast<int>(photos_.size()))
          ? photoframe::displayName(photos_[static_cast<size_t>(viewerIndex_)])
          : std::string();
  std::snprintf(topBuf, sizeof(topBuf), "%d / %u   %s", viewerIndex_ + 1, static_cast<unsigned>(photos_.size()),
                label.c_str());
  renderer.fillRect(0, 0, sw, 48, true);
  drawCenteredLabelInRect(renderer, toybox::kReadingBoldSmallFontId, kMargin, 0, sw - kMargin * 2, 48, topBuf, false);

  // Bottom control bar
  const int barH = 132;
  const int barY = sh - barH - 10;
  renderer.fillRect(kMargin - 6, barY, sw - (kMargin - 6) * 2, barH, false);
  renderer.drawRect(kMargin - 6, barY, sw - (kMargin - 6) * 2, barH, 3, true);

  for (int i = 0; i < buttonCount_; ++i) {
    drawButton(buttons_[i], toybox::kButtonFontId);
  }
}

bool PhotoFrameActivity::renderViewerBmp(const std::string& fullPath) {
  const FontCacheManager* fonts = renderer.getFontCacheManager();
  if (fonts != nullptr && fonts->isScanning()) return false;

  HalFile file;
  if (!Storage.openFileForRead("PFRAME", fullPath, file)) return false;

  const bool useOrigThresholds =
      renderer.grayscaleCapabilities(activeGrayscaleMode(renderer)).supported() &&
      display.getController() == HalDisplay::Controller::SSD1677;
  Bitmap bitmap(file, /*dithering=*/true, useOrigThresholds);
  if (bitmap.parseHeaders() != BmpReaderError::Ok) return false;

  const int pageW = renderer.getScreenWidth();
  const int pageH = renderer.getScreenHeight();
  int x = 0;
  int y = 0;
  if (bitmap.getWidth() > pageW || bitmap.getHeight() > pageH) {
    const float ratio = static_cast<float>(bitmap.getWidth()) / static_cast<float>(bitmap.getHeight());
    const float screenRatio = static_cast<float>(pageW) / static_cast<float>(pageH);
    if (ratio > screenRatio) {
      x = 0;
      y = static_cast<int>(std::round((static_cast<float>(pageH) - static_cast<float>(pageW) / ratio) / 2.0f));
    } else {
      x = static_cast<int>(std::round((static_cast<float>(pageW) - static_cast<float>(pageH) * ratio) / 2.0f));
      y = 0;
    }
  } else {
    x = (pageW - bitmap.getWidth()) / 2;
    y = (pageH - bitmap.getHeight()) / 2;
  }

  renderer.clearScreen();
  if (!renderer.drawBitmap(bitmap, x, y, pageW, pageH, 0.0f, 0.0f)) return false;
  drawViewerOverlay();

  if (!bitmap.hasGreyscale()) {
    renderer.displayBuffer(HalDisplay::HALF_REFRESH);
    return true;
  }

  const HalDisplay::GrayscaleMode grayMode = activeGrayscaleMode(renderer);
  const bool absolute = renderer.grayscaleCapabilities(grayMode).supported();
  if (absolute) {
    if (!renderer.displayGrayscaleBase(grayMode)) {
      renderer.displayBuffer(HalDisplay::HALF_REFRESH);
      return true;
    }
  } else {
    renderer.displayGrayscaleBase(HalDisplay::HALF_REFRESH);
  }

  bool planesReady = true;
  for (const auto mode : {GfxRenderer::GRAYSCALE_LSB, GfxRenderer::GRAYSCALE_MSB}) {
    if (bitmap.rewindToData() != BmpReaderError::Ok) {
      planesReady = false;
      break;
    }
    renderer.clearScreen(absolute ? 0xFF : 0x00);
    renderer.setRenderMode(mode);
    if (!renderer.drawBitmap(bitmap, x, y, pageW, pageH, 0.0f, 0.0f)) {
      planesReady = false;
      break;
    }
    drawViewerOverlay();
    if (mode == GfxRenderer::GRAYSCALE_LSB) {
      renderer.copyGrayscaleLsbBuffers();
    } else {
      renderer.copyGrayscaleMsbBuffers();
    }
  }
  if (planesReady) {
    renderer.displayGrayBuffer();
  }
  renderer.setRenderMode(GfxRenderer::BW);
  if (!absolute) {
    renderer.clearScreen();
    if (bitmap.rewindToData() == BmpReaderError::Ok) {
      renderer.drawBitmap(bitmap, x, y, pageW, pageH, 0.0f, 0.0f);
    }
    drawViewerOverlay();
    renderer.cleanupGrayscaleWithFrameBuffer();
  }
  return true;
}

bool PhotoFrameActivity::renderViewerJpgPng(const std::string& fullPath, const bool isJpeg) {
  JpegToFramebufferConverter jpegDec;
  PngToFramebufferConverter pngDec;
  ImageToFramebufferDecoder& dec =
      isJpeg ? static_cast<ImageToFramebufferDecoder&>(jpegDec) : static_cast<ImageToFramebufferDecoder&>(pngDec);

  ImageDimensions dims;
  if (!dec.getDimensions(fullPath, dims) || dims.width <= 0 || dims.height <= 0) return false;

  const int pageW = renderer.getScreenWidth();
  const int pageH = renderer.getScreenHeight();
  const float scale = std::min({static_cast<float>(pageW) / dims.width, static_cast<float>(pageH) / dims.height, 1.0f});
  const int w = std::max(1, std::min(pageW, static_cast<int>(dims.width * scale)));
  const int h = std::max(1, std::min(pageH, static_cast<int>(dims.height * scale)));
  RenderConfig cfg{(pageW - w) / 2, (pageH - h) / 2, w, h};
  cfg.useExactDimensions = true;

  renderer.clearScreen();
  if (!dec.decodeToFramebuffer(fullPath, renderer, cfg)) return false;
  drawViewerOverlay();

  if (!isJpeg) {
    renderer.displayBuffer(HalDisplay::HALF_REFRESH);
    return true;
  }

  const HalDisplay::GrayscaleMode grayMode = activeGrayscaleMode(renderer);
  const bool absolute = renderer.grayscaleCapabilities(grayMode).supported();
  if (absolute) {
    if (!renderer.displayGrayscaleBase(grayMode)) {
      renderer.displayBuffer(HalDisplay::HALF_REFRESH);
      return true;
    }
  } else {
    renderer.displayGrayscaleBase(HalDisplay::HALF_REFRESH);
  }

  bool ready = true;
  for (const auto mode : {GfxRenderer::GRAYSCALE_LSB, GfxRenderer::GRAYSCALE_MSB}) {
    renderer.clearScreen(absolute ? 0xFF : 0x00);
    renderer.setRenderMode(mode);
    if (!dec.decodeToFramebuffer(fullPath, renderer, cfg)) {
      ready = false;
      break;
    }
    drawViewerOverlay();
    if (mode == GfxRenderer::GRAYSCALE_LSB) {
      renderer.copyGrayscaleLsbBuffers();
    } else {
      renderer.copyGrayscaleMsbBuffers();
    }
  }
  if (ready) renderer.displayGrayBuffer();
  renderer.setRenderMode(GfxRenderer::BW);
  if (!absolute) {
    renderer.clearScreen();
    dec.decodeToFramebuffer(fullPath, renderer, cfg);
    drawViewerOverlay();
    renderer.cleanupGrayscaleWithFrameBuffer();
  }
  return true;
}

void PhotoFrameActivity::renderViewer() {
  if (photos_.empty() || viewerIndex_ < 0 || viewerIndex_ >= static_cast<int>(photos_.size())) {
    renderer.clearScreen();
    drawHeader("PHOTO FRAME", "");
    renderer.drawCenteredText(toybox::kUiFontId, renderer.getScreenHeight() / 2, "No photos found", true);
    renderer.displayBuffer(HalDisplay::FAST_REFRESH);
    return;
  }

  const std::string& name = photos_[static_cast<size_t>(viewerIndex_)];
  const std::string fullPath = photoframe::photoPath(config_.folder, name);

  bool ok = false;
  if (photoframe::isBmpFile(name)) {
    ok = renderViewerBmp(fullPath);
  } else {
    const bool isJpg = name.size() >= 4 && (name.back() == 'g' || name.back() == 'G') &&
                       (name[name.size() - 2] == 'p' || name[name.size() - 2] == 'P' ||
                        name[name.size() - 2] == 'e' || name[name.size() - 2] == 'E');
    ok = renderViewerJpgPng(fullPath, isJpg);
  }

  if (!ok) {
    renderer.clearScreen();
    drawHeader("PHOTO FRAME", "");
    renderer.drawCenteredText(toybox::kUiFontId, renderer.getScreenHeight() / 2 - 20, "Could not open image", true);
    renderer.drawCenteredText(toybox::kReadingFontId, renderer.getScreenHeight() / 2 + 20, name.c_str(), true);
    drawViewerOverlay();
    renderer.displayBuffer(HalDisplay::HALF_REFRESH);
  }
}

void PhotoFrameActivity::renderFolders() {
  const int sw = renderer.getScreenWidth();
  const int sh = renderer.getScreenHeight();
  renderer.clearScreen();
  drawHeader("FOLDERS", "");

  const int base = folderPage_ * kFoldersPerPage;
  for (int i = 0; i < buttonCount_; ++i) {
    const HitBtn& b = buttons_[i];
    if (b.id == BtnId::FolderPrevPage || b.id == BtnId::FolderNextPage) {
      drawButton(b, toybox::kButtonFontId);
      continue;
    }
    if (b.id < BtnId::FolderRow0 || b.id > BtnId::FolderRow6) continue;
    const int row = base + (static_cast<int>(b.id) - static_cast<int>(BtnId::FolderRow0));
    const bool isRoot = (row == 0);
    const std::string folderName = isRoot ? "" : folders_[static_cast<size_t>(row - 1)];
    const bool active = (folderName == config_.folder);
    const bool focused = (row == selectedFolderRow_);

    renderer.fillRect(b.x, b.y, b.w, b.h, active);
    renderer.drawRect(b.x, b.y, b.w, b.h, focused ? 3 : 2, true);

    std::vector<std::string> countVec;
    photoframe::engine::listPhotos(folderName, countVec, false);
    char cntBuf[24];
    const unsigned cnt = static_cast<unsigned>(countVec.size());
    std::snprintf(cntBuf, sizeof(cntBuf), "%u photo%s", cnt, cnt == 1 ? "" : "s");
    const int cntW = renderer.getTextWidth(toybox::kReadingSmallFontId, cntBuf);

    const std::string title = isRoot ? "All Photos" : folderName;
    const int pad = 16;
    const int gap = 16;
    const int titleMaxW = std::max(40, b.w - pad * 2 - cntW - gap);
    drawLeftLabelInRect(renderer, toybox::kReadingBoldSmallFontId, b.x + pad, b.y, titleMaxW, b.h, title.c_str(),
                        !active);
    drawRightLabelInRect(renderer, toybox::kReadingSmallFontId, b.x + b.w - pad - cntW, b.y, cntW, b.h, cntBuf,
                         !active);
  }

  drawCenteredLabelInRect(renderer, toybox::kReadingSmallFontId, kMargin, sh - 56, sw - kMargin * 2, 32,
                          "Add folders from the phone page", true);
  renderer.displayBuffer(HalDisplay::FAST_REFRESH);
}

void PhotoFrameActivity::renderSchedule() {
  const int sw = renderer.getScreenWidth();
  renderer.clearScreen();
  drawHeader("SCHEDULE", "");

  auto drawRow = [&](const int rowIdx, const BtnId id, const char* key, const std::string& val) {
    for (int i = 0; i < buttonCount_; ++i) {
      const HitBtn& b = buttons_[i];
      if (b.id != id) continue;
      const bool focused = (rowIdx == selectedSchedRow_);
      renderer.fillRect(b.x, b.y, b.w, b.h, false);
      renderer.drawRect(b.x, b.y, b.w, b.h, focused ? 4 : 2, true);

      const int pad = 16;
      const int gap = 16;
      const int valW = std::min(b.w / 2, renderer.getTextWidth(toybox::kReadingSmallFontId, val.c_str()));
      const int keyMaxW = std::max(60, b.w - pad * 2 - valW - gap);
      drawLeftLabelInRect(renderer, toybox::kReadingBoldSmallFontId, b.x + pad, b.y, keyMaxW, b.h, key, true);
      drawRightLabelInRect(renderer, toybox::kReadingSmallFontId, b.x + b.w - pad - valW, b.y, valW, b.h, val.c_str(),
                           true);
    }
  };

  drawRow(0, BtnId::SchedFolder, "Folder", activeFolderLabel());
  drawRow(1, BtnId::SchedInterval, "Interval", photoframe::intervalLabel(config_.intervalSeconds));
  drawRow(2, BtnId::SchedOrder, "Order", photoframe::orderLabel(config_.order));
  drawRow(3, BtnId::SchedSleepRotate, "Sleep Rotate", config_.sleepRotation ? "ON" : "OFF");
  drawRow(4, BtnId::SchedAwakeSlideshow, "Slideshow", config_.awakeSlideshow ? "ON" : "OFF");
  drawRow(5, BtnId::SchedOrientation, "Orientation", photoframe::orientationLabel(config_.orientation));

  drawCenteredLabelInRect(renderer, toybox::kReadingSmallFontId, kMargin, kChromeH + 18 + 76 * 6 + 10, sw - kMargin * 2,
                          30, "Tap any row to change", true);

  for (int i = 0; i < buttonCount_; ++i) {
    if (buttons_[i].id == BtnId::SchedStartFrame) {
      drawButton(buttons_[i], toybox::kButtonFontId);
    }
  }
  renderer.displayBuffer(HalDisplay::FAST_REFRESH);
}

void PhotoFrameActivity::renderUpload() {
  const int sw = renderer.getScreenWidth();
  renderer.clearScreen();
  drawHeader("ADD PHOTOS", "");

  const int headY = kChromeH + 22;
  const int headFont =
      pickBestFont(renderer, "SCAN THIS CODE", sw - kMargin * 2, toybox::kDisplayFontId, toybox::kUiFontId);
  drawCenteredLabelInRect(renderer, headFont, kMargin, headY, sw - kMargin * 2, 46, "SCAN THIS CODE", true);

  const int qrSide = 236;
  const int qrX = (sw - qrSide) / 2;
  const int qrY = headY + 66;
  renderer.drawRect(qrX - 8, qrY - 8, qrSide + 16, qrSide + 16, 2, true);
  QrUtils::drawQrCode(renderer, Rect{qrX, qrY, qrSide, qrSide}, server_.qrUrl());

  const int urlY = qrY + qrSide + 30;
  const std::string primaryUrl = stripHttpScheme(server_.displayUrl());
  const int urlFont = pickBestFont(renderer, primaryUrl.c_str(), sw - kMargin * 2, toybox::kReadingBoldSmallFontId,
                                   toybox::kReadingSmallFontId);
  drawCenteredLabelInRect(renderer, urlFont, kMargin, urlY, sw - kMargin * 2, 34, primaryUrl.c_str(), true);

  if (!server_.fallbackUrl().empty()) {
    const std::string ipUrl = stripHttpScheme(server_.fallbackUrl());
    drawCenteredLabelInRect(renderer, toybox::kReadingSmallFontId, kMargin, urlY + 40, sw - kMargin * 2, 30,
                            ipUrl.c_str(), true);
  }

  const int infoY = urlY + 96;
  if (server_.uploadedCount() > 0) {
    char statBuf[48];
    std::snprintf(statBuf, sizeof(statBuf), "%lu photo%s received",
                  static_cast<unsigned long>(server_.uploadedCount()), server_.uploadedCount() == 1 ? "" : "s");
    drawCenteredLabelInRect(renderer, toybox::kReadingBoldSmallFontId, kMargin, infoY, sw - kMargin * 2, 36, statBuf,
                            true);
  } else {
    drawCenteredLabelInRect(renderer, toybox::kReadingSmallFontId, kMargin, infoY, sw - kMargin * 2, 32,
                            "Connect phone to the same Wi-Fi.", true);
  }

  for (int i = 0; i < buttonCount_; ++i) {
    drawButton(buttons_[i], toybox::kButtonFontId);
  }
  renderer.displayBuffer(HalDisplay::FAST_REFRESH);
}

void PhotoFrameActivity::renderConfirmDelete() {
  const int sw = renderer.getScreenWidth();
  renderer.clearScreen();
  drawHeader("DELETE PHOTO", "");

  const std::string name =
      (deletePhotoIndex_ >= 0 && deletePhotoIndex_ < static_cast<int>(photos_.size()))
          ? photoframe::displayName(photos_[static_cast<size_t>(deletePhotoIndex_)])
          : std::string("this photo");
  const std::string headline = "Delete " + name + "?";
  const int headFont = pickBestFont(renderer, headline.c_str(), sw - kMargin * 2, toybox::kDisplayFontId,
                                    toybox::kUiFontId, toybox::kReadingBoldSmallFontId);
  drawCenteredLabelInRect(renderer, headFont, kMargin, kChromeH + 96, sw - kMargin * 2, 48, headline.c_str(), true);
  drawCenteredLabelInRect(renderer, toybox::kReadingSmallFontId, kMargin, kChromeH + 168, sw - kMargin * 2, 34,
                          "Removes this photo from SD.", true);

  for (int i = 0; i < buttonCount_; ++i) {
    drawButton(buttons_[i], toybox::kButtonFontId);
  }
  renderer.displayBuffer(HalDisplay::FAST_REFRESH);
}

void PhotoFrameActivity::renderNotice() {
  const int sw = renderer.getScreenWidth();
  renderer.clearScreen();
  drawHeader(noticeTitle_.c_str(), "");
  UITheme::drawCenteredWrappedText(renderer, Rect{kMargin * 2, kChromeH + 88, sw - kMargin * 4, 280},
                                   toybox::kReadingSmallFontId, noticeBody_.c_str(), 8);
  for (int i = 0; i < buttonCount_; ++i) {
    drawButton(buttons_[i], toybox::kButtonFontId);
  }
  renderer.displayBuffer(HalDisplay::FAST_REFRESH);
}
