#pragma once

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdlib>
#include <cstring>

struct HalDisplay {
  enum RefreshMode { FULL_REFRESH, HALF_REFRESH, FAST_REFRESH };
};

enum Color : uint8_t { Clear = 0x00, White = 0x01, LightGray = 0x05, DarkGray = 0x0A, Black = 0x10 };

// Faithful 480x800 1-bit framebuffer implementation matching lib/GfxRenderer/GfxRenderer.cpp
// rasterization algorithms (drawRect, fillRect, drawRoundedRect, fillRoundedRect, drawArc,
// fillArc, fillRectDither LightGray/DarkGray, fillPolygon) for host A/B benchmarking.
class GfxRenderer {
 public:
  static constexpr int WIDTH = 480;
  static constexpr int HEIGHT = 800;
  static constexpr int WIDTH_BYTES = WIDTH / 8;
  static constexpr size_t BUFFER_SIZE = static_cast<size_t>(WIDTH_BYTES) * HEIGHT;

  mutable std::array<uint8_t, BUFFER_SIZE> fb{};

  GfxRenderer() { clearScreen(0xFF); }

  int getScreenWidth() const { return WIDTH; }
  int getScreenHeight() const { return HEIGHT; }

  void clearScreen(const uint8_t color = 0xFF) const { std::memset(fb.data(), color, fb.size()); }

  inline void drawPixel(const int x, const int y, const bool state = true) const {
    if (x < 0 || x >= WIDTH || y < 0 || y >= HEIGHT) return;
    const size_t idx = static_cast<size_t>(y) * WIDTH_BYTES + static_cast<size_t>(x >> 3);
    const uint8_t mask = static_cast<uint8_t>(0x80u >> (x & 7));
    if (state) {
      fb[idx] &= static_cast<uint8_t>(~mask);  // 0 = black ink (matches HalDisplay)
    } else {
      fb[idx] |= mask;  // 1 = white background
    }
  }

  void drawLine(int x1, int y1, int x2, int y2, const bool state = true) const {
    if (x1 == x2) {
      if (y1 > y2) std::swap(y1, y2);
      fillRect(x1, y1, 1, y2 - y1 + 1, state);
      return;
    }
    if (y1 == y2) {
      if (x1 > x2) std::swap(x1, x2);
      fillRect(x1, y1, x2 - x1 + 1, 1, state);
      return;
    }
    const int dx = std::abs(x2 - x1);
    const int sx = x1 < x2 ? 1 : -1;
    const int dy = -std::abs(y2 - y1);
    const int sy = y1 < y2 ? 1 : -1;
    int err = dx + dy;
    while (true) {
      drawPixel(x1, y1, state);
      if (x1 == x2 && y1 == y2) break;
      const int e2 = 2 * err;
      if (e2 >= dy) {
        err += dy;
        x1 += sx;
      }
      if (e2 <= dx) {
        err += dx;
        y1 += sy;
      }
    }
  }

  void drawRect(const int x, const int y, const int width, const int height, const bool state = true) const {
    if (width <= 0 || height <= 0) return;
    drawLine(x, y, x + width - 1, y, state);
    drawLine(x + width - 1, y, x + width - 1, y + height - 1, state);
    drawLine(x + width - 1, y + height - 1, x, y + height - 1, state);
    drawLine(x, y, x, y + height - 1, state);
  }

  void drawRect(const int x, const int y, const int width, const int height, const int lineWidth,
                const bool state = true) const {
    for (int i = 0; i < lineWidth; ++i) {
      drawLine(x + i, y + i, x + width - 1 - i, y + i, state);
      drawLine(x + width - 1 - i, y + i, x + width - 1 - i, y + height - 1 - i, state);
      drawLine(x + width - 1 - i, y + height - 1 - i, x + i, y + height - 1 - i, state);
      drawLine(x + i, y + height - 1 - i, x + i, y + i, state);
    }
  }

  void fillRect(int x, int y, int width, int height, const bool state = true) const {
    if (width <= 0 || height <= 0) return;
    const int x0 = std::max(0, x);
    const int y0 = std::max(0, y);
    const int x1 = std::min(WIDTH, x + width);
    const int y1 = std::min(HEIGHT, y + height);
    if (x0 >= x1 || y0 >= y1) return;

    // Byte-aligned fast path matching GfxRenderer::fillRectImpl
    const int firstByte = x0 >> 3;
    const int lastByte = (x1 - 1) >> 3;
    const uint8_t headMask = static_cast<uint8_t>(0xFFu >> (x0 & 7));
    const uint8_t tailMask = static_cast<uint8_t>(0xFFu << (7 - ((x1 - 1) & 7)));

    for (int py = y0; py < y1; ++py) {
      uint8_t* row = fb.data() + static_cast<size_t>(py) * WIDTH_BYTES;
      if (firstByte == lastByte) {
        const uint8_t mask = static_cast<uint8_t>(headMask & tailMask);
        if (state) {
          row[firstByte] &= static_cast<uint8_t>(~mask);
        } else {
          row[firstByte] |= mask;
        }
      } else {
        if (state) {
          row[firstByte] &= static_cast<uint8_t>(~headMask);
          if (lastByte > firstByte + 1) {
            std::memset(row + firstByte + 1, 0x00, static_cast<size_t>(lastByte - firstByte - 1));
          }
          row[lastByte] &= static_cast<uint8_t>(~tailMask);
        } else {
          row[firstByte] |= headMask;
          if (lastByte > firstByte + 1) {
            std::memset(row + firstByte + 1, 0xFF, static_cast<size_t>(lastByte - firstByte - 1));
          }
          row[lastByte] |= tailMask;
        }
      }
    }
  }

  void fillRectDither(const int x, const int y, const int width, const int height, const Color color) const {
    if (width <= 0 || height <= 0 || color == Color::Clear) return;
    if (color == Color::Black) {
      fillRect(x, y, width, height, true);
      return;
    }
    if (color == Color::White) {
      fillRect(x, y, width, height, false);
      return;
    }
    const int x0 = std::max(0, x);
    const int y0 = std::max(0, y);
    const int x1 = std::min(WIDTH, x + width);
    const int y1 = std::min(HEIGHT, y + height);
    if (color == Color::LightGray) {
      for (int py = y0; py < y1; ++py) {
        for (int px = x0; px < x1; ++px) {
          drawPixel(px, py, (px & 1) == 0 && (py & 1) == 0);
        }
      }
    } else if (color == Color::DarkGray) {
      for (int py = y0; py < y1; ++py) {
        for (int px = x0; px < x1; ++px) {
          drawPixel(px, py, ((px + py) & 1) == 0);
        }
      }
    }
  }

  void drawArc(const int maxRadius, const int cx, const int cy, const int xDir, const int yDir, const int lineWidth,
               const bool state) const {
    const int stroke = std::min(lineWidth, maxRadius);
    const int innerRadius = std::max(maxRadius - stroke, 0);
    const int outerRadius = maxRadius;
    if (outerRadius <= 0) return;

    const int outerRadiusSq = outerRadius * outerRadius;
    const int innerRadiusSq = innerRadius * innerRadius;
    int xOuter = outerRadius;
    int xInner = innerRadius;
    for (int dy = 0; dy <= outerRadius; ++dy) {
      while (xOuter > 0 && (xOuter * xOuter + dy * dy) > outerRadiusSq) --xOuter;
      while (xInner > 0 && ((xInner - 1) * (xInner - 1) + dy * dy) >= innerRadiusSq) --xInner;
      if (xOuter < xInner) continue;
      const int x0 = cx + xDir * xInner;
      const int x1 = cx + xDir * xOuter;
      fillRect(std::min(x0, x1), cy + yDir * dy, std::abs(x1 - x0) + 1, 1, state);
    }
  }

  void drawRoundedRect(const int x, const int y, const int width, const int height, const int lineWidth,
                       const int cornerRadius, const bool state = true) const {
    if (lineWidth <= 0 || width <= 0 || height <= 0) return;
    const int maxRadius = std::min({cornerRadius, width / 2, height / 2});
    if (maxRadius <= 0) {
      drawRect(x, y, width, height, lineWidth, state);
      return;
    }
    const int stroke = std::min(lineWidth, maxRadius);
    const int right = x + width - 1;
    const int bottom = y + height - 1;
    const int horizontalWidth = width - 2 * maxRadius;
    if (horizontalWidth > 0) {
      fillRect(x + maxRadius, y, horizontalWidth, stroke, state);
      fillRect(x + maxRadius, bottom - stroke + 1, horizontalWidth, stroke, state);
    }
    const int verticalHeight = height - 2 * maxRadius;
    if (verticalHeight > 0) {
      fillRect(x, y + maxRadius, stroke, verticalHeight, state);
      fillRect(right - stroke + 1, y + maxRadius, stroke, verticalHeight, state);
    }
    drawArc(maxRadius, x + maxRadius, y + maxRadius, -1, -1, lineWidth, state);
    drawArc(maxRadius, right - maxRadius, y + maxRadius, 1, -1, lineWidth, state);
    drawArc(maxRadius, right - maxRadius, bottom - maxRadius, 1, 1, lineWidth, state);
    drawArc(maxRadius, x + maxRadius, bottom - maxRadius, -1, 1, lineWidth, state);
  }

  void fillArc(const int maxRadius, const int cx, const int cy, const int xDir, const int yDir,
               const Color color) const {
    if (maxRadius <= 0 || color == Color::Clear) return;
    const int radiusSq = maxRadius * maxRadius;
    int x = maxRadius;
    for (int dy = 0; dy <= maxRadius; ++dy) {
      while (x > 0 && (x * x + dy * dy) > radiusSq) --x;
      if (x < 0) break;
      const int py = cy + yDir * dy;
      if (py < 0 || py >= HEIGHT) continue;
      int x0 = cx;
      int x1 = cx + xDir * x;
      if (x0 > x1) std::swap(x0, x1);
      fillRectDither(x0, py, x1 - x0 + 1, 1, color);
    }
  }

  void fillRoundedRect(const int x, const int y, const int width, const int height, const int cornerRadius,
                       const Color color) const {
    if (width <= 0 || height <= 0) return;
    const int maxRadius = std::min({cornerRadius, width / 2, height / 2});
    if (maxRadius <= 0) {
      fillRectDither(x, y, width, height, color);
      return;
    }
    const int horizontalWidth = width - 2 * maxRadius;
    if (horizontalWidth > 0) {
      fillRectDither(x + maxRadius + 1, y, horizontalWidth - 2, height, color);
    }
    const int leftTop = y + maxRadius + 1;
    const int leftBottom = y + height - 1 - (maxRadius + 1);
    if (leftBottom >= leftTop) {
      fillRectDither(x, leftTop, maxRadius + 1, leftBottom - leftTop + 1, color);
      fillRectDither(x + width - maxRadius - 1, leftTop, maxRadius + 1, leftBottom - leftTop + 1, color);
    }
    fillArc(maxRadius, x + maxRadius, y + maxRadius, -1, -1, color);
    fillArc(maxRadius, x + width - maxRadius - 1, y + maxRadius, 1, -1, color);
    fillArc(maxRadius, x + width - maxRadius - 1, y + height - maxRadius - 1, 1, 1, color);
    fillArc(maxRadius, x + maxRadius, y + height - maxRadius - 1, -1, 1, color);
  }

  void fillTriangle(const int x0, const int y0, const int x1, const int y1, const int x2, const int y2,
                    const bool state = true) const {
    const int minY = std::max(0, std::min({y0, y1, y2}));
    const int maxY = std::min(HEIGHT - 1, std::max({y0, y1, y2}));
    const int xs[3] = {x0, x1, x2};
    const int ys[3] = {y0, y1, y2};
    for (int py = minY; py <= maxY; ++py) {
      int lo = WIDTH;
      int hi = -1;
      for (int i = 0; i < 3; ++i) {
        const int j = (i + 1) % 3;
        if ((ys[i] <= py && ys[j] > py) || (ys[j] <= py && ys[i] > py)) {
          const int ix = xs[i] + (py - ys[i]) * (xs[j] - xs[i]) / (ys[j] - ys[i]);
          lo = std::min(lo, ix);
          hi = std::max(hi, ix);
        }
      }
      if (lo <= hi) fillRect(lo, py, hi - lo + 1, 1, state);
    }
  }

  // Deterministic synthetic glyph run (approximates 12pt proportional text at ~22% ink fill
  // so text inversion cost when flipping black<->white is accurately included in Hamming counts).
  void drawSyntheticText(const int x, const int y, const int charCount, const int charW, const int charH,
                         const bool black) const {
    for (int c = 0; c < charCount; ++c) {
      const int gx = x + c * charW;
      // Draw a compact glyph skeleton (vertical stem + crossbars)
      fillRect(gx + 1, y + 2, 2, std::max(4, charH - 4), black);
      fillRect(gx + 1, y + 2, std::max(3, charW - 3), 2, black);
      fillRect(gx + 1, y + charH / 2, std::max(3, charW - 4), 2, black);
    }
  }
};
