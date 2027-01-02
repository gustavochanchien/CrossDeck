#pragma once

#include <algorithm>
#include <cstdint>

// Glyph rasterizer that resolves orientation, clipping and framebuffer
// addressing once per glyph instead of once per pixel. It has no dependency
// on GfxRenderer so it can be unit-tested on the host.
namespace glyphBitmap {

// Framebuffer plane a glyph is painted into.
enum class Plane : uint8_t { BW, GrayLSB, GrayMSB };

// Position of glyph pixel (0, 0) plus the step for one move along the glyph's
// x and y axes, all in one coordinate space. The axes must describe an
// orthogonal unit rotation: each is +/-1 on exactly one component.
struct Frame {
  int x;
  int y;
  int dxX;
  int dxY;
  int dyX;
  int dyY;
};

// Where a glyph lands in physical framebuffer space.
struct Target {
  uint8_t* buffer;  // First byte of row originY (framebuffer or strip scratch)
  int width;        // Physical panel width in pixels
  int stride;       // Bytes per physical row
  int originY;      // First physical row held by buffer
  int rows;         // Number of physical rows held by buffer
  Frame frame;      // Physical placement of the glyph
};

// Half-open rectangle in glyph-local pixel coordinates.
struct Clip {
  int left;
  int top;
  int right;
  int bottom;
};

// Narrow [start, end) on one glyph axis so that base + i * step stays within
// [lower, upper). step is +1 or -1 because the transform is orthogonal.
inline void clipAxis(int base, int step, int lower, int upper, int& start, int& end) {
  if (step > 0) {
    start = std::max(start, lower - base);
    end = std::min(end, upper - base);
  } else {
    start = std::max(start, base - upper + 1);
    end = std::min(end, base - lower + 1);
  }
}

// Narrow a glyph-local clip so every kept pixel maps inside the half-open
// rectangle [left, right) x [top, bottom) of the space frame is expressed in.
// Which glyph axis runs along that space's x depends on the rotation:
// dxX != 0 means glyph x does. Runs twice per glyph, so it stays inline
// under -Os.
__attribute__((always_inline)) inline void clipToRect(const Frame& frame, int left, int top, int right, int bottom,
                                                      Clip& clip) {
  if (frame.dxX != 0) {
    clipAxis(frame.x, frame.dxX, left, right, clip.left, clip.right);
    clipAxis(frame.y, frame.dyY, top, bottom, clip.top, clip.bottom);
  } else {
    clipAxis(frame.x, frame.dyX, left, right, clip.top, clip.bottom);
    clipAxis(frame.y, frame.dxY, top, bottom, clip.left, clip.right);
  }
}

// Keep pixel writes inline when decoding a group of four pixels.
__attribute__((always_inline)) inline void paint(uint8_t* buffer, int destination, uint8_t ink, uint8_t levels,
                                                 bool clearBits) {
  if ((levels & (1u << ink)) == 0) return;
  const uint8_t mask = 0x80u >> (destination & 7);
  if (clearBits)
    buffer[destination >> 3] &= static_cast<uint8_t>(~mask);
  else
    buffer[destination >> 3] |= mask;
}

inline uint8_t sampleGlyphInk(const uint8_t* bitmap, const int width, const int height, const bool twoBit, const int x,
                              const int y) {
  if (x < 0 || x >= width || y < 0 || y >= height) return 0;
  const int pos = y * width + x;
  if (twoBit) {
    return (bitmap[pos >> 2] >> (6 - (pos & 3) * 2)) & 3u;
  }
  return ((bitmap[pos >> 3] >> (7 - (pos & 7))) & 1u) ? 3u : 0u;
}

// 3x3 optical diagonal anti-aliasing filter for Smooth View:
// - Bridges L-shaped diagonal stair-step crooks (c == 0, exactly 2 adjacent solid cardinal
//   neighbors) with light gray (level 1), leaving tight 3-sided counters open.
// - Softens exposed diagonal tips (c == 3, <= 1 solid cardinal neighbor, diagonal solid neighbor)
//   to dark gray (level 2), keeping straight stems and punctuation pitch black (level 3).
// Works identically for both 2-bit and 1-bit fonts across BW, GrayLSB, and GrayMSB planes.
inline uint8_t smoothGlyphInk(const uint8_t* bitmap, const int width, const int height, const bool twoBit, const int x,
                              const int y) {
  const uint8_t c = sampleGlyphInk(bitmap, width, height, twoBit, x, y);
  const bool uS = sampleGlyphInk(bitmap, width, height, twoBit, x, y - 1) >= 2;
  const bool dS = sampleGlyphInk(bitmap, width, height, twoBit, x, y + 1) >= 2;
  const bool lS = sampleGlyphInk(bitmap, width, height, twoBit, x - 1, y) >= 2;
  const bool rS = sampleGlyphInk(bitmap, width, height, twoBit, x + 1, y) >= 2;
  const int solidCard = (uS ? 1 : 0) + (dS ? 1 : 0) + (lS ? 1 : 0) + (rS ? 1 : 0);

  if (c == 0) {
    if (solidCard == 2 && ((uS && lS) || (uS && rS) || (dS && lS) || (dS && rS))) {
      return 1;
    }
    return 0;
  }
  if (c == 3 && solidCard <= 1) {
    const bool hasDiag = sampleGlyphInk(bitmap, width, height, twoBit, x - 1, y - 1) >= 2 ||
                         sampleGlyphInk(bitmap, width, height, twoBit, x + 1, y - 1) >= 2 ||
                         sampleGlyphInk(bitmap, width, height, twoBit, x - 1, y + 1) >= 2 ||
                         sampleGlyphInk(bitmap, width, height, twoBit, x + 1, y + 1) >= 2;
    if (hasDiag) return 2;
  }
  return c;
}

// Paint a packed glyph into target.
//
// bitmap: rows are contiguous, MSB first, 1 or 2 bits per pixel; widths need
//   not be byte-aligned. 2bpp values are 0=white, 1=light gray, 2=dark gray,
//   3=black. 1bpp value 1 is ink.
// plane: which 2bpp values are painted. BW paints every non-white value and
//   honours state (true clears the bit, i.e. black). The gray planes only ever
//   set bits, because there 0 means leave alone and 1 means update: MSB paints
//   both grays, LSB paints dark gray only. 1bpp glyphs paint ink with state on
//   every plane (unless smoothText synthesizes 2bpp grayscale levels).
// Clipping happens before pixel decoding, so fully hidden glyphs cost nothing.
// Compute per-plane ink level bitmasks for 2bpp (and Smooth View) glyphs.
// crispness: 0=Fast/Soft, 1=Balanced (default), 2=Crisp, 3=Max Crisp.
//   - Soft (0): full soft coverage; retains 25% fringe even in 1-bit crispBw mode (0x0e).
//   - Balanced (1): default behavior (BW 0x0e with AA / 0x0c without AA, MSB 0x06, LSB 0x04).
//   - Crisp (2): white-floor clamp — snaps 25% light-gray fringe to pure white (BW 0x0c,
//                MSB 0x04, LSB 0x04) while keeping 50% dark-gray edges and pure-black stems.
//   - Max Crisp (3): full high-contrast B/W clamp — snaps 25% fringe to pure white and
//                    promotes 50% stem shoulders to pure black (BW 0x0c, MSB 0x00, LSB 0x00).
inline uint8_t levelsForPlane(const Plane plane, const bool crispBw, const uint8_t crispness) {
  if (plane == Plane::BW) {
    if (crispness >= 2) return 0x0c;
    if (crispness == 0) return 0x0e;
    return crispBw ? 0x0c : 0x0e;
  }
  if (crispness >= 3) return 0x00;
  if (plane == Plane::GrayMSB) {
    return crispness >= 2 ? 0x04 : 0x06;
  }
  return 0x04;
}

template <bool paired>
inline void drawImpl(const uint8_t* bitmap, int width, int height, bool twoBit, Plane plane, bool state,
                     const Target& target, Clip clip, uint8_t* secondBuffer, bool crispBw = false,
                     bool smoothText = false, uint8_t crispness = 1) {
  // Bit n of levels set means source value n is painted.
  const bool effectiveTwoBit = twoBit || smoothText;
  uint8_t levels = 0x02;
  uint8_t secondLevels = 0x02;
  bool clearBits = state;
  if (effectiveTwoBit) {
    levels = levelsForPlane(plane, crispBw, crispness);
    secondLevels = plane != Plane::BW ? levelsForPlane(Plane::GrayMSB, crispBw, crispness) : levels;
    if (plane != Plane::BW) clearBits = false;
  }

  const auto paintPixel = [&](int destination, uint8_t ink) __attribute__((always_inline)) {
    paint(target.buffer, destination, ink, levels, clearBits);
    if constexpr (paired) {
      paint(secondBuffer, destination, ink, secondLevels, clearBits);
    }
  };

  // Intersect with the glyph bounds, then with the panel width and the
  // buffered row band.
  clip.left = std::max(clip.left, 0);
  clip.top = std::max(clip.top, 0);
  clip.right = std::min(clip.right, width);
  clip.bottom = std::min(clip.bottom, height);
  clipToRect(target.frame, 0, target.originY, target.width, target.originY + target.rows, clip);
  if (clip.left >= clip.right || clip.top >= clip.bottom) return;

  // Walk the framebuffer as a flat bit index. One glyph column advances
  // stepX bits and one glyph row advances stepY bits; each is +/-1 for the
  // axis that maps to physical x, or +/-strideBits for physical y.
  const Frame& frame = target.frame;
  const int strideBits = target.stride * 8;
  const int stepX = frame.dxY * strideBits + frame.dxX;
  const int stepY = frame.dyY * strideBits + frame.dyX;
  int rowBit = (frame.y - target.originY) * strideBits + frame.x + clip.left * stepX + clip.top * stepY;
  if (smoothText) {
    for (int y = clip.top; y < clip.bottom; ++y, rowBit += stepY) {
      int destination = rowBit;
      for (int x = clip.left; x < clip.right; ++x, destination += stepX) {
        paintPixel(destination, smoothGlyphInk(bitmap, width, height, twoBit, x, y));
      }
    }
    return;
  }

  for (int y = clip.top; y < clip.bottom; ++y, rowBit += stepY) {
    int source = y * width + clip.left;
    int destination = rowBit;
    int remaining = clip.right - clip.left;
    if (twoBit) {
      // Rows are bit-contiguous, not byte-padded. Align after any clipped prefix.
      while (remaining && (source & 3)) {
        paintPixel(destination, (bitmap[source >> 2] >> (6 - (source & 3) * 2)) & 3);
        ++source;
        destination += stepX;
        --remaining;
      }
      while (remaining >= 4) {
        const uint8_t packed = bitmap[source >> 2];
        paintPixel(destination, packed >> 6);
        paintPixel(destination + stepX, (packed >> 4) & 3);
        paintPixel(destination + 2 * stepX, (packed >> 2) & 3);
        paintPixel(destination + 3 * stepX, packed & 3);
        source += 4;
        destination += 4 * stepX;
        remaining -= 4;
      }
    }
    // One-bit glyphs and the clipped tail use scalar decoding.
    while (remaining--) {
      const uint8_t ink = twoBit ? ((bitmap[source >> 2] >> (6 - (source & 3) * 2)) & 3)
                                 : ((bitmap[source >> 3] >> (7 - (source & 7))) & 1);
      paintPixel(destination, ink);
      ++source;
      destination += stepX;
    }
  }
}

inline void draw(const uint8_t* bitmap, int width, int height, bool twoBit, Plane plane, bool state,
                 const Target& target, Clip clip, bool crispBw = false, bool smoothText = false,
                 uint8_t crispness = 1) {
  drawImpl<false>(bitmap, width, height, twoBit, plane, state, target, clip, nullptr, crispBw, smoothText, crispness);
}

// Identical geometry and clipping for both planes; decode each source pixel once.
inline void drawGrayPair(const uint8_t* bitmap, int width, int height, bool twoBit, bool absolute, bool state,
                         const Target& lsb, uint8_t* msb, Clip clip, bool smoothText = false, uint8_t crispness = 1) {
  drawImpl<true>(bitmap, width, height, twoBit, absolute ? Plane::BW : Plane::GrayLSB, state, lsb, clip, msb, false,
                 smoothText, crispness);
}

}  // namespace glyphBitmap
