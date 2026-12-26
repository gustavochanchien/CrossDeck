#include "BenchmarkActivity.h"

#include <Arduino.h>
#include <BitmapHelpers.h>
#include <BoardConfig.h>
#include <GfxRenderer.h>
#include <HalClock.h>
#include <HalDisplay.h>
#include <HalFrontlight.h>
#include <HalGPIO.h>
#include <HalMemory.h>
#include <HalPowerManager.h>
#include <HalStorage.h>
#include <HalTiltSensor.h>

#include <Memory.h>
#include <algorithm>
#include <cmath>
#include <cstdio>

#include "CrossPointSettings.h"
#include "components/UITheme.h"
#include "fontIds.h"

namespace apps {
namespace {

constexpr int OUTER_X = 32;
constexpr unsigned long IMU_POLL_MS = 180;
constexpr const char* DIAG_SD_TMP_PATH = "/.crossink/_diag_bench.tmp";
constexpr uint32_t DIAG_SD_CHUNK_BYTES = 256;
constexpr uint32_t DIAG_SD_LARGE_CHUNK_BYTES = 4096;
constexpr uint32_t DIAG_SD_CHUNKS = 64;  // 256 KB w/ 4 KB heap buf, or 16 KB stack fallback
constexpr uint8_t kFrontlightSteps[5] = {0, 25, 50, 75, 100};

const char* controllerFallbackName(const BoardConfig::DisplayController c) {
  switch (c) {
    case BoardConfig::DisplayController::SSD1677:
      return "SSD1677";
    case BoardConfig::DisplayController::UC8253:
      return "UC8253";
    case BoardConfig::DisplayController::ED2208:
      return "ED2208";
    case BoardConfig::DisplayController::LgfxEpd:
      return "LovyanGFX";
    case BoardConfig::DisplayController::IT8951:
      return "IT8951";
    case BoardConfig::DisplayController::UC8279:
      return "UC8279";
    case BoardConfig::DisplayController::UC8179:
      return "UC8179";
    case BoardConfig::DisplayController::UC8279C:
      return "UC8279C";
  }
  return "EPD";
}

const char* liveControllerName() {
  const char* live = display.controllerName();
  return (live && live[0] != '\0') ? live : controllerFallbackName(BoardConfig::ACTIVE.displayController);
}

const char* grayscaleCapLabel(const GfxRenderer& renderer) {
  if (renderer.grayscaleCapabilities(HalDisplay::GrayscaleMode::Direct).supported()) return "4-Lvl Direct";
  if (renderer.grayscaleCapabilities(HalDisplay::GrayscaleMode::Absolute).supported()) return "4-Lvl Abs";
  if (renderer.grayscaleCapabilities(HalDisplay::GrayscaleMode::Overlay).supported()) return "4-Lvl Overlay";
  return "1-Bit BW";
}

void formatGbOrMb(const uint64_t bytes, char* out, const size_t outCap) {
  constexpr uint64_t MIB = 1024ull * 1024ull;
  constexpr uint64_t GIB = 1024ull * MIB;
  if (bytes == 0) {
    std::snprintf(out, outCap, "None");
  } else if (bytes >= GIB) {
    const uint64_t tenths = (bytes * 10ull + GIB / 2ull) / GIB;
    std::snprintf(out, outCap, "%u.%u GB", static_cast<unsigned>(tenths / 10ull),
                  static_cast<unsigned>(tenths % 10ull));
  } else {
    std::snprintf(out, outCap, "%u MB", static_cast<unsigned>((bytes + MIB / 2ull) / MIB));
  }
}

void drawStatusBadge(const GfxRenderer& renderer, const int rightX, const int y, const bench::CheckStatus status) {
  const char* tag = bench::statusTag(status);
  const int tw = renderer.getTextWidth(SMALL_FONT_ID, tag, EpdFontFamily::BOLD);
  const int bw = tw + 12;
  const int bh = 20;
  const int bx = rightX - bw;
  if (status == bench::CheckStatus::Pass) {
    renderer.fillRoundedRect(bx, y, bw, bh, 5, Color::Black);
    renderer.drawText(SMALL_FONT_ID, bx + 6, y + 2, tag, false, EpdFontFamily::BOLD);
  } else {
    renderer.fillRoundedRect(bx, y, bw, bh, 5, Color::White);
    renderer.drawRoundedRect(bx, y, bw, bh, (status == bench::CheckStatus::Fail) ? 2 : 1, 5, true);
    renderer.drawText(SMALL_FONT_ID, bx + 6, y + 2, tag, true, EpdFontFamily::BOLD);
  }
}

const char* inputBtnLabel(const int idx) {
  switch (idx) {
    case 0:
      return "Back";
    case 1:
      return "Select";
    case 2:
      return "Left";
    case 3:
      return "Right";
    case 4:
      return "Up";
    case 5:
      return "Down";
    default:
      return "?";
  }
}

}  // namespace

const char* BenchmarkActivity::tabTitle(const int tab) {
  switch (tab) {
    case 0:
      return "Diag";
    case 1:
      return "Refresh";
    case 2:
      return "Gray";
    case 3:
      return "Pixels";
    case 4:
    default:
      return "Inputs";
  }
}

const char* BenchmarkActivity::refreshModeLabel(const RefreshModeChoice mode) {
  switch (mode) {
    case RefreshModeChoice::Turbo:
      return "TURBO";
    case RefreshModeChoice::Fast:
      return "FAST";
    case RefreshModeChoice::Half:
      return "HALF";
    case RefreshModeChoice::Full:
    default:
      return "FULL";
  }
}

BenchmarkActivity::RefreshModeChoice BenchmarkActivity::nextRefreshMode(const RefreshModeChoice cur,
                                                                        const bool turboSupported) {
  const int next = (static_cast<int>(cur) + 1) % 4;
  if (next == static_cast<int>(RefreshModeChoice::Turbo) && !turboSupported) {
    return RefreshModeChoice::Fast;
  }
  return static_cast<RefreshModeChoice>(next);
}

void BenchmarkActivity::ensureImuForInputsTab(const bool wantActive) {
#ifndef SIMULATOR
  if (wantActive && !imuAcquired && halTiltSensor.isAvailable()) {
    imuAcquired = halTiltSensor.acquireAppSensor();
  } else if (!wantActive && imuAcquired) {
    halTiltSensor.releaseAppSensor();
    imuAcquired = false;
  }
#else
  (void)wantActive;
#endif
}

void BenchmarkActivity::onEnter() {
  Activity::onEnter();
  activeTab.store(0, std::memory_order_relaxed);
  diagRunRequested.store(false, std::memory_order_relaxed);
  diagShowHardware.store(false, std::memory_order_relaxed);

  const bool turboOk = CrossPointSettings::fastUiRefreshSupported();
  const auto initMode = turboOk ? RefreshModeChoice::Turbo : RefreshModeChoice::Fast;
  refreshModeChoice.store(static_cast<uint8_t>(initMode), std::memory_order_relaxed);
  refreshLive.store(false, std::memory_order_relaxed);
  refreshScrubRequested.store(false, std::memory_order_relaxed);

  grayChartIdx.store(0, std::memory_order_relaxed);
  grayInverted.store(false, std::memory_order_relaxed);
  grayFullScrubRequested.store(false, std::memory_order_relaxed);

  pixelPatternIdx.store(0, std::memory_order_relaxed);
  pixelGhostInverted.store(false, std::memory_order_relaxed);
  pixelForceFull.store(false, std::memory_order_relaxed);

  inputLockActive.store(false, std::memory_order_relaxed);
  lastPressedBtn.store(-1, std::memory_order_relaxed);
  for (int i = 0; i < BTN_TEST_COUNT; ++i) {
    btnPressCounts[i].store(0, std::memory_order_relaxed);
  }
  imuHasSample.store(false, std::memory_order_relaxed);
  lastTapX.store(-1, std::memory_order_relaxed);
  lastTapY.store(-1, std::memory_order_relaxed);

  report = bench::DiagReport{};
  refreshStats.reset();
  statsMode = initMode;
  refreshFrameCount = 0;
  lastRefreshDrawUs = 0;
  lastGrayPassMs = 0;
  lastImuPollMs = 0;

  savedFrontlightPresent = Frontlight.present();
  if (savedFrontlightPresent) {
    savedFrontlightOn = Frontlight.isOn();
    savedFrontlightLevel = Frontlight.brightness();
    frontlightStepIdx = savedFrontlightOn ? 2 : 0;
  }

  renderer.setFastUiMode(false);
  userDirty.store(false, std::memory_order_relaxed);
  frameInFlight.store(true, std::memory_order_release);
  requestUpdate();
}

void BenchmarkActivity::onExit() {
  ensureImuForInputsTab(false);
  display.setOverlayFullTone(false);
  renderer.setRenderMode(GfxRenderer::BW);
  renderer.setFastUiMode(SETTINGS.fastUiRefresh != 0 && CrossPointSettings::fastUiRefreshSupported());
  if (savedFrontlightPresent) {
    Frontlight.setBrightness(savedFrontlightLevel);
    Frontlight.setOn(savedFrontlightOn);
  }
  if (Storage.exists(DIAG_SD_TMP_PATH)) {
    Storage.remove(DIAG_SD_TMP_PATH);
  }
  Activity::onExit();
}

void BenchmarkActivity::loop() {
  const int curTab = activeTab.load(std::memory_order_relaxed);

  // Inputs tab lock-in mode captures every key safely; hold Back (800 ms) unlocks.
  if (curTab == 4 && inputLockActive.load(std::memory_order_relaxed)) {
    if (mappedInput.wasLongPressed(MappedInputManager::Button::Back, 800)) {
      inputLockActive.store(false, std::memory_order_relaxed);
      userDirty.store(true, std::memory_order_release);
    } else {
      const MappedInputManager::Button buttons[BTN_TEST_COUNT] = {
          MappedInputManager::Button::Back,
          MappedInputManager::Button::Confirm,
          mappedInput.menuButton(MappedInputManager::Button::Left),
          mappedInput.menuButton(MappedInputManager::Button::Right),
          mappedInput.menuButton(MappedInputManager::Button::Up),
          mappedInput.menuButton(MappedInputManager::Button::Down),
      };
      for (int i = 0; i < BTN_TEST_COUNT; ++i) {
        if (mappedInput.wasPressed(buttons[i])) {
          btnPressCounts[i].fetch_add(1, std::memory_order_relaxed);
          lastPressedBtn.store(i, std::memory_order_relaxed);
          userDirty.store(true, std::memory_order_release);
          break;
        }
      }
    }
  } else {
    if (mappedInput.wasReleased(MappedInputManager::Button::Back)) {
      refreshLive.store(false, std::memory_order_relaxed);
      finish();
      return;
    }

    const auto navUp = mappedInput.menuButton(MappedInputManager::Button::Up);
    const auto navDown = mappedInput.menuButton(MappedInputManager::Button::Down);
    const auto navLeft = mappedInput.menuButton(MappedInputManager::Button::Left);
    const auto navRight = mappedInput.menuButton(MappedInputManager::Button::Right);

    bool changed = false;

    if (mappedInput.wasPressed(navRight)) {
      const int nextTab = (curTab + 1) % TAB_COUNT;
      activeTab.store(nextTab, std::memory_order_relaxed);
      refreshLive.store(false, std::memory_order_relaxed);
      ensureImuForInputsTab(nextTab == 4);
      changed = true;
    } else if (mappedInput.wasPressed(navLeft)) {
      const int nextTab = (curTab + TAB_COUNT - 1) % TAB_COUNT;
      activeTab.store(nextTab, std::memory_order_relaxed);
      refreshLive.store(false, std::memory_order_relaxed);
      ensureImuForInputsTab(nextTab == 4);
      changed = true;
    } else if (curTab == 0) {
      // Diag tab: Select runs full auto-diagnostic, Up/Down toggles Hardware Spec vs Scorecard
      if (mappedInput.wasReleased(MappedInputManager::Button::Confirm)) {
        diagRunRequested.store(true, std::memory_order_release);
        changed = true;
      } else if (mappedInput.wasPressed(navUp) || mappedInput.wasPressed(navDown)) {
        diagShowHardware.store(!diagShowHardware.load(std::memory_order_relaxed), std::memory_order_relaxed);
        changed = true;
      }
    } else if (curTab == 1) {
      // Refresh tab: Select toggles live loop, Up cycles waveform, Down runs clean full scrub
      if (mappedInput.wasReleased(MappedInputManager::Button::Confirm)) {
        refreshLive.store(!refreshLive.load(std::memory_order_relaxed), std::memory_order_relaxed);
        changed = true;
      } else if (mappedInput.wasPressed(navUp)) {
        const auto curM = static_cast<RefreshModeChoice>(refreshModeChoice.load(std::memory_order_relaxed));
        const auto nextM = nextRefreshMode(curM, CrossPointSettings::fastUiRefreshSupported());
        refreshModeChoice.store(static_cast<uint8_t>(nextM), std::memory_order_relaxed);
        changed = true;
      } else if (mappedInput.wasPressed(navDown)) {
        refreshScrubRequested.store(true, std::memory_order_release);
        changed = true;
      }
    } else if (curTab == 2) {
      // Gray tab: Select cycles chart, Up toggles polarity invert, Down forces Full refresh base
      if (mappedInput.wasReleased(MappedInputManager::Button::Confirm)) {
        const int next = (grayChartIdx.load(std::memory_order_relaxed) + 1) % GRAY_CHART_COUNT;
        grayChartIdx.store(next, std::memory_order_relaxed);
        changed = true;
      } else if (mappedInput.wasPressed(navUp)) {
        grayInverted.store(!grayInverted.load(std::memory_order_relaxed), std::memory_order_relaxed);
        changed = true;
      } else if (mappedInput.wasPressed(navDown)) {
        grayFullScrubRequested.store(true, std::memory_order_release);
        changed = true;
      }
    } else if (curTab == 3) {
      // Pixels tab: Select advances pattern, Up flips ghosting or previous pattern, Down forces Full scrub
      const int pat = pixelPatternIdx.load(std::memory_order_relaxed);
      if (mappedInput.wasReleased(MappedInputManager::Button::Confirm)) {
        pixelPatternIdx.store((pat + 1) % PIXEL_PATTERN_COUNT, std::memory_order_relaxed);
        pixelGhostInverted.store(false, std::memory_order_relaxed);
        changed = true;
      } else if (mappedInput.wasPressed(navUp)) {
        if (pat == 4) {
          pixelGhostInverted.store(!pixelGhostInverted.load(std::memory_order_relaxed), std::memory_order_relaxed);
        } else {
          pixelPatternIdx.store((pat + PIXEL_PATTERN_COUNT - 1) % PIXEL_PATTERN_COUNT, std::memory_order_relaxed);
        }
        changed = true;
      } else if (mappedInput.wasPressed(navDown)) {
        pixelForceFull.store(true, std::memory_order_release);
        changed = true;
      }
    } else if (curTab == 4) {
      // Inputs tab: Select enters lock-in key test, Up/Down steps frontlight if present or resets counts
      if (mappedInput.wasReleased(MappedInputManager::Button::Confirm)) {
        inputLockActive.store(true, std::memory_order_relaxed);
        changed = true;
      } else if (mappedInput.wasPressed(navUp)) {
        if (savedFrontlightPresent) {
          frontlightStepIdx = static_cast<uint8_t>((frontlightStepIdx + 1u) % 5u);
          const uint8_t pct = kFrontlightSteps[frontlightStepIdx];
          Frontlight.setOn(pct > 0);
          if (pct > 0) Frontlight.setBrightness(pct);
        } else {
          for (int i = 0; i < BTN_TEST_COUNT; ++i) btnPressCounts[i].store(0, std::memory_order_relaxed);
          lastPressedBtn.store(-1, std::memory_order_relaxed);
        }
        changed = true;
      } else if (mappedInput.wasPressed(navDown)) {
        for (int i = 0; i < BTN_TEST_COUNT; ++i) btnPressCounts[i].store(0, std::memory_order_relaxed);
        lastPressedBtn.store(-1, std::memory_order_relaxed);
        changed = true;
      }
    }

    if (changed) {
      userDirty.store(true, std::memory_order_release);
    }
  }

  // Optional touch probe and gentle IMU polling while on Inputs tab.
  if (activeTab.load(std::memory_order_relaxed) == 4) {
    if (mappedInput.hasTouch()) {
      int tx = 0;
      int ty = 0;
      if (mappedInput.wasScreenTapped(tx, ty)) {
        lastTapX.store(tx, std::memory_order_relaxed);
        lastTapY.store(ty, std::memory_order_relaxed);
        userDirty.store(true, std::memory_order_release);
      }
    }
#ifndef SIMULATOR
    if (imuAcquired) {
      const unsigned long now = millis();
      if (lastImuPollMs == 0 || now - lastImuPollMs >= IMU_POLL_MS) {
        lastImuPollMs = now;
        float ax = 0.0f, ay = 0.0f, az = -1.0f;
        if (halTiltSensor.readAccel(ax, ay, az)) {
          const int32_t mx = static_cast<int32_t>(ax * 1000.0f);
          const int32_t my = static_cast<int32_t>(ay * 1000.0f);
          const int32_t mz = static_cast<int32_t>(az * 1000.0f);
          const int32_t prevX = imuAxMilliG.exchange(mx, std::memory_order_relaxed);
          const int32_t prevY = imuAyMilliG.exchange(my, std::memory_order_relaxed);
          imuAzMilliG.store(mz, std::memory_order_relaxed);
          const bool wasSample = imuHasSample.exchange(true, std::memory_order_relaxed);
          if (!wasSample || std::abs(mx - prevX) >= 85 || std::abs(my - prevY) >= 85) {
            userDirty.store(true, std::memory_order_release);
          }
        }
      }
    }
#endif
  }

  // Strict 1:1 refresh pacing: schedule next render only once previous displayBuffer() completes.
  const bool isLiveRefresh =
      (activeTab.load(std::memory_order_relaxed) == 1) && refreshLive.load(std::memory_order_relaxed);
  const bool wantsFrame = isLiveRefresh || userDirty.load(std::memory_order_acquire);
  if (wantsFrame && !frameInFlight.exchange(true, std::memory_order_acq_rel)) {
    userDirty.store(false, std::memory_order_relaxed);
    requestUpdate();
  }
}

void BenchmarkActivity::drawHeaderAndTabs(const int tab, const char* badgeText, int& outBodyTop,
                                          int& outBodyBottom) const {
  const Rect safe = UITheme::getInstance().getScreenSafeArea(renderer, true, false);
  const int contentW = safe.width - OUTER_X * 2;
  const int headerY = safe.y + 8;

  renderer.drawText(UI_12_FONT_ID, safe.x + OUTER_X, headerY, "Display Bench", true, EpdFontFamily::BOLD);
  if (badgeText && badgeText[0] != '\0') {
    const int bw = renderer.getTextWidth(SMALL_FONT_ID, badgeText, EpdFontFamily::BOLD);
    renderer.fillRoundedRect(safe.x + safe.width - OUTER_X - bw - 12, headerY + 2, bw + 12, 22, 6, Color::Black);
    renderer.drawText(SMALL_FONT_ID, safe.x + safe.width - OUTER_X - bw - 6, headerY + 5, badgeText, false,
                      EpdFontFamily::BOLD);
  }

  const int tabY = headerY + renderer.getLineHeight(UI_12_FONT_ID) + 10;
  constexpr int TAB_H = 28;
  constexpr int TAB_GAP = 5;
  const int tabW = (contentW - TAB_GAP * (TAB_COUNT - 1)) / TAB_COUNT;
  for (int t = 0; t < TAB_COUNT; ++t) {
    const int tx = safe.x + OUTER_X + t * (tabW + TAB_GAP);
    const bool active = (t == tab);
    if (active) {
      renderer.fillRoundedRect(tx, tabY, tabW, TAB_H, 6, Color::Black);
    } else {
      renderer.drawRoundedRect(tx, tabY, tabW, TAB_H, 1, 6, true);
    }
    const char* lbl = tabTitle(t);
    const auto st = active ? EpdFontFamily::BOLD : EpdFontFamily::REGULAR;
    const int lw = renderer.getTextWidth(SMALL_FONT_ID, lbl, st);
    renderer.drawText(SMALL_FONT_ID, tx + std::max(2, (tabW - lw) / 2), tabY + 5, lbl, !active, st);
  }

  outBodyTop = tabY + TAB_H + 10;
  outBodyBottom = safe.y + safe.height - 8;
}

void BenchmarkActivity::runFullDiagnostic() {
  report = bench::DiagReport{};
  const Rect safe = UITheme::getInstance().getScreenSafeArea(renderer, true, false);
  const int contentW = safe.width - OUTER_X * 2;
  const int screenW = renderer.getScreenWidth();
  const int screenH = renderer.getScreenHeight();

  auto showProgress = [&](const char* stepTitle, const char* detail, const int pct, const bool altBars) {
    renderer.clearScreen(0xFF);
    int bodyTop = 0, bodyBottom = 0;
    drawHeaderAndTabs(0, "RUNNING", bodyTop, bodyBottom);
    const int cardY = bodyTop + 14;
    const int cardH = 128;
    renderer.drawRoundedRect(safe.x + OUTER_X, cardY, contentW, cardH, 2, 10, true);
    renderer.drawText(UI_10_FONT_ID, safe.x + OUTER_X + 14, cardY + 14, stepTitle, true, EpdFontFamily::BOLD);
    renderer.drawText(SMALL_FONT_ID, safe.x + OUTER_X + 14, cardY + 44, detail, true);

    const int barX = safe.x + OUTER_X + 14;
    const int barY = cardY + 78;
    const int barW = contentW - 28;
    const int barH = 22;
    renderer.drawRoundedRect(barX, barY, barW, barH, 2, 6, true);
    const int fillW = std::clamp((barW * pct) / 100, 0, barW);
    if (fillW > 2) renderer.fillRoundedRect(barX + 2, barY + 2, fillW - 4, barH - 4, 4, Color::Black);

    // High-contrast alternating bars below progress card so waveform sweeps flip real pixels
    const int testY = cardY + cardH + 20;
    const int testH = std::max(80, bodyBottom - testY - 12);
    constexpr int STRIPES = 8;
    const int stripeW = contentW / STRIPES;
    for (int s = 0; s < STRIPES; ++s) {
      const bool black = ((s & 1) == 0) ^ altBars;
      renderer.fillRect(safe.x + OUTER_X + s * stripeW, testY, stripeW, testH, black);
    }
    renderer.drawRect(safe.x + OUTER_X, testY, stripeW * STRIPES, testH, 2, true);
  };

  // Step 1/5: Pure CPU/RAM framebuffer draw throughput (clear + fill + dither + text)
  {
    const unsigned long tFill0 = micros();
    for (int i = 0; i < 4; ++i) {
      renderer.clearScreen(0xFF);
      renderer.fillRect(0, 0, screenW, screenH, true);
    }
    report.fillUs = static_cast<uint32_t>(std::max<unsigned long>(1, (micros() - tFill0) / 4ul));
    report.fillMpixTenths = bench::drawMpixTenths(static_cast<uint32_t>(screenW) * static_cast<uint32_t>(screenH),
                                                  report.fillUs);

    const unsigned long tDith0 = micros();
    renderer.clearScreen(0xFF);
    renderer.fillRectDither(0, 0, screenW, screenH, Color::DarkGray);
    report.ditherUs = static_cast<uint32_t>(std::max<unsigned long>(1, micros() - tDith0));

    const unsigned long tText0 = micros();
    renderer.clearScreen(0xFF);
    for (int row = 0; row < 10; ++row) {
      renderer.drawText(UI_10_FONT_ID, 24, 40 + row * 28, "CrossDeck 0123456789 Benchmark", true);
    }
    report.textUs = static_cast<uint32_t>(std::max<unsigned long>(1, micros() - tText0));
  }
  yield();

  // Step 2/5: Refresh waveform timing sweep (Turbo, Fast, Half, Full)
  report.turboSupported = CrossPointSettings::fastUiRefreshSupported();
  if (report.turboSupported) {
    bench::TimingStats turboStats;
    renderer.setFastUiMode(true);
    for (int i = 0; i < 4; ++i) {
      showProgress("Step 1/5 · Turbo UI LUT", "Measuring shortened single-phase refresh...", 15 + i * 4, (i & 1) != 0);
      const unsigned long t0 = millis();
      renderer.displayBuffer(HalDisplay::FAST_REFRESH);
      turboStats.record(static_cast<uint32_t>(std::max<unsigned long>(1, millis() - t0)));
    }
    renderer.setFastUiMode(false);
    report.turboAvgMs = turboStats.avgMs();
    report.turboHzTenths = turboStats.hzTenths();
  }
  yield();

  {
    bench::TimingStats fastStats;
    renderer.setFastUiMode(false);
    for (int i = 0; i < 3; ++i) {
      showProgress("Step 2/5 · Fast Waveform", "Measuring standard FAST_REFRESH latency...", 35 + i * 5, (i & 1) != 0);
      const unsigned long t0 = millis();
      renderer.displayBuffer(HalDisplay::FAST_REFRESH);
      fastStats.record(static_cast<uint32_t>(std::max<unsigned long>(1, millis() - t0)));
    }
    report.fastAvgMs = fastStats.avgMs();
    report.fastHzTenths = fastStats.hzTenths();
  }
  yield();

  {
    showProgress("Step 2/5 · Half Refresh", "Measuring balanced HALF_REFRESH settle...", 55, false);
    const unsigned long t0 = millis();
    renderer.displayBuffer(HalDisplay::HALF_REFRESH);
    report.halfMs = static_cast<uint32_t>(std::max<unsigned long>(1, millis() - t0));
  }
  yield();

  {
    showProgress("Step 2/5 · Full Refresh", "Measuring complete FULL_REFRESH waveform...", 68, true);
    const unsigned long t0 = millis();
    renderer.displayBuffer(HalDisplay::FULL_REFRESH);
    report.fullMs = static_cast<uint32_t>(std::max<unsigned long>(1, millis() - t0));
  }
  yield();

  // Step 3/5: True 4-Level Hardware Grayscale test
  const bool directGray = renderer.grayscaleCapabilities(HalDisplay::GrayscaleMode::Direct).supported();
  const bool absGray = directGray || renderer.grayscaleCapabilities(HalDisplay::GrayscaleMode::Absolute).supported();
  const bool overlayGray = renderer.grayscaleCapabilities(HalDisplay::GrayscaleMode::Overlay).supported();
  report.graySupported = directGray || absGray || overlayGray;
  if (report.graySupported) {
    int bodyTop = 0, bodyBottom = 0;
    const auto drawDiagGray = [&](const GfxRenderer::RenderMode mode) {
      renderer.setRenderMode(mode);
      if (mode == GfxRenderer::BW) {
        renderer.clearScreen(0xFF);
        drawHeaderAndTabs(0, "GRAY TEST", bodyTop, bodyBottom);
      } else {
        renderer.clearScreen(absGray ? 0xFF : 0x00);
        if (absGray) drawHeaderAndTabs(0, "GRAY TEST", bodyTop, bodyBottom);
      }
      const int y0 = bodyTop + 14;
      const int bandH = std::max(40, (bodyBottom - y0 - 16) / 4);
      for (int lvl = 0; lvl < 4; ++lvl) {
        drawGrayLevelRect(safe.x + OUTER_X, y0 + lvl * bandH, contentW, bandH - 4, static_cast<uint8_t>(lvl), absGray);
      }
    };

    display.setOverlayFullTone(true);
    const unsigned long tGray0 = millis();
    drawDiagGray(GfxRenderer::BW);
    bool baseOk = true;
    if (directGray) {
      baseOk = renderer.displayGrayscaleBase(HalDisplay::GrayscaleMode::Direct, HalDisplay::HALF_REFRESH);
    } else if (absGray) {
      baseOk = renderer.displayGrayscaleBase(HalDisplay::GrayscaleMode::Absolute, HalDisplay::HALF_REFRESH);
    } else {
      if (renderer.grayscaleCapabilities(HalDisplay::GrayscaleMode::Overlay).base == HalDisplay::GrayscaleBase::Combined) {
        renderer.displayGrayscaleBase(HalDisplay::HALF_REFRESH);
      } else {
        renderer.displayBuffer(HalDisplay::HALF_REFRESH);
        renderer.preconditionGrayscale();
      }
    }
    if (baseOk) {
      drawDiagGray(GfxRenderer::GRAYSCALE_LSB);
      renderer.copyGrayscaleLsbBuffers();
      drawDiagGray(GfxRenderer::GRAYSCALE_MSB);
      renderer.copyGrayscaleMsbBuffers();
      renderer.displayGrayBuffer();
    }
    report.grayMs = static_cast<uint32_t>(std::max<unsigned long>(1, millis() - tGray0));
    display.setOverlayFullTone(false);

    renderer.setRenderMode(GfxRenderer::BW);
    drawDiagGray(GfxRenderer::BW);
    renderer.cleanupGrayscaleWithFrameBuffer();
    lastGrayPassMs = report.grayMs;
  }
  report.displayStatus = (report.fastAvgMs > 0 && report.fullMs > 0) ? bench::CheckStatus::Pass : bench::CheckStatus::Fail;
  yield();

  // Step 4/5: SD Card 256 KB integrity, throughput & worst-stall latency test (always cleaned up)
  {
    auto heapBuf = makeUniqueNoThrow<uint8_t[]>(DIAG_SD_LARGE_CHUNK_BYTES);
    uint8_t stackBuf[DIAG_SD_CHUNK_BYTES];
    uint8_t* const buf = heapBuf ? heapBuf.get() : stackBuf;
    const uint32_t chunkBytes = heapBuf ? DIAG_SD_LARGE_CHUNK_BYTES : DIAG_SD_CHUNK_BYTES;
    const uint32_t totalBytes = chunkBytes * DIAG_SD_CHUNKS;
    report.sdTestKb = totalBytes / 1024u;
    report.sdMaxStallMs = 0;

    showProgress("Step 4/5 · SD Card Health", "Testing write/read speed, stalls & CRC...", 85, false);
    renderer.displayBuffer(HalDisplay::FAST_REFRESH);

    bool sdOk = Storage.ensureDirectoryExists("/.crossink");
    if (sdOk) {
      HalFile wf;
      if (Storage.openFileForWrite("BENCH", DIAG_SD_TMP_PATH, wf)) {
        const unsigned long tw0 = micros();
        uint32_t maxChunkUs = 0;
        for (uint32_t c = 0; c < DIAG_SD_CHUNKS && sdOk; ++c) {
          for (uint32_t i = 0; i < chunkBytes; ++i) {
            buf[i] = bench::diagPatternByte(c * chunkBytes + i);
          }
          const unsigned long cw0 = micros();
          if (wf.write(buf, chunkBytes) != chunkBytes) sdOk = false;
          const uint32_t cwUs = static_cast<uint32_t>(micros() - cw0);
          if (cwUs > maxChunkUs) maxChunkUs = cwUs;
        }
        wf.flush();
        wf.close();
        const uint32_t wUs = static_cast<uint32_t>(std::max<unsigned long>(1, micros() - tw0));
        if (sdOk) {
          report.sdWriteKbps = bench::throughputKbps(totalBytes, wUs);
          report.sdMaxStallMs = (maxChunkUs + 500u) / 1000u;
        }
      } else {
        sdOk = false;
      }
    }

    if (sdOk) {
      HalFile rf;
      if (Storage.openFileForRead("BENCH", DIAG_SD_TMP_PATH, rf)) {
        const unsigned long tr0 = micros();
        for (uint32_t c = 0; c < DIAG_SD_CHUNKS && sdOk; ++c) {
          if (rf.read(buf, chunkBytes) != static_cast<int>(chunkBytes)) {
            sdOk = false;
            break;
          }
          for (uint32_t i = 0; i < chunkBytes; ++i) {
            if (buf[i] != bench::diagPatternByte(c * chunkBytes + i)) {
              sdOk = false;
              break;
            }
          }
        }
        rf.close();
        const uint32_t rUs = static_cast<uint32_t>(std::max<unsigned long>(1, micros() - tr0));
        if (sdOk) report.sdReadKbps = bench::throughputKbps(totalBytes, rUs);
      } else {
        sdOk = false;
      }
    }

    Storage.remove(DIAG_SD_TMP_PATH);
    report.sdStatus = bench::DiagReport::evaluateSdCard(sdOk, report.sdWriteKbps, report.sdMaxStallMs);
  }
  yield();

  // Step 5/5: Heap, Power, RTC, and IMU sanity checks
  {
    const auto internalHeap = HalMemory::getInternalHeap();
    report.freeHeapKb = static_cast<uint32_t>(internalHeap.freeBytes / 1024u);
    report.maxBlockKb = static_cast<uint32_t>(internalHeap.largestBlockBytes / 1024u);
    report.heapFragPct = bench::fragmentationPct(internalHeap.freeBytes, internalHeap.largestBlockBytes);
    report.heapStatus = bench::DiagReport::evaluateHeap(internalHeap.freeBytes, internalHeap.largestBlockBytes);

    report.batteryPct = powerManager.getBatteryPercentage();
    report.powerStatus = bench::DiagReport::evaluatePower(report.batteryPct, gpio.isUsbConnected());
    report.rtcStatus = halClock.isAvailable() ? bench::CheckStatus::Pass : bench::CheckStatus::Skipped;

#ifndef SIMULATOR
    if (halTiltSensor.isAvailable()) {
      const bool tempAcquire = !imuAcquired && halTiltSensor.acquireAppSensor();
      float ax = 0.0f, ay = 0.0f, az = 0.0f;
      if (halTiltSensor.readAccel(ax, ay, az)) {
        const float mag = std::sqrt(ax * ax + ay * ay + az * az);
        report.imuMagMilliG = static_cast<int32_t>(mag * 1000.0f);
        report.imuStatus = bench::DiagReport::evaluateImuMagnitudeMilliG(report.imuMagMilliG);
      } else {
        report.imuStatus = bench::CheckStatus::Warn;
      }
      if (tempAcquire) halTiltSensor.releaseAppSensor();
    } else {
      report.imuStatus = bench::CheckStatus::Skipped;
    }
#else
    report.imuStatus = bench::CheckStatus::Skipped;
#endif
  }

  report.hasRun = true;
  diagShowHardware.store(false, std::memory_order_relaxed);
}

void BenchmarkActivity::renderDiagTab(const int tab) {
  if (diagRunRequested.exchange(false, std::memory_order_acq_rel)) {
    runFullDiagnostic();
  }

  renderer.clearScreen(0xFF);
  char badge[32];
  std::snprintf(badge, sizeof(badge), "%s", liveControllerName());
  int bodyTop = 0, bodyBottom = 0;
  drawHeaderAndTabs(tab, badge, bodyTop, bodyBottom);

  const Rect safe = UITheme::getInstance().getScreenSafeArea(renderer, true, false);
  const int leftX = safe.x + OUTER_X;
  const int contentW = safe.width - OUTER_X * 2;
  const bool showSpecs = !report.hasRun || diagShowHardware.load(std::memory_order_relaxed);

  int y = bodyTop + 2;
  char line[96];

  auto drawKvRow = [&](const char* key, const char* val) {
    renderer.drawText(SMALL_FONT_ID, leftX + 12, y, key, true, EpdFontFamily::BOLD);
    const int vw = renderer.getTextWidth(SMALL_FONT_ID, val);
    const int maxValW = contentW - 140;
    const std::string clipped = (vw > maxValW) ? renderer.truncatedText(SMALL_FONT_ID, val, maxValW) : std::string(val);
    const int cw = renderer.getTextWidth(SMALL_FONT_ID, clipped.c_str());
    renderer.drawText(SMALL_FONT_ID, leftX + contentW - 12 - cw, y, clipped.c_str(), true);
    y += 24;
  };

  if (showSpecs) {
    // Hardware & Display Profile card
    const int cardTop = y;
    y += 10;
    renderer.drawText(UI_10_FONT_ID, leftX + 12, y, "Device & Display Hardware", true, EpdFontFamily::BOLD);
    y += 28;

    std::snprintf(line, sizeof(line), "%s (%s r%u)", BoardConfig::ACTIVE.name, ESP.getChipModel(),
                  static_cast<unsigned>(ESP.getChipRevision()));
    drawKvRow("Device", line);

#ifndef SIMULATOR
    std::snprintf(line, sizeof(line), "%u MHz · %u MB Flash", static_cast<unsigned>(getCpuFrequencyMhz()),
                  static_cast<unsigned>(ESP.getFlashChipSize() / (1024u * 1024u)));
#else
    std::snprintf(line, sizeof(line), "Simulator · %u MB Flash",
                  static_cast<unsigned>(ESP.getFlashChipSize() / (1024u * 1024u)));
#endif
    drawKvRow("MCU / Flash", line);

    const char* panel = display.panelName();
    if (panel && panel[0] != '\0') {
      std::snprintf(line, sizeof(line), "%s (%s)", liveControllerName(), panel);
    } else {
      std::snprintf(line, sizeof(line), "%s", liveControllerName());
    }
    drawKvRow("Controller", line);

    std::snprintf(line, sizeof(line), "%dx%d (%u KB FB)", renderer.getScreenWidth(), renderer.getScreenHeight(),
                  static_cast<unsigned>((renderer.getBufferSize() + 512u) / 1024u));
    drawKvRow("Resolution", line);

    std::snprintf(line, sizeof(line), "%s · Turbo: %s", grayscaleCapLabel(renderer),
                  CrossPointSettings::fastUiRefreshSupported() ? "Yes" : "No");
    drawKvRow("Modes", line);

    const auto iHeap = HalMemory::getInternalHeap();
    const uint32_t frag = bench::fragmentationPct(iHeap.freeBytes, iHeap.largestBlockBytes);
    std::snprintf(line, sizeof(line), "%u/%u KB · Max %u KB (%u%% frag)",
                  static_cast<unsigned>(iHeap.freeBytes / 1024u), static_cast<unsigned>(iHeap.totalBytes / 1024u),
                  static_cast<unsigned>(iHeap.largestBlockBytes / 1024u), static_cast<unsigned>(frag));
    drawKvRow("Internal RAM", line);

    const auto psram = HalMemory::getPsramHeap();
    if (psram.totalBytes > 0) {
      std::snprintf(line, sizeof(line), "%u / %u KB free", static_cast<unsigned>(psram.freeBytes / 1024u),
                    static_cast<unsigned>(psram.totalBytes / 1024u));
      drawKvRow("PSRAM", line);
    }

    char sdCap[24];
    formatGbOrMb(Storage.sdTotalBytes(), sdCap, sizeof(sdCap));
    std::snprintf(line, sizeof(line), "%u%% (%s) · SD %s", static_cast<unsigned>(powerManager.getBatteryPercentage()),
                  gpio.isUsbConnected() ? "USB" : "Bat", sdCap);
    drawKvRow("Power & SD", line);

    std::snprintf(line, sizeof(line), "RTC:%s  IMU:%s  Light:%s  Touch:%s", halClock.isAvailable() ? "Y" : "N",
                  halTiltSensor.isAvailable() ? "Y" : "N", Frontlight.present() ? "Y" : "N",
                  mappedInput.hasTouch() ? "Y" : "N");
    drawKvRow("Sensors", line);

    y += 4;
    renderer.drawRoundedRect(leftX, cardTop, contentW, y - cardTop, 2, 10, true);

    // Run Diagnostic CTA card
    const int ctaY = y + 12;
    const int ctaH = std::min(126, std::max(84, bodyBottom - ctaY - 4));
    if (ctaY + 70 <= bodyBottom) {
      renderer.fillRoundedRect(leftX, ctaY, contentW, ctaH, 10, Color::Black);
      renderer.drawCenteredText(UI_10_FONT_ID, ctaY + 14, "Press Select to Run Full Diagnostic", false,
                                EpdFontFamily::BOLD);
      renderer.drawCenteredText(SMALL_FONT_ID, ctaY + 44, "Measures Turbo / Fast / Half / Full / Grayscale ms,", false);
      renderer.drawCenteredText(SMALL_FONT_ID, ctaY + 64, "framebuffer fill speed, 16 KB SD I/O & sensors.", false);
      if (report.hasRun && ctaH >= 104) {
        renderer.drawCenteredText(SMALL_FONT_ID, ctaY + 88, "Press Up / Down to view last scorecard", false,
                                  EpdFontFamily::BOLD);
      }
    }
  } else {
    // Diagnostic Scorecard view
    const bool allGood = (report.countByStatus(bench::CheckStatus::Fail) == 0 &&
                          report.countByStatus(bench::CheckStatus::Warn) == 0);
    const int bannerH = 38;
    if (allGood) {
      renderer.fillRoundedRect(leftX, y, contentW, bannerH, 8, Color::Black);
      renderer.drawCenteredText(UI_10_FONT_ID, y + 9, report.overallVerdict(), false, EpdFontFamily::BOLD);
    } else {
      renderer.drawRoundedRect(leftX, y, contentW, bannerH, 2, 8, true);
      renderer.drawCenteredText(UI_10_FONT_ID, y + 9, report.overallVerdict(), true, EpdFontFamily::BOLD);
    }
    y += bannerH + 10;

    // Display Timing Card
    const int timingTop = y;
    y += 8;
    renderer.drawText(UI_10_FONT_ID, leftX + 12, y, "Display & Draw Benchmarks", true, EpdFontFamily::BOLD);
    y += 26;

    if (report.turboSupported) {
      std::snprintf(line, sizeof(line), "%u ms  (%u.%u Hz)", static_cast<unsigned>(report.turboAvgMs),
                    static_cast<unsigned>(report.turboHzTenths / 10u),
                    static_cast<unsigned>(report.turboHzTenths % 10u));
    } else {
      std::snprintf(line, sizeof(line), "Not supported on board");
    }
    drawKvRow("Turbo UI LUT", line);

    std::snprintf(line, sizeof(line), "%u ms  (%u.%u Hz)", static_cast<unsigned>(report.fastAvgMs),
                  static_cast<unsigned>(report.fastHzTenths / 10u), static_cast<unsigned>(report.fastHzTenths % 10u));
    drawKvRow("Fast Refresh", line);

    std::snprintf(line, sizeof(line), "%u ms  ·  Full: %u ms", static_cast<unsigned>(report.halfMs),
                  static_cast<unsigned>(report.fullMs));
    drawKvRow("Half / Full", line);

    if (report.graySupported) {
      std::snprintf(line, sizeof(line), "%u ms  (%s)", static_cast<unsigned>(report.grayMs),
                    grayscaleCapLabel(renderer));
    } else {
      std::snprintf(line, sizeof(line), "BW Panel only");
    }
    drawKvRow("4-Level Gray", line);

    std::snprintf(line, sizeof(line), "Fill %uus (%u.%u MP/s) · Txt %uus", static_cast<unsigned>(report.fillUs),
                  static_cast<unsigned>(report.fillMpixTenths / 10u),
                  static_cast<unsigned>(report.fillMpixTenths % 10u), static_cast<unsigned>(report.textUs));
    drawKvRow("CPU Render", line);
    y += 4;
    renderer.drawRoundedRect(leftX, timingTop, contentW, y - timingTop, 2, 10, true);
    y += 10;

    // Subsystem Checks Card
    const int subTop = y;
    y += 8;
    renderer.drawText(UI_10_FONT_ID, leftX + 12, y, "Hardware Diagnostics", true, EpdFontFamily::BOLD);
    y += 26;

    auto drawCheckRow = [&](const char* label, const char* detail, const bench::CheckStatus st) {
      renderer.drawText(SMALL_FONT_ID, leftX + 12, y + 2, label, true, EpdFontFamily::BOLD);
      const std::string clipped = renderer.truncatedText(SMALL_FONT_ID, detail, contentW - 155);
      renderer.drawText(SMALL_FONT_ID, leftX + 94, y + 2, clipped.c_str(), true);
      drawStatusBadge(renderer, leftX + contentW - 10, y, st);
      y += 26;
    };

    std::snprintf(line, sizeof(line), "%s %dx%d", liveControllerName(), renderer.getScreenWidth(),
                  renderer.getScreenHeight());
    drawCheckRow("Display", line, report.displayStatus);

    std::snprintf(line, sizeof(line), "Free %u KB · Max %u KB (%u%% frag)", static_cast<unsigned>(report.freeHeapKb),
                  static_cast<unsigned>(report.maxBlockKb), static_cast<unsigned>(report.heapFragPct));
    drawCheckRow("Heap", line, report.heapStatus);

    if (report.sdStatus == bench::CheckStatus::Pass || report.sdStatus == bench::CheckStatus::Warn) {
      std::snprintf(line, sizeof(line), "W %u · R %u KB/s · %ums (%s)", static_cast<unsigned>(report.sdWriteKbps),
                    static_cast<unsigned>(report.sdReadKbps), static_cast<unsigned>(report.sdMaxStallMs),
                    report.sdStatus == bench::CheckStatus::Pass ? "Healthy" : "Slow");
    } else {
      std::snprintf(line, sizeof(line), "SD write/verify error (%u KB)", static_cast<unsigned>(report.sdTestKb));
    }
    drawCheckRow("SD Card", line, report.sdStatus);

    std::snprintf(line, sizeof(line), "%u%% · %s", static_cast<unsigned>(report.batteryPct),
                  gpio.isUsbConnected() ? "USB Connected" : "On Battery");
    drawCheckRow("Power", line, report.powerStatus);

    std::snprintf(line, sizeof(line), "%s", halClock.isAvailable() ? "Hardware RTC responding" : "No RTC hardware");
    drawCheckRow("RTC", line, report.rtcStatus);

    if (report.imuStatus == bench::CheckStatus::Skipped) {
      std::snprintf(line, sizeof(line), "No IMU present");
    } else {
      std::snprintf(line, sizeof(line), "|g| = %d.%02dg (expect ~1.00g)", static_cast<int>(report.imuMagMilliG / 1000),
                    static_cast<int>(std::abs(report.imuMagMilliG % 1000) / 10));
    }
    drawCheckRow("IMU", line, report.imuStatus);

    y += 4;
    renderer.drawRoundedRect(leftX, subTop, contentW, y - subTop, 2, 10, true);
  }

  const char* upDownLbl = report.hasRun ? (showSpecs ? "Score" : "Specs") : "Specs";
  const auto hints = mappedInput.mapMenuHints("Back", report.hasRun ? "Re-Run" : "Run", upDownLbl, upDownLbl, "<", ">");
  GUI.drawButtonHints(renderer, hints.front.btn1, hints.front.btn2, hints.front.btn3, hints.front.btn4);
  GUI.drawSideButtonHints(renderer, hints.sideTop, hints.sideBottom);
  renderer.setFastUiMode(false);
  renderer.displayBuffer(HalDisplay::HALF_REFRESH);
}

void BenchmarkActivity::renderRefreshTab(const int tab) {
  const auto modeChoice = static_cast<RefreshModeChoice>(refreshModeChoice.load(std::memory_order_relaxed));
  const bool live = refreshLive.load(std::memory_order_relaxed);
  const bool scrub = refreshScrubRequested.exchange(false, std::memory_order_acq_rel);

  if (modeChoice != statsMode || scrub) {
    statsMode = modeChoice;
    refreshStats.reset();
    refreshFrameCount = 0;
  }

  const unsigned long drawStart = micros();
  renderer.clearScreen(0xFF);

  char badge[32];
  std::snprintf(badge, sizeof(badge), "%s · %s", refreshModeLabel(modeChoice), live ? "LIVE" : "PAUSED");
  int bodyTop = 0, bodyBottom = 0;
  drawHeaderAndTabs(tab, badge, bodyTop, bodyBottom);

  const Rect safe = UITheme::getInstance().getScreenSafeArea(renderer, true, false);
  const int leftX = safe.x + OUTER_X;
  const int contentW = safe.width - OUTER_X * 2;
  int y = bodyTop + 2;

  // Live telemetry card
  const int statsH = 74;
  renderer.drawRoundedRect(leftX, y, contentW, statsH, 2, 8, true);
  char row1[80];
  char row2[80];
  const uint32_t avgHz = refreshStats.hzTenths();
  const uint32_t lastHz = refreshStats.lastHzTenths();
  if (refreshStats.count > 0) {
    std::snprintf(row1, sizeof(row1), "Last: %u ms (%u.%u Hz)  ·  Avg: %u ms (%u.%u Hz)",
                  static_cast<unsigned>(refreshStats.lastMs), static_cast<unsigned>(lastHz / 10u),
                  static_cast<unsigned>(lastHz % 10u), static_cast<unsigned>(refreshStats.avgMs()),
                  static_cast<unsigned>(avgHz / 10u), static_cast<unsigned>(avgHz % 10u));
    std::snprintf(row2, sizeof(row2), "Min: %u ms  ·  Max: %u ms  ·  Draw: %u us  ·  #%u",
                  static_cast<unsigned>(refreshStats.minMs), static_cast<unsigned>(refreshStats.maxMs),
                  static_cast<unsigned>(lastRefreshDrawUs), static_cast<unsigned>(refreshStats.count));
  } else {
    std::snprintf(row1, sizeof(row1), "Waveform: %s  ·  Press Select to Start Live Sweep",
                  refreshModeLabel(modeChoice));
    std::snprintf(row2, sizeof(row2), "Up: Change Waveform   ·   Down: Full Scrub & Reset");
  }
  const std::string c1 = renderer.truncatedText(SMALL_FONT_ID, row1, contentW - 20, EpdFontFamily::BOLD);
  const std::string c2 = renderer.truncatedText(SMALL_FONT_ID, row2, contentW - 20);
  renderer.drawText(SMALL_FONT_ID, leftX + 10, y + 12, c1.c_str(), true, EpdFontFamily::BOLD);
  renderer.drawText(SMALL_FONT_ID, leftX + 10, y + 40, c2.c_str(), true);
  y += statsH + 12;

  // Motion Sweep Track (sweeping bar + bouncing block against a ruler scale)
  const int trackH = 112;
  renderer.drawRoundedRect(leftX, y, contentW, trackH, 2, 8, true);
  renderer.drawText(SMALL_FONT_ID, leftX + 10, y + 6, "Motion & Frame Pacing Track", true, EpdFontFamily::BOLD);
  // Ruler ticks
  const int innerX = leftX + 12;
  const int innerW = contentW - 24;
  for (int t = 0; t <= 10; ++t) {
    const int tx = innerX + (innerW * t) / 10;
    renderer.drawLine(tx, y + 28, tx, y + ((t % 5 == 0) ? 38 : 34), true);
  }
  // Triangle-wave ping-pong motion across 20 steps so motion never teleports
  const int phase = static_cast<int>(refreshFrameCount % 32u);
  const int step = (phase <= 16) ? phase : (32 - phase);
  const int barW = 36;
  const int sweepX = innerX + ((innerW - barW) * step) / 16;
  renderer.fillRoundedRect(sweepX, y + 44, barW, 54, 4, Color::Black);
  char frameLbl[16];
  std::snprintf(frameLbl, sizeof(frameLbl), "%u", static_cast<unsigned>(refreshFrameCount % 1000u));
  const int fw = renderer.getTextWidth(SMALL_FONT_ID, frameLbl, EpdFontFamily::BOLD);
  renderer.drawText(SMALL_FONT_ID, sweepX + std::max(2, (barW - fw) / 2), y + 62, frameLbl, false, EpdFontFamily::BOLD);
  y += trackH + 12;

  // Ghosting & Contrast Stress Zone
  const int zoneH = std::max(140, bodyBottom - y - 4);
  renderer.drawRoundedRect(leftX, y, contentW, zoneH, 2, 8, true);
  renderer.drawText(SMALL_FONT_ID, leftX + 10, y + 8, "Contrast Flip & Ghosting Inspector", true, EpdFontFamily::BOLD);

  const int splitY = y + 32;
  const int splitH = std::max(80, zoneH - 44);
  const int halfW = (contentW - 30) / 2;
  const bool flip = (refreshFrameCount & 1u) != 0u;

  // Left half: alternating high-contrast checkerboard bars
  constexpr int BANDS = 6;
  const int bh = splitH / BANDS;
  for (int b = 0; b < BANDS; ++b) {
    const bool blk = ((b & 1) == 0) ^ flip;
    renderer.fillRect(leftX + 10, splitY + b * bh, halfW, bh, blk);
  }
  renderer.drawRect(leftX + 10, splitY, halfW, bh * BANDS, 2, true);

  // Right half: crisp text + alternating dark badge to reveal text ghosting
  const int rightX = leftX + 20 + halfW;
  renderer.drawRect(rightX, splitY, halfW, bh * BANDS, 1, true);
  const int blockH = (bh * BANDS) / 2;
  if (flip) {
    renderer.fillRect(rightX + 4, splitY + 4, halfW - 8, blockH - 6, true);
    renderer.drawText(UI_10_FONT_ID, rightX + 10, splitY + 14, "BLACK", false, EpdFontFamily::BOLD);
    renderer.drawText(SMALL_FONT_ID, rightX + 10, splitY + blockH + 10, "Check white", true);
    renderer.drawText(SMALL_FONT_ID, rightX + 10, splitY + blockH + 30, "for ghosting", true);
  } else {
    renderer.drawText(SMALL_FONT_ID, rightX + 10, splitY + 14, "Check white", true);
    renderer.drawText(SMALL_FONT_ID, rightX + 10, splitY + 34, "for ghosting", true);
    renderer.fillRect(rightX + 4, splitY + blockH + 2, halfW - 8, blockH - 6, true);
    renderer.drawText(UI_10_FONT_ID, rightX + 10, splitY + blockH + 14, "BLACK", false, EpdFontFamily::BOLD);
  }

  const auto hints = mappedInput.mapMenuHints("Back", live ? "Pause" : "Start", "Mode", "Scrub", "<", ">");
  GUI.drawButtonHints(renderer, hints.front.btn1, hints.front.btn2, hints.front.btn3, hints.front.btn4);
  GUI.drawSideButtonHints(renderer, hints.sideTop, hints.sideBottom);
  lastRefreshDrawUs = static_cast<uint32_t>(micros() - drawStart);

  // Present with exact selected hardware waveform
  HalDisplay::RefreshMode hwMode;
  bool useTurbo = false;
  if (scrub) {
    hwMode = HalDisplay::FULL_REFRESH;
  } else if (modeChoice == RefreshModeChoice::Turbo && CrossPointSettings::fastUiRefreshSupported()) {
    hwMode = HalDisplay::FAST_REFRESH;
    useTurbo = true;
  } else if (modeChoice == RefreshModeChoice::Fast) {
    hwMode = HalDisplay::FAST_REFRESH;
  } else if (modeChoice == RefreshModeChoice::Half) {
    hwMode = HalDisplay::HALF_REFRESH;
  } else {
    hwMode = HalDisplay::FULL_REFRESH;
  }

  renderer.setFastUiMode(useTurbo);
  const unsigned long t0 = millis();
  renderer.displayBuffer(hwMode);
  const uint32_t einkMs = static_cast<uint32_t>(std::max<unsigned long>(1, millis() - t0));

  if (live && !scrub) {
    refreshStats.record(einkMs);
    refreshFrameCount++;
  }
}

void BenchmarkActivity::drawGrayLevelRect(const int x, const int y, const int w, const int h, const uint8_t level,
                                          const bool absolute) const {
  if (w <= 0 || h <= 0) return;
  const auto mode = renderer.getRenderMode();
  if (mode == GfxRenderer::BW) {
    renderer.fillRect(x, y, w, h, level < 3u);
    return;
  }
  const auto px = grayPlanePixel(level, mode == GfxRenderer::GRAYSCALE_MSB, absolute);
  if (px.write) {
    renderer.fillRect(x, y, w, h, px.black);
  }
}

void BenchmarkActivity::drawBayerRect(const int x, const int y, const int w, const int h, const int darkness0to16,
                                      const bool inverted) const {
  if (w <= 0 || h <= 0) return;
  const int d = inverted ? (16 - darkness0to16) : darkness0to16;
  if (d <= 0) return;
  if (d >= 16) {
    renderer.fillRect(x, y, w, h, true);
    return;
  }
  for (int py = y; py < y + h; ++py) {
    for (int px = x; px < x + w; ++px) {
      if (bench::bayer4x4Black(px, py, d)) {
        renderer.drawPixel(px, py, true);
      }
    }
  }
}

void BenchmarkActivity::drawContinuousBayerBar(const int x, const int y, const int w, const int h,
                                               const bool inverted) const {
  if (w <= 1 || h <= 0) return;
  for (int dx = 0; dx < w; ++dx) {
    int d = bench::gradientToBayer16(dx, w);
    if (inverted) d = 16 - d;
    if (d <= 0) continue;
    if (d >= 16) {
      renderer.drawLine(x + dx, y, x + dx, y + h - 1, true);
      continue;
    }
    for (int py = y; py < y + h; ++py) {
      if (bench::bayer4x4Black(x + dx, py, d)) {
        renderer.drawPixel(x + dx, py, true);
      }
    }
  }
}

void BenchmarkActivity::drawGrayChartPass(const int chartIdx, const bool inverted, const bool absolute,
                                          const int bodyTop, const int bodyBottom) const {
  const auto mode = renderer.getRenderMode();
  const bool drawMonoChrome = (mode == GfxRenderer::BW || absolute);
  const Rect safe = UITheme::getInstance().getScreenSafeArea(renderer, true, false);
  const int leftX = safe.x + OUTER_X;
  const int contentW = safe.width - OUTER_X * 2;
  const bool hasHwGray = renderer.grayscaleCapabilities(HalDisplay::GrayscaleMode::Direct).supported() ||
                         renderer.grayscaleCapabilities(HalDisplay::GrayscaleMode::Absolute).supported() ||
                         renderer.grayscaleCapabilities(HalDisplay::GrayscaleMode::Overlay).supported();

  auto drawLabelOnGray = [&](const int lx, const int ly, const char* text, const bool blackInk,
                             const EpdFontFamily::Style style = EpdFontFamily::BOLD) {
    const bool planeInk = (mode == GfxRenderer::BW || absolute) ? blackInk : true;
    renderer.drawText(SMALL_FONT_ID, lx, ly, text, planeInk, style);
  };

  auto drawPatch = [&](const int x, const int y, const int w, const int h, uint8_t level) {
    if (inverted) level = static_cast<uint8_t>(3u - level);
    if (hasHwGray) {
      drawGrayLevelRect(x, y, w, h, level, absolute);
    } else if (drawMonoChrome) {
      static constexpr int kFallbackBayer[4] = {16, 11, 5, 0};
      drawBayerRect(x, y, w, h, kFallbackBayer[level & 3u], false);
    }
  };

  int y = bodyTop;
  if (chartIdx == 0) {
    // Chart 0: Combined Scale (4-Level HW Gray + Contrast Nest + 16-Step Bayer + Smooth Gradient)
    if (drawMonoChrome) {
      char info[72];
      if (lastGrayPassMs > 0) {
        std::snprintf(info, sizeof(info), "Hardware: %s  ·  %s  ·  Pass: %u ms", grayscaleCapLabel(renderer),
                      inverted ? "Inverted" : "Normal", static_cast<unsigned>(lastGrayPassMs));
      } else {
        std::snprintf(info, sizeof(info), "Hardware: %s  ·  %s", grayscaleCapLabel(renderer),
                      inverted ? "Inverted" : "Normal");
      }
      renderer.drawText(SMALL_FONT_ID, leftX, y, info, true, EpdFontFamily::BOLD);
    }
    y += 22;

    // 4-Level Hardware Grayscale Swatches
    static constexpr const char* kLevelNames[4] = {"0 Black", "1 Dark", "2 Light", "3 White"};
    const int swGap = 6;
    const int swW = (contentW - swGap * 3) / 4;
    const int swH = 104;
    for (int i = 0; i < 4; ++i) {
      const int sx = leftX + i * (swW + swGap);
      drawPatch(sx, y, swW, swH, static_cast<uint8_t>(i));
      if (drawMonoChrome) {
        renderer.drawRect(sx, y, swW, swH, 1, true);
      }
      const uint8_t eff = inverted ? static_cast<uint8_t>(3 - i) : static_cast<uint8_t>(i);
      const bool textBlack = (eff >= 2);
      const int lw = renderer.getTextWidth(SMALL_FONT_ID, kLevelNames[i], EpdFontFamily::BOLD);
      drawLabelOnGray(sx + std::max(2, (swW - lw) / 2), y + swH - 22, kLevelNames[i], textBlack);
    }
    y += swH + 14;

    // Nested Contrast Squares (edge halo & bleed inspection between every gray level pair)
    if (drawMonoChrome) {
      renderer.drawText(SMALL_FONT_ID, leftX, y, "Nested Tone Contrast (Halo / Bleed Check)", true,
                        EpdFontFamily::BOLD);
    }
    y += 20;
    const int nestH = 74;
    for (int i = 0; i < 4; ++i) {
      const int sx = leftX + i * (swW + swGap);
      const uint8_t outerLvl = static_cast<uint8_t>(i);
      const uint8_t innerLvl = static_cast<uint8_t>(3 - i);
      drawPatch(sx, y, swW, nestH, outerLvl);
      const int padX = swW / 4;
      const int padY = nestH / 4;
      drawPatch(sx + padX, y + padY, swW - padX * 2, nestH - padY * 2, innerLvl);
      if (drawMonoChrome) {
        renderer.drawRect(sx, y, swW, nestH, 1, true);
      }
    }
    y += nestH + 14;

    // 16-Step Ordered Bayer Dither Ramp (0/16 .. 16/16)
    if (drawMonoChrome) {
      renderer.drawText(SMALL_FONT_ID, leftX, y, "17-Step Bayer 4x4 Halftone Scale (0% -> 100%)", true,
                        EpdFontFamily::BOLD);
    }
    y += 20;
    const int stepH = 74;
    if (drawMonoChrome) {
      constexpr int STEPS = 17;
      for (int s = 0; s < STEPS; ++s) {
        const int x0 = leftX + (contentW * s) / STEPS;
        const int x1 = leftX + (contentW * (s + 1)) / STEPS;
        drawBayerRect(x0, y, x1 - x0, stepH, s, inverted);
      }
      renderer.drawRect(leftX, y, contentW, stepH, 2, true);
    }
    y += stepH + 12;

    // Continuous Gradient Bar
    const int gradH = std::min(76, std::max(36, bodyBottom - y - 24));
    if (drawMonoChrome && y + 36 <= bodyBottom) {
      renderer.drawText(SMALL_FONT_ID, leftX, y, "Continuous Smooth Halftone Gradient", true, EpdFontFamily::BOLD);
      y += 20;
      drawContinuousBayerBar(leftX, y, contentW, gradH, inverted);
      renderer.drawRect(leftX, y, contentW, gradH, 2, true);
    }
  } else if (chartIdx == 1) {
    // Chart 1: Full-Width 4-Level Uniformity Bands
    if (drawMonoChrome) {
      renderer.drawText(SMALL_FONT_ID, leftX, y, "Full-Width 4-Level Hardware Grayscale Uniformity", true,
                        EpdFontFamily::BOLD);
    }
    y += 22;
    const int availH = std::max(120, bodyBottom - y - 4);
    const int bandH = availH / 4;
    static constexpr const char* kBandLabels[4] = {
        "Level 0 · Pure Black (00)",
        "Level 1 · Dark Gray",
        "Level 2 · Light Gray",
        "Level 3 · Pure White (11)",
    };
    for (int i = 0; i < 4; ++i) {
      const int by = y + i * bandH;
      drawPatch(leftX, by, contentW, bandH - 4, static_cast<uint8_t>(i));
      if (drawMonoChrome) {
        renderer.drawRect(leftX, by, contentW, bandH - 4, 1, true);
      }
      const uint8_t eff = inverted ? static_cast<uint8_t>(3 - i) : static_cast<uint8_t>(i);
      drawLabelOnGray(leftX + 12, by + (bandH - 22) / 2, kBandLabels[i], eff >= 2);
    }
  } else {
    // Chart 2: 4x4 Halftone Swatch Matrix + Pixel Acuity Checkerboards
    if (drawMonoChrome) {
      renderer.drawText(SMALL_FONT_ID, leftX, y, "4x4 Bayer Matrix (1..16) & Micro-Pattern Acuity", true,
                        EpdFontFamily::BOLD);
      y += 22;
      constexpr int COLS = 4;
      constexpr int ROWS = 4;
      const int gap = 6;
      const int cellW = (contentW - gap * (COLS - 1)) / COLS;
      const int availH = std::max(220, bodyBottom - y - 96);
      const int cellH = std::max(40, (availH - gap * (ROWS - 1)) / ROWS);

      for (int r = 0; r < ROWS; ++r) {
        for (int c = 0; c < COLS; ++c) {
          const int step = r * COLS + c + 1;  // 1..16
          const int cx = leftX + c * (cellW + gap);
          const int cy = y + r * (cellH + gap);
          drawBayerRect(cx, cy, cellW, cellH, step, inverted);
          renderer.drawRect(cx, cy, cellW, cellH, 1, true);
          char pctBuf[12];
          std::snprintf(pctBuf, sizeof(pctBuf), "%d%%", (step * 100) / 16);
          const int tw = renderer.getTextWidth(SMALL_FONT_ID, pctBuf, EpdFontFamily::BOLD);
          const int pillW = tw + 8;
          renderer.fillRect(cx + 3, cy + 3, pillW, 18, false);
          renderer.drawText(SMALL_FONT_ID, cx + 7, cy + 4, pctBuf, true, EpdFontFamily::BOLD);
        }
      }

      y += ROWS * (cellH + gap) + 6;
      const int patH = std::max(44, bodyBottom - y - 4);
      static constexpr int kSizes[4] = {1, 2, 4, 8};
      static constexpr const char* kNames[4] = {"1x1", "2x2", "4x4", "8x8"};
      for (int p = 0; p < 4; ++p) {
        const int cx = leftX + p * (cellW + gap);
        const int sz = kSizes[p];
        for (int py = 0; py < patH; ++py) {
          for (int px = 0; px < cellW; ++px) {
            const bool blk = (((px / sz) + (py / sz)) & 1) == 0;
            if (blk ^ inverted) renderer.drawPixel(cx + px, y + py, true);
          }
        }
        renderer.drawRect(cx, y, cellW, patH, 1, true);
        renderer.fillRect(cx + 3, y + 3, 34, 18, false);
        renderer.drawText(SMALL_FONT_ID, cx + 6, y + 4, kNames[p], true, EpdFontFamily::BOLD);
      }
    }
  }
}

void BenchmarkActivity::renderGrayTab(const int tab) {
  const int chartIdx = grayChartIdx.load(std::memory_order_relaxed);
  const bool inverted = grayInverted.load(std::memory_order_relaxed);
  const bool forceFull = grayFullScrubRequested.exchange(false, std::memory_order_acq_rel);

  static constexpr const char* kChartTags[GRAY_CHART_COUNT] = {"1/3 SCALES", "2/3 BANDS", "3/3 MATRIX"};
  const bool directGray = renderer.grayscaleCapabilities(HalDisplay::GrayscaleMode::Direct).supported();
  const bool absGray = directGray || renderer.grayscaleCapabilities(HalDisplay::GrayscaleMode::Absolute).supported();
  const bool overlayGray = renderer.grayscaleCapabilities(HalDisplay::GrayscaleMode::Overlay).supported();
  const bool runHwGray = (chartIdx < 2) && (directGray || absGray || overlayGray);

  const auto hints = mappedInput.mapMenuHints("Back", "Chart", "Invert", "Scrub", "<", ">");
  const auto drawPass = [&](const GfxRenderer::RenderMode mode) {
    renderer.setRenderMode(mode);
    int bodyTop = 0, bodyBottom = 0;
    if (mode == GfxRenderer::BW) {
      renderer.clearScreen(0xFF);
      drawHeaderAndTabs(tab, kChartTags[chartIdx], bodyTop, bodyBottom);
    } else {
      renderer.clearScreen(absGray ? 0xFF : 0x00);
      if (absGray) {
        drawHeaderAndTabs(tab, kChartTags[chartIdx], bodyTop, bodyBottom);
      } else {
        const Rect safe = UITheme::getInstance().getScreenSafeArea(renderer, true, false);
        bodyTop = safe.y + 8 + renderer.getLineHeight(UI_12_FONT_ID) + 10 + 28 + 10;
        bodyBottom = safe.y + safe.height - 8;
      }
    }
    drawGrayChartPass(chartIdx, inverted, absGray, bodyTop, bodyBottom);
    GUI.drawButtonHints(renderer, hints.front.btn1, hints.front.btn2, hints.front.btn3, hints.front.btn4);
    if (mode == GfxRenderer::BW || absGray) {
      GUI.drawSideButtonHints(renderer, hints.sideTop, hints.sideBottom);
    }
  };

  renderer.setFastUiMode(false);
  if (!runHwGray) {
    drawPass(GfxRenderer::BW);
    renderer.displayBuffer(forceFull ? HalDisplay::FULL_REFRESH : HalDisplay::HALF_REFRESH);
    return;
  }

  display.setOverlayFullTone(true);
  const unsigned long t0 = millis();
  drawPass(GfxRenderer::BW);
  const HalDisplay::RefreshMode baseMode = forceFull ? HalDisplay::FULL_REFRESH : HalDisplay::HALF_REFRESH;
  bool baseOk = true;
  if (directGray) {
    baseOk = renderer.displayGrayscaleBase(HalDisplay::GrayscaleMode::Direct, baseMode);
  } else if (absGray) {
    baseOk = renderer.displayGrayscaleBase(HalDisplay::GrayscaleMode::Absolute, baseMode);
  } else {
    if (renderer.grayscaleCapabilities(HalDisplay::GrayscaleMode::Overlay).base == HalDisplay::GrayscaleBase::Combined) {
      renderer.displayGrayscaleBase(baseMode);
    } else {
      renderer.displayBuffer(baseMode);
      renderer.preconditionGrayscale();
    }
  }

  if (baseOk) {
    drawPass(GfxRenderer::GRAYSCALE_LSB);
    renderer.copyGrayscaleLsbBuffers();
    drawPass(GfxRenderer::GRAYSCALE_MSB);
    renderer.copyGrayscaleMsbBuffers();
    renderer.displayGrayBuffer();
  }
  lastGrayPassMs = static_cast<uint32_t>(std::max<unsigned long>(1, millis() - t0));
  display.setOverlayFullTone(false);

  // Restore clean BW baseline with zero extra RAM allocation
  drawPass(GfxRenderer::BW);
  renderer.cleanupGrayscaleWithFrameBuffer();
}

void BenchmarkActivity::renderPixelsTab(const int tab) {
  const int pat = pixelPatternIdx.load(std::memory_order_relaxed);
  const bool ghostInv = pixelGhostInverted.load(std::memory_order_relaxed);
  const bool forceFull = pixelForceFull.exchange(false, std::memory_order_acq_rel);
  const int screenW = renderer.getScreenWidth();
  const int screenH = renderer.getScreenHeight();

  renderer.setFastUiMode(false);

  // Patterns 1 & 2 are full-screen dead/stuck pixel inspection screens (edge-to-edge white / black)
  if (pat == 1 || pat == 2) {
    const bool allBlack = (pat == 2);
    renderer.clearScreen(allBlack ? 0x00 : 0xFF);
    const char* msg = allBlack ? "ALL BLACK (Check stuck white) · Select: Next · Back: Exit"
                               : "ALL WHITE (Check stuck black) · Select: Next · Back: Exit";
    renderer.drawCenteredText(SMALL_FONT_ID, screenH - 28, msg, !allBlack);
    renderer.displayBuffer(HalDisplay::FULL_REFRESH);
    return;
  }

  renderer.clearScreen(0xFF);
  static constexpr const char* kPatBadges[PIXEL_PATTERN_COUNT] = {"1/5 SHARP", "2/5 WHITE", "3/5 BLACK", "4/5 CHECK",
                                                                  "5/5 GHOST"};
  int bodyTop = 0, bodyBottom = 0;
  drawHeaderAndTabs(tab, kPatBadges[pat], bodyTop, bodyBottom);

  const Rect safe = UITheme::getInstance().getScreenSafeArea(renderer, true, false);
  const int leftX = safe.x + OUTER_X;
  const int contentW = safe.width - OUTER_X * 2;
  const int bodyH = std::max(160, bodyBottom - bodyTop - 4);

  if (pat == 0) {
    // Pattern 0: Edge-to-Edge Geometry, Line Gratings & Typography Sharpness
    renderer.drawRect(0, 0, screenW, screenH, 1, true);
    // Corner crosshairs (verify bezel alignment)
    renderer.drawLine(0, 12, 24, 12, true);
    renderer.drawLine(12, 0, 12, 24, true);
    renderer.drawLine(screenW - 25, 12, screenW - 1, 12, true);
    renderer.drawLine(screenW - 13, 0, screenW - 13, 24, true);

    int y = bodyTop + 2;
    char dimBuf[64];
    std::snprintf(dimBuf, sizeof(dimBuf), "Full Panel: %dx%d · Safe: %dx%d (1px Edge Frame)", screenW, screenH,
                  safe.width, safe.height);
    renderer.drawText(SMALL_FONT_ID, leftX, y, dimBuf, true, EpdFontFamily::BOLD);
    y += 22;

    // 1px, 2px, 3px vertical & horizontal line gratings
    const int boxW = (contentW - 16) / 3;
    const int boxH = 100;
    for (int g = 0; g < 3; ++g) {
      const int pitch = g + 1;
      const int bx = leftX + g * (boxW + 8);
      renderer.drawRect(bx, y, boxW, boxH, 1, true);
      // Top half vertical lines
      for (int px = bx + 2; px < bx + boxW - 2; px += pitch * 2) {
        renderer.fillRect(px, y + 2, pitch, boxH / 2 - 4, true);
      }
      // Bottom half horizontal lines
      for (int py = y + boxH / 2 + 2; py < y + boxH - 2; py += pitch * 2) {
        renderer.fillRect(bx + 2, py, boxW - 4, pitch, true);
      }
      char glbl[12];
      std::snprintf(glbl, sizeof(glbl), "%dpx", pitch);
      renderer.fillRect(bx + 4, y + 4, 30, 18, false);
      renderer.drawText(SMALL_FONT_ID, bx + 7, y + 5, glbl, true, EpdFontFamily::BOLD);
    }
    y += boxH + 14;

    // Concentric circles + diagonal focus target on left, typography sharpness ladder on right
    const int targetSize = std::min(150, std::max(100, (contentW - 16) / 3));
    const int cx = leftX + targetSize / 2;
    const int cy = y + targetSize / 2;
    renderer.drawRect(leftX, y, targetSize, targetSize, 1, true);
    renderer.drawLine(leftX, y, leftX + targetSize - 1, y + targetSize - 1, true);
    renderer.drawLine(leftX + targetSize - 1, y, leftX, y + targetSize - 1, true);
    for (int r = 14; r <= targetSize / 2 - 4; r += 16) {
      renderer.drawRoundedRect(cx - r, cy - r, r * 2, r * 2, 1, r, true);
    }

    const int tx = leftX + targetSize + 14;
    const int tw = contentW - targetSize - 14;
    int ty = y;
    renderer.drawText(UI_12_FONT_ID, tx, ty, "UI12 Bold AaBb09", true, EpdFontFamily::BOLD);
    ty += 28;
    renderer.drawText(UI_10_FONT_ID, tx, ty, "UI10 Regular AaBb09", true);
    ty += 24;
    renderer.drawText(SMALL_FONT_ID, tx, ty, "SMALL Regular 0123456789", true);
    ty += 20;
    renderer.fillRoundedRect(tx, ty, tw, 30, 6, Color::Black);
    renderer.drawText(UI_10_FONT_ID, tx + 8, ty + 5, "Inverted Crispness", false, EpdFontFamily::BOLD);
    ty += 36;
    renderer.fillRoundedRect(tx, ty, tw, 24, 6, Color::Black);
    renderer.drawText(SMALL_FONT_ID, tx + 8, ty + 4, "Small White-on-Black 0123", false);

    // Lower pixel alignment & aspect-ratio grid (32px square cells)
    const int gridY = y + targetSize + 14;
    const int gridH = bodyBottom - gridY - 6;
    if (gridH >= 64) {
      renderer.drawRect(leftX, gridY, contentW, gridH, 2, true);
      for (int gx = leftX + 32; gx < leftX + contentW; gx += 32) {
        renderer.drawLine(gx, gridY, gx, gridY + gridH - 1, true);
      }
      for (int gy = gridY + 32; gy < gridY + gridH; gy += 32) {
        renderer.drawLine(leftX, gy, leftX + contentW - 1, gy, true);
      }
      // Corner solid blocks to check edge bleed and alignment
      renderer.fillRect(leftX + 4, gridY + 4, 24, 24, true);
      renderer.fillRect(leftX + contentW - 28, gridY + gridH - 28, 24, 24, true);
    }
  } else if (pat == 3) {
    // Pattern 3: Split 1x1 fine checkerboard + 16x16 coarse checkerboard
    const int halfH = (bodyH - 12) / 2;
    for (int py = bodyTop; py < bodyTop + halfH; ++py) {
      for (int px = leftX; px < leftX + contentW; ++px) {
        if (((px + py) & 1) == 0) renderer.drawPixel(px, py, true);
      }
    }
    renderer.drawRect(leftX, bodyTop, contentW, halfH, 2, true);
    renderer.fillRect(leftX + 8, bodyTop + 8, 178, 22, false);
    renderer.drawText(SMALL_FONT_ID, leftX + 12, bodyTop + 10, "1x1 Fine Uniformity Check", true, EpdFontFamily::BOLD);

    const int botY = bodyTop + halfH + 12;
    for (int py = 0; py < halfH; ++py) {
      for (int px = 0; px < contentW; ++px) {
        if ((((px / 16) + (py / 16)) & 1) == 0) renderer.drawPixel(leftX + px, botY + py, true);
      }
    }
    renderer.drawRect(leftX, botY, contentW, halfH, 2, true);
    renderer.fillRect(leftX + 8, botY + 8, 186, 22, false);
    renderer.drawText(SMALL_FONT_ID, leftX + 12, botY + 10, "16x16 Contrast Checkerboard", true, EpdFontFamily::BOLD);
  } else {
    // Pattern 4: Interactive Ghosting Burn-In & Recovery Test
    int y = bodyTop + 2;
    renderer.drawText(SMALL_FONT_ID, leftX, y, "Up: Flip Polarity (FAST) · Down: Full Scrub", true,
                      EpdFontFamily::BOLD);
    y += 24;
    const int areaH = std::max(140, bodyBottom - y - 4);
    const int halfH = areaH / 2;

    if (!ghostInv) {
      renderer.fillRect(leftX, y, contentW, halfH - 4, true);
      renderer.drawCenteredText(UI_12_FONT_ID, y + halfH / 2 - 22, "HIGH CONTRAST", false, EpdFontFamily::BOLD);
      renderer.drawCenteredText(UI_10_FONT_ID, y + halfH / 2 + 8, "Press Up to flip to white", false);

      renderer.drawRect(leftX, y + halfH + 4, contentW, halfH - 8, 2, true);
      renderer.drawCenteredText(UI_10_FONT_ID, y + halfH + halfH / 2 - 10, "Clean white zone", true);
    } else {
      renderer.drawRect(leftX, y, contentW, halfH - 4, 2, true);
      renderer.drawCenteredText(UI_10_FONT_ID, y + halfH / 2 - 10, "Inspect here for ghosting!", true,
                                EpdFontFamily::BOLD);

      renderer.fillRect(leftX, y + halfH + 4, contentW, halfH - 8, true);
      renderer.drawCenteredText(UI_12_FONT_ID, y + halfH + halfH / 2 - 22, "HIGH CONTRAST", false, EpdFontFamily::BOLD);
      renderer.drawCenteredText(UI_10_FONT_ID, y + halfH + halfH / 2 + 8, "Down = Full Scrub", false);
    }
  }

  const char* upLbl = (pat == 4) ? "Flip" : "Prev";
  const auto hints = mappedInput.mapMenuHints("Back", "Next", upLbl, "Scrub", "<", ">");
  GUI.drawButtonHints(renderer, hints.front.btn1, hints.front.btn2, hints.front.btn3, hints.front.btn4);
  GUI.drawSideButtonHints(renderer, hints.sideTop, hints.sideBottom);

  HalDisplay::RefreshMode refresh = HalDisplay::HALF_REFRESH;
  if (forceFull) {
    refresh = HalDisplay::FULL_REFRESH;
  } else if (pat == 4) {
    refresh = HalDisplay::FAST_REFRESH;
  }
  renderer.displayBuffer(refresh);
}

void BenchmarkActivity::renderInputsTab(const int tab) {
  const bool locked = inputLockActive.load(std::memory_order_relaxed);
  const int lastBtn = lastPressedBtn.load(std::memory_order_relaxed);

  renderer.clearScreen(0xFF);
  int bodyTop = 0, bodyBottom = 0;
  drawHeaderAndTabs(tab, locked ? "KEY LOCK" : "SENSORS", bodyTop, bodyBottom);

  const Rect safe = UITheme::getInstance().getScreenSafeArea(renderer, true, false);
  const int leftX = safe.x + OUTER_X;
  const int contentW = safe.width - OUTER_X * 2;
  int y = bodyTop + 2;

  // Lock-in status banner
  const int banH = 34;
  if (locked) {
    renderer.fillRoundedRect(leftX, y, contentW, banH, 8, Color::Black);
    renderer.drawCenteredText(SMALL_FONT_ID, y + 8, "LOCKED: Press any key · Hold Back 1s to exit", false,
                              EpdFontFamily::BOLD);
  } else {
    renderer.drawRoundedRect(leftX, y, contentW, banH, 1, 8, true);
    renderer.drawCenteredText(SMALL_FONT_ID, y + 8, "Press Select to lock & test all 6 physical keys", true,
                              EpdFontFamily::BOLD);
  }
  y += banH + 12;

  // 3x2 physical button counter grid
  constexpr int COLS = 3;
  constexpr int GAP = 8;
  const int keyW = (contentW - GAP * (COLS - 1)) / COLS;
  const int keyH = 68;
  for (int i = 0; i < BTN_TEST_COUNT; ++i) {
    const int col = i % COLS;
    const int row = i / COLS;
    const int kx = leftX + col * (keyW + GAP);
    const int ky = y + row * (keyH + GAP);
    const bool active = (i == lastBtn);
    if (active) {
      renderer.fillRoundedRect(kx, ky, keyW, keyH, 8, Color::Black);
    } else {
      renderer.drawRoundedRect(kx, ky, keyW, keyH, 2, 8, true);
    }
    const char* name = inputBtnLabel(i);
    const int nw = renderer.getTextWidth(UI_10_FONT_ID, name, EpdFontFamily::BOLD);
    renderer.drawText(UI_10_FONT_ID, kx + (keyW - nw) / 2, ky + 10, name, !active, EpdFontFamily::BOLD);
    char cntBuf[24];
    std::snprintf(cntBuf, sizeof(cntBuf), "Hits: %u",
                  static_cast<unsigned>(btnPressCounts[i].load(std::memory_order_relaxed)));
    const int cw = renderer.getTextWidth(SMALL_FONT_ID, cntBuf);
    renderer.drawText(SMALL_FONT_ID, kx + (keyW - cw) / 2, ky + 40, cntBuf, !active);
  }
  y += 2 * (keyH + GAP) + 6;

  // Live Sensors Card (IMU Tilt Level, Battery/USB, Frontlight, Touch)
  const int cardH = std::max(120, bodyBottom - y - 4);
  renderer.drawRoundedRect(leftX, y, contentW, cardH, 2, 10, true);
  int sy = y + 10;
  renderer.drawText(UI_10_FONT_ID, leftX + 12, sy, "Live Hardware Probes", true, EpdFontFamily::BOLD);
  sy += 28;

  char buf[80];
  std::snprintf(buf, sizeof(buf), "Battery: %u%%  ·  USB: %s  ·  RTC: %s",
                static_cast<unsigned>(powerManager.getBatteryPercentage()),
                gpio.isUsbConnected() ? "Connected" : "No", halClock.isAvailable() ? "OK" : "None");
  renderer.drawText(SMALL_FONT_ID, leftX + 12, sy, buf, true);
  sy += 24;

  if (savedFrontlightPresent) {
    std::snprintf(buf, sizeof(buf), "Frontlight: %s (%u%%) · Press Up to step", Frontlight.isOn() ? "ON" : "OFF",
                  static_cast<unsigned>(Frontlight.brightness()));
    renderer.drawText(SMALL_FONT_ID, leftX + 12, sy, buf, true);
    sy += 24;
  }

  if (mappedInput.hasTouch()) {
    const int tx = lastTapX.load(std::memory_order_relaxed);
    const int ty = lastTapY.load(std::memory_order_relaxed);
    if (tx >= 0) {
      std::snprintf(buf, sizeof(buf), "Touch: Last tap (%d, %d)", tx, ty);
    } else {
      std::snprintf(buf, sizeof(buf), "Touch: Tap anywhere to verify coordinates");
    }
    renderer.drawText(SMALL_FONT_ID, leftX + 12, sy, buf, true);
    sy += 24;
  }

  if (halTiltSensor.isAvailable()) {
    const int32_t ax = imuAxMilliG.load(std::memory_order_relaxed);
    const int32_t ay = imuAyMilliG.load(std::memory_order_relaxed);
    const int32_t az = imuAzMilliG.load(std::memory_order_relaxed);
    const int32_t mag = static_cast<int32_t>(std::sqrt(static_cast<float>(ax * ax + ay * ay + az * az)));
    if (imuHasSample.load(std::memory_order_relaxed)) {
      std::snprintf(buf, sizeof(buf), "IMU: X %+d  Y %+d  Z %+d mG (|g|=%d)", static_cast<int>(ax),
                    static_cast<int>(ay), static_cast<int>(az), static_cast<int>(mag));
    } else {
      std::snprintf(buf, sizeof(buf), "IMU: Reading accelerometer...");
    }
    renderer.drawText(SMALL_FONT_ID, leftX + 12, sy, buf, true);
    sy += 24;

    // Compact spirit-level bullseye target when vertical room allows
    const int avail = (y + cardH) - sy - 10;
    if (avail >= 76) {
      const int rad = std::min(46, avail / 2 - 4);
      const int cx = leftX + contentW / 2;
      const int cy = sy + avail / 2;
      renderer.drawRoundedRect(cx - rad, cy - rad, rad * 2, rad * 2, 2, rad, true);
      renderer.drawRoundedRect(cx - rad / 2, cy - rad / 2, rad, rad, 1, rad / 2, true);
      renderer.drawLine(cx - rad, cy, cx + rad, cy, true);
      renderer.drawLine(cx, cy - rad, cx, cy + rad, true);
      const int bx = cx + std::clamp<int>((ax * (rad - 8)) / 1000, -(rad - 8), rad - 8);
      const int by = cy + std::clamp<int>((-ay * (rad - 8)) / 1000, -(rad - 8), rad - 8);
      renderer.fillRoundedRect(bx - 6, by - 6, 12, 12, 6, Color::Black);
    }
  } else {
    renderer.drawText(SMALL_FONT_ID, leftX + 12, sy, "IMU: Not present on this hardware", true);
  }

  const char* upLbl = savedFrontlightPresent ? "Light" : "Reset";
  const auto hints = mappedInput.mapMenuHints(locked ? "Hold" : "Back", locked ? "Test" : "Lock", upLbl, "Reset", "<",
                                              ">");
  GUI.drawButtonHints(renderer, hints.front.btn1, hints.front.btn2, hints.front.btn3, hints.front.btn4);
  GUI.drawSideButtonHints(renderer, hints.sideTop, hints.sideBottom);
  renderer.setFastUiMode(false);
  renderer.displayBuffer(HalDisplay::FAST_REFRESH);
}

void BenchmarkActivity::render(RenderLock&&) {
  const int tab = activeTab.load(std::memory_order_relaxed);
  switch (tab) {
    case 0:
      renderDiagTab(tab);
      break;
    case 1:
      renderRefreshTab(tab);
      break;
    case 2:
      renderGrayTab(tab);
      break;
    case 3:
      renderPixelsTab(tab);
      break;
    case 4:
    default:
      renderInputsTab(tab);
      break;
  }

  // Release handoff AFTER displayBuffer() completes so live loops pace strictly 1:1 with the glass.
  frameInFlight.store(false, std::memory_order_release);
}

}  // namespace apps
