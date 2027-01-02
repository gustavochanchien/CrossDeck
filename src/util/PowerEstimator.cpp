#include "PowerEstimator.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

#include "apps/BenchmarkSuite.h"

#if defined(ESP_PLATFORM) && !defined(SIMULATOR)
#include <Arduino.h>
#include <HalGPIO.h>
#include <HalPowerManager.h>
#include <HalStorage.h>
#endif

namespace {

constexpr uint16_t kMinValidMv = 2000;
constexpr uint16_t kMaxValidMv = 5000;
constexpr float kMinObservedMvPerMin = 0.15f;
constexpr float kRisingMvPerMinThresh = -0.50f;
constexpr float kMinPctPerHour = 0.5f;
constexpr float kMaxPctPerHour = 80.0f;

// Lightweight in-memory EMA across active download sessions in the current boot
// (never persisted to internal flash/NVS). Helps bridge flat mid-plateau voltage
// segments on subsequent downloads in the same session.
bool gHasLearnedRate = false;
float gLearnedPctPerHour = 0.0f;
float gLearnedMvPerMin = 0.0f;

// Cached per-device Wi-Fi download drain profile loaded lazily from SD
// (/.crossink/power_profile.json) once per session (stack-only read, zero heap).
bool gProfileLoadAttempted = false;
bool gHasDeviceProfile = false;
float gProfilePctPerHour = 0.0f;
float gProfileMvPerMin = 0.0f;

// Universal 1S Li-ion / LiPo OCV slope (mV per 1% SoC) by operating voltage band.
// Conservative 5.0 mV/% floor on the mid-plateau prevents ADC jitter from
// overestimating battery drain on voltage-only boards.
float localMvPerPct(const uint16_t mv) {
  if (mv >= 4060) return 11.0f;
  if (mv >= 3920) return 7.0f;
  if (mv >= 3740) return 5.0f;
  if (mv >= 3650) return 7.5f;
  return 12.0f;
}

}  // namespace

void PowerEstimator::clearLearnedRate() {
  gHasLearnedRate = false;
  gLearnedPctPerHour = 0.0f;
  gLearnedMvPerMin = 0.0f;
  gProfileLoadAttempted = false;
  gHasDeviceProfile = false;
  gProfilePctPerHour = 0.0f;
  gProfileMvPerMin = 0.0f;
}

void PowerEstimator::invalidateDeviceProfile() {
  gProfileLoadAttempted = false;
  gHasDeviceProfile = false;
  gProfilePctPerHour = 0.0f;
  gProfileMvPerMin = 0.0f;
}

void PowerEstimator::setDeviceProfileRate(const float pctPerHour, const float mvPerMin) {
  gProfileLoadAttempted = true;
  if (pctPerHour >= kMinPctPerHour) {
    gHasDeviceProfile = true;
    gProfilePctPerHour = std::clamp(pctPerHour, kMinPctPerHour, kMaxPctPerHour);
    gProfileMvPerMin = std::max(0.0f, mvPerMin);
  } else {
    gHasDeviceProfile = false;
    gProfilePctPerHour = 0.0f;
    gProfileMvPerMin = 0.0f;
  }
}

bool PowerEstimator::loadDeviceProfile() {
  if (gProfileLoadAttempted) {
    return gHasDeviceProfile;
  }
  gProfileLoadAttempted = true;
#if defined(ESP_PLATFORM) && !defined(SIMULATOR)
  HalFile file;
  if (!Storage.openFileForRead("PWR", bench::kPowerProfilePath, file)) {
    return false;
  }
  char buf[512];
  const int n = file.read(buf, sizeof(buf) - 1);
  file.close();
  if (n <= 0) {
    return false;
  }
  buf[n] = '\0';
  bench::DevicePowerProfile profile{};
  if (bench::parsePowerProfileJson(buf, profile) && profile.valid && profile.wifiDlPctPerHrTenths > 0u) {
    gProfilePctPerHour =
        std::clamp(static_cast<float>(profile.wifiDlPctPerHrTenths) * 0.1f, kMinPctPerHour, kMaxPctPerHour);
    gProfileMvPerMin = static_cast<float>(profile.wifiDlMvPerHr) / 60.0f;
    gHasDeviceProfile = true;
  }
#endif
  return gHasDeviceProfile;
}

void PowerEstimator::clearBaseline() {
  baselineReady_ = false;
  baseMs_ = 0;
  lastSampleMs_ = 0;
  baseMv_ = 0;
  lastMv_ = 0;
  basePct_ = 0;
  lastPct_ = 0;
  maxPctStep_ = 0;
  sampleCount_ = 0;
  voltageRising_ = false;
  sumX_ = 0.0;
  sumY_ = 0.0;
  sumXX_ = 0.0;
  sumXY_ = 0.0;
  liveRateValid_ = false;
  liveMvPerMin_ = 0.0f;
  livePctPerHour_ = 0.0f;
}

void PowerEstimator::reset(const uint32_t nowMs) {
  loadDeviceProfile();
  startMs_ = nowMs;
  lastPollMs_ = 0;
  initialized_ = true;
  usbConnected_ = false;
  clearBaseline();
}

void PowerEstimator::addSample(const uint32_t nowMs, const uint16_t batteryMv, const uint16_t batteryPct,
                               const bool usbConnected) {
  if (!initialized_) {
    reset(nowMs);
  }
  lastPollMs_ = nowMs;

  if (usbConnected) {
    usbConnected_ = true;
    startMs_ = nowMs;
    clearBaseline();
    return;
  }

  if (usbConnected_) {
    // Just transitioned off USB power; start a clean settle window.
    usbConnected_ = false;
    startMs_ = nowMs;
    clearBaseline();
  }

  if (batteryMv < kMinValidMv || batteryMv > kMaxValidMv) {
    return;
  }

  // Wait past the initial Wi-Fi TX IR voltage-sag transient before anchoring baseline.
  if (static_cast<uint32_t>(nowMs - startMs_) < kSettleMs) {
    return;
  }

  const uint16_t clampedPct = std::min<uint16_t>(batteryPct, 100u);
  if (!baselineReady_) {
    baselineReady_ = true;
    baseMs_ = nowMs;
    lastSampleMs_ = nowMs;
    baseMv_ = batteryMv;
    lastMv_ = batteryMv;
    basePct_ = clampedPct;
    lastPct_ = clampedPct;
    maxPctStep_ = 0;
    sampleCount_ = 1;
    sumX_ = 0.0;
    sumY_ = 0.0;
    sumXX_ = 0.0;
    sumXY_ = 0.0;
    return;
  }

  if (static_cast<uint32_t>(nowMs - lastSampleMs_) < kMinSampleIntervalMs) {
    return;
  }

  const double x = static_cast<double>(static_cast<uint32_t>(nowMs - baseMs_)) * 0.001;
  const double y = static_cast<double>(static_cast<int32_t>(batteryMv) - static_cast<int32_t>(baseMv_));
  sumX_ += x;
  sumY_ += y;
  sumXX_ += x * x;
  sumXY_ += x * y;
  ++sampleCount_;

  const uint16_t step = (clampedPct < lastPct_) ? static_cast<uint16_t>(lastPct_ - clampedPct)
                                                : static_cast<uint16_t>(clampedPct - lastPct_);
  if (step > maxPctStep_) {
    maxPctStep_ = step;
  }

  lastSampleMs_ = nowMs;
  lastMv_ = batteryMv;
  lastPct_ = clampedPct;

  recomputeLiveRate();
}

void PowerEstimator::recomputeLiveRate() {
  if (!baselineReady_ || sampleCount_ < kMinSamples) {
    liveRateValid_ = false;
    return;
  }
  const uint32_t elapsedMs = static_cast<uint32_t>(lastSampleMs_ - baseMs_);
  if (elapsedMs < kMinWindowMs) {
    liveRateValid_ = false;
    return;
  }

  const double elapsedSec = static_cast<double>(elapsedMs) * 0.001;
  const double n = static_cast<double>(sampleCount_);
  const double denom = n * sumXX_ - sumX_ * sumX_;

  bool hasMvSlope = false;
  float mvPerMin = 0.0f;
  if (denom > 1.0) {
    const double slopeMvPerSec = (n * sumXY_ - sumX_ * sumY_) / denom;
    mvPerMin = static_cast<float>(-slopeMvPerSec * 60.0);
    hasMvSlope = true;
  }

  voltageRising_ = (hasMvSlope && mvPerMin < kRisingMvPerMinThresh);
  if (voltageRising_) {
    liveRateValid_ = false;
    return;
  }

  bool hasMvRate = false;
  float mvPctPerHour = 0.0f;
  if (hasMvSlope && mvPerMin >= kMinObservedMvPerMin) {
    const uint16_t avgMv = static_cast<uint16_t>((static_cast<uint32_t>(baseMv_) + lastMv_) / 2u);
    mvPctPerHour = (mvPerMin * 60.0f) / localMvPerPct(avgMv);
    hasMvRate = true;
  }

  // Trust direct percentage delta only on fine-grained (1%) fuel gauges; coarse
  // 10%-notched ADC tables jump by 10% across boundaries (maxPctStep_ >= 5).
  bool hasSocRate = false;
  float socPctPerHour = 0.0f;
  uint16_t pctDrop = 0;
  if (basePct_ > lastPct_) {
    pctDrop = static_cast<uint16_t>(basePct_ - lastPct_);
    if (pctDrop >= 2u && maxPctStep_ <= 3u) {
      socPctPerHour = static_cast<float>(pctDrop) * 3600.0f / static_cast<float>(elapsedSec);
      hasSocRate = true;
    }
  }

  float combinedPctPerHour = 0.0f;
  if (hasSocRate && hasMvRate) {
    combinedPctPerHour = (pctDrop >= 3u) ? socPctPerHour : (0.7f * socPctPerHour + 0.3f * mvPctPerHour);
  } else if (hasSocRate) {
    combinedPctPerHour = socPctPerHour;
  } else if (hasMvRate) {
    combinedPctPerHour = mvPctPerHour;
  } else {
    liveRateValid_ = false;
    return;
  }

  combinedPctPerHour = std::clamp(combinedPctPerHour, kMinPctPerHour, kMaxPctPerHour);
  liveRateValid_ = true;
  liveMvPerMin_ = std::max(0.0f, mvPerMin);
  livePctPerHour_ = combinedPctPerHour;

  if (!gHasLearnedRate) {
    gHasLearnedRate = true;
    gLearnedPctPerHour = livePctPerHour_;
    gLearnedMvPerMin = liveMvPerMin_;
  } else {
    gLearnedPctPerHour = 0.85f * gLearnedPctPerHour + 0.15f * livePctPerHour_;
    gLearnedMvPerMin = 0.85f * gLearnedMvPerMin + 0.15f * liveMvPerMin_;
  }
}

void PowerEstimator::sampleNow() {
#if defined(ESP_PLATFORM) && !defined(SIMULATOR)
  const uint32_t nowMs = static_cast<uint32_t>(::millis());
  if (initialized_ && lastPollMs_ != 0 && static_cast<uint32_t>(nowMs - lastPollMs_) < kMinSampleIntervalMs) {
    return;
  }
  const bool usb = gpio.isUsbConnected();
  const uint16_t mv = usb ? 0u : powerManager.getBatteryMillivolts();
  const uint16_t pct = usb ? 0u : powerManager.getBatteryPercentage();
  addSample(nowMs, mv, pct, usb);
#endif
}

bool PowerEstimator::estimateForRemainingSec(const uint64_t remainingSec, Estimate& out) const {
  if (usbConnected_ || remainingSec == 0) {
    return false;
  }

  const bool settledReady =
      baselineReady_ && sampleCount_ >= kMinSamples && static_cast<uint32_t>(lastSampleMs_ - baseMs_) >= kMinWindowMs;

  float pctPerHour = 0.0f;
  float mvPerMin = 0.0f;
  if (settledReady && liveRateValid_) {
    if (gHasDeviceProfile) {
      // Smoothly blend learned per-device Power Study profile with live session slope
      // (25% live at 10s post-settle -> 85% live by 40s post-settle).
      const uint32_t elapsedMs = static_cast<uint32_t>(lastSampleMs_ - baseMs_);
      const float liveWeight =
          std::clamp(0.25f + (static_cast<float>(elapsedMs - kMinWindowMs) / 30000.0f) * 0.60f, 0.25f, 0.85f);
      pctPerHour = liveWeight * livePctPerHour_ + (1.0f - liveWeight) * gProfilePctPerHour;
      mvPerMin = liveWeight * liveMvPerMin_ + (1.0f - liveWeight) * gProfileMvPerMin;
    } else {
      pctPerHour = livePctPerHour_;
      mvPerMin = liveMvPerMin_;
    }
  } else if (settledReady && gHasLearnedRate && !voltageRising_) {
    pctPerHour = gLearnedPctPerHour;
    mvPerMin = gLearnedMvPerMin;
  } else if (gHasDeviceProfile && !voltageRising_) {
    // Immediate calibrated estimate from the device's SD power profile right from second 0.
    pctPerHour = gProfilePctPerHour;
    mvPerMin = gProfileMvPerMin;
  } else {
    return false;
  }

  const double costPct = (static_cast<double>(pctPerHour) * static_cast<double>(remainingSec)) / 3600.0;
  const long roundedTenths = std::lround(costPct * 10.0);
  const uint16_t clampedTenths = static_cast<uint16_t>(std::clamp<long>(roundedTenths, 0L, 1000L));

  out.estPctTenths = clampedTenths;
  out.mvPerMin = mvPerMin;
  out.pctPerHour = pctPerHour;
  return true;
}

bool PowerEstimator::estimateForTransfer(const uint64_t bytesDone, const uint64_t bytesTotal,
                                         const uint64_t bytesPerSec, Estimate& out) const {
  loadDeviceProfile();
  if (bytesTotal <= bytesDone || bytesPerSec == 0) {
    return false;
  }
  const uint64_t remBytes = bytesTotal - bytesDone;
  const uint64_t remSec = (remBytes + bytesPerSec - 1ULL) / bytesPerSec;
  return estimateForRemainingSec(remSec, out);
}

size_t PowerEstimator::formatCost(const uint16_t estPctTenths, char* buf, const size_t bufSize) {
  if (!buf || bufSize < 12) return 0;
  int n = 0;
  if (estPctTenths == 0) {
    n = std::snprintf(buf, bufSize, "~<0.1%% batt");
  } else if (estPctTenths < 100) {
    n = std::snprintf(buf, bufSize, "~%u.%u%% batt", static_cast<unsigned>(estPctTenths / 10u),
                      static_cast<unsigned>(estPctTenths % 10u));
  } else {
    const unsigned whole = static_cast<unsigned>((estPctTenths + 5u) / 10u);
    n = std::snprintf(buf, bufSize, "~%u%% batt", whole);
  }
  if (n <= 0) return 0;
  return std::min<size_t>(static_cast<size_t>(n), bufSize - 1);
}
