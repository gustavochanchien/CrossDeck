#pragma once

#include <atomic>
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
  bool controlsFastUiMode() const override { return true; }

 private:
  enum class RefreshPreset : uint8_t {
    Ultra = 0,   // Hardware X3 turbo LUT (fastest Hz, tests panel limit)
    Fast = 1,    // Standard FAST_REFRESH (sharper contrast, balanced Hz)
    Crisp = 2,   // HALF_REFRESH every frame (zero ghosting, slow Hz)
    Paused = 3,  // Frozen frame to inspect droplets & ghosting
  };

  void applyDensityPresetOnRender(int idx, int tankW, int tankH);
  void drawFastDisc(int cx, int cy, int r) const;

  // Owned exclusively by the render task once active (zero cross-task data races).
  fluid::FluidEngine engine;
  int appliedDensityIdx = -1;

  // Main-task input state
  int manualTiltDeg = 0;
  bool imuActive = false;
  unsigned long lastImuPollMs = 0;
  int32_t smoothedGxQ8 = 0;
  int32_t smoothedGyQ8 = 256;

  // Lock-free handoff from main task (loop) to render task (render)
  std::atomic<uint8_t> requestedMode{static_cast<uint8_t>(RefreshPreset::Ultra)};
  std::atomic<int8_t> requestedDensityIdx{1};  // 0=96, 1=180, 2=280, 3=400 particles
  std::atomic<bool> requestedObstacle{true};
  std::atomic<bool> requestedUseManualTilt{false};
  std::atomic<bool> resetRequested{false};
  std::atomic<int32_t> targetGxQ8{0};
  std::atomic<int32_t> targetGyQ8{256};

  // Strict 1:1 refresh pacing: loop() only schedules the next frame after render()
  // finishes displayBuffer(), so physics steps at the exact e-ink refresh rate.
  std::atomic<bool> frameInFlight{false};
  std::atomic<bool> userDirty{false};

  uint32_t frameCount = 0;
  uint32_t lastSimUs = 0;
  uint32_t lastDrawUs = 0;
  uint32_t lastEinkMs = 0;
  uint32_t smoothTotalMs = 0;
};

}  // namespace apps
