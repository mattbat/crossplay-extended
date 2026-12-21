#include "TempestActivity.h"

#include <Arduino.h>
#include <BitmapHelpers.h>
#include <GfxRenderer.h>
#include <HalDisplay.h>
#include <HalGPIO.h>
#include <Logging.h>
#include <Memory.h>
#include <WiFi.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "../../DevMode.h"
#include "../../SilentRestart.h"
#include "../../activities/network/WifiSelectionActivity.h"
#include "../../apps_local/Shelf.h"
#include "../../apps_local/ui/Toybox.h"
#include "../../apps_local/ui/ToyboxFonts.h"
#include "../../util/QrUtils.h"
#include "TempestEngine.h"
#include "TempestScreens.h"

namespace {

constexpr const char* kTag = "TEMPEST";
constexpr int kMargin = 16;
constexpr int kHeaderH = 68;
constexpr int kHeaderRuleGap = 4;
constexpr int kHeaderRuleH = 3;
constexpr int kChromeH = kHeaderH + kHeaderRuleGap + kHeaderRuleH;
constexpr int kGap = 12;

HalDisplay::GrayscaleMode activeGrayscaleMode(const GfxRenderer& renderer) {
  return renderer.grayscaleCapabilities(HalDisplay::GrayscaleMode::Direct).supported()
             ? HalDisplay::GrayscaleMode::Direct
             : HalDisplay::GrayscaleMode::Absolute;
}

GfxRenderer::Orientation toGfxOrientation(const tempest::LandscapeDir dir) {
  return dir == tempest::LandscapeDir::CW ? GfxRenderer::Orientation::LandscapeClockwise
                                          : GfxRenderer::Orientation::LandscapeCounterClockwise;
}

bool isSerifCut(const int fontId) {
  return fontId == toybox::kReadingFontId || fontId == toybox::kReadingBoldFontId ||
         fontId == toybox::kReadingSmallFontId || fontId == toybox::kReadingBoldSmallFontId;
}

int verticalCenterY(const int fontId, const int y, const int h) {
  const toybox::FontMetrics m = toybox::metricsFor(fontId);
  const int descenderNudge = isSerifCut(fontId) ? 2 : 0;
  return y + (h - m.capHeight) / 2 - m.ascender + m.capTop - descenderNudge;
}

void drawCenteredLabel(const GfxRenderer& renderer, const int fontId, const int x, const int y, const int w,
                       const int h, const char* text, const bool black) {
  if (!text || *text == '\0') return;
  const int maxW = std::max(8, w - 12);
  const std::string fitted = renderer.truncatedText(fontId, text, maxW);
  const int tw = renderer.getTextWidth(fontId, fitted.c_str());
  const int tx = x + std::max(0, (w - tw) / 2);
  const int ty = verticalCenterY(fontId, y, h);
  renderer.drawText(fontId, tx, ty, fitted.c_str(), black);
}

void drawLeftLabel(const GfxRenderer& renderer, const int fontId, const int x, const int y, const int w, const int h,
                   const char* text, const bool black) {
  if (!text || *text == '\0') return;
  const std::string fitted = renderer.truncatedText(fontId, text, std::max(8, w));
  const int ty = verticalCenterY(fontId, y, h);
  renderer.drawText(fontId, x, ty, fitted.c_str(), black);
}

void drawRightLabel(const GfxRenderer& renderer, const int fontId, const int x, const int y, const int w, const int h,
                    const char* text, const bool black) {
  if (!text || *text == '\0') return;
  const std::string fitted = renderer.truncatedText(fontId, text, std::max(8, w));
  const int tw = renderer.getTextWidth(fontId, fitted.c_str());
  const int tx = x + std::max(0, w - tw);
  const int ty = verticalCenterY(fontId, y, h);
  renderer.drawText(fontId, tx, ty, fitted.c_str(), black);
}

// Local RAII timezone scope for activity rendering & schedule checks.
class ScopedTz {
 public:
  explicit ScopedTz(const char* tzPosix) {
    const char* cur = std::getenv("TZ");
    if (cur) {
      hadPrev_ = true;
      prev_ = cur;
    }
    tempest::applyTimezone(tzPosix);
  }
  ~ScopedTz() {
#ifdef _WIN32
    if (hadPrev_) {
      _putenv_s("TZ", prev_.c_str());
    } else {
      _putenv_s("TZ", "");
    }
    _tzset();
#else
    if (hadPrev_) {
      setenv("TZ", prev_.c_str(), 1);
    } else {
      unsetenv("TZ");
    }
    tzset();
#endif
  }

 private:
  bool hadPrev_ = false;
  std::string prev_;
};

}  // namespace

TempestActivity::~TempestActivity() { stopSetupServer(); }

std::unique_ptr<Activity> TempestActivity::create(GfxRenderer& renderer, MappedInputManager& mappedInput) {
  return makeUniqueNoThrow<TempestActivity>(renderer, mappedInput);
}

void TempestActivity::onEnter() {
  Activity::onEnter();
  RenderLock lock;
  toybox::ensureFonts(renderer);

  data_ = makeUniqueNoThrow<tempest::WeatherData>();
  if (data_) {
    tempest::weatherDataInit(*data_);
  } else {
    LOG_ERR(kTag, "OOM allocating WeatherData");
  }
  canvas_ = makeUniqueNoThrow<uint8_t[]>(tempest::kFbBytes);
  if (!canvas_) {
    LOG_ERR(kTag, "OOM allocating %u byte canvas", static_cast<unsigned>(tempest::kFbBytes));
  }

  tempest::engine::loadConfig(config_);
  if (data_ && tempest::engine::loadCache(*data_) && data_->valid) {
    hasData_ = true;
  }

  view_ = View::Display;
  mode_ = DisplayMode::Auto;
  overlay_ = false;
  offline_ = false;
  updating_ = false;

  if (config_.isConfigured()) {
    const int64_t now = tempest::engine::nowEpoch();
    const int64_t ageSec =
        (hasData_ && now > 0 && data_->fetchedEpoch > 0) ? (now - static_cast<int64_t>(data_->fetchedEpoch)) : 999999;
    // Refresh automatically on open if no cache or cache is older than half the interval (min 5 min).
    const int64_t staleThreshold = std::max<int64_t>(300, static_cast<int64_t>(config_.intervalMin) * 30);
    if (!hasData_ || ageSec >= staleThreshold) {
      refreshOnFirstPass_ = true;
      updating_ = true;
    }
    scheduleNextAwakeRefresh();
  }

  applyOrientationForView(View::Display);
  buildLayout();
  requestUpdate();
}

void TempestActivity::onExit() {
  stopSetupServer();
  renderer.setOrientation(GfxRenderer::Orientation::Portrait);
  canvas_.reset();
  data_.reset();
  Activity::onExit();
  if (WiFi.getMode() != WIFI_MODE_NULL && !devmode::holdsRadio()) {
    WiFi.disconnect(false);
    delay(30);
    silentRestart();
  }
}

bool TempestActivity::preventAutoSleep() {
  if (updating_ || pendingNet_ != PendingNet::None) return true;
  if (view_ == View::Setup && server_.isRunning()) return true;
  if (view_ == View::Display && config_.awakeRefresh && config_.isConfigured()) return true;
  return false;
}

bool TempestActivity::skipLoopDelay() { return view_ == View::Setup && server_.isRunning(); }

uint32_t TempestActivity::surfaceMeaning() const {
  uint32_t m = 0x544D5001u;
  m = (m * 33u) ^ static_cast<uint32_t>(view_);
  m = (m * 33u) ^ static_cast<uint32_t>(mode_);
  m = (m * 33u) ^ (overlay_ ? 1u : 0u);
  m = (m * 33u) ^ (config_.isConfigured() ? 2u : 0u);
  m = (m * 33u) ^ static_cast<uint32_t>(config_.orientation);
  return m;
}

void TempestActivity::applyOrientationForView(const View v) {
  if (v == View::Display) {
    renderer.setOrientation(toGfxOrientation(config_.orientation));
  } else {
    renderer.setOrientation(GfxRenderer::Orientation::Portrait);
  }
}

void TempestActivity::setView(const View next) {
  RenderLock lock;
  if (view_ == View::Setup && next != View::Setup) {
    stopSetupServer();
    tempest::engine::loadConfig(config_);
  }
  view_ = next;
  if (next != View::Display) overlay_ = false;
  applyOrientationForView(next);
  buildLayout();
  requestUpdate();
}

void TempestActivity::showNotice(const char* title, const char* body, const View returnView) {
  RenderLock lock;
  noticeTitle_ = title ? title : "NOTICE";
  noticeBody_ = body ? body : "";
  noticeReturnView_ = returnView;
  view_ = View::Notice;
  overlay_ = false;
  applyOrientationForView(View::Notice);
  buildLayout();
  requestUpdate();
}

// ---- Shared layout & hit-testing ----

void TempestActivity::buildLayout() {
  buttonCount_ = 0;
  auto add = [&](const int x, const int y, const int w, const int h, const BtnId id, const char* label,
                 const bool filled = false) {
    if (buttonCount_ >= kMaxButtons) return;
    buttons_[buttonCount_++] = HitBtn{x, y, w, h, id, label, filled};
  };

  const int sw = renderer.getScreenWidth();
  const int sh = renderer.getScreenHeight();

  switch (view_) {
    case View::Display: {
      if (!config_.isConfigured()) {
        // Matches CTA rect in tempest::drawSetupNeeded().
        constexpr int bw = 280;
        constexpr int bh = 56;
        add((sw - bw) / 2, 376, bw, bh, BtnId::SetupCta, "SETUP ON PHONE", true);
        return;
      }
      if (!overlay_) return;

      const int barH = 128;
      const int barY = sh - barH - 10;
      const int innerW = sw - kMargin * 2;
      const int colW = (innerW - kGap * 2) / 3;
      const int rowH = 52;
      const int r1Y = barY + 10;
      const int r2Y = r1Y + rowH + 8;

      const char* modeLabel = (mode_ == DisplayMode::Overnight)
                                  ? "VIEW: NIGHT"
                                  : (mode_ == DisplayMode::Live ? "VIEW: LIVE" : "VIEW: AUTO");

      add(kMargin, r1Y, colW, rowH, BtnId::Refresh, "REFRESH", true);
      add(kMargin + colW + kGap, r1Y, colW, rowH, BtnId::ToggleMode, modeLabel, false);
      add(kMargin + (colW + kGap) * 2, r1Y, innerW - (colW + kGap) * 2, rowH, BtnId::ToggleSleep,
          config_.sleepDisplay ? "SLEEP: ON" : "SLEEP: OFF", config_.sleepDisplay);

      add(kMargin, r2Y, colW, rowH, BtnId::Rotate, "ROTATE", false);
      add(kMargin + colW + kGap, r2Y, colW, rowH, BtnId::ToggleAwake, config_.awakeRefresh ? "AWAKE: ON" : "AWAKE: OFF",
          config_.awakeRefresh);
      add(kMargin + (colW + kGap) * 2, r2Y, innerW - (colW + kGap) * 2, rowH, BtnId::OpenSetup, "SETUP", false);
      break;
    }

    case View::Setup: {
      add(kMargin, sh - 90, sw - kMargin * 2, 64, BtnId::SetupDone, "DONE", true);
      break;
    }

    case View::Notice: {
      add(kMargin, sh - 106, sw - kMargin * 2, 66, BtnId::NoticeOk, "OK", true);
      break;
    }
  }
}

TempestActivity::BtnId TempestActivity::hitTest(const int x, const int y) const {
  for (int i = 0; i < buttonCount_; ++i) {
    const HitBtn& b = buttons_[i];
    if (x >= b.x && x < b.x + b.w && y >= b.y && y < b.y + b.h) {
      return b.id;
    }
  }
  return BtnId::None;
}

// ---- Network & schedule ----

void TempestActivity::ensureWifiFor(const PendingNet what) {
#if defined(SIMULATOR)
  if (what == PendingNet::Setup) {
    startSetupServer();
  } else if (what == PendingNet::Refresh) {
    RenderLock lock;
    updating_ = true;
    pendingNet_ = PendingNet::Refresh;
    requestUpdate();
  }
#else
  if (WiFi.status() == WL_CONNECTED) {
    if (what == PendingNet::Setup) {
      startSetupServer();
    } else if (what == PendingNet::Refresh) {
      RenderLock lock;
      updating_ = true;
      pendingNet_ = PendingNet::Refresh;
      requestUpdate();
    }
    return;
  }

  afterWifi_ = what;
  waitingWifi_ = true;
  backPressSeen_ = false;
  WiFi.mode(WIFI_STA);
  renderer.setOrientation(GfxRenderer::Orientation::Portrait);
  startActivityForResult(
      std::make_unique<WifiSelectionActivity>(renderer, mappedInput), [this](const ActivityResult& res) {
        waitingWifi_ = false;
        const PendingNet next = afterWifi_;
        afterWifi_ = PendingNet::None;
        if (res.isCancelled || WiFi.status() != WL_CONNECTED) {
          if (next == PendingNet::Setup) {
            showNotice("NO WI-FI", "Connect to Wi-Fi to configure Tempest from your phone.", View::Display);
          } else {
            RenderLock lock;
            updating_ = false;
            offline_ = true;
            lastError_ = "Wi-Fi not connected";
            applyOrientationForView(View::Display);
            buildLayout();
            requestUpdate();
          }
          return;
        }
        if (next == PendingNet::Setup) {
          startSetupServer();
        } else if (next == PendingNet::Refresh) {
          RenderLock lock;
          updating_ = true;
          pendingNet_ = PendingNet::Refresh;
          applyOrientationForView(View::Display);
          buildLayout();
          requestUpdate();
        }
      });
#endif
}

void TempestActivity::startSetupServer() {
  if (!server_.start()) {
    showNotice("SERVER ERROR", "Could not start the local setup server. Check Wi-Fi and try again.", View::Display);
    return;
  }
  setView(View::Setup);
}

void TempestActivity::stopSetupServer() {
  if (server_.isRunning()) {
    server_.stop();
  }
}

bool TempestActivity::pollDuringRequest() {
  mappedInput.update();
  if (mappedInput.wasHomeGesture()) {
    interrupt_ = Interrupt::Home;
  } else if (gpio.hasHomeKey() && gpio.wasHomeKeyPressed()) {
    interrupt_ = Interrupt::HomeKey;
  } else if (mappedInput.wasPressed(MappedInputManager::Button::Back) ||
             mappedInput.wasReleased(MappedInputManager::Button::Back)) {
    interrupt_ = Interrupt::Back;
  }
  return interrupt_ != Interrupt::None;
}

bool TempestActivity::effectiveIsOvernight(const int64_t now, tempest::OvernightTitles& titlesOut) const {
  titlesOut = tempest::OvernightTitles::TodayTomorrow;
  if (mode_ == DisplayMode::Live) return false;
  if (mode_ == DisplayMode::Overnight) return true;

  if (now <= 0 || !config_.quietEnabled) return false;
  tempest::ScheduleInput sin{};
  sin.timeValid = true;
  sin.nowEpoch = now;
  sin.reason = tempest::WakeReason::User;
  sin.intervalMin = config_.intervalMin;
  sin.quietEnabled = config_.quietEnabled;
  sin.quietStartHour = config_.quietStartHour;
  sin.quietEndHour = config_.quietEndHour;

  ScopedTz tzGuard(config_.tz.c_str());
  const tempest::Plan plan = tempest::planWake(sin);
  titlesOut = plan.titles;
  return plan.action == tempest::PlanAction::Overnight;
}

void TempestActivity::scheduleNextAwakeRefresh() {
  const int64_t now = tempest::engine::nowEpoch();
  if (now <= 0) {
    nextAwakeRefreshEpoch_ = 0;
    lastAwakeTickMs_ = millis();
    return;
  }
  tempest::ScheduleInput sin{};
  sin.timeValid = true;
  sin.nowEpoch = now;
  sin.reason = tempest::WakeReason::User;
  sin.intervalMin = config_.intervalMin;
  sin.quietEnabled = config_.quietEnabled;
  sin.quietStartHour = config_.quietStartHour;
  sin.quietEndHour = config_.quietEndHour;
  ScopedTz tzGuard(config_.tz.c_str());
  const tempest::Plan plan = tempest::planWake(sin);
  nextAwakeRefreshEpoch_ = plan.wakeEpoch;
  lastAwakeTickMs_ = millis();
}

void TempestActivity::pinCurrentToSleep(const bool showToast) {
  if (!canvas_ || !data_) return;
  const int64_t now = tempest::engine::nowEpoch();
  tempest::ScreenStatus st{};
  st.nowEpoch = now;
  st.batteryPercent = tempest::engine::readBatteryPercent();
  st.batteryVolts = tempest::engine::readBatteryVolts();
  st.offline = offline_;
  st.lastGoodEpoch =
      config_.lastGoodEpoch > 0 ? config_.lastGoodEpoch : (hasData_ ? static_cast<int64_t>(data_->fetchedEpoch) : 0);
  st.label = config_.label.c_str();
  st.quietEndHour = config_.quietEndHour;

  tempest::TempestGfx g;
  g.begin(canvas_.get());
  {
    ScopedTz tzGuard(config_.tz.c_str());
    if (hasData_) {
      tempest::OvernightTitles titles = tempest::OvernightTitles::TodayTomorrow;
      if (effectiveIsOvernight(now, titles)) {
        tempest::drawOvernight(g, *data_, st, titles);
      } else {
        tempest::drawLive(g, *data_, st);
      }
    } else {
      tempest::drawError(g, lastError_.c_str(), st);
    }
  }
  const bool ok = tempest::engine::writeSleepBmp(g, config_.orientation, /*configureSleepSettings=*/true);
  if (showToast) {
    toastText_ = ok ? "Sleep weather enabled" : "Could not write /sleep.bmp";
    toastUntilMs_ = millis() + 2500;
  }
}

void TempestActivity::runFetch() {
  if (!data_) return;
  interrupt_ = Interrupt::None;

  tempest::OvernightTitles titles = tempest::OvernightTitles::TodayTomorrow;
  const int64_t preNow = tempest::engine::nowEpoch();
  effectiveIsOvernight(preNow, titles);

  auto fresh = makeUniqueNoThrow<tempest::WeatherData>();
  if (!fresh) {
    LOG_ERR(kTag, "OOM allocating temporary WeatherData");
    RenderLock lock;
    updating_ = false;
    offline_ = true;
    lastError_ = "Out of memory";
    return;
  }

  const tempest::FetchResult res =
      tempest::engine::fetchAll(config_, *fresh, titles, [this] { return pollDuringRequest(); });

  RenderLock lock;
  updating_ = false;
  if (interrupt_ != Interrupt::None) {
    LOG_INF(kTag, "Tempest fetch cancelled by user");
    return;
  }

  if (res.status == tempest::FetchStatus::Ok) {
    *data_ = *fresh;
    hasData_ = true;
    offline_ = false;
    lastError_.clear();
    const int64_t now = tempest::engine::nowEpoch();
    config_.lastGoodEpoch = now > 0 ? now : static_cast<int64_t>(data_->fetchedEpoch);
    tempest::engine::saveCache(*data_);
    tempest::engine::saveConfig(config_);
    if (config_.sleepDisplay) {
      pinCurrentToSleep(/*showToast=*/false);
    }
    LOG_INF(kTag, "Tempest updated: %.1f F, %s", static_cast<double>(data_->cur.tempF), data_->cur.conditions);
  } else {
    char msg[96];
    tempest::describeFetchResult(res, msg, sizeof(msg));
    lastError_ = msg;
    offline_ = true;
    LOG_ERR(kTag, "Tempest fetch failed: %s", msg);
  }
  scheduleNextAwakeRefresh();
}

// ---- Main loop & input ----

void TempestActivity::loop() {
  if (waitingWifi_) return;
  if (mappedInput.wasPressed(MappedInputManager::Button::Back)) backPressSeen_ = true;

  if (refreshOnFirstPass_) {
    refreshOnFirstPass_ = false;
    ensureWifiFor(PendingNet::Refresh);
    return;
  }

  if (pendingNet_ == PendingNet::Refresh) {
    pendingNet_ = PendingNet::None;
    runFetch();
    const Interrupt ir = interrupt_;
    interrupt_ = Interrupt::None;
    backPressSeen_ = false;
    if (ir == Interrupt::Home) {
      onGoHome();
      return;
    }
    requestUpdate();
    return;
  }

  if (view_ == View::Setup && server_.isRunning()) {
    server_.handleClient();
    if (server_.takeSaved()) {
      stopSetupServer();
      {
        RenderLock lock;
        tempest::engine::loadConfig(config_);
        view_ = View::Display;
        overlay_ = false;
        updating_ = true;
        pendingNet_ = PendingNet::Refresh;
        applyOrientationForView(View::Display);
        buildLayout();
      }
      requestUpdate();
      return;
    }
  }

  if (view_ == View::Display && !toastText_.empty() && millis() >= toastUntilMs_) {
    RenderLock lock;
    toastText_.clear();
    requestUpdate();
  }

  // Awake auto-refresh check (when desk mode is enabled).
  if (view_ == View::Display && config_.awakeRefresh && config_.isConfigured() && !updating_ &&
      millis() - lastAwakeTickMs_ >= 10000UL) {
    lastAwakeTickMs_ = millis();
    const int64_t now = tempest::engine::nowEpoch();
    if (now > 0 && nextAwakeRefreshEpoch_ > 0 && now >= nextAwakeRefreshEpoch_) {
      ensureWifiFor(PendingNet::Refresh);
      return;
    }
  }

  switch (view_) {
    case View::Display:
      handleDisplayInput();
      break;
    case View::Setup:
      handleSetupInput();
      break;
    case View::Notice:
      handleNoticeInput();
      break;
  }
}

void TempestActivity::handleButtonAction(const BtnId id) {
  switch (id) {
    case BtnId::None:
      return;
    case BtnId::SetupCta:
    case BtnId::OpenSetup:
      overlay_ = false;
      ensureWifiFor(PendingNet::Setup);
      return;
    case BtnId::Refresh:
      overlay_ = false;
      buildLayout();
      ensureWifiFor(PendingNet::Refresh);
      return;
    case BtnId::ToggleMode: {
      RenderLock lock;
      if (mode_ == DisplayMode::Auto) {
        mode_ = DisplayMode::Overnight;
      } else if (mode_ == DisplayMode::Overnight) {
        mode_ = DisplayMode::Live;
      } else {
        mode_ = DisplayMode::Auto;
      }
      buildLayout();
      requestUpdate();
      return;
    }
    case BtnId::ToggleSleep: {
      RenderLock lock;
      config_.sleepDisplay = !config_.sleepDisplay;
      tempest::engine::saveConfig(config_);
      if (config_.sleepDisplay) {
        pinCurrentToSleep(/*showToast=*/true);
      } else {
        toastText_ = "Sleep weather off";
        toastUntilMs_ = millis() + 2200;
      }
      buildLayout();
      requestUpdate();
      return;
    }
    case BtnId::Rotate: {
      RenderLock lock;
      config_.orientation =
          (config_.orientation == tempest::LandscapeDir::CCW) ? tempest::LandscapeDir::CW : tempest::LandscapeDir::CCW;
      tempest::engine::saveConfig(config_);
      applyOrientationForView(View::Display);
      if (config_.sleepDisplay) {
        pinCurrentToSleep(/*showToast=*/false);
      }
      buildLayout();
      requestUpdate();
      return;
    }
    case BtnId::ToggleAwake: {
      RenderLock lock;
      config_.awakeRefresh = !config_.awakeRefresh;
      tempest::engine::saveConfig(config_);
      scheduleNextAwakeRefresh();
      toastText_ = config_.awakeRefresh ? "Stay-awake desk mode ON" : "Stay-awake desk mode OFF";
      toastUntilMs_ = millis() + 2200;
      buildLayout();
      requestUpdate();
      return;
    }
    case BtnId::SetupDone:
      setView(View::Display);
      return;
    case BtnId::NoticeOk:
      setView(noticeReturnView_);
      return;
  }
}

void TempestActivity::handleDisplayInput() {
  if (backPressSeen_ && mappedInput.wasReleased(MappedInputManager::Button::Back)) {
    backPressSeen_ = false;
    if (overlay_) {
      RenderLock lock;
      overlay_ = false;
      buildLayout();
      requestUpdate();
      return;
    }
    shelf::leave(renderer, mappedInput);
    return;
  }

  int tx = 0;
  int ty = 0;
  if (mappedInput.wasScreenTapped(tx, ty) && surfaceRevealed()) {
    if (!config_.isConfigured()) {
      const BtnId hit = hitTest(tx, ty);
      if (hit == BtnId::SetupCta) {
        handleButtonAction(hit);
      }
      return;
    }
    if (overlay_) {
      const BtnId hit = hitTest(tx, ty);
      if (hit != BtnId::None) {
        handleButtonAction(hit);
      } else {
        RenderLock lock;
        overlay_ = false;
        buildLayout();
        requestUpdate();
      }
    } else {
      RenderLock lock;
      overlay_ = true;
      buildLayout();
      requestUpdate();
    }
    return;
  }

  if (mappedInput.wasReleased(MappedInputManager::Button::Up) ||
      mappedInput.wasReleased(MappedInputManager::Button::Down)) {
    if (config_.isConfigured()) {
      handleButtonAction(BtnId::ToggleMode);
    }
  } else if (mappedInput.wasReleased(MappedInputManager::Button::Confirm)) {
    if (!config_.isConfigured()) {
      handleButtonAction(BtnId::SetupCta);
    } else {
      handleButtonAction(BtnId::Refresh);
    }
  }
}

void TempestActivity::handleSetupInput() {
  if (backPressSeen_ && mappedInput.wasReleased(MappedInputManager::Button::Back)) {
    backPressSeen_ = false;
    setView(View::Display);
    return;
  }
  int tx = 0;
  int ty = 0;
  if (mappedInput.wasScreenTapped(tx, ty) && surfaceRevealed()) {
    handleButtonAction(hitTest(tx, ty));
    return;
  }
  if (mappedInput.wasReleased(MappedInputManager::Button::Confirm)) {
    setView(View::Display);
  }
}

void TempestActivity::handleNoticeInput() {
  if ((backPressSeen_ && mappedInput.wasReleased(MappedInputManager::Button::Back)) ||
      mappedInput.wasReleased(MappedInputManager::Button::Confirm)) {
    backPressSeen_ = false;
    setView(noticeReturnView_);
    return;
  }
  int tx = 0;
  int ty = 0;
  if (mappedInput.wasScreenTapped(tx, ty) && surfaceRevealed()) {
    handleButtonAction(hitTest(tx, ty));
  }
}

// ---- Rendering ----

void TempestActivity::render(RenderLock&&) {
  switch (view_) {
    case View::Display:
      renderDisplay();
      break;
    case View::Setup:
      renderSetup();
      break;
    case View::Notice:
      renderNotice();
      break;
  }
}

void TempestActivity::drawButton(const HitBtn& b, const int fontId) const {
  if (b.filled) {
    renderer.fillRect(b.x, b.y, b.w, b.h, true);
    drawCenteredLabel(renderer, fontId, b.x, b.y, b.w, b.h, b.label, false);
  } else {
    renderer.fillRect(b.x, b.y, b.w, b.h, false);
    renderer.drawRect(b.x, b.y, b.w, b.h, 2, true);
    drawCenteredLabel(renderer, fontId, b.x, b.y, b.w, b.h, b.label, true);
  }
}

void TempestActivity::drawPortraitHeader(const char* title, const char* rightText) const {
  const int sw = renderer.getScreenWidth();
  renderer.fillRect(0, 0, sw, kHeaderH, true);
  renderer.fillRect(0, kHeaderH + kHeaderRuleGap, sw, kHeaderRuleH, true);

  int rightW = 0;
  if (rightText && *rightText != '\0') {
    rightW = renderer.getTextWidth(toybox::kUiFontId, rightText);
  }
  const int availTitleW = sw - kMargin * 2 - (rightW > 0 ? (rightW + 20) : 0);
  const int titleFont =
      renderer.getTextWidth(toybox::kDisplayFontId, title) <= availTitleW ? toybox::kDisplayFontId : toybox::kUiFontId;
  drawLeftLabel(renderer, titleFont, kMargin, 0, availTitleW, kHeaderH, title, false);
  if (rightW > 0) {
    drawRightLabel(renderer, toybox::kUiFontId, sw - kMargin - rightW, 0, rightW, kHeaderH, rightText, false);
  }
}

void TempestActivity::drawDisplayOverlayAndToast() {
  const int sw = renderer.getScreenWidth();
  const int sh = renderer.getScreenHeight();

  const char* pill = nullptr;
  if (updating_) {
    pill = "UPDATING TEMPEST...";
  } else if (!toastText_.empty()) {
    pill = toastText_.c_str();
  }
  if (pill) {
    const int tw = std::min(sw - 32, renderer.getTextWidth(toybox::kReadingBoldSmallFontId, pill) + 36);
    const int tx = (sw - tw) / 2;
    const int ty = 10;
    renderer.fillRect(tx, ty, tw, 40, true);
    drawCenteredLabel(renderer, toybox::kReadingBoldSmallFontId, tx, ty, tw, 40, pill, false);
  }

  if (!overlay_) return;

  const int barH = 128;
  const int barY = sh - barH - 10;
  renderer.fillRect(kMargin - 6, barY, sw - (kMargin - 6) * 2, barH, false);
  renderer.drawRect(kMargin - 6, barY, sw - (kMargin - 6) * 2, barH, 3, true);
  for (int i = 0; i < buttonCount_; ++i) {
    drawButton(buttons_[i], toybox::kButtonFontId);
  }
}

void TempestActivity::blitCanvasGrayscale(const tempest::TempestGfx& g, const bool drawOverlayAndToast) {
  auto drawPass = [&](const GfxRenderer::RenderMode mode, const bool absolute) {
    for (int y = 0; y < tempest::kPanelHeight; ++y) {
      for (int x = 0; x < tempest::kPanelWidth; ++x) {
        const uint8_t val = g.get(x, y);
        if (mode == GfxRenderer::BW) {
          if (val < 3) renderer.drawPixel(x, y, true);
        } else {
          const auto px = grayPlanePixel(val, mode == GfxRenderer::GRAYSCALE_MSB, absolute);
          if (px.write) renderer.drawPixel(x, y, px.black);
        }
      }
    }
    if (!drawOverlayAndToast) return;
    if (mode == GfxRenderer::BW || absolute) {
      drawDisplayOverlayAndToast();
    } else if (overlay_) {
      // Overlay-mode nudge planes: clear the overlay box bits to 0 (no gray nudge)
      // so canvas grayscale under the popup does not bleed through.
      const int sw = renderer.getScreenWidth();
      const int sh = renderer.getScreenHeight();
      constexpr int barH = 128;
      const int barY = sh - barH - 10;
      renderer.fillRect(kMargin - 6, barY, sw - (kMargin - 6) * 2, barH, true);
    }
  };

  // Pass 1: BW base frame.
  renderer.setRenderMode(GfxRenderer::BW);
  renderer.clearScreen();
  drawPass(GfxRenderer::BW, false);

  const HalDisplay::GrayscaleMode grayMode = activeGrayscaleMode(renderer);
  const bool absolute = renderer.grayscaleCapabilities(grayMode).supported();
  if (absolute) {
    if (!renderer.displayGrayscaleBase(grayMode)) {
      renderer.displayBuffer(HalDisplay::HALF_REFRESH);
      return;
    }
  } else {
    renderer.displayGrayscaleBase(HalDisplay::HALF_REFRESH);
  }

  // Pass 2 & 3: 4-level grayscale LSB and MSB planes.
  for (const auto mode : {GfxRenderer::GRAYSCALE_LSB, GfxRenderer::GRAYSCALE_MSB}) {
    renderer.clearScreen(absolute ? 0xFF : 0x00);
    renderer.setRenderMode(mode);
    drawPass(mode, absolute);
    if (mode == GfxRenderer::GRAYSCALE_LSB) {
      renderer.copyGrayscaleLsbBuffers();
    } else {
      renderer.copyGrayscaleMsbBuffers();
    }
  }
  renderer.displayGrayBuffer();
  renderer.setRenderMode(GfxRenderer::BW);
}

void TempestActivity::renderDisplay() {
  if (!canvas_) {
    renderer.clearScreen();
    drawCenteredLabel(renderer, toybox::kUiFontId, 0, 200, renderer.getScreenWidth(), 48, "OUT OF MEMORY", true);
    renderer.displayBuffer(HalDisplay::FAST_REFRESH);
    return;
  }

  const int64_t now = tempest::engine::nowEpoch();
  tempest::ScreenStatus st{};
  st.nowEpoch = now;
  st.batteryPercent = tempest::engine::readBatteryPercent();
  st.batteryVolts = tempest::engine::readBatteryVolts();
  st.offline = offline_;
  st.lastGoodEpoch = config_.lastGoodEpoch > 0 ? config_.lastGoodEpoch
                                               : ((hasData_ && data_) ? static_cast<int64_t>(data_->fetchedEpoch) : 0);
  st.label = config_.label.c_str();
  st.quietEndHour = config_.quietEndHour;

  tempest::TempestGfx g;
  g.begin(canvas_.get());
  {
    ScopedTz tzGuard(config_.tz.c_str());
    if (!config_.isConfigured()) {
      tempest::drawSetupNeeded(g, st);
    } else if (hasData_ && data_) {
      tempest::OvernightTitles titles = tempest::OvernightTitles::TodayTomorrow;
      if (effectiveIsOvernight(now, titles)) {
        tempest::drawOvernight(g, *data_, st, titles);
      } else {
        tempest::drawLive(g, *data_, st);
      }
    } else if (updating_) {
      tempest::drawError(g, "Connecting to Tempest...", st);
    } else {
      tempest::drawError(g, lastError_.empty() ? "Tap screen to Refresh or Setup" : lastError_.c_str(), st);
    }
  }

  blitCanvasGrayscale(g, /*drawOverlayAndToast=*/true);
}

void TempestActivity::renderSetup() {
  const int sw = renderer.getScreenWidth();
  renderer.clearScreen();
  drawPortraitHeader("TEMPEST SETUP", "WI-FI");

  int y = kChromeH + 24;
  drawCenteredLabel(renderer, toybox::kReadingBoldFontId, kMargin, y, sw - kMargin * 2, 34, "Scan with your phone",
                    true);
  y += 42;

  const std::string& qrUrl = server_.qrUrl();
  if (!qrUrl.empty()) {
    constexpr int qrBox = 260;
    const int qx = (sw - qrBox) / 2;
    QrUtils::drawQrCode(renderer, Rect{qx, y, qrBox, qrBox}, qrUrl);
    y += qrBox + 22;
  }

  const std::string& primaryUrl = server_.displayUrl();
  drawCenteredLabel(renderer, toybox::kReadingBoldSmallFontId, kMargin, y, sw - kMargin * 2, 30, primaryUrl.c_str(),
                    true);
  y += 32;
  if (!server_.fallbackUrl().empty() && server_.fallbackUrl() != primaryUrl) {
    drawCenteredLabel(renderer, toybox::kReadingSmallFontId, kMargin, y, sw - kMargin * 2, 26,
                      server_.fallbackUrl().c_str(), true);
    y += 30;
  }

  y += 18;
  drawCenteredLabel(renderer, toybox::kReadingSmallFontId, kMargin, y, sw - kMargin * 2, 26,
                    "Enter your Tempest token, station ID,", true);
  y += 28;
  drawCenteredLabel(renderer, toybox::kReadingSmallFontId, kMargin, y, sw - kMargin * 2, 26,
                    "label, timezone, and schedule.", true);
  y += 34;
  drawCenteredLabel(renderer, toybox::kReadingSmallFontId, kMargin, y, sw - kMargin * 2, 26,
                    "Or edit /.crosspoint/tempest.cfg on SD.", true);

  for (int i = 0; i < buttonCount_; ++i) {
    drawButton(buttons_[i], toybox::kButtonFontId);
  }
  renderer.displayBuffer(HalDisplay::FAST_REFRESH);
}

void TempestActivity::renderNotice() {
  const int sw = renderer.getScreenWidth();
  renderer.clearScreen();
  drawPortraitHeader(noticeTitle_.c_str(), "");

  const auto lines = renderer.wrappedText(toybox::kReadingFontId, noticeBody_.c_str(), sw - kMargin * 4, 8);
  int y = kChromeH + 100;
  for (const auto& line : lines) {
    drawCenteredLabel(renderer, toybox::kReadingFontId, kMargin * 2, y, sw - kMargin * 4, 34, line.c_str(), true);
    y += 38;
  }

  for (int i = 0; i < buttonCount_; ++i) {
    drawButton(buttons_[i], toybox::kButtonFontId);
  }
  renderer.displayBuffer(HalDisplay::FAST_REFRESH);
}
