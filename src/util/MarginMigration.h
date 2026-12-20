#pragma once

#include <algorithm>
#include <cstdint>

namespace margins {

static constexpr uint8_t MIN_MARGIN = 5;
static constexpr uint8_t MAX_MARGIN = 40;
static constexpr uint8_t STEP_MARGIN = 5;

inline uint8_t clampMargin(const int value) {
  return static_cast<uint8_t>(std::clamp<int>(value, MIN_MARGIN, MAX_MARGIN));
}

struct MarginResolution {
  uint8_t horizontal = MIN_MARGIN;
  uint8_t vertical = MIN_MARGIN;
  bool migrated = false;
};

// Migrates legacy single `screenMargin` into independent horizontal/vertical margins
// when the new keys are absent from settings.json, while honoring explicit H/V values.
inline MarginResolution resolveMargins(const bool hasLegacy, const int legacyVal, const bool hasHorizontal,
                                       const int horizontalVal, const bool hasVertical, const int verticalVal) {
  MarginResolution out;
  const uint8_t fallback = hasLegacy ? clampMargin(legacyVal) : MIN_MARGIN;
  if (hasHorizontal) {
    out.horizontal = clampMargin(horizontalVal);
  } else {
    out.horizontal = fallback;
    if (hasLegacy) out.migrated = true;
  }
  if (hasVertical) {
    out.vertical = clampMargin(verticalVal);
  } else {
    out.vertical = fallback;
    if (hasLegacy) out.migrated = true;
  }
  return out;
}

}  // namespace margins
