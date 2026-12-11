#pragma once

#include <algorithm>
#include <array>
#include <cstdint>

namespace statusBarHints {

enum class ReaderButtonRole : uint8_t { Prev = 0, Next = 1, Menu = 2, Back = 3, None = 4 };

// Compact 9x9 1-bit pixel icons (MSB = bit 8 = leftmost pixel), tuned to match
// the stroke weight of SMALL_FONT_ID and the battery indicator on 1-bit e-ink.
// Kept in flash as a tiny 72-byte table with zero font/Unicode dependency.
constexpr int kHintIconSize = 9;
constexpr int kClusterIconGap = 7;
constexpr int kClusterPadX = 6;
constexpr int kPillWidth = kClusterPadX * 2 + 4 * kHintIconSize + 3 * kClusterIconGap;  // 69 px
constexpr int kAlignedRowHeight = 16;
constexpr int kAlignedTickHalfWidth = 8;
constexpr int kInlineTitleGap = 14;
constexpr int kMinAlignedGap = 8;
constexpr int kMinClusterGap = 10;

// Indexed by static_cast<uint8_t>(ReaderButtonRole) for Prev..Back.
inline constexpr uint16_t kIconRows[4][kHintIconSize] = {
    // Prev (<)
    {0x00C, 0x018, 0x030, 0x060, 0x0C0, 0x060, 0x030, 0x018, 0x00C},
    // Next (>)
    {0x060, 0x030, 0x018, 0x00C, 0x006, 0x00C, 0x018, 0x030, 0x060},
    // Menu (≡): three crisp 1px bars separated by 2px white gaps to avoid bleed on 1-bit e-ink
    {0x000, 0x1FF, 0x000, 0x000, 0x1FF, 0x000, 0x000, 0x1FF, 0x000},
    // Back / Return (↩)
    {0x030, 0x060, 0x0FE, 0x1FE, 0x063, 0x033, 0x003, 0x07F, 0x07E},
};

// Orientation values match GfxRenderer::Orientation (0=Portrait, 1=LandscapeCW,
// 2=PortraitInverted, 3=LandscapeCCW) so this header stays renderer-independent.
constexpr bool isPortraitOrientation(const uint8_t orientation) { return orientation == 0 || orientation == 2; }

inline std::array<ReaderButtonRole, 4> resolveReaderButtonRoles(const std::array<uint8_t, 4>& frontHwOrder,
                                                                const uint8_t frontButtonBack,
                                                                const uint8_t frontButtonConfirm,
                                                                const uint8_t frontButtonLeft,
                                                                const uint8_t frontButtonRight,
                                                                const bool navDirectionSwapped,
                                                                const bool reverseDisplayOrder) {
  std::array<ReaderButtonRole, 4> roles{};
  for (size_t i = 0; i < 4; ++i) {
    const uint8_t hw = frontHwOrder[i];
    if (hw == frontButtonLeft) {
      roles[i] = navDirectionSwapped ? ReaderButtonRole::Next : ReaderButtonRole::Prev;
    } else if (hw == frontButtonRight) {
      roles[i] = navDirectionSwapped ? ReaderButtonRole::Prev : ReaderButtonRole::Next;
    } else if (hw == frontButtonConfirm) {
      roles[i] = ReaderButtonRole::Menu;
    } else if (hw == frontButtonBack) {
      roles[i] = ReaderButtonRole::Back;
    } else {
      roles[i] = ReaderButtonRole::None;
    }
  }
  if (reverseDisplayOrder) {
    std::reverse(roles.begin(), roles.end());
  }
  return roles;
}

// Horizontal centers for the 4 bottom physical front buttons.
// Matches LyraTheme's calibrated X4 (480px) and X3 (528px) button positions in
// portrait, mirrored when inverted, and centered evenly in landscape.
inline std::array<int, 4> computeAlignedHintsCenters(const int screenWidth, const uint8_t orientation) {
  if (isPortraitOrientation(orientation)) {
    std::array<int, 4> centers =
        screenWidth >= 528 ? std::array<int, 4>{105, 197, 331, 423} : std::array<int, 4>{98, 186, 294, 382};
    if (orientation == 2) {
      centers = {screenWidth - 1 - centers[3], screenWidth - 1 - centers[2], screenWidth - 1 - centers[1],
                 screenWidth - 1 - centers[0]};
    }
    return centers;
  }
  const int cx = screenWidth / 2;
  return {cx - 90, cx - 30, cx + 30, cx + 90};
}

struct InlineHintsLayout {
  bool visible = false;
  bool drawPill = false;
  bool drawTicks = false;
  int pillX = 0;
  int pillWidth = 0;
  int reserveRightPx = 0;
  std::array<int, 4> iconCenterX{};
};

inline void fillPillIconCenters(InlineHintsLayout& layout) {
  for (int i = 0; i < 4; ++i) {
    layout.iconCenterX[i] = layout.pillX + kClusterPadX + i * (kHintIconSize + kClusterIconGap) + kHintIconSize / 2;
  }
}

inline InlineHintsLayout computeInlineHintsLayout(const int screenWidth, const uint8_t orientation,
                                                  const int leftClusterRight, const int rightClusterLeft,
                                                  const bool hasRightCluster, const bool hasTitle) {
  InlineHintsLayout layout;
  const int avail = rightClusterLeft - leftClusterRight;

  // No title + Portrait: align directly above the 4 physical bottom buttons
  // whenever the left/right clusters leave clean breathing room.
  if (!hasTitle && isPortraitOrientation(orientation)) {
    const auto centers = computeAlignedHintsCenters(screenWidth, orientation);
    const int half = kHintIconSize / 2;
    if (centers[0] - half >= leftClusterRight + kMinAlignedGap &&
        centers[3] + half <= rightClusterLeft - kMinAlignedGap) {
      layout.visible = true;
      layout.drawTicks = true;
      layout.iconCenterX = centers;
      return layout;
    }
  }

  // No title fallback (landscape or wide left/right clusters): center a compact pill.
  if (!hasTitle) {
    if (avail >= kPillWidth + 2 * kMinClusterGap) {
      layout.visible = true;
      layout.drawPill = true;
      layout.pillWidth = kPillWidth;
      layout.pillX = leftClusterRight + (avail - kPillWidth) / 2;
      fillPillIconCenters(layout);
    }
    return layout;
  }

  // With title: place the compact pill neatly to the left of the right cluster
  // and reserve its width so the title centers/truncates without any collision.
  const int rightGap = hasRightCluster ? kMinClusterGap : 0;
  if (avail >= rightGap + kPillWidth + kMinClusterGap) {
    layout.visible = true;
    layout.drawPill = true;
    layout.pillWidth = kPillWidth;
    layout.pillX = rightClusterLeft - rightGap - kPillWidth;
    layout.reserveRightPx = rightGap + kPillWidth;
    fillPillIconCenters(layout);
  }
  return layout;
}

}  // namespace statusBarHints
