#pragma once

// Native custom Tempest Weather Display app for the Seeed reTerminal Sticky.
//
// Features:
//  - Faithful 800x480 landscape 4-level grayscale port of the Tempest e-ink
//    display: Live screen (with 24h measured+forecast chart or full-width
//    Lightning/Rain/UV alert band), Overnight summary, Charge me, and Error
//  - 2-bit antialiased Atkinson Hyperlegible typography
//  - Local Wi-Fi QR phone setup page for token, station ID, label, timezone,
//    update interval, quiet hours, and orientation (plus /.crosspoint/tempest.cfg)
//  - Interactive live display with tap overlay controls + Awake desk auto-refresh
//  - Optional unattended deep-sleep timer mode (via TempestEngine + main.cpp)

#include <cstdint>
#include <memory>
#include <string>

#include "../../activities/Activity.h"
#include "TempestCore.h"
#include "TempestData.h"
#include "TempestGfx.h"
#include "TempestServer.h"

class TempestActivity final : public Activity {
 public:
  TempestActivity(GfxRenderer& renderer, MappedInputManager& mappedInput)
      : Activity("Tempest", renderer, mappedInput) {}
  ~TempestActivity() override;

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
    Display = 0,
    Setup = 1,
    Notice = 2,
  };

  enum class DisplayMode : uint8_t {
    Auto = 0,
    Live = 1,
    Overnight = 2,
  };

  enum class BtnId : uint8_t {
    None = 0,
    SetupCta,
    Refresh,
    ToggleMode,
    ToggleSleep,
    Rotate,
    ToggleAwake,
    OpenSetup,
    SetupDone,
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

  enum class PendingNet : uint8_t { None = 0, Refresh, Setup };
  enum class Interrupt : uint8_t { None = 0, Back, Home, HomeKey };

  static constexpr int kMaxButtons = 10;

  void applyOrientationForView(View v);
  void setView(View next);
  void buildLayout();
  BtnId hitTest(int x, int y) const;
  void showNotice(const char* title, const char* body, View returnView);

  void ensureWifiFor(PendingNet what);
  void startSetupServer();
  void stopSetupServer();
  void runFetch();
  bool pollDuringRequest();
  void pinCurrentToSleep(bool showToast);
  void scheduleNextAwakeRefresh();
  bool effectiveIsOvernight(int64_t now, tempest::OvernightTitles& titlesOut) const;

  void handleButtonAction(BtnId id);
  void handleDisplayInput();
  void handleSetupInput();
  void handleNoticeInput();

  void renderDisplay();
  void renderSetup();
  void renderNotice();
  void blitCanvasGrayscale(const tempest::TempestGfx& g, bool drawOverlayAndToast);
  void drawDisplayOverlayAndToast();
  void drawButton(const HitBtn& b, int fontId) const;
  void drawPortraitHeader(const char* title, const char* rightText) const;

  View view_ = View::Display;
  View noticeReturnView_ = View::Display;
  DisplayMode mode_ = DisplayMode::Auto;

  tempest::Config config_;
  std::unique_ptr<tempest::WeatherData> data_;
  std::unique_ptr<uint8_t[]> canvas_;
  bool hasData_ = false;
  bool offline_ = false;
  bool updating_ = false;
  bool refreshOnFirstPass_ = false;
  bool waitingWifi_ = false;
  bool overlay_ = false;
  bool backPressSeen_ = false;

  PendingNet pendingNet_ = PendingNet::None;
  PendingNet afterWifi_ = PendingNet::None;
  Interrupt interrupt_ = Interrupt::None;

  int64_t nextAwakeRefreshEpoch_ = 0;
  unsigned long lastAwakeTickMs_ = 0;

  std::string lastError_;
  std::string toastText_;
  unsigned long toastUntilMs_ = 0;
  std::string noticeTitle_;
  std::string noticeBody_;

  tempest::TempestServer server_;
  HitBtn buttons_[kMaxButtons] = {};
  int buttonCount_ = 0;
};
