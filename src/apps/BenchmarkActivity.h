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
  bool preventAutoSleep() override {
    return refreshLive.load(std::memory_order_relaxed) || battRunning.load(std::memory_order_relaxed);
  }

 private:
  static constexpr int TAB_COUNT = 6;  // Diag, Refresh, Gray, Pixels, Inputs, Battery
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
  void getTabBarGeometry(int& outLeftX, int& outTabY, int& outTabW, int& outTabH, int& outGap) const;
  void drawHeaderAndTabs(int tab, const char* badgeText, int& outBodyTop, int& outBodyBottom) const;
  void renderDiagTab(int tab);
  void runFullDiagnostic();
  void renderRefreshTab(int tab);
  void renderGrayTab(int tab);
  void renderPixelsTab(int tab);
  void renderInputsTab(int tab);
  void renderBatteryTab(int tab);
  void renderBatteryBookPage(const bench::BatteryBenchResult& snap, bool fullRefresh, const char* headerOverride);
  void renderBatteryTelemetry(int tab, const bench::BatteryBenchResult& snap, const char* radioNote);
  void renderPowerStudyDashboard(int tab);

  void drawGrayChartPass(int chartIdx, bool inverted, bool absolute, int bodyTop, int bodyBottom) const;
  void drawGrayLevelRect(int x, int y, int w, int h, uint8_t level, bool absolute) const;
  void drawBayerRect(int x, int y, int w, int h, int darkness0to16, bool inverted) const;
  void drawContinuousBayerBar(int x, int y, int w, int h, bool inverted) const;

  void ensureImuForInputsTab(bool wantActive);
  void sampleBatteryLive(uint16_t& outPct, uint16_t& outMv) const;
  void loadLastBatteryResult();
  void saveBatteryCheckpoint(const bench::BatteryBenchResult& res);
  void loadLastPowerProfile();
  void savePowerProfileCheckpoint(const bench::DevicePowerProfile& prof);
  void startBatteryTest();
  void stopBatteryTest(const char* reason);
  void tickBatteryTest();
  void enterStudyStage(bench::StudyStage stage);
  void finishCurrentStudyStage(bool aborted);
  void tickPowerStudy();
  bool beginWifiAttempt(size_t credIndex);
  bool runWifiKeepaliveProbe();
  bool runWifiDownloadBurst(uint32_t maxDurationMs, uint32_t& outBytes, uint32_t& outElapsedMs);
  void releaseBatterySubsystems();

  // Main-task state
  bool imuAcquired = false;
  bool savedFrontlightPresent = false;
  bool savedFrontlightOn = false;
  uint8_t savedFrontlightLevel = 0;
  uint8_t frontlightStepIdx = 0;
  unsigned long lastImuPollMs = 0;

  // Main-task battery test & multi-stage power study runtime state
  unsigned long battStartMs = 0;
  unsigned long battLastSampleMs = 0;
  unsigned long battLastActionMs = 0;
  unsigned long battLastBleServiceMs = 0;
  unsigned long battWifiAttemptMs = 0;
  unsigned long battWifiRetryAfterMs = 0;
  uint32_t battLastCheckpointSec = 0;
  uint16_t battLastCheckpointPct = 100;
  size_t battWifiCredIdx = 0;
  bool battWifiActivated = false;
  bool battWifiConnecting = false;
  bool battBleActivated = false;
  uint8_t battSavedBleEnabled = 0;
  bool battFrontlightOverridden = false;
  uint64_t battDlBytes = 0;
  uint32_t battDlActiveMs = 0;

  bool studyActive = false;
  bench::StudyStage studyStage = bench::StudyStage::Idle;
  unsigned long studyStageStartMs = 0;
  unsigned long studyStageBaseMs = 0;
  unsigned long studyWifiConnectedMs = 0;
  uint16_t studyStageBasePct = 0;
  uint16_t studyStageBaseMv = 0;
  uint16_t studyPreWifiRestingMv = 0;
  uint32_t studyStageBaseTurns = 0;
  uint64_t studyStageBaseDlBytes = 0;
  uint32_t studyStageBaseDlMs = 0;
  bool studyStageSettled = false;
  bool studyWifiSagMeasured = false;
  bool studyWifiAvailable = false;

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

  // Battery tab state (scalars atomic; structs/buffers synced under RenderLock)
  std::atomic<uint8_t> battProfileIdx{0};
  std::atomic<uint8_t> battTargetIdx{0};
  std::atomic<uint8_t> studyDurationIdx{0};
  std::atomic<bool> battRunning{false};
  bench::BatteryBenchResult battLive{};
  bench::BatteryBenchResult battLastSaved{};
  bench::DevicePowerProfile studyLiveProfile{};
  bench::DevicePowerProfile lastPowerProfile{};
  uint8_t studyStageStates[bench::kStudyStageCount]{};
  char studyStageSummary[bench::kStudyStageCount][36]{};
  uint32_t studyStageElapsedSec = 0;
  uint32_t studyStageTargetSec = 180;
  bool studyStageInSettle = true;
  uint16_t battIdlePct = 0;
  uint16_t battIdleMv = 0;
  bool battIdleUsb = false;
  bool battPendingFullRefresh = false;
  char battRadioNote[64] = "";
  char battNotice[64] = "";
  // Idle touch hitboxes updated during render (guarded by RenderLock)
  int battProfileRowY = 0;
  int battTargetRowY = 0;
  int battStartBtnY = 0;
  int battStartBtnH = 0;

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
