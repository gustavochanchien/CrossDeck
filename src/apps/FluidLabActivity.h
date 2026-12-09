#pragma once

#include <cstdint>

#include "activities/Activity.h"

namespace apps {

class FluidLabActivity final : public Activity {
 public:
  FluidLabActivity(GfxRenderer& renderer, MappedInputManager& mappedInput)
      : Activity("FluidLab", renderer, mappedInput) {}

  void onEnter() override;
  void onExit() override;
  void loop() override;
  void render(RenderLock&& lock) override;

 private:
  struct Particle {
    float x = 0.0f;
    float y = 0.0f;
    float vx = 0.0f;
    float vy = 0.0f;
  };

  static constexpr int MAX_PARTICLES = 120;
  static constexpr int GRID_COLS = 14;
  static constexpr int GRID_ROWS = 16;

  void resetParticles();
  void stepPhysics(float dt);

  Particle particles[MAX_PARTICLES];
  int activeCount = 84;
  bool imuActive = false;
  bool paused = false;
  bool useObstacle = true;
  bool halfRefreshMode = false;
  int manualTiltDeg = 0;  // Fallback / override gravity tilt when no IMU or user presses < / >
  bool useManualTilt = false;

  float gx = 0.0f;
  float gy = 1.0f;
  int tankW = 440;
  int tankH = 500;

  unsigned long lastFrameMs = 0;
  uint32_t frameCount = 0;
  uint32_t lastRefreshMs = 0;
  float smoothFps = 0.0f;
};

}  // namespace apps
