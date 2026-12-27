#pragma once

#include <atomic>
#include <cstdint>

namespace frontlightedge {

// Logical screen orientation indices matching GfxRenderer::Orientation.
enum class Orientation : uint8_t {
  Portrait = 0,
  LandscapeClockwise = 1,
  PortraitInverted = 2,
  LandscapeCounterClockwise = 3,
};

enum class Edge : uint8_t {
  None = 0,
  Left,   // Brightness (0..100; 0 turns off when allowTurnOff is true)
  Right,  // Warmth / color temperature (0..100, dual-tone hardware only)
};

// Active strip width along each vertical edge (~12% of logical width, min 40 px).
static constexpr int EDGE_STRIP_PERCENT = 12;
static constexpr int MIN_EDGE_STRIP_PX = 40;
// Deliberate vertical drag required before committing: rejects stationary palms (#64)
// and short brushes while staying below the SDK's 60 px flick threshold.
static constexpr int ACTIVATION_DRAG_PX = 28;
// Horizontal drift before activation rejects the contact so page-turn swipes pass through.
static constexpr int HORIZONTAL_CANCEL_PX = 20;
// Vertical travel covering the full 0..100% range (60% of logical height, min 160 px).
static constexpr int FULL_RANGE_PERCENT = 60;
static constexpr int MIN_TRAVEL_SPAN_PX = 160;
// How long the post-release level pill stays visible before restoring the clean page.
static constexpr unsigned long PILL_DURATION_MS = 1400;

struct LogicalPoint {
  int x = 0;
  int y = 0;
  int width = 0;
  int height = 0;
};

// Maps normalized panel-native touch coordinates (0..1) into oriented logical coordinates,
// matching GfxRenderer::tapToLogical across all four screen orientations.
inline LogicalPoint normalizedToLogical(const float nx, const float ny, const int panelWidth, const int panelHeight,
                                        const Orientation orientation) {
  if (panelWidth <= 0 || panelHeight <= 0) return {};
  int phyX = static_cast<int>(nx * panelWidth);
  int phyY = static_cast<int>(ny * panelHeight);
  if (phyX < 0) phyX = 0;
  if (phyX >= panelWidth) phyX = panelWidth - 1;
  if (phyY < 0) phyY = 0;
  if (phyY >= panelHeight) phyY = panelHeight - 1;

  LogicalPoint out;
  switch (orientation) {
    case Orientation::Portrait:
      out.width = panelHeight;
      out.height = panelWidth;
      out.x = panelHeight - 1 - phyY;
      out.y = phyX;
      break;
    case Orientation::PortraitInverted:
      out.width = panelHeight;
      out.height = panelWidth;
      out.x = phyY;
      out.y = panelWidth - 1 - phyX;
      break;
    case Orientation::LandscapeClockwise:
      out.width = panelWidth;
      out.height = panelHeight;
      out.x = panelWidth - 1 - phyX;
      out.y = panelHeight - 1 - phyY;
      break;
    case Orientation::LandscapeCounterClockwise:
    default:
      out.width = panelWidth;
      out.height = panelHeight;
      out.x = phyX;
      out.y = phyY;
      break;
  }
  return out;
}

inline int edgeStripWidth(const int screenWidth) {
  if (screenWidth <= 0) return 0;
  const int pct = (screenWidth * EDGE_STRIP_PERCENT) / 100;
  const int width = pct > MIN_EDGE_STRIP_PX ? pct : MIN_EDGE_STRIP_PX;
  const int maxWidth = screenWidth / 3;
  return width < maxWidth ? width : maxWidth;
}

inline Edge classifyEdge(const int x, const int y, const int screenWidth, const int screenHeight,
                         const bool hasWarmth) {
  if (screenWidth <= 0 || screenHeight <= 0) return Edge::None;
  if (x < 0 || x >= screenWidth || y < 0 || y >= screenHeight) return Edge::None;
  const int strip = edgeStripWidth(screenWidth);
  if (x < strip) return Edge::Left;
  if (hasWarmth && x >= screenWidth - strip) return Edge::Right;
  return Edge::None;
}

struct Sample {
  bool isHeld = false;
  int x = 0;
  int y = 0;
  int screenWidth = 0;
  int screenHeight = 0;
  bool hasWarmth = false;
  bool allowTurnOff = true;
  uint8_t currentBrightness = 60;
  uint8_t currentWarmth = 50;
  bool currentOn = false;
};

struct UpdateResult {
  bool active = false;           // True while an edge drag owns the contact
  bool consumedRelease = false;  // True once on finger lift after an active drag
  bool applyLive = false;        // True when HAL brightness/warmth/on changed this tick
  bool persist = false;          // True once on release when final state differs from initial
  bool showFeedback = false;     // True once on release of an active drag
  Edge edge = Edge::None;
  uint8_t level = 0;             // 0..100 (for Left: 0 means off when allowTurnOff is true)
  bool lightOn = false;
};

// Pure state machine for vertical frontlight edge-swipes in logical coordinates.
// Applies changes live while dragging and signals persistence once on finger release.
class Controller {
 public:
  void reset() {
    state_ = State::Idle;
    edge_ = Edge::None;
    anchorX_ = 0;
    anchorY_ = 0;
    initialBrightness_ = 0;
    initialWarmth_ = 0;
    initialOn_ = false;
    allowTurnOff_ = true;
    startLevel_ = 0;
    currentLevel_ = 0;
    lastAppliedLevel_ = 0;
    lastAppliedOn_ = false;
  }

  bool isActive() const { return state_ == State::Active; }

  UpdateResult update(const Sample& s) {
    UpdateResult res;

    if (!s.isHeld) {
      if (state_ == State::Active) {
        res.consumedRelease = true;
        res.edge = edge_;
        res.level = currentLevel_;
        res.lightOn = (edge_ == Edge::Left) ? (allowTurnOff_ ? (currentLevel_ > 0) : initialOn_) : initialOn_;
        res.showFeedback = true;
        if (edge_ == Edge::Left) {
          if (allowTurnOff_) {
            res.persist = (res.lightOn != initialOn_) || (res.lightOn && currentLevel_ != initialBrightness_);
          } else {
            res.persist = (currentLevel_ != initialBrightness_);
          }
        } else if (edge_ == Edge::Right) {
          res.persist = (currentLevel_ != initialWarmth_);
        }
      }
      reset();
      return res;
    }

    if (state_ == State::Idle) {
      const Edge hit = classifyEdge(s.x, s.y, s.screenWidth, s.screenHeight, s.hasWarmth);
      if (hit == Edge::None) {
        state_ = State::Rejected;
        return res;
      }
      state_ = State::Armed;
      edge_ = hit;
      anchorX_ = s.x;
      anchorY_ = s.y;
      initialBrightness_ = s.currentBrightness > 100 ? 100 : s.currentBrightness;
      initialWarmth_ = s.currentWarmth > 100 ? 100 : s.currentWarmth;
      initialOn_ = s.currentOn;
      allowTurnOff_ = s.allowTurnOff;
      if (edge_ == Edge::Left) {
        if (allowTurnOff_ && !initialOn_) {
          startLevel_ = 0;
        } else if (!allowTurnOff_ && initialBrightness_ < 1) {
          startLevel_ = 1;
        } else {
          startLevel_ = initialBrightness_;
        }
      } else {
        startLevel_ = initialWarmth_;
      }
      currentLevel_ = startLevel_;
      lastAppliedLevel_ = startLevel_;
      lastAppliedOn_ = initialOn_;
      return res;
    }

    if (state_ == State::Rejected) {
      return res;
    }

    if (state_ == State::Armed) {
      const int dx = s.x - anchorX_;
      const int dy = s.y - anchorY_;
      const int adx = dx < 0 ? -dx : dx;
      const int ady = dy < 0 ? -dy : dy;
      const bool steepVertical = (ady * 2) > (adx * 3);  // |dy| > |dx| * 1.5

      if (ady >= ACTIVATION_DRAG_PX && steepVertical) {
        state_ = State::Active;
      } else {
        if (adx >= HORIZONTAL_CANCEL_PX && !steepVertical) {
          state_ = State::Rejected;
        }
        return res;
      }
    }

    // Active vertical drag: upward movement (-dy) increases level, downward decreases.
    const int spanPct = (s.screenHeight > 0) ? ((s.screenHeight * FULL_RANGE_PERCENT) / 100) : 0;
    const int travelSpan = spanPct > MIN_TRAVEL_SPAN_PX ? spanPct : MIN_TRAVEL_SPAN_PX;
    const int dy = s.y - anchorY_;
    const int num = -dy * 100;
    const int delta = (num >= 0) ? ((num + travelSpan / 2) / travelSpan) : ((num - travelSpan / 2) / travelSpan);
    const int minLevel = (edge_ == Edge::Left && !allowTurnOff_) ? 1 : 0;

    int raw = static_cast<int>(startLevel_) + delta;
    if (raw > 100) {
      raw = 100;
      startLevel_ = 100;
      anchorY_ = s.y;
    } else if (raw < minLevel) {
      raw = minLevel;
      startLevel_ = static_cast<uint8_t>(minLevel);
      anchorY_ = s.y;
    }

    const uint8_t nextLevel = static_cast<uint8_t>(raw);
    const bool nextOn = (edge_ == Edge::Left) ? (allowTurnOff_ ? (nextLevel > 0) : initialOn_) : initialOn_;

    currentLevel_ = nextLevel;
    res.active = true;
    res.edge = edge_;
    res.level = nextLevel;
    res.lightOn = nextOn;

    if (nextLevel != lastAppliedLevel_ || (edge_ == Edge::Left && nextOn != lastAppliedOn_)) {
      lastAppliedLevel_ = nextLevel;
      lastAppliedOn_ = nextOn;
      res.applyLive = true;
    }
    return res;
  }

 private:
  enum class State : uint8_t { Idle, Armed, Active, Rejected };

  State state_ = State::Idle;
  Edge edge_ = Edge::None;
  int anchorX_ = 0;
  int anchorY_ = 0;
  uint8_t initialBrightness_ = 0;
  uint8_t initialWarmth_ = 0;
  bool initialOn_ = false;
  bool allowTurnOff_ = true;
  uint8_t startLevel_ = 0;
  uint8_t currentLevel_ = 0;
  uint8_t lastAppliedLevel_ = 0;
  bool lastAppliedOn_ = false;
};

// Lock-free post-release level pill state shared between the loop and render tasks.
class FeedbackState {
 public:
  struct Snapshot {
    bool visible = false;
    Edge edge = Edge::None;
    uint8_t level = 0;
  };

  void show(const Edge edge, const uint8_t level, const unsigned long nowMs) {
    const uint8_t clamped = level > 100 ? 100 : level;
    const uint16_t bits =
        static_cast<uint16_t>(kVisibleBit | (edge == Edge::Right ? kWarmthBit : 0u) | static_cast<uint16_t>(clamped));
    packed_.store(bits, std::memory_order_release);
    shownAtMs_ = nowMs;
  }

  bool tick(const unsigned long nowMs) {
    const uint16_t bits = packed_.load(std::memory_order_relaxed);
    if ((bits & kVisibleBit) == 0) return false;
    if (static_cast<unsigned long>(nowMs - shownAtMs_) >= PILL_DURATION_MS) {
      clear();
      return true;
    }
    return false;
  }

  void clear() { packed_.store(0, std::memory_order_release); }

  Snapshot snapshot() const {
    const uint16_t bits = packed_.load(std::memory_order_acquire);
    if ((bits & kVisibleBit) == 0) return {};
    Snapshot out;
    out.visible = true;
    out.edge = (bits & kWarmthBit) != 0 ? Edge::Right : Edge::Left;
    out.level = static_cast<uint8_t>(bits & kLevelMask);
    return out;
  }

 private:
  static constexpr uint16_t kVisibleBit = 1u << 15;
  static constexpr uint16_t kWarmthBit = 1u << 14;
  static constexpr uint16_t kLevelMask = 0x7Fu;

  std::atomic<uint16_t> packed_{0};
  unsigned long shownAtMs_ = 0;
};

}  // namespace frontlightedge
