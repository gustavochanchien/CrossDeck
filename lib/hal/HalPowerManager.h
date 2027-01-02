#pragma once

#include <Arduino.h>
#include <BatteryMonitor.h>
#include <InputManager.h>
#include <Logging.h>
#include <freertos/semphr.h>

#include <cassert>

#if defined(CONFIG_PM_ENABLE) && CONFIG_PM_ENABLE
#include <esp_pm.h>
#endif

#include "HalGPIO.h"

class HalPowerManager;
extern HalPowerManager powerManager;  // Singleton

class HalPowerManager {
  int normalFreq = 0;  // MHz
  bool isLowPower = false;

  mutable int _batteryCachedPercent = 0;          // Last read battery percentage (0-100)
  mutable unsigned long _batteryLastPollMs = 0;   // Timestamp of last battery read in milliseconds
  mutable uint16_t _batteryCachedMv = 0;          // Last valid battery voltage (mV)
  mutable unsigned long _batteryMvLastPollMs = 0; // Timestamp of last mV poll in milliseconds

  uint32_t lockCount = 0;                 // Overlapping jobs keep full speed until the last lock ends.
  bool inBusyWait = false;                // True while panel BUSY wait allows lower CPU clock.
  SemaphoreHandle_t modeMutex = nullptr;  // Protect access to lockCount and CPU mode
#if defined(CONFIG_PM_ENABLE) && CONFIG_PM_ENABLE
  bool pmConfigured = false;
  esp_pm_lock_handle_t activeCpuLock = nullptr;
  esp_pm_lock_handle_t noLightSleepLock = nullptr;
  bool pmCpuLockHeld = false;
  bool pmNoSleepLockHeld = false;
  void updatePmLocksLocked();
#endif

 public:
#if BOARD_HAS_PSRAM
  static constexpr int LOW_POWER_FREQ = 80;  // MHz
#else
  static constexpr int LOW_POWER_FREQ = 10;  // MHz
#endif
  static constexpr unsigned long IDLE_POWER_SAVING_MS = 3000;  // ms
  static constexpr unsigned long BATTERY_POLL_MS = 1500;       // ms

  void begin();

  // Control CPU frequency for power saving
  void setPowerSaving(bool enabled);

  // Drop CPU clock while waiting on long e-ink panel BUSY intervals (>20 ms)
  void enterBusyWaitIdle();
  void exitBusyWaitIdle();

  // Setup wake up GPIO (and optional deep-sleep RTC timer in seconds) and enter deep sleep
  // Should be called inside main loop() to handle the current lock count
  // wakeOnHeldButton: arm the wake without waiting for the power button's
  // release, so a press that is still down wakes the device straight back up
  // through the normal power-button wake path.
  void startDeepSleep(HalGPIO& gpio, bool wakeOnHeldButton = false, uint32_t timerWakeSeconds = 0) const;

#if FREEINK_DEVICE_PICCO
  // While USB powers the device, light-sleep instead of deep sleep (deep sleep
  // cannot observe the charger), calling onStatus whenever the charging state
  // or percentage changes. Returns true when the power button ended the hold,
  // false when USB went away or was never present.
  bool holdWhileUsbPowered(HalGPIO& gpio, void (*onStatus)(bool charging, uint16_t percent)) const;
#endif

  // Get battery percentage (range 0-100)
  uint16_t getBatteryPercentage() const;

  // One fresh reading. False when the battery cannot be read, which
  // getBatteryPercentage() reports as its last value or 0.
  bool readBatteryPercentage(uint16_t& percent) const;

  // Get battery voltage in millivolts (cached/smoothed; 0 when unreadable).
  uint16_t getBatteryMillivolts() const;

  // One fresh battery voltage reading in millivolts. Returns false when
  // unreadable or out of plausible 1S Li-ion range, leaving `mv` unchanged.
  bool readBatteryMillivolts(uint16_t& mv) const;

  // RAII helper class to manage power saving locks
  // Usage: create an instance of Lock in a scope to disable power saving, for example when running a task that needs
  // full performance. When the Lock instance is destroyed (goes out of scope), power saving will be re-enabled.
  class Lock {
    friend class HalPowerManager;
    bool valid = false;

   public:
    explicit Lock();
    ~Lock();

    // Non-copyable and non-movable
    Lock(const Lock&) = delete;
    Lock& operator=(const Lock&) = delete;
    Lock(Lock&&) = delete;
    Lock& operator=(Lock&&) = delete;
  };
};
