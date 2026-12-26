#pragma once

#include <cstdint>

namespace touchword {

// Must mirror CrossPointSettings::TOUCH_WORD_SELECTION and TOUCH_PALM_MARGIN.
enum class Mode : uint8_t {
  Off = 0,
  LongPress = 1,
  Standard = 2,
};

static constexpr unsigned long DELIBERATE_HOLD_MS = 600;
static constexpr int MAX_STATIONARY_DRIFT_PX = 12;

inline int palmMarginPixels(const uint8_t palmSetting) {
  switch (palmSetting) {
    case 1:
      return 12;
    case 2:
      return 24;
    default:
      return 0;
  }
}

// Returns true when (x, y) falls inside the outer bezel palm-rejection band.
inline bool isInPalmMargin(const int x, const int y, const int screenWidth, const int screenHeight,
                           const int marginPx) {
  if (marginPx <= 0 || screenWidth <= 0 || screenHeight <= 0) return false;
  return x < marginPx || x >= (screenWidth - marginPx) || y < marginPx || y >= (screenHeight - marginPx);
}

// Gate for the SDK's standard touch long-press trigger (Mode::Standard).
inline bool allowStandardLongPress(const uint8_t modeSetting, const int x, const int y, const int screenWidth,
                                   const int screenHeight, const uint8_t palmSetting) {
  if (modeSetting != static_cast<uint8_t>(Mode::Standard)) return false;
  return !isInPalmMargin(x, y, screenWidth, screenHeight, palmMarginPixels(palmSetting));
}

// Deliberate stationary-hold guard for Mode::LongPress.
// Rejects bezel touches, short brushes (< 600 ms), and moving contacts (>= 12 px drift).
class DeliberateHoldGuard {
 public:
  void reset() {
    tracking_ = false;
    suppressed_ = false;
    triggered_ = false;
    anchorX_ = 0;
    anchorY_ = 0;
    downMs_ = 0;
  }

  bool update(const bool isHeld, const int x, const int y, const unsigned long nowMs, const int screenWidth,
              const int screenHeight, const uint8_t palmSetting, int& outX, int& outY) {
    if (!isHeld) {
      reset();
      return false;
    }

    if (!tracking_) {
      tracking_ = true;
      anchorX_ = x;
      anchorY_ = y;
      downMs_ = nowMs;
      triggered_ = false;
      suppressed_ = isInPalmMargin(x, y, screenWidth, screenHeight, palmMarginPixels(palmSetting));
      return false;
    }

    if (suppressed_ || triggered_) {
      return false;
    }

    const int dx = x - anchorX_;
    const int dy = y - anchorY_;
    if ((dx * dx + dy * dy) >= (MAX_STATIONARY_DRIFT_PX * MAX_STATIONARY_DRIFT_PX)) {
      suppressed_ = true;
      return false;
    }

    if (static_cast<unsigned long>(nowMs - downMs_) >= DELIBERATE_HOLD_MS) {
      triggered_ = true;
      outX = anchorX_;
      outY = anchorY_;
      return true;
    }
    return false;
  }

 private:
  bool tracking_ = false;
  bool suppressed_ = false;
  bool triggered_ = false;
  int anchorX_ = 0;
  int anchorY_ = 0;
  unsigned long downMs_ = 0;
};

}  // namespace touchword
