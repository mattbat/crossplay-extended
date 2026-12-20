#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "../../activities/Activity.h"
#include "PhotoFrameCore.h"
#include "PhotoFrameServer.h"

// Native custom Photo Frame app for the Seeed reTerminal Sticky.
//
// Features:
//  - Browse photos in /photos and subfolders with a 2x2 thumbnail gallery
//  - Full-screen 4-level grayscale viewer with manual Prev/Next, Rotate, Pin Sleep, Delete
//  - Live awake slideshow (prevents auto-sleep while open) AND silent deep-sleep
//    timer rotation (via PhotoFrameEngine + main.cpp)
//  - Built-in local Wi-Fi QR phone uploader supporting batch uploads, Portrait &
//    Landscape framing, 4-level grayscale / 1-bit dithering, and folder management

class PhotoFrameActivity final : public Activity {
 public:
  PhotoFrameActivity(GfxRenderer& renderer, MappedInputManager& mappedInput)
      : Activity("PhotoFrame", renderer, mappedInput) {}
  ~PhotoFrameActivity() override;

  static std::unique_ptr<Activity> create(GfxRenderer& renderer, MappedInputManager& mappedInput);

  void onEnter() override;
  void onExit() override;
  void loop() override;
  void render(RenderLock&&) override;
  bool preventAutoSleep() override;
  bool skipLoopDelay() override;
  uint32_t surfaceMeaning() const override;

 private:
  enum class View : uint8_t {
    Gallery = 0,
    Viewer = 1,
    Folders = 2,
    Schedule = 3,
    Upload = 4,
    ConfirmDelete = 5,
    Notice = 6,
  };

  enum class BtnId : uint8_t {
    None = 0,
    OpenUpload,
    OpenFolders,
    OpenSchedule,
    PrevPage,
    NextPage,
    Tile0,
    Tile1,
    Tile2,
    Tile3,
    // Viewer overlay
    ViewPrev,
    ViewNext,
    ViewSlideshow,
    ViewRotate,
    ViewPinSleep,
    ViewDelete,
    // Folders list (up to 7 rows per page + paging)
    FolderRow0,
    FolderRow1,
    FolderRow2,
    FolderRow3,
    FolderRow4,
    FolderRow5,
    FolderRow6,
    FolderPrevPage,
    FolderNextPage,
    // Schedule rows
    SchedFolder,
    SchedInterval,
    SchedOrder,
    SchedSleepRotate,
    SchedAwakeSlideshow,
    SchedOrientation,
    SchedStartFrame,
    // Upload view
    UploadDone,
    UploadViewNow,
    // Confirm delete
    DeleteKeep,
    DeleteConfirm,
    // Notice
    NoticeOk,
  };

  struct HitBtn {
    int x = 0;
    int y = 0;
    int w = 0;
    int h = 0;
    BtnId id = BtnId::None;
    const char* label = "";
    bool filled = false;
  };

  struct Thumb {
    int16_t w = 0;
    int16_t h = 0;
    int16_t ox = 0;
    int16_t oy = 0;
    std::vector<uint8_t> bits;  // packed 1-bit MSB-first, (w+7)/8 bytes per row
    bool ok = false;
  };

  static constexpr int kPerPage = 4;
  static constexpr int kFoldersPerPage = 7;
  static constexpr int kMaxButtons = 20;

  // Library & thumbnail management
  void refreshLibrary();
  void invalidateThumbs();
  void ensureThumbsForPage();
  Thumb loadOrDecodeThumb(const std::string& filename, int16_t cellW, int16_t cellH) const;
  Thumb decodeBmpThumb(const std::string& path, int16_t cellW, int16_t cellH) const;
  int galleryPageCount() const;
  void clampGalleryPage();

  // Navigation & actions
  void setView(View next);
  void applyOrientationForView(View v);
  void openViewerAt(int photoIndex);
  void stepPhoto(int delta);
  void openUpload();
  void startUploadServer();
  void stopUploadServer();
  void showNotice(const char* title, const char* body, View returnView);
  void pinCurrentToSleep(bool showFeedback);
  void executeDelete();
  void handleButtonAction(BtnId id);
  void handleGalleryInput();
  void handleViewerInput();
  void handleFoldersInput();
  void handleScheduleInput();
  void handleUploadInput();
  void handleConfirmDeleteInput();
  void handleNoticeInput();

  // Shared geometry & drawing
  void buildLayout();
  BtnId hitTest(int x, int y) const;
  void drawHeader(const char* title, const char* rightText) const;
  void drawButton(const HitBtn& b, int fontId) const;
  void renderGallery();
  void renderViewer();
  bool renderViewerBmp(const std::string& fullPath);
  bool renderViewerJpgPng(const std::string& fullPath, bool isJpeg);
  void drawViewerOverlay();
  void renderFolders();
  void renderSchedule();
  void renderUpload();
  void renderConfirmDelete();
  void renderNotice();
  std::string scheduleSummary() const;
  std::string activeFolderLabel() const;

  View view_ = View::Gallery;
  View noticeReturnView_ = View::Gallery;
  View deleteReturnView_ = View::Gallery;

  photoframe::Config config_;
  std::vector<std::string> folders_;
  std::vector<std::string> photos_;

  int galleryPage_ = 0;
  int selectedTile_ = 0;
  int folderPage_ = 0;
  int selectedFolderRow_ = 0;
  int selectedSchedRow_ = 0;

  int viewerIndex_ = 0;
  bool viewerOverlay_ = false;
  unsigned long lastSlideAdvanceMs_ = 0;
  std::string toastText_;
  unsigned long toastUntilMs_ = 0;

  int deletePhotoIndex_ = -1;
  std::string noticeTitle_;
  std::string noticeBody_;

  // Thumbnail cache for the currently visible gallery page.
  int cachedThumbPage_ = -1;
  std::string cachedThumbFolder_;
  Thumb thumbs_[kPerPage];

  // Upload server state
  photoframe::PhotoFrameServer server_;
  uint32_t lastServerChangeCount_ = 0;
  bool waitingWifi_ = false;

  // Shared hit-test table rebuilt in buildLayout() for the current view.
  HitBtn buttons_[kMaxButtons] = {};
  int buttonCount_ = 0;
};
