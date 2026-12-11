#pragma once

#include <algorithm>
#include <cstdint>
#include <cstring>

namespace fluid {

// Pure integer Q4 fixed-point (1 px = 16 units) Position-Based Fluid (PBD) engine.
// Designed for ESP32-C3 (RISC-V RV32IMC without hardware FPU):
// - Zero floating-point math, zero sqrt, zero division in the pairwise kernel.
// - Half-neighborhood 16x16px uniform grid (power-of-2 bit shifts) visits every pair once.
// - Non-overshooting position relaxation + zero-restitution boundaries + XSPH viscosity
//   eliminates explicit-Euler "popcorn" bouncing and settles droplets cleanly.
// - Scratch arrays live as object members (heap-owned with the activity), keeping stack tiny.
class FluidEngine {
 public:
  static constexpr int MAX_PARTICLES = 400;
  static constexpr int GRID_COLS = 32;  // 32 * 16px = 512px
  static constexpr int GRID_ROWS = 40;  // 40 * 16px = 640px (covers full X3 tank)
  static constexpr int Q = 4;           // 16 subpixels per pixel

  struct Particle {
    int16_t x = 0;   // Q4 pixels
    int16_t y = 0;   // Q4 pixels
    int16_t vx = 0;  // Q4 pixels per substep
    int16_t vy = 0;  // Q4 pixels per substep
  };

  void configure(const int wPx, const int hPx, const int count, const int radiusPx) {
    tankW = std::clamp(wPx, 120, GRID_COLS * 16 - 4);
    tankH = std::clamp(hPx, 120, GRID_ROWS * 16 - 4);
    activeCount = std::clamp(count, 16, MAX_PARTICLES);
    dropRadiusPx = std::clamp(radiusPx, 3, 8);
    // Keep interaction diameter <= 16px so 1-ring 16px spatial grid catches every neighbor.
    interactPx = std::clamp(dropRadiusPx * 2 + 1, 7, 16);
  }

  void resetParticles() {
    const int spacing = std::max(dropRadiusPx * 2 + 1, 7);
    const int maxCols = std::max(6, (tankW - 48) / spacing);
    const int cols = std::min(maxCols, (activeCount <= 96) ? 12 : (activeCount <= 180 ? 18 : 24));
    const int startX = std::max(dropRadiusPx + 8, (tankW - (cols - 1) * spacing) / 2);
    const int inset = dropRadiusPx + 2;
    for (int i = 0; i < MAX_PARTICLES; ++i) {
      const int r = i / cols;
      const int c = i % cols;
      const int px =
          std::clamp(startX + c * spacing + ((r & 1) ? (spacing / 2) : 0), inset + 2, tankW - inset - 2);
      const int py = std::clamp(20 + r * spacing, inset + 2, tankH - inset - 2);
      particles[i].x = static_cast<int16_t>(px << Q);
      particles[i].y = static_cast<int16_t>(py << Q);
      particles[i].vx = 0;
      particles[i].vy = 0;
    }
  }

  // gxQ8, gyQ8: gravity vector in Q8 fixed-point (256 = 1.0g).
  void step(const int32_t gxQ8, const int32_t gyQ8, const bool useObstacle) {
    const int nCols = std::min(GRID_COLS, (tankW >> 4) + 1);
    const int nRows = std::min(GRID_ROWS, (tankH >> 4) + 1);

    const int32_t inset = dropRadiusPx + 2;
    const int32_t minX = inset << Q;
    const int32_t maxX = (tankW - inset) << Q;
    const int32_t minY = inset << Q;
    const int32_t maxY = (tankH - inset) << Q;
    // Cap per-substep speed at 7 px (~14 px per 2-substep e-ink frame) so motion stays continuous.
    const int32_t maxVel = 7 << Q;

    const int32_t obsX = (tankW >> 1) << Q;
    const int32_t obsY = ((tankH * 48) / 100) << Q;
    const int32_t obsR = (44 + dropRadiusPx + 1) << Q;
    const int32_t obsR2 = obsR * obsR;

    auto clampBounds = [&](int32_t& x, int32_t& y) {
      if (x < minX) x = minX;
      else if (x > maxX) x = maxX;
      if (y < minY) y = minY;
      else if (y > maxY) y = maxY;

      if (useObstacle) {
        const int32_t dx = x - obsX;
        const int32_t dy = y - obsY;
        if (dx > -obsR && dx < obsR && dy > -obsR && dy < obsR) {
          const int32_t d2 = dx * dx + dy * dy;
          if (d2 > 0 && d2 < obsR2) {
            const int32_t d = isqrt32(static_cast<uint32_t>(d2));
            if (d > 0) {
              x = obsX + (dx * obsR) / d;
              y = obsY + (dy * obsR) / d;
            }
          } else if (d2 == 0) {
            y = obsY - obsR;
          }
        }
      }
    };

    // 1) Predict positions under gravity + gentle drag and build 16x16px spatial hash.
    std::memset(head, 0xFF, static_cast<size_t>(nRows * GRID_COLS) * sizeof(head[0]));
    const int32_t ax = (gxQ8 * 10) >> 8;  // ~0.625 px/substep^2 at 1g
    const int32_t ay = (gyQ8 * 10) >> 8;

    for (int i = 0; i < activeCount; ++i) {
      Particle& p = particles[i];
      prevX[i] = p.x;
      prevY[i] = p.y;

      int32_t vx = static_cast<int32_t>(p.vx) - (static_cast<int32_t>(p.vx) >> 4) + ax;
      int32_t vy = static_cast<int32_t>(p.vy) - (static_cast<int32_t>(p.vy) >> 4) + ay;
      if (vx > maxVel) vx = maxVel;
      else if (vx < -maxVel) vx = -maxVel;
      if (vy > maxVel) vy = maxVel;
      else if (vy < -maxVel) vy = -maxVel;

      int32_t nx = static_cast<int32_t>(p.x) + vx;
      int32_t ny = static_cast<int32_t>(p.y) + vy;
      clampBounds(nx, ny);
      p.x = static_cast<int16_t>(nx);
      p.y = static_cast<int16_t>(ny);

      int cx = nx >> 8;
      int cy = ny >> 8;
      if (cx < 0) cx = 0;
      else if (cx >= nCols) cx = nCols - 1;
      if (cy < 0) cy = 0;
      else if (cy >= nRows) cy = nRows - 1;
      const int b = cy * GRID_COLS + cx;
      nextIdx[i] = head[b];
      head[b] = static_cast<int16_t>(i);
    }

    // 2) Two passes of non-overshooting Position-Based overlap relaxation.
    // For separation fraction w = (r2 - d2) / (4 * r2), total pair push / overlap = t*(1+t)/2 <= 1.0
    // for all t = d/r in (0,1), mathematically preventing spring overshoot and popcorn bouncing.
    const int32_t rQ2 = interactPx << 2;
    const int32_t r2 = rQ2 * rQ2;
    const int32_t r2Quarter = r2 >> 2;
    const int32_t invScaleQ20 = (1 << 20) / (4 * r2);

    auto visitNeighborPairs = [&](auto&& fn) {
      for (int cy = 0; cy < nRows; ++cy) {
        const int rowOff = cy * GRID_COLS;
        for (int cx = 0; cx < nCols; ++cx) {
          const int16_t h0 = head[rowOff + cx];
          if (h0 < 0) continue;

          // Same-cell pairs (forward links only)
          for (int16_t i = h0; i >= 0; i = nextIdx[i]) {
            Particle& p = particles[i];
            for (int16_t j = nextIdx[i]; j >= 0; j = nextIdx[j]) {
              fn(p, particles[j]);
            }
          }

          // 4 forward neighbor cells -> every pair visited exactly once
          const int nbs[4] = {
              (cx + 1 < nCols) ? (rowOff + cx + 1) : -1,
              (cy + 1 < nRows && cx > 0) ? (rowOff + GRID_COLS + cx - 1) : -1,
              (cy + 1 < nRows) ? (rowOff + GRID_COLS + cx) : -1,
              (cy + 1 < nRows && cx + 1 < nCols) ? (rowOff + GRID_COLS + cx + 1) : -1,
          };
          for (int k = 0; k < 4; ++k) {
            if (nbs[k] < 0) continue;
            const int16_t hj = head[nbs[k]];
            if (hj < 0) continue;
            for (int16_t i = h0; i >= 0; i = nextIdx[i]) {
              Particle& p = particles[i];
              for (int16_t j = hj; j >= 0; j = nextIdx[j]) {
                fn(p, particles[j]);
              }
            }
          }
        }
      }
    };

    auto relaxPair = [&](Particle& p, Particle& q) {
      const int32_t dxQ4 = static_cast<int32_t>(q.x) - static_cast<int32_t>(p.x);
      const int32_t dyQ4 = static_cast<int32_t>(q.y) - static_cast<int32_t>(p.y);
      const int32_t dx = dxQ4 >> 2;
      const int32_t dy = dyQ4 >> 2;
      const int32_t d2 = dx * dx + dy * dy;
      if (d2 > 0 && d2 < r2) {
        int32_t wQ12 = ((r2 - d2) * invScaleQ20) >> 8;
        // Double push for deep overlap (t < 0.5): still strictly <= 0.75 * overlap (zero overshoot).
        if (d2 < r2Quarter) wQ12 <<= 1;
        const int32_t corrX = (dxQ4 * wQ12) >> 12;
        const int32_t corrY = (dyQ4 * wQ12) >> 12;
        p.x = static_cast<int16_t>(p.x - corrX);
        p.y = static_cast<int16_t>(p.y - corrY);
        q.x = static_cast<int16_t>(q.x + corrX);
        q.y = static_cast<int16_t>(q.y + corrY);
      } else if (d2 == 0) {
        // Gentle deterministic tie-break on exact overlap
        p.x = static_cast<int16_t>(p.x - 4);
        q.x = static_cast<int16_t>(q.x + 4);
      }
    };

    for (int iter = 0; iter < 2; ++iter) {
      visitNeighborPairs(relaxPair);
      for (int i = 0; i < activeCount; ++i) {
        int32_t nx = particles[i].x;
        int32_t ny = particles[i].y;
        clampBounds(nx, ny);
        particles[i].x = static_cast<int16_t>(nx);
        particles[i].y = static_cast<int16_t>(ny);
      }
    }

    // 3) Derive post-constraint velocities strictly from constrained displacement (zero wall/baffle bounce!).
    for (int i = 0; i < activeCount; ++i) {
      Particle& p = particles[i];
      int32_t vx = static_cast<int32_t>(p.x) - static_cast<int32_t>(prevX[i]);
      int32_t vy = static_cast<int32_t>(p.y) - static_cast<int32_t>(prevY[i]);
      if (vx > maxVel) vx = maxVel;
      else if (vx < -maxVel) vx = -maxVel;
      if (vy > maxVel) vy = maxVel;
      else if (vy < -maxVel) vy = -maxVel;
      p.vx = static_cast<int16_t>(vx);
      p.vy = static_cast<int16_t>(vy);
    }

    // 4) Energy-dissipative XSPH viscosity smoothing so neighbors move together as cohesive fluid.
    auto smoothViscosity = [&](Particle& p, Particle& q) {
      const int32_t dx = (static_cast<int32_t>(q.x) - static_cast<int32_t>(p.x)) >> 2;
      const int32_t dy = (static_cast<int32_t>(q.y) - static_cast<int32_t>(p.y)) >> 2;
      if (dx * dx + dy * dy < r2) {
        const int32_t dvx = (static_cast<int32_t>(q.vx) - static_cast<int32_t>(p.vx)) >> 4;
        const int32_t dvy = (static_cast<int32_t>(q.vy) - static_cast<int32_t>(p.vy)) >> 4;
        p.vx = static_cast<int16_t>(p.vx + dvx);
        p.vy = static_cast<int16_t>(p.vy + dvy);
        q.vx = static_cast<int16_t>(q.vx - dvx);
        q.vy = static_cast<int16_t>(q.vy - dvy);
      }
    };
    visitNeighborPairs(smoothViscosity);

    // 5) Micro-jitter sleep deadzone so settled pools rest cleanly with zero tremor.
    for (int i = 0; i < activeCount; ++i) {
      Particle& p = particles[i];
      if (p.vx >= -1 && p.vx <= 1) p.vx = 0;
      if (p.vy >= -1 && p.vy <= 1) p.vy = 0;
    }
  }

  int count() const { return activeCount; }
  int radiusPx() const { return dropRadiusPx; }
  int width() const { return tankW; }
  int height() const { return tankH; }
  int particlePxX(const int idx) const { return particles[idx].x >> Q; }
  int particlePxY(const int idx) const { return particles[idx].y >> Q; }
  int particleVxQ4(const int idx) const { return particles[idx].vx; }
  int particleVyQ4(const int idx) const { return particles[idx].vy; }

 private:
  static int32_t isqrt32(uint32_t n) {
    uint32_t res = 0;
    uint32_t bit = 1u << 30;
    while (bit > n) bit >>= 2;
    while (bit != 0) {
      if (n >= res + bit) {
        n -= res + bit;
        res = (res >> 1) + bit;
      } else {
        res >>= 1;
      }
      bit >>= 2;
    }
    return static_cast<int32_t>(res);
  }

  Particle particles[MAX_PARTICLES];
  int16_t prevX[MAX_PARTICLES]{};
  int16_t prevY[MAX_PARTICLES]{};
  int16_t head[GRID_COLS * GRID_ROWS]{};
  int16_t nextIdx[MAX_PARTICLES]{};
  int activeCount = 180;
  int dropRadiusPx = 5;
  int interactPx = 11;
  int tankW = 440;
  int tankH = 500;
};

}  // namespace fluid
