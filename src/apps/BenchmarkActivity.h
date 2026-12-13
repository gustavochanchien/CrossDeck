#pragma once

#include <atomic>
#include <cstdint>

#include "BenchmarkSuite.h"
#include "activities/Activity.h"

namespace apps {

class BenchmarkActivity final : public Activity {
 public:
  BenchmarkActivity(GfxRenderer& renderer, MappedInputManager& mappedInput)
      : Activity("Benchmark", renderer, mappedInput) {}

  void onEnter() override;
  void onExit() override;
  void loop() override;
  void render(RenderLock&& lock) override;
  bool controlsFastUiMode() const override { return true; }

 private:
  static constexpr int TAB_COUNT = 5;  // Diag, Refresh, Gray, Pixels, Inputs
  static constexpr int BTN_TEST_COUNT = 6;
  static constexpr int GRAY_CHART_COUNT = 3;
  static constexpr int PIXEL_PATTERN_COUNT = 5;

  enum class RefreshModeChoice : uint8_t {
    Turbo = 0,
    Fast = 1,
    Half = 2,
    Full = 3,
  };

  static const char* tabTitle(int tab);
  static const char* refreshModeLabel(RefreshModeChoice mode);
  static RefreshModeChoice nextRefreshMode(RefreshModeChoice cur, bool turboSupported);

  // Render helpers (render task)
  void drawHeaderAndTabs(int tab, const char* badgeText, int& outBodyTop, int& outBodyBottom) const;
  void renderDiagTab(int tab);
  void runFullDiagnostic();
  void renderRefreshTab(int tab);
  void renderGrayTab(int tab);
  void renderPixelsTab(int tab);
  void renderInputsTab(int tab);

  void drawGrayChartPass(int chartIdx, bool inverted, bool absolute, int bodyTop, int bodyBottom) const;
  void drawGrayLevelRect(int x, int y, int w, int h, uint8_t level, bool absolute) const;
  void drawBayerRect(int x, int y, int w, int h, int darkness0to16, bool inverted) const;
  void drawContinuousBayerBar(int x, int y, int w, int h, bool inverted) const;

  void ensureImuForInputsTab(bool wantActive);

  // Main-task state
  bool imuAcquired = false;
  bool savedFrontlightPresent = false;
  bool savedFrontlightOn = false;
  uint8_t savedFrontlightLevel = 0;
  uint8_t frontlightStepIdx = 0;
  unsigned long lastImuPollMs = 0;

  // Lock-free main -> render task state
  std::atomic<int> activeTab{0};
  std::atomic<bool> diagRunRequested{false};
  std::atomic<bool> diagShowHardware{false};

  std::atomic<uint8_t> refreshModeChoice{static_cast<uint8_t>(RefreshModeChoice::Fast)};
  std::atomic<bool> refreshLive{false};
  std::atomic<bool> refreshScrubRequested{false};

  std::atomic<int> grayChartIdx{0};
  std::atomic<bool> grayInverted{false};
  std::atomic<bool> grayFullScrubRequested{false};

  std::atomic<int> pixelPatternIdx{0};
  std::atomic<bool> pixelGhostInverted{false};
  std::atomic<bool> pixelForceFull{false};

  std::atomic<bool> inputLockActive{false};
  std::atomic<int> lastPressedBtn{-1};
  std::atomic<uint32_t> btnPressCounts[BTN_TEST_COUNT]{};
  std::atomic<int32_t> imuAxMilliG{0};
  std::atomic<int32_t> imuAyMilliG{0};
  std::atomic<int32_t> imuAzMilliG{-1000};
  std::atomic<bool> imuHasSample{false};
  std::atomic<int> lastTapX{-1};
  std::atomic<int> lastTapY{-1};

  // 1:1 refresh pacing for live refresh test
  std::atomic<bool> frameInFlight{false};
  std::atomic<bool> userDirty{false};

  // Render-task owned benchmark state
  bench::DiagReport report;
  bench::TimingStats refreshStats;
  RefreshModeChoice statsMode = RefreshModeChoice::Fast;
  uint32_t refreshFrameCount = 0;
  uint32_t lastRefreshDrawUs = 0;
  uint32_t lastGrayPassMs = 0;
};

}  // namespace apps
