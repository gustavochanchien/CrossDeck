#include <gtest/gtest.h>

#include <array>
#include <utility>
#include <vector>

#include "lib/GfxRenderer/GlyphBitmap.h"

namespace {
constexpr int PANEL_WIDTH = 40;
constexpr int PANEL_HEIGHT = 32;
constexpr int STRIDE = PANEL_WIDTH / 8;

using glyphBitmap::Plane;

// Logical placements used by the renderer: unrotated text, and side-button
// labels rotated 90 degrees clockwise (glyph x runs up, glyph y runs right).
constexpr std::array<std::array<int, 4>, 2> AXES = {{{1, 0, 0, 1}, {0, -1, 1, 0}}};

std::pair<int, int> physical(int orientation, int x, int y) {
  switch (orientation) {
    case 0:
      return {y, PANEL_HEIGHT - 1 - x};
    case 1:
      return {PANEL_WIDTH - 1 - x, PANEL_HEIGHT - 1 - y};
    case 2:
      return {PANEL_WIDTH - 1 - y, x};
    default:
      return {x, y};
  }
}

// Logical rectangle the renderer clips to; the glyph-local clip is derived from it.
struct Rect {
  int left;
  int top;
  int right;
  int bottom;
};

void compare(int orientation, int rotation, bool twoBit, Plane plane, bool state, int width, int height, int x, int y,
             int originY, int rows, Rect clip) {
  SCOPED_TRACE(::testing::Message() << orientation << ',' << rotation << ',' << twoBit << ',' << static_cast<int>(plane)
                                    << ',' << state << " size=" << width << 'x' << height << " at=" << x << ',' << y
                                    << " band=" << originY << ',' << rows);
  const auto [dxX, dxY, dyX, dyY] = AXES[rotation];
  const glyphBitmap::Frame logical{x, y, dxX, dxY, dyX, dyY};
  std::vector<uint8_t> bitmap((width * height * (twoBit ? 2 : 1) + 7) / 8);
  for (size_t i = 0; i < bitmap.size(); ++i) bitmap[i] = static_cast<uint8_t>(i * 73 + 0x1b);
  // Nonuniform background and guards verify transparent pixels and all off-band bytes.
  std::vector<uint8_t> expected(rows * STRIDE + 32);
  for (size_t i = 0; i < expected.size(); ++i) expected[i] = static_cast<uint8_t>(i * 53 + 0xa5);
  auto actual = expected;
  for (int gy = 0; gy < height; ++gy) {
    for (int gx = 0; gx < width; ++gx) {
      const int lx = x + gx * dxX + gy * dyX;
      const int ly = y + gx * dxY + gy * dyY;
      if (lx < clip.left || ly < clip.top || lx >= clip.right || ly >= clip.bottom) continue;
      const auto [px, py] = physical(orientation, lx, ly);
      if (px < 0 || px >= PANEL_WIDTH || py < originY || py >= originY + rows) continue;
      const int source = gy * width + gx;
      bool draw = false;
      bool black = state;
      if (twoBit) {
        const int value = 3 - ((bitmap[source / 4] >> ((3 - source % 4) * 2)) & 3);
        if (plane == Plane::BW) draw = value < 3;
        if (plane == Plane::GrayLSB) draw = value == 1;
        if (plane == Plane::GrayMSB) draw = value == 1 || value == 2;
        if (plane != Plane::BW) black = false;
      } else {
        draw = (bitmap[source / 8] >> (7 - source % 8)) & 1;
      }
      if (!draw) continue;
      auto& byte = expected[16 + (py - originY) * STRIDE + px / 8];
      if (black)
        byte &= static_cast<uint8_t>(~(0x80 >> (px % 8)));
      else
        byte |= 0x80 >> (px % 8);
    }
  }

  glyphBitmap::Clip local{0, 0, width, height};
  glyphBitmap::clipToRect(logical, clip.left, clip.top, clip.right, clip.bottom, local);

  const auto [px, py] = physical(orientation, x, y);
  const auto [xx, xy] = physical(orientation, x + dxX, y + dxY);
  const auto [yx, yy] = physical(orientation, x + dyX, y + dyY);
  const glyphBitmap::Target target{
      actual.data() + 16, PANEL_WIDTH, STRIDE, originY, rows, {px, py, xx - px, xy - py, yx - px, yy - py}};
  glyphBitmap::draw(bitmap.data(), width, height, twoBit, plane, state, target, local);
  EXPECT_EQ(expected, actual);
  if (plane == Plane::GrayMSB) return;
  auto pairLsb = expected;
  auto pairMsb = expected;
  auto referenceLsb = expected;
  auto referenceMsb = expected;
  auto pairedTarget = target;
  pairedTarget.buffer = pairLsb.data() + 16;
  const bool absolute = plane == Plane::BW;
  glyphBitmap::drawGrayPair(bitmap.data(), width, height, twoBit, absolute, state, pairedTarget, pairMsb.data() + 16,
                            local);
  auto referenceTarget = target;
  referenceTarget.buffer = referenceLsb.data() + 16;
  glyphBitmap::draw(bitmap.data(), width, height, twoBit, plane, state, referenceTarget, local);
  referenceTarget.buffer = referenceMsb.data() + 16;
  glyphBitmap::draw(bitmap.data(), width, height, twoBit, absolute ? Plane::BW : Plane::GrayMSB, state, referenceTarget,
                    local);
  EXPECT_EQ(referenceLsb, pairLsb);
  EXPECT_EQ(referenceMsb, pairMsb);
}
}  // namespace

TEST(GlyphBitmap, MatchesPerPixelReferenceAcrossOrientationsRotationsPlanesAndClipping) {
  for (int orientation = 0; orientation < 4; ++orientation) {
    for (int rotation = 0; rotation < 2; ++rotation) {
      for (bool twoBit : {false, true}) {
        for (Plane plane : {Plane::BW, Plane::GrayLSB, Plane::GrayMSB}) {
          for (bool state : {false, true}) {
            for (int width : {1, 3, 7, 16, 31}) {
              for (const auto [x, y] : {std::pair{-5, -3}, std::pair{0, 0}, std::pair{9, 11}, std::pair{29, 31}}) {
                for (const auto [origin, rows] :
                     {std::pair{0, 32}, std::pair{0, 7}, std::pair{7, 11}, std::pair{28, 4}}) {
                  compare(orientation, rotation, twoBit, plane, state, width, 13, x, y, origin, rows,
                          {-20, -20, 60, 60});
                  compare(orientation, rotation, twoBit, plane, state, width, 13, x, y, origin, rows, {2, 3, 18, 20});
                }
              }
            }
          }
        }
      }
    }
  }
}

TEST(GlyphBitmap, EmptyAndFullyClippedGlyphsDoNotWrite) {
  for (int orientation = 0; orientation < 4; ++orientation) {
    for (int rotation = 0; rotation < 2; ++rotation) {
      compare(orientation, rotation, true, Plane::BW, true, 0, 0, 0, 0, 0, 32, {0, 0, 40, 32});
      compare(orientation, rotation, true, Plane::BW, true, 11, 9, 100, 100, 0, 32, {0, 0, 40, 32});
      compare(orientation, rotation, true, Plane::BW, true, 11, 9, 0, 0, 0, 32, {12, 10, 15, 20});
    }
  }
}

TEST(GlyphBitmap, CrispBwDropsQuarterCoverageFringe) {
  // Single 4-pixel 2bpp row holding ink values 0 (0%), 1 (25%), 2 (50%), 3 (75%+).
  const uint8_t row = static_cast<uint8_t>((0u << 6) | (1u << 4) | (2u << 2) | 3u);
  const glyphBitmap::Clip clip{0, 0, 4, 1};

  auto renderBits = [&](Plane plane, bool crispBw, uint8_t initByte) {
    uint8_t buf[1] = {initByte};
    const glyphBitmap::Target target{buf, 8, 1, 0, 1, {0, 0, 1, 0, 0, 1}};
    glyphBitmap::draw(&row, 4, 1, /*twoBit=*/true, plane, /*state=*/true, target, clip, crispBw);
    return static_cast<uint8_t>(buf[0] >> 4);
  };

  // Standard BW (for Overlay AA base): clears levels 1, 2, 3 -> 0b1000.
  EXPECT_EQ(renderBits(Plane::BW, false, 0xFF), 0b1000);
  // Crisp 1-bit BW (AA off): clears levels 2, 3 only -> 0b1100 (drops 25% fringe).
  EXPECT_EQ(renderBits(Plane::BW, true, 0xFF), 0b1100);
  // Grayscale planes remain unaffected by crispBw.
  EXPECT_EQ(renderBits(Plane::GrayLSB, true, 0x00), 0b0010);
  EXPECT_EQ(renderBits(Plane::GrayMSB, true, 0x00), 0b0110);
}

TEST(GlyphBitmap, SmoothViewSoftensDiagonalStepsWithoutMuddyingStemsOrCounters) {
  // 4x4 1-bit diagonal staircase:
  //   1 1 0 0
  //   0 1 1 0
  //   0 0 1 1
  //   0 0 0 1
  // Packed MSB-first (16 bits = 2 bytes): 0b1100_0110, 0b0011_0001
  const uint8_t stair1b[2] = {0b11000110, 0b00110001};

  // Diagonal crook (2,0) has left(1,0)=1 and down(2,1)=1 -> smoothed to level 1 (light gray)
  EXPECT_EQ(glyphBitmap::smoothGlyphInk(stair1b, 4, 4, false, 2, 0), 1u);
  // Diagonal crook (0,1) has up(0,0)=1 and right(1,1)=1 -> smoothed to level 1 (light gray)
  EXPECT_EQ(glyphBitmap::smoothGlyphInk(stair1b, 4, 4, false, 0, 1), 1u);
  // Interior diagonal step (1,1) has up(1,0)=1 and right(2,1)=1 (2 solid cardinals) -> stays solid black (3)
  EXPECT_EQ(glyphBitmap::smoothGlyphInk(stair1b, 4, 4, false, 1, 1), 3u);
  // Exposed corner tip (0,0) has only 1 cardinal (1,0) and diagonal (1,1) -> softened to level 2 (dark gray)
  EXPECT_EQ(glyphBitmap::smoothGlyphInk(stair1b, 4, 4, false, 0, 0), 2u);
  // Far background (3,0) stays white (0)
  EXPECT_EQ(glyphBitmap::smoothGlyphInk(stair1b, 4, 4, false, 3, 0), 0u);

  // Tight 3-sided inner counter:
  //   1 1 1
  //   1 0 1
  //   0 0 0
  // Center (1,1) has 3 solid cardinals (up, left, right) -> must NOT be filled!
  const uint8_t counter1b[2] = {0b11110100, 0b00000000};
  EXPECT_EQ(glyphBitmap::smoothGlyphInk(counter1b, 3, 3, false, 1, 1), 0u);

  // Verify 1-bit glyph routed through draw(..., smoothText=true) populates GrayMSB and GrayLSB planes!
  uint8_t bw[4] = {0xFF, 0xFF, 0xFF, 0xFF};
  uint8_t lsb[4] = {};
  uint8_t msb[4] = {};
  const glyphBitmap::Clip clip{0, 0, 4, 4};
  auto runPlane = [&](uint8_t* buf, Plane plane) {
    const glyphBitmap::Target target{buf, 8, 1, 0, 4, {0, 0, 1, 0, 0, 1}};
    glyphBitmap::draw(stair1b, 4, 4, /*twoBit=*/false, plane, /*state=*/true, target, clip, /*crispBw=*/false,
                      /*smoothText=*/true);
  };
  runPlane(bw, Plane::BW);
  runPlane(lsb, Plane::GrayLSB);
  runPlane(msb, Plane::GrayMSB);

  // At (2,0) (crook -> level 1): BW inked (bit cleared), MSB set (0x06), LSB clear (0x04)
  EXPECT_EQ((bw[0] >> 5) & 1u, 0u);
  EXPECT_EQ((msb[0] >> 5) & 1u, 1u);
  EXPECT_EQ((lsb[0] >> 5) & 1u, 0u);
  // At (0,0) (exposed tip -> level 2): BW inked, MSB set, LSB set
  EXPECT_EQ((bw[0] >> 7) & 1u, 0u);
  EXPECT_EQ((msb[0] >> 7) & 1u, 1u);
  EXPECT_EQ((lsb[0] >> 7) & 1u, 1u);
  // At (1,1) (solid stem -> level 3): BW inked, MSB clear, LSB clear
  EXPECT_EQ((bw[1] >> 6) & 1u, 0u);
  EXPECT_EQ((msb[1] >> 6) & 1u, 0u);
  EXPECT_EQ((lsb[1] >> 6) & 1u, 0u);
}

TEST(GlyphBitmap, ReaderCrispnessAdjustsBwAndGrayThresholds) {
  // Single 4-pixel 2bpp row holding ink values 0 (0%), 1 (25%), 2 (50%), 3 (75%+).
  const uint8_t row = static_cast<uint8_t>((0u << 6) | (1u << 4) | (2u << 2) | 3u);
  const glyphBitmap::Clip clip{0, 0, 4, 1};

  auto renderBits = [&](Plane plane, bool crispBw, uint8_t crispness, uint8_t initByte) {
    uint8_t buf[1] = {initByte};
    const glyphBitmap::Target target{buf, 8, 1, 0, 1, {0, 0, 1, 0, 0, 1}};
    glyphBitmap::draw(&row, 4, 1, /*twoBit=*/true, plane, /*state=*/true, target, clip, crispBw, /*smoothText=*/false,
                      crispness);
    return static_cast<uint8_t>(buf[0] >> 4);
  };

  // Soft (0): full coverage (1,2,3 inked even when crispBw=true); full 4-level AA planes.
  EXPECT_EQ(renderBits(Plane::BW, false, 0, 0xFF), 0b1000);
  EXPECT_EQ(renderBits(Plane::BW, true, 0, 0xFF), 0b1000);
  EXPECT_EQ(renderBits(Plane::GrayMSB, false, 0, 0x00), 0b0110);
  EXPECT_EQ(renderBits(Plane::GrayLSB, false, 0, 0x00), 0b0010);

  // Balanced (1): default behavior (BW 0x0e with AA / 0x0c without AA; MSB 0x06, LSB 0x04).
  EXPECT_EQ(renderBits(Plane::BW, false, 1, 0xFF), 0b1000);
  EXPECT_EQ(renderBits(Plane::BW, true, 1, 0xFF), 0b1100);
  EXPECT_EQ(renderBits(Plane::GrayMSB, false, 1, 0x00), 0b0110);
  EXPECT_EQ(renderBits(Plane::GrayLSB, false, 1, 0x00), 0b0010);

  // Crisp (2): snaps 25% light-gray fringe cleanly to pure white (BW 0x0c, MSB 0x04, LSB 0x04),
  // keeping 50% edges dark gray and 75%+ stems pure black.
  EXPECT_EQ(renderBits(Plane::BW, false, 2, 0xFF), 0b1100);
  EXPECT_EQ(renderBits(Plane::BW, true, 2, 0xFF), 0b1100);
  EXPECT_EQ(renderBits(Plane::GrayMSB, false, 2, 0x00), 0b0010);
  EXPECT_EQ(renderBits(Plane::GrayLSB, false, 2, 0x00), 0b0010);

  // Max Crisp (3): snaps 25% fringe to pure white AND 50% edges to pure black (MSB=0, LSB=0).
  EXPECT_EQ(renderBits(Plane::BW, false, 3, 0xFF), 0b1100);
  EXPECT_EQ(renderBits(Plane::BW, true, 3, 0xFF), 0b1100);
  EXPECT_EQ(renderBits(Plane::GrayMSB, false, 3, 0x00), 0b0000);
  EXPECT_EQ(renderBits(Plane::GrayLSB, false, 3, 0x00), 0b0000);

  // Paired gray path (PSRAM Overlay) honors Crisp (2) and Max Crisp (3) for both LSB and MSB planes.
  auto renderPair = [&](uint8_t crispness) {
    uint8_t lsb[1] = {0x00};
    uint8_t msb[1] = {0x00};
    const glyphBitmap::Target target{lsb, 8, 1, 0, 1, {0, 0, 1, 0, 0, 1}};
    glyphBitmap::drawGrayPair(&row, 4, 1, /*twoBit=*/true, /*absolute=*/false, /*state=*/true, target, msb, clip,
                              /*smoothText=*/false, crispness);
    return std::pair<uint8_t, uint8_t>{static_cast<uint8_t>(lsb[0] >> 4), static_cast<uint8_t>(msb[0] >> 4)};
  };
  EXPECT_EQ(renderPair(1), (std::pair<uint8_t, uint8_t>{0b0010, 0b0110}));
  EXPECT_EQ(renderPair(2), (std::pair<uint8_t, uint8_t>{0b0010, 0b0010}));
  EXPECT_EQ(renderPair(3), (std::pair<uint8_t, uint8_t>{0b0000, 0b0000}));
}
