#pragma once

#include <cstdint>

#include "activities/Activity.h"

namespace apps {

class Magic8BallActivity final : public Activity {
 public:
  Magic8BallActivity(GfxRenderer& renderer, MappedInputManager& mappedInput)
      : Activity("Magic8Ball", renderer, mappedInput) {}

  void onEnter() override;
  void onExit() override;
  void loop() override;
  void render(RenderLock&& lock) override;

 private:
  void triggerShake();

  int answerIdx = -1;  // -1 = resting "8" face
  uint32_t shakeCount = 0;
  bool imuActive = false;
  bool hasPrevAccel = false;
  float prevAx = 0.0f;
  float prevAy = 0.0f;
  float prevAz = -1.0f;
  unsigned long lastPollMs = 0;
  unsigned long lastShakeMs = 0;
};

}  // namespace apps
