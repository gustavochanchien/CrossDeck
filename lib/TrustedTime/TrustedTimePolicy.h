#pragma once

#include <cstdint>

namespace trustedtime {

// Below this the clock was obviously never set (2025-01-01 UTC).
constexpr int64_t MIN_VALID_EPOCH = 1735689600LL;
// Above this a value is a fault, not a date (2100-01-01 UTC).
constexpr int64_t MAX_VALID_EPOCH = 4102444800LL;
// Maximum forward jump accepted over an already-stored floor from a single source (1 year).
constexpr int64_t MAX_UNCONFIRMED_LEAD_SECS = 31536000LL;

constexpr bool isPlausibleEpoch(const int64_t epoch) {
  return epoch >= MIN_VALID_EPOCH && epoch <= MAX_VALID_EPOCH;
}

// Returns true if `candidate` is a safe, plausible clock reading relative to
// an existing `storedFloor` (0 if unset). Rejects timestamps outside the
// 2025..2100 window or jumping more than a year ahead of an established floor.
constexpr bool isAcceptableEpochForFloor(const int64_t candidate, const int64_t storedFloor) {
  if (!isPlausibleEpoch(candidate)) return false;
  if (storedFloor >= MIN_VALID_EPOCH && candidate - storedFloor > MAX_UNCONFIRMED_LEAD_SECS) {
    return false;
  }
  return true;
}

}  // namespace trustedtime
