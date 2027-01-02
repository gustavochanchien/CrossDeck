#pragma once

#include <cstddef>
#include <cstdint>

// Device-agnostic dynamic battery cost estimator for active Wi-Fi downloads
// and heavy sessions. Derives discharge rate strictly from live battery
// millivolt and percentage observations on the current device (zero per-device
// wattage/mA constants). Ignores initial Wi-Fi TX IR voltage sag via a settle
// window and suppresses estimates while USB-powered or before enough settled
// samples exist.
class PowerEstimator {
 public:
  struct Estimate {
    uint16_t estPctTenths = 0;  // Estimated remaining battery cost in 0.1% units (e.g. 12 = 1.2%)
    float mvPerMin = 0.0f;      // Observed battery voltage drop rate (mV/min, >= 0)
    float pctPerHour = 0.0f;    // Observed battery drain rate (%/hour, > 0)
  };

  static constexpr uint32_t kSettleMs = 6000;             // Ignore initial Wi-Fi TX IR voltage sag
  static constexpr uint32_t kMinWindowMs = 10000;         // Minimum post-settle observation window
  static constexpr uint32_t kMinSampleIntervalMs = 1500;  // Minimum spacing between accepted samples
  static constexpr uint16_t kMinSamples = 3;              // Minimum post-settle samples

  void reset(uint32_t nowMs);

  // Record a live battery sample. While usbConnected is true, clears discharge
  // tracking so plugged-in sessions never produce bogus drain estimates; if
  // unplugged later, a fresh settle window starts cleanly.
  void addSample(uint32_t nowMs, uint16_t batteryMv, uint16_t batteryPct, bool usbConnected);

  // Convenience sampler for on-device callers (reads HalGPIO + HalPowerManager,
  // rate-limited to kMinSampleIntervalMs). No-op on host builds.
  void sampleNow();

  // Compute remaining battery cost for a known remaining duration (seconds).
  // Returns false when USB-powered, remainingSec == 0, or insufficient settled
  // observations exist to produce a trustworthy rate.
  bool estimateForRemainingSec(uint64_t remainingSec, Estimate& out) const;

  // Compute remaining battery cost from transfer progress and throughput.
  bool estimateForTransfer(uint64_t bytesDone, uint64_t bytesTotal, uint64_t bytesPerSec, Estimate& out) const;

  // Format estPctTenths as e.g. "~1.2% batt", "~<0.1% batt", or "~12% batt".
  // Returns characters written (excluding NUL), or 0 on error.
  static size_t formatCost(uint16_t estPctTenths, char* buf, size_t bufSize);

  // Lazily load the learned per-device Wi-Fi download drain rate from SD
  // (/.crossink/power_profile.json) once per session using stack buffers only.
  // Returns true if a calibrated device profile rate is loaded.
  static bool loadDeviceProfile();

  // Force the next loadDeviceProfile() call to re-read /.crossink/power_profile.json
  // (called after DisplayBench saves a newly completed Power Study).
  static void invalidateDeviceProfile();

  // Directly seed the calibrated per-device profile rate (also used by host tests).
  static void setDeviceProfileRate(float pctPerHour, float mvPerMin);

  // Clear the lightweight in-memory session EMA and cached device profile (useful for unit tests).
  static void clearLearnedRate();

 private:
  uint32_t startMs_ = 0;
  uint32_t baseMs_ = 0;
  uint32_t lastSampleMs_ = 0;
  uint32_t lastPollMs_ = 0;

  uint16_t baseMv_ = 0;
  uint16_t lastMv_ = 0;
  uint16_t basePct_ = 0;
  uint16_t lastPct_ = 0;
  uint16_t maxPctStep_ = 0;
  uint16_t sampleCount_ = 0;

  bool initialized_ = false;
  bool baselineReady_ = false;
  bool usbConnected_ = false;
  bool voltageRising_ = false;

  // OLS accumulators centered at (baseMs_, baseMv_): x in seconds, y in mV.
  double sumX_ = 0.0;
  double sumY_ = 0.0;
  double sumXX_ = 0.0;
  double sumXY_ = 0.0;

  bool liveRateValid_ = false;
  float liveMvPerMin_ = 0.0f;
  float livePctPerHour_ = 0.0f;

  void clearBaseline();
  void recomputeLiveRate();
};
