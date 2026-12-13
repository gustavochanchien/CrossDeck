#include "FluidLabActivity.h"

#include <Arduino.h>
#include <GfxRenderer.h>
#include <HalTiltSensor.h>

#include <algorithm>
#include <cstdio>

#include "CrossPointSettings.h"
#include "components/UITheme.h"
#include "fontIds.h"

namespace apps {
namespace {

constexpr int OUTER_X = 32;
constexpr unsigned long IMU_POLL_INTERVAL_MS = 30;
constexpr int SUBSTEPS_PER_FRAME = 2;

struct DensityPreset {
  int count;
  int radiusPx;
};

constexpr DensityPreset kDensities[4] = {
    {96, 7},
    {180, 5},
    {280, 4},
    {400, 3},
};

// 12-step 30-degree sin/cos lookup table in Q8 (256 = 1.0) — zero float trig!
constexpr int16_t kSin30Q8[12] = {0, 128, 222, 256, 222, 128, 0, -128, -222, -256, -222, -128};
constexpr int16_t kCos30Q8[12] = {256, 222, 128, 0, -128, -222, -256, -222, -128, 0, 128, 222};

const char* modeHeaderLabel(const uint8_t mode) {
  switch (mode) {
    case 0:
      return "ULTRA · Max Hz";
    case 1:
      return "FAST · Sharp";
    case 2:
      return "CRISP · No Ghost";
    default:
      return "PAUSED";
  }
}

}  // namespace

void FluidLabActivity::applyDensityPresetOnRender(const int idx, const int tankW, const int tankH) {
  const int safeIdx = ((idx % 4) + 4) % 4;
  appliedDensityIdx = safeIdx;
  engine.configure(tankW, tankH, kDensities[safeIdx].count, kDensities[safeIdx].radiusPx);
  engine.resetParticles();
}

void FluidLabActivity::drawFastDisc(const int cx, const int cy, const int r) const {
  // Precomputed crisp circular scanline spans (3 to 4 fillRect calls — ~10x faster than fillRoundedRect!)
  if (r <= 3) {
    renderer.fillRect(cx - 1, cy - 3, 3, 7, true);
    renderer.fillRect(cx - 2, cy - 2, 5, 5, true);
    renderer.fillRect(cx - 3, cy - 1, 7, 3, true);
  } else if (r == 4) {
    renderer.fillRect(cx - 2, cy - 4, 5, 9, true);
    renderer.fillRect(cx - 3, cy - 3, 7, 7, true);
    renderer.fillRect(cx - 4, cy - 1, 9, 3, true);
  } else if (r == 5) {
    renderer.fillRect(cx - 2, cy - 5, 5, 11, true);
    renderer.fillRect(cx - 4, cy - 4, 9, 9, true);
    renderer.fillRect(cx - 5, cy - 2, 11, 5, true);
  } else {
    // r == 7
    renderer.fillRect(cx - 3, cy - 7, 7, 15, true);
    renderer.fillRect(cx - 5, cy - 6, 11, 13, true);
    renderer.fillRect(cx - 6, cy - 5, 13, 11, true);
    renderer.fillRect(cx - 7, cy - 3, 15, 7, true);
  }
}

void FluidLabActivity::onEnter() {
  Activity::onEnter();
  requestedMode.store(static_cast<uint8_t>(RefreshPreset::Ultra), std::memory_order_relaxed);
  requestedDensityIdx.store(1, std::memory_order_relaxed);
  requestedObstacle.store(true, std::memory_order_relaxed);
  resetRequested.store(false, std::memory_order_relaxed);
  manualTiltDeg = 0;
  smoothedGxQ8 = 0;
  smoothedGyQ8 = 256;
  targetGxQ8.store(0, std::memory_order_relaxed);
  targetGyQ8.store(256, std::memory_order_relaxed);
  lastImuPollMs = 0;
  frameCount = 0;
  lastSimUs = 0;
  lastDrawUs = 0;
  lastEinkMs = 0;
  smoothTotalMs = 0;

  const auto& metrics = UITheme::getInstance().getMetrics();
  const Rect safe = UITheme::getInstance().getScreenSafeArea(renderer, true, false);
  const int initW = safe.width - OUTER_X * 2;
  const int initH = std::max(240, safe.height - metrics.buttonHintsHeight - 110);
  applyDensityPresetOnRender(1, initW, initH);

#ifndef SIMULATOR
  imuActive = halTiltSensor.acquireAppSensor();
  requestedUseManualTilt.store(!imuActive, std::memory_order_relaxed);
#else
  imuActive = false;
  requestedUseManualTilt.store(true, std::memory_order_relaxed);
#endif

  renderer.setAdaptiveFastUi(false);
  renderer.setFastUiMode(true);
  userDirty.store(false, std::memory_order_relaxed);
  frameInFlight.store(true, std::memory_order_release);
  requestUpdate();
}

void FluidLabActivity::onExit() {
  // Restore user's global Fast UI Refresh / Efficient Mode preference cleanly!
  const bool fastUi = (SETTINGS.fastUiRefresh != 0 || SETTINGS.efficientMode != 0) &&
                      CrossPointSettings::fastUiRefreshSupported();
  renderer.setFastUiMode(fastUi);
  renderer.setAdaptiveFastUi(fastUi);
#ifndef SIMULATOR
  if (imuActive) {
    halTiltSensor.releaseAppSensor();
    imuActive = false;
  }
#endif
  Activity::onExit();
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

  bool changed = false;

  // Up: cycle particle count (96 -> 180 -> 280 -> 400)
  if (mappedInput.wasPressed(navUp)) {
    const int nextIdx = (requestedDensityIdx.load(std::memory_order_relaxed) + 1) % 4;
    requestedDensityIdx.store(static_cast<int8_t>(nextIdx), std::memory_order_relaxed);
    resetRequested.store(true, std::memory_order_release);
    changed = true;
  } else if (mappedInput.wasPressed(navDown)) {
    // Down: toggle center circular baffle
    requestedObstacle.store(!requestedObstacle.load(std::memory_order_relaxed), std::memory_order_relaxed);
    changed = true;
  } else if (mappedInput.wasPressed(navLeft)) {
    // Side < / >: manually tilt gravity in 30-degree steps (0 returns to live IMU if present)
    manualTiltDeg = (manualTiltDeg + 330) % 360;
    requestedUseManualTilt.store(!(imuActive && manualTiltDeg == 0), std::memory_order_relaxed);
    changed = true;
  } else if (mappedInput.wasPressed(navRight)) {
    manualTiltDeg = (manualTiltDeg + 30) % 360;
    requestedUseManualTilt.store(!(imuActive && manualTiltDeg == 0), std::memory_order_relaxed);
    changed = true;
  } else if (mappedInput.wasPressed(MappedInputManager::Button::Confirm)) {
    // Select: cycle refresh waveform mode: ULTRA -> FAST -> CRISP -> PAUSED -> ULTRA
    const uint8_t nextMode = (requestedMode.load(std::memory_order_relaxed) + 1u) % 4u;
    requestedMode.store(nextMode, std::memory_order_relaxed);
    changed = true;
  }

  if (changed) {
    userDirty.store(true, std::memory_order_release);
  }

  // Keep I2C IMU sampling on the main task and publish smoothed gravity atomically.
  const bool useManual = requestedUseManualTilt.load(std::memory_order_relaxed);
  if (!useManual && imuActive) {
#ifndef SIMULATOR
    const unsigned long now = millis();
    if (lastImuPollMs == 0 || now - lastImuPollMs >= IMU_POLL_INTERVAL_MS) {
      lastImuPollMs = now;
      float ax = 0.0f, ay = 0.0f, az = -1.0f;
      if (halTiltSensor.readAccel(ax, ay, az)) {
        const int32_t tx = std::clamp<int32_t>(static_cast<int32_t>(ax * 256.0f), -320, 320);
        const int32_t ty = std::clamp<int32_t>(static_cast<int32_t>(-ay * 256.0f), -320, 320);
        // Gentle EMA filter damps MEMS accelerometer noise while staying responsive to tilts.
        smoothedGxQ8 = (smoothedGxQ8 * 3 + tx) >> 2;
        smoothedGyQ8 = (smoothedGyQ8 * 3 + ty) >> 2;
        targetGxQ8.store(smoothedGxQ8, std::memory_order_relaxed);
        targetGyQ8.store(smoothedGyQ8, std::memory_order_relaxed);
      }
    }
#endif
  } else {
    const int stepIdx = (manualTiltDeg / 30) % 12;
    smoothedGxQ8 = kSin30Q8[stepIdx];
    smoothedGyQ8 = kCos30Q8[stepIdx];
    targetGxQ8.store(smoothedGxQ8, std::memory_order_relaxed);
    targetGyQ8.store(smoothedGyQ8, std::memory_order_relaxed);
  }

  // Schedule the next render frame strictly 1:1 after the previous e-ink refresh completes.
  const auto curMode = static_cast<RefreshPreset>(requestedMode.load(std::memory_order_relaxed));
  const bool wantsFrame = (curMode != RefreshPreset::Paused) || userDirty.load(std::memory_order_acquire);
  if (wantsFrame && !frameInFlight.exchange(true, std::memory_order_acq_rel)) {
    userDirty.store(false, std::memory_order_relaxed);
    requestUpdate();
  }
}

void FluidLabActivity::render(RenderLock&&) {
  const auto curMode = static_cast<RefreshPreset>(requestedMode.load(std::memory_order_relaxed));
  const int curDensityIdx = requestedDensityIdx.load(std::memory_order_relaxed);
  const bool curObstacle = requestedObstacle.load(std::memory_order_relaxed);
  const bool curManualTilt = requestedUseManualTilt.load(std::memory_order_relaxed);
  const int32_t gxQ8 = targetGxQ8.load(std::memory_order_relaxed);
  const int32_t gyQ8 = targetGyQ8.load(std::memory_order_relaxed);

  const auto& metrics = UITheme::getInstance().getMetrics();
  const Rect safe = UITheme::getInstance().getScreenSafeArea(renderer, true, false);
  const int contentW = safe.width - OUTER_X * 2;
  const int headerY = safe.y + 8;
  const int hudY = headerY + renderer.getLineHeight(UI_12_FONT_ID) + 6;
  const int tankTop = hudY + renderer.getLineHeight(SMALL_FONT_ID) + 8;
  const int tankBottom = safe.y + safe.height - metrics.buttonHintsHeight - 14;
  const int tankW = contentW;
  const int tankH = std::max(240, tankBottom - tankTop);
  const int tankX = safe.x + OUTER_X;

  const bool needsReset = resetRequested.exchange(false, std::memory_order_acq_rel);
  if (needsReset || curDensityIdx != appliedDensityIdx) {
    applyDensityPresetOnRender(curDensityIdx, tankW, tankH);
  } else if (tankW != engine.width() || tankH != engine.height()) {
    engine.configure(tankW, tankH, kDensities[appliedDensityIdx].count, kDensities[appliedDensityIdx].radiusPx);
  }

  // Step physics strictly once per rendered e-ink frame so droplets move smoothly
  // in lockstep with the display refresh rate (no background substeps while BUSY).
  if (curMode != RefreshPreset::Paused && frameCount > 0 && !needsReset) {
    const unsigned long simStart = micros();
    for (int s = 0; s < SUBSTEPS_PER_FRAME; ++s) {
      engine.step(gxQ8, gyQ8, curObstacle);
    }
    lastSimUs = static_cast<uint32_t>(micros() - simStart);
  }

  const unsigned long drawStart = micros();
  renderer.clearScreen(0xFF);

  renderer.drawText(UI_12_FONT_ID, safe.x + OUTER_X, headerY, "IMU Fluid Lab", true, EpdFontFamily::BOLD);
  const char* modeTag = modeHeaderLabel(static_cast<uint8_t>(curMode));
  const int mw = renderer.getTextWidth(SMALL_FONT_ID, modeTag, EpdFontFamily::BOLD);
  renderer.fillRoundedRect(safe.x + safe.width - OUTER_X - mw - 14, headerY + 2, mw + 14, 24, 6, Color::Black);
  renderer.drawText(SMALL_FONT_ID, safe.x + safe.width - OUTER_X - mw - 7, headerY + 6, modeTag, false,
                    EpdFontFamily::BOLD);

  const uint32_t simMs = (lastSimUs + 500) / 1000;
  const uint32_t drawMs = (lastDrawUs + 500) / 1000;
  const uint32_t hzTenths = (smoothTotalMs > 0) ? (10000u / smoothTotalMs) : 0u;
  char hud[96];
  std::snprintf(hud, sizeof(hud), "Sim:%ums Draw:%ums E-Ink:%ums (%u.%uHz) · %dp · %s",
                static_cast<unsigned>(simMs), static_cast<unsigned>(drawMs), static_cast<unsigned>(lastEinkMs),
                static_cast<unsigned>(hzTenths / 10u), static_cast<unsigned>(hzTenths % 10u), engine.count(),
                curManualTilt ? "Keys" : "IMU");
  const std::string clippedHud = renderer.truncatedText(SMALL_FONT_ID, hud, contentW);
  renderer.drawText(SMALL_FONT_ID, safe.x + OUTER_X, hudY, clippedHud.c_str(), true);

  // Tank border
  renderer.drawRoundedRect(tankX, tankTop, tankW, tankH, 2, 10, true);

  // Optional central circular baffle
  if (curObstacle) {
    const int ox = tankX + tankW / 2;
    const int oy = tankTop + (tankH * 48) / 100;
    renderer.drawRoundedRect(ox - 44, oy - 44, 88, 88, 2, 44, true);
  }

  // Gravity compass indicator in top-right corner of tank
  const int gCx = tankX + tankW - 24;
  const int gCy = tankTop + 24;
  renderer.drawRoundedRect(gCx - 15, gCy - 15, 30, 30, 1, 15, true);
  renderer.drawLine(gCx, gCy, gCx + static_cast<int>((gxQ8 * 12) >> 8), gCy + static_cast<int>((gyQ8 * 12) >> 8), 2,
                    true);

  // Fast scanline-span droplets
  const int r = engine.radiusPx();
  const int n = engine.count();
  for (int i = 0; i < n; ++i) {
    drawFastDisc(tankX + engine.particlePxX(i), tankTop + engine.particlePxY(i), r);
  }

  const char* modeBtn = (curMode == RefreshPreset::Paused) ? "Resume" : "Mode";
  const auto hints = mappedInput.mapMenuHints("Back", modeBtn, "Drops", "Baffle", "<", ">");
  GUI.drawButtonHints(renderer, hints.front.btn1, hints.front.btn2, hints.front.btn3, hints.front.btn4);
  GUI.drawSideButtonHints(renderer, hints.sideTop, hints.sideBottom);
  lastDrawUs = static_cast<uint32_t>(micros() - drawStart);

  // Present framebuffer with selected hardware waveform
  renderer.setFastUiMode(curMode == RefreshPreset::Ultra);
  const unsigned long t0 = millis();
  HalDisplay::RefreshMode refresh = HalDisplay::FAST_REFRESH;
  if (curMode == RefreshPreset::Crisp) {
    refresh = HalDisplay::HALF_REFRESH;
  } else if (curMode != RefreshPreset::Paused && frameCount > 0 && (frameCount % 60u) == 0u) {
    refresh = HalDisplay::HALF_REFRESH;  // Periodic ghosting scrub in Ultra/Fast
  }
  renderer.displayBuffer(refresh);
  const uint32_t einkMs = static_cast<uint32_t>(std::max<unsigned long>(1, millis() - t0));
  lastEinkMs = einkMs;
  const uint32_t totalMs = einkMs + ((lastSimUs + lastDrawUs + 500) / 1000);
  smoothTotalMs = (frameCount == 0) ? totalMs : ((smoothTotalMs * 3u + totalMs) >> 2);
  frameCount++;

  // Release handoff AFTER displayBuffer() completes so the next sim step runs at the true refresh rate.
  frameInFlight.store(false, std::memory_order_release);
}

}  // namespace apps
