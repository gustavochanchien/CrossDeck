#pragma once

#include <cstdint>

namespace reader {

// Tracks whether the currently displayed reader page was painted with a fast
// partial refresh and should automatically perform one crisp ghost-clearing
// full refresh after the reader settles on the page without interacting.
//
// Invariants:
// - Never fires if the page already rendered with a clean/full refresh.
// - Never fires while an overlay, popup, end-of-book screen, or background
//   build is active.
// - Fires at most ONCE per settled page (never repeats while reading or idling
//   toward auto-sleep).
// - Any user interaction resets the settle timer so rapid page flipping stays
//   100% fast and flash-free.
struct IdleCleanState {
  static constexpr uint32_t DEFAULT_SETTLE_MS = 4000;

  bool pending = false;
  uint32_t settledAtMs = 0;

  void onPageRendered(const uint32_t nowMs, const bool usedCleanRefresh) {
    if (usedCleanRefresh) {
      pending = false;
      settledAtMs = 0;
    } else {
      pending = true;
      settledAtMs = nowMs;
    }
  }

  void noteUserActivity(const uint32_t nowMs) {
    if (pending) {
      settledAtMs = nowMs;
    }
  }

  void cancel() {
    pending = false;
    settledAtMs = 0;
  }

  bool pollTrigger(const uint32_t nowMs, const bool blocked, const uint32_t settleDelayMs = DEFAULT_SETTLE_MS) {
    if (!pending) return false;
    if (blocked) return false;
    if (static_cast<uint32_t>(nowMs - settledAtMs) < settleDelayMs) return false;
    pending = false;
    settledAtMs = 0;
    return true;
  }
};

}  // namespace reader
