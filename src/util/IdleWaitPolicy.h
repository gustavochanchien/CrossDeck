#pragma once

#include <algorithm>
#include <cstdint>

namespace idlepolicy {

// Computes the main-loop idle wait timeout (ms) instead of fixed 50 ms polling.
// Inspired by kuslota/InkBoy's deadline-driven idle loop (epd_present_service_deadline
// + ws154_idle_next_check): gpio.waitForInput() already wakes immediately on any
// button edge / wakeSignal, so sleeping up to the next real deadline cuts idle
// main-loop wakeups up to 10x without adding input latency.
struct IdleWaitInput {
  uint32_t idleElapsedMs = 0;         // millis() - lastActivityTime
  uint32_t sleepTimeoutMs = 0;        // 0 = auto-sleep disabled
  uint32_t minPollDelayMs = 10;       // activity's inputPollDelayMs()
  uint32_t earlyIdleWindowMs = 2500;  // keep tighter checks while idle POF / settle may fire
  uint32_t earlyIdleCapMs = 250;      // cap during early idle window
  uint32_t steadyBackstopMs = 500;    // steady-state backstop for USB / battery / timer checks
  bool hasPolledTouch = false;        // capacitive touch builds without IRQ wake keep 50 ms cap
  bool hasPolledSensor = false;       // active IMU / loop-polled sensor keeps 50 ms (20 Hz) cap
};

inline uint32_t computeIdleWaitMs(const IdleWaitInput& in) {
  const uint32_t floorMs = std::max<uint32_t>(1, in.minPollDelayMs);
  uint32_t capMs = (in.hasPolledTouch || in.hasPolledSensor)
                       ? 50u
                       : (in.idleElapsedMs < in.earlyIdleWindowMs ? in.earlyIdleCapMs : in.steadyBackstopMs);
  if (capMs < floorMs) capMs = floorMs;

  if (in.sleepTimeoutMs > 0) {
    if (in.idleElapsedMs >= in.sleepTimeoutMs) {
      return floorMs;
    }
    const uint32_t untilSleepMs = in.sleepTimeoutMs - in.idleElapsedMs;
    if (untilSleepMs < capMs) {
      capMs = std::max(floorMs, untilSleepMs);
    }
  }
  return capMs;
}

}  // namespace idlepolicy
