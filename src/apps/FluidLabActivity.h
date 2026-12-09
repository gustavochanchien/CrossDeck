#pragma once

#include <cstdint>

#include "FluidEngine.h"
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
  enum class RefreshPreset : uint8_t {
    Ultra = 0,   // Hardware X3 turbo LUT (fastest Hz, tests panel limit)
    Fast = 1,    // Standard FAST_REFRESH (sharper contrast, balanced Hz)
    Crisp = 2,   // HALF_REFRESH every frame (zero ghosting, slow Hz)
    Paused = 3,  // Frozen frame to inspect droplets & ghosting
  };

  void applyDensityPreset(int idx);
  void drawFastDisc(int cx, int cy, int r) const;

  fluid::FluidEngine engine;
  int densityIdx = 1;  // 0=96, 1=180, 2=280, 3=400 particles
  RefreshPreset mode = RefreshPreset::Ultra;
  bool imuActive = false;
  bool useObstacle = true;
  int manualTiltDeg = 0;
  bool useManualTilt = false;

  int32_t gxQ8 = 0;
  int32_t gyQ8 = 256;

  uint32_t frameCount = 0;
  uint32_t lastSimUs = 0;
  uint32_t lastDrawUs = 0;
  uint32_t lastEinkMs = 0;
  uint32_t smoothTotalMs = 0;
};

}  // namespace apps
