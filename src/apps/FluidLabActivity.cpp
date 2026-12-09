#include "FluidLabActivity.h"

#include <Arduino.h>
#include <GfxRenderer.h>
#include <HalTiltSensor.h>

#include <algorithm>
#include <cmath>
#include <cstdio>

#include "components/UITheme.h"
#include "fontIds.h"

namespace apps {
namespace {

constexpr int OUTER_X = 28;
constexpr float PARTICLE_RADIUS = 11.0f;
constexpr float INTERACT_RADIUS = 24.0f;
constexpr float INTERACT_RADIUS_SQ = INTERACT_RADIUS * INTERACT_RADIUS;
constexpr float PI_F = 3.14159265f;

}  // namespace

void FluidLabActivity::onEnter() {
  Activity::onEnter();
  activeCount = 84;
  paused = false;
  useObstacle = true;
  halfRefreshMode = false;
  manualTiltDeg = 0;
  useManualTilt = false;
  gx = 0.0f;
  gy = 1.0f;
  frameCount = 0;
  lastRefreshMs = 0;
  smoothFps = 0.0f;
  lastFrameMs = millis();

#ifndef SIMULATOR
  imuActive = halTiltSensor.acquireAppSensor();
#else
  imuActive = false;
  useManualTilt = true;
#endif

  resetParticles();
  requestUpdate();
}

void FluidLabActivity::onExit() {
#ifndef SIMULATOR
  if (imuActive) {
    halTiltSensor.releaseAppSensor();
    imuActive = false;
  }
#endif
  Activity::onExit();
}

void FluidLabActivity::resetParticles() {
  const int cols = 12;
  const float spacing = 24.0f;
  const float startX = std::max(24.0f, (static_cast<float>(tankW) - (cols - 1) * spacing) * 0.5f);
  for (int i = 0; i < MAX_PARTICLES; ++i) {
    const int r = i / cols;
    const int c = i % cols;
    particles[i].x = startX + c * spacing + ((r & 1) ? 8.0f : 0.0f);
    particles[i].y = 40.0f + r * spacing;
    particles[i].vx = 0.0f;
    particles[i].vy = 0.0f;
  }
}

void FluidLabActivity::stepPhysics(const float dt) {
  // Spatial hash buckets (linked list via nextIdx[] — zero heap allocations!)
  int16_t head[GRID_COLS * GRID_ROWS];
  int16_t nextIdx[MAX_PARTICLES];
  std::fill(std::begin(head), std::end(head), static_cast<int16_t>(-1));

  const float cellW = static_cast<float>(tankW) / GRID_COLS;
  const float cellH = static_cast<float>(tankH) / GRID_ROWS;

  for (int i = 0; i < activeCount; ++i) {
    const int cx = std::clamp(static_cast<int>(particles[i].x / cellW), 0, GRID_COLS - 1);
    const int cy = std::clamp(static_cast<int>(particles[i].y / cellH), 0, GRID_ROWS - 1);
    const int bucket = cy * GRID_COLS + cx;
    nextIdx[i] = head[bucket];
    head[bucket] = static_cast<int16_t>(i);
  }

  const float gravAccel = 920.0f;
  const float damping = 0.965f;

  // Pairwise pressure repulsion + gentle viscosity damping
  for (int i = 0; i < activeCount; ++i) {
    Particle& p = particles[i];
    p.vx += gx * gravAccel * dt;
    p.vy += gy * gravAccel * dt;

    const int cx = std::clamp(static_cast<int>(p.x / cellW), 0, GRID_COLS - 1);
    const int cy = std::clamp(static_cast<int>(p.y / cellH), 0, GRID_ROWS - 1);
    for (int ny = std::max(0, cy - 1); ny <= std::min(GRID_ROWS - 1, cy + 1); ++ny) {
      for (int nx = std::max(0, cx - 1); nx <= std::min(GRID_COLS - 1, cx + 1); ++nx) {
        int16_t j = head[ny * GRID_COLS + nx];
        while (j >= 0) {
          if (j > i) {
            Particle& q = particles[j];
            const float dx = q.x - p.x;
            const float dy = q.y - p.y;
            const float distSq = dx * dx + dy * dy;
            if (distSq > 0.01f && distSq < INTERACT_RADIUS_SQ) {
              const float dist = std::sqrt(distSq);
              const float overlap = (INTERACT_RADIUS - dist) / INTERACT_RADIUS;
              const float nxv = dx / dist;
              const float nyv = dy / dist;
              const float impulse = overlap * 360.0f * dt;
              p.vx -= nxv * impulse;
              p.vy -= nyv * impulse;
              q.vx += nxv * impulse;
              q.vy += nyv * impulse;

              // Light viscosity smoothing
              const float dvx = (q.vx - p.vx) * (0.04f * overlap);
              const float dvy = (q.vy - p.vy) * (0.04f * overlap);
              p.vx += dvx;
              p.vy += dvy;
              q.vx -= dvx;
              q.vy -= dvy;
            }
          }
          j = nextIdx[j];
        }
      }
    }
  }

  // Integrate & enforce tank walls + optional central circular baffle
  const float minX = PARTICLE_RADIUS;
  const float maxX = static_cast<float>(tankW) - PARTICLE_RADIUS;
  const float minY = PARTICLE_RADIUS;
  const float maxY = static_cast<float>(tankH) - PARTICLE_RADIUS;
  const float obsX = static_cast<float>(tankW) * 0.5f;
  const float obsY = static_cast<float>(tankH) * 0.48f;
  const float obsR = 46.0f + PARTICLE_RADIUS;
  const float obsRSq = obsR * obsR;

  for (int i = 0; i < activeCount; ++i) {
    Particle& p = particles[i];
    p.vx *= damping;
    p.vy *= damping;
    p.vx = std::clamp(p.vx, -520.0f, 520.0f);
    p.vy = std::clamp(p.vy, -520.0f, 520.0f);
    p.x += p.vx * dt;
    p.y += p.vy * dt;

    if (p.x < minX) {
      p.x = minX;
      p.vx = std::fabs(p.vx) * 0.45f;
    } else if (p.x > maxX) {
      p.x = maxX;
      p.vx = -std::fabs(p.vx) * 0.45f;
    }
    if (p.y < minY) {
      p.y = minY;
      p.vy = std::fabs(p.vy) * 0.45f;
    } else if (p.y > maxY) {
      p.y = maxY;
      p.vy = -std::fabs(p.vy) * 0.45f;
    }

    if (useObstacle) {
      const float dx = p.x - obsX;
      const float dy = p.y - obsY;
      const float d2 = dx * dx + dy * dy;
      if (d2 > 0.01f && d2 < obsRSq) {
        const float d = std::sqrt(d2);
        const float ux = dx / d;
        const float uy = dy / d;
        p.x = obsX + ux * obsR;
        p.y = obsY + uy * obsR;
        const float vn = p.vx * ux + p.vy * uy;
        if (vn < 0.0f) {
          p.vx -= 1.45f * vn * ux;
          p.vy -= 1.45f * vn * uy;
        }
      }
    }
  }
}

void FluidLabActivity::loop() {
  if (mappedInput.wasPressed(MappedInputManager::Button::Back)) {
    finishAfterBackPress();
    return;
  }

  const auto navUp = mappedInput.menuButton(MappedInputManager::Button::Up);
  const auto navDown = mappedInput.menuButton(MappedInputManager::Button::Down);
  const auto navLeft = mappedInput.menuButton(MappedInputManager::Button::Left);
  const auto navRight = mappedInput.menuButton(MappedInputManager::Button::Right);

  // Up/Down changes particle count (48 / 84 / 120)
  if (mappedInput.wasPressed(navUp)) {
    activeCount = (activeCount == 48) ? 84 : (activeCount == 84 ? 120 : 48);
    resetParticles();
    requestUpdate();
    return;
  }
  if (mappedInput.wasPressed(navDown)) {
    useObstacle = !useObstacle;
    requestUpdate();
    return;
  }
  // Side < / > manually tilts gravity vector (and returns to IMU when passing 0 if IMU active)
  if (mappedInput.wasPressed(navLeft)) {
    manualTiltDeg = (manualTiltDeg - 30 + 360) % 360;
    useManualTilt = !(imuActive && manualTiltDeg == 0);
    requestUpdate();
    return;
  }
  if (mappedInput.wasPressed(navRight)) {
    manualTiltDeg = (manualTiltDeg + 30) % 360;
    useManualTilt = !(imuActive && manualTiltDeg == 0);
    requestUpdate();
    return;
  }
  // Select cycles: Fast continuous -> Half crisp -> Paused
  if (mappedInput.wasPressed(MappedInputManager::Button::Confirm)) {
    if (!paused && !halfRefreshMode) {
      halfRefreshMode = true;
    } else if (!paused && halfRefreshMode) {
      paused = true;
    } else {
      paused = false;
      halfRefreshMode = false;
    }
    requestUpdate();
    return;
  }

  if (paused) return;

  // Read live accelerometer gravity vector (or manual tilt angle)
  if (!useManualTilt && imuActive) {
#ifndef SIMULATOR
    float ax = 0.0f, ay = 0.0f, az = -1.0f;
    if (halTiltSensor.readAccel(ax, ay, az)) {
      // Smooth low-pass gravity in screen X/Y plane
      gx = gx * 0.55f + std::clamp(ax, -1.5f, 1.5f) * 0.45f;
      gy = gy * 0.55f + std::clamp(-ay, -1.5f, 1.5f) * 0.45f;
    }
#endif
  } else {
    const float rad = static_cast<float>(manualTiltDeg) * PI_F / 180.0f;
    gx = std::sin(rad);
    gy = std::cos(rad);
  }

  const unsigned long now = millis();
  if (now - lastFrameMs >= 60) {
    lastFrameMs = now;
    // Run 3 fast substeps per e-ink frame so fluid motion feels lively at e-ink refresh cadence
    for (int s = 0; s < 3; ++s) {
      stepPhysics(0.022f);
    }
    requestUpdate();
  }
}

void FluidLabActivity::render(RenderLock&&) {
  renderer.clearScreen(0xFF);
  const auto& metrics = UITheme::getInstance().getMetrics();
  const Rect safe = UITheme::getInstance().getScreenSafeArea(renderer, true, false);
  const int contentW = safe.width - OUTER_X * 2;
  const int headerY = safe.y + 8;

  renderer.drawText(UI_12_FONT_ID, safe.x + OUTER_X, headerY, "IMU Fluid Lab", true, EpdFontFamily::BOLD);
  const char* modeTag = paused ? "PAUSED" : (halfRefreshMode ? "HALF" : "FAST");
  const int mw = renderer.getTextWidth(SMALL_FONT_ID, modeTag, EpdFontFamily::BOLD);
  renderer.drawText(SMALL_FONT_ID, safe.x + safe.width - OUTER_X - mw, headerY + 6, modeTag, true, EpdFontFamily::BOLD);

  const int hudY = headerY + renderer.getLineHeight(UI_12_FONT_ID) + 6;
  char hud[96];
  std::snprintf(hud, sizeof(hud), "%ums/f (%.1fHz) · %dp · g=(%.1f,%.1f) · %s",
                static_cast<unsigned>(lastRefreshMs), static_cast<double>(smoothFps), activeCount,
                static_cast<double>(gx), static_cast<double>(gy), useManualTilt ? "TiltKeys" : "IMU");
  const std::string clippedHud = renderer.truncatedText(SMALL_FONT_ID, hud, contentW);
  renderer.drawText(SMALL_FONT_ID, safe.x + OUTER_X, hudY, clippedHud.c_str(), true);

  const int tankTop = hudY + renderer.getLineHeight(SMALL_FONT_ID) + 8;
  const int tankBottom = safe.y + safe.height - metrics.buttonHintsHeight - 16;
  tankW = contentW;
  tankH = std::max(240, tankBottom - tankTop);
  const int tankX = safe.x + OUTER_X;

  // Crisp tank border
  renderer.drawRoundedRect(tankX, tankTop, tankW, tankH, 2, 10, true);

  // Optional central circular baffle
  if (useObstacle) {
    const int ox = tankX + tankW / 2;
    const int oy = tankTop + (tankH * 48) / 100;
    renderer.drawRoundedRect(ox - 46, oy - 46, 92, 92, 2, 46, true);
  }

  // Gravity indicator arrow in top-right corner of tank
  const int gCx = tankX + tankW - 26;
  const int gCy = tankTop + 26;
  renderer.drawRoundedRect(gCx - 16, gCy - 16, 32, 32, 1, 16, true);
  renderer.drawLine(gCx, gCy, gCx + static_cast<int>(gx * 13.0f), gCy + static_cast<int>(gy * 13.0f), 2, true);

  // Draw fluid droplets as crisp filled discs
  const int r = static_cast<int>(PARTICLE_RADIUS) - 1;
  for (int i = 0; i < activeCount; ++i) {
    const int px = tankX + static_cast<int>(particles[i].x);
    const int py = tankTop + static_cast<int>(particles[i].y);
    renderer.fillRoundedRect(px - r, py - r, r * 2, r * 2, r, Color::Black);
  }

  const auto labels = mappedInput.mapLabels("Back", paused ? "Resume" : "Mode", "Drops", "Baffle");
  GUI.drawButtonHints(renderer, labels.btn1, labels.btn2, labels.btn3, labels.btn4);
  GUI.drawSideButtonHints(renderer, "<", ">");

  const unsigned long t0 = millis();
  const bool periodicClean = (!halfRefreshMode && frameCount > 0 && (frameCount % 45u) == 0u);
  renderer.displayBuffer((halfRefreshMode || periodicClean) ? HalDisplay::HALF_REFRESH : HalDisplay::FAST_REFRESH);
  const unsigned long dtMs = std::max<unsigned long>(1, millis() - t0);
  lastRefreshMs = static_cast<uint32_t>(dtMs);
  const float instFps = 1000.0f / static_cast<float>(dtMs);
  smoothFps = (frameCount == 0) ? instFps : (smoothFps * 0.7f + instFps * 0.3f);
  frameCount++;
}

}  // namespace apps
