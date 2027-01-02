#include "HalPowerManager.h"

#include <BoardConfig.h>
#include <Logging.h>
#include <PowerManager.h>
#include <WiFi.h>
#include <esp_sleep.h>
#include <soc/soc_caps.h>

#include <algorithm>
#include <cassert>

#include "HalGPIO.h"

#if FREEINK_DEVICE_EEGO_A4 || FREEINK_DEVICE_PICCO
#include <HalFrontlight.h>
#endif

#if FREEINK_DEVICE_PICCO
#include <driver/gpio.h>
#endif

#if FREEINK_DEVICE_PAPERMONO
#include <M5Pm1.h>
#endif

HalPowerManager powerManager;  // Singleton instance

// GPIO13 controls the X4 battery latch and the X3 SD power rail on the C3
// Xteink boards. Other boards use it for unrelated signals, including the
// X4 Pro display chip select.
static constexpr gpio_num_t XTEINK_C3_GPIO13 = GPIO_NUM_13;

void HalPowerManager::begin() {
  if (BoardConfig::ACTIVE.batteryAdc >= 0) {
    pinMode(BoardConfig::ACTIVE.batteryAdc, INPUT);
  }
  // Board charger setup (Picco SGM41562: stock charge voltage and limits); a
  // no-op on boards without a configurable charger.
  if (BatteryMonitor::configureCharger()) LOG_INF("PWR", "Charger configured");
  normalFreq = getCpuFrequencyMhz();
  modeMutex = xSemaphoreCreateMutex();
  assert(modeMutex != nullptr);

#if defined(CONFIG_PM_ENABLE) && CONFIG_PM_ENABLE
  // Keep automatic light sleep disabled on ESP32-C3: light sleep gates the SAR
  // ADC and USB-Serial-JTAG domains, which breaks XteinkAdcLadder button reads
  // after IDLE_POWER_SAVING_MS. Dynamic frequency scaling (DFS) down to the
  // native 40 MHz XTAL clock still powers off the 160 MHz PLL safely without
  // sub-XTAL clock dividers that glitch USB-CDC, SPI, or ADC reads.
  const int minFreqMhz = std::min(normalFreq, 40);
  esp_pm_config_t pmCfg = {};
  pmCfg.max_freq_mhz = normalFreq;
  pmCfg.min_freq_mhz = minFreqMhz;
  pmCfg.light_sleep_enable = false;
  esp_err_t pmErr = esp_pm_configure(&pmCfg);
  pmConfigured = (pmErr == ESP_OK);
  if (pmConfigured) {
    if (esp_pm_lock_create(ESP_PM_CPU_FREQ_MAX, 0, "crossdeck-cpu", &activeCpuLock) == ESP_OK) {
      pmCpuLockHeld = (esp_pm_lock_acquire(activeCpuLock) == ESP_OK);
    }
    if (esp_pm_lock_create(ESP_PM_NO_LIGHT_SLEEP, 0, "crossdeck-nosleep", &noLightSleepLock) == ESP_OK) {
      pmNoSleepLockHeld = (esp_pm_lock_acquire(noLightSleepLock) == ESP_OK);
    }
    LOG_INF("PWR", "ESP-IDF DFS enabled (%d-%d MHz, light_sleep=0)", pmCfg.min_freq_mhz, normalFreq);
  } else {
    LOG_ERR("PWR", "esp_pm_configure failed (err=%d, normal=%d); falling back to static clocks",
            static_cast<int>(pmErr), normalFreq);
  }
#endif
}

#if defined(CONFIG_PM_ENABLE) && CONFIG_PM_ENABLE
void HalPowerManager::updatePmLocksLocked() {
  if (!pmConfigured) return;
  const bool wifiActive = WiFi.getMode() != WIFI_MODE_NULL;
  const bool usbConnected = gpio.isUsbConnected();
  const bool wantFullCpu = (!isLowPower || lockCount > 0 || wifiActive) && (!inBusyWait || wifiActive);
  const bool wantNoLightSleep = !isLowPower || lockCount > 0 || wifiActive || inBusyWait || usbConnected;

  if (activeCpuLock != nullptr && wantFullCpu != pmCpuLockHeld) {
    if (wantFullCpu) {
      pmCpuLockHeld = (esp_pm_lock_acquire(activeCpuLock) == ESP_OK);
    } else if (esp_pm_lock_release(activeCpuLock) == ESP_OK) {
      pmCpuLockHeld = false;
    }
  }
  if (noLightSleepLock != nullptr && wantNoLightSleep != pmNoSleepLockHeld) {
    if (wantNoLightSleep) {
      pmNoSleepLockHeld = (esp_pm_lock_acquire(noLightSleepLock) == ESP_OK);
    } else if (esp_pm_lock_release(noLightSleepLock) == ESP_OK) {
      pmNoSleepLockHeld = false;
    }
  }
}
#endif

void HalPowerManager::setPowerSaving(bool enabled) {
  if (normalFreq <= 0 || modeMutex == nullptr) {
    return;  // invalid state
  }

  auto wifiMode = WiFi.getMode();
  if (wifiMode != WIFI_MODE_NULL) {
    // Wifi is active, force disabling power saving
    enabled = false;
  }

  // Held across the check and the switch: a Lock taken in between would find full speed, do
  // nothing, and then run at LOW_POWER_FREQ until the next key press.
  xSemaphoreTake(modeMutex, portMAX_DELAY);
  const bool locked = lockCount > 0;

#if defined(CONFIG_PM_ENABLE) && CONFIG_PM_ENABLE
  if (pmConfigured) {
    const bool nextLowPower = !locked && enabled;
    if (nextLowPower != isLowPower) {
      LOG_DBG("PWR", nextLowPower ? "Entering PM idle (DFS)" : "Exiting PM idle");
      isLowPower = nextLowPower;
    }
    updatePmLocksLocked();
    xSemaphoreGive(modeMutex);
    return;
  }
#endif

  if (!locked && enabled && !isLowPower) {
    LOG_DBG("PWR", "Going to low-power mode");
    if (!setCpuFrequencyMhz(LOW_POWER_FREQ)) {
      LOG_DBG("PWR", "Failed to set CPU frequency = %d MHz", LOW_POWER_FREQ);
      xSemaphoreGive(modeMutex);
      return;
    }
    isLowPower = true;

  } else if ((!enabled || locked) && isLowPower) {
    LOG_DBG("PWR", "Restoring normal CPU frequency");
    if (!setCpuFrequencyMhz(normalFreq)) {
      LOG_DBG("PWR", "Failed to set CPU frequency = %d MHz", normalFreq);
      xSemaphoreGive(modeMutex);
      return;
    }
    isLowPower = false;
  }

  // Otherwise, no change needed
  xSemaphoreGive(modeMutex);
}

void HalPowerManager::enterBusyWaitIdle() {
  if (normalFreq <= 0 || modeMutex == nullptr) return;
  xSemaphoreTake(modeMutex, portMAX_DELAY);
  inBusyWait = true;
#if defined(CONFIG_PM_ENABLE) && CONFIG_PM_ENABLE
  if (pmConfigured) {
    updatePmLocksLocked();
    xSemaphoreGive(modeMutex);
    return;
  }
#endif
  if (!isLowPower && WiFi.getMode() == WIFI_MODE_NULL) {
    setCpuFrequencyMhz(LOW_POWER_FREQ);
  }
  xSemaphoreGive(modeMutex);
}

void HalPowerManager::exitBusyWaitIdle() {
  if (normalFreq <= 0 || modeMutex == nullptr) return;
  xSemaphoreTake(modeMutex, portMAX_DELAY);
  const bool wasBusyWait = inBusyWait;
  inBusyWait = false;
#if defined(CONFIG_PM_ENABLE) && CONFIG_PM_ENABLE
  if (pmConfigured) {
    updatePmLocksLocked();
    xSemaphoreGive(modeMutex);
    return;
  }
#endif
  if (wasBusyWait && !isLowPower) {
    setCpuFrequencyMhz(normalFreq);
  }
  xSemaphoreGive(modeMutex);
}

void HalPowerManager::startDeepSleep(HalGPIO& gpio, const bool wakeOnHeldButton,
                                     const uint32_t timerWakeSeconds) const {
#if FREEINK_DEVICE_EEGO_A4 || FREEINK_DEVICE_PICCO
  // The frontlight driver and touch share I2C; turn the light off before touch
  // releases the bus. On Picco this also puts the TMA525C to sleep.
  Frontlight.setOn(false);
  gpio.prepareForDeepSleep();
#endif
#ifdef ENABLE_SERIAL_LOG
  // Tear down HWCDC so the host sees a clean disconnect and the peripheral
  // doesn't hold power domains that interfere with USB-powered GPIO wake.
  // logSerial is the raw HWCDC reference; Serial is the MySerialImpl proxy
  // (which doesn't expose end()).
  logSerial.end();
#endif

#if !SOC_PM_SUPPORT_EXT1_WAKEUP
  if (gpio.isXteinkDevice()) {
    // GPIO13 gates the battery MOSFET on both Xteink C3 boards; driving it low
    // is the battery power-off (the SDK wake source still handles USB power).
    // Release any surviving pad hold first: hold_en survives deep sleep via
    // the SDK's deepSleep() (esp_sleep_config_gpio_isolate +
    // gpio_deep_sleep_hold_en), and a held pad silently ignores the drive.
    gpio_hold_dis(XTEINK_C3_GPIO13);
    gpio_set_direction(XTEINK_C3_GPIO13, GPIO_MODE_OUTPUT);
    gpio_set_level(XTEINK_C3_GPIO13, 0);
    gpio_hold_en(XTEINK_C3_GPIO13);
  }
#endif

  // Hold every configured power-latch pin HIGH through deep sleep. These are
  // keep-alive enables (the X4 Pro's master peripheral rail on GPIO1, the
  // Sticky's PWR_HOLD/PWR_LOCK): deepSleep() isolates all pads
  // (esp_sleep_config_gpio_isolate), so a latch without an armed hold loses its
  // output driver and floats — on the X4 Pro the latch drops as soon as
  // external power leaves (serial/pogo adapter unplugged), and the next power-
  // button press cold-boots instead of fast-waking. holdPowerRails() asserted
  // the latches at boot but arms no sleep hold; arm it here instead. Skips
  // XTEINK_C3_GPIO13: it IS power.latch0 on the C3 Xteink boards, where the
  // block above drives it LOW on purpose (battery power-off).
  for (const int8_t pin : {BoardConfig::ACTIVE.power.latch0, BoardConfig::ACTIVE.power.latch1}) {
    if (pin < 0 || static_cast<gpio_num_t>(pin) == XTEINK_C3_GPIO13) continue;
    const auto g = static_cast<gpio_num_t>(pin);
    // Release any surviving pad hold first: a held pad silently ignores the
    // drive below (same trap as the GPIO13 block above).
    gpio_hold_dis(g);
    pinMode(pin, OUTPUT);
    digitalWrite(pin, HIGH);
    gpio_hold_en(g);
  }

  // Cut the gated peripheral rails (touch/SD/EPD on boards like the Sticky) and
  // hold the enables off through deep sleep — otherwise the GT911 and SD card
  // stay powered all through "off" and drain the battery. No-op on boards with
  // no switched rails (X4/X3). Trade-off: no touch-to-wake; wake is the power
  // button. Must run after display.deepSleep() so the panel controller gets its
  // deep-sleep command while its rail is still up (enterDeepSleep() in main.cpp
  // guarantees that ordering).
  freeink::PowerManager::powerDownRailsForSleep();

#if FREEINK_DEVICE_PAPERMONO
  // Its power button is behind the M5PM1 PMIC rather than an ESP GPIO, so
  // normal GPIO deep sleep would have no wake source. Ask the PMIC to shut the
  // device down; a button click then restarts it through a cold boot.
  if (freeink::m5pm1::requestShutdown()) {
    delay(1000);  // allow the PMIC firmware time to drop power
  }
#endif
#if FREEINK_DEVICE_METALIO_EINK4
  // Deep sleep leaves the board, 4G modem and audio module powered, so cut
  // power instead; the button cold-boots it. Returns only on USB power.
  freeink::metalio::powerOff();
#endif

  if (timerWakeSeconds > 0) {
    esp_sleep_enable_timer_wakeup(static_cast<uint64_t>(timerWakeSeconds) * 1000000ULL);
  } else {
    esp_sleep_disable_wakeup_source(ESP_SLEEP_WAKEUP_TIMER);
  }

  if (wakeOnHeldButton) {
    freeink::PowerManager::armPowerButtonWakeup();
    freeink::PowerManager::deepSleep();
  }
  // Waits for the power button to be physically released (so holding it doesn't
  // immediately wake the device again), then arms the wake source and sleeps.
  freeink::PowerManager::deepSleepUntilPowerButton();
}

#if FREEINK_DEVICE_PICCO
// ponytail: 30 s poll; the SGM41562 status is I2C-only, so USB unplug and
// charge progress are only seen when the timer fires.
static constexpr uint64_t USB_HOLD_POLL_US = 30ULL * 1000 * 1000;

bool HalPowerManager::holdWhileUsbPowered(HalGPIO& gpio, void (*onStatus)(bool charging, uint16_t percent)) const {
  if (!gpio.isUsbConnected()) return false;
  LOG_DBG("PWR", "USB power present, holding in light sleep");
  const auto powerPin = static_cast<gpio_num_t>(BoardConfig::ACTIVE.input.power);
  // The press that requested sleep may still be down; it must not end the hold.
  while (digitalRead(powerPin) == LOW) delay(10);  // Picco power button is active-low
  const BatteryMonitor battery;
  int lastCharging = -1;
  int lastPercent = -1;
  while (gpio.isUsbConnected()) {
    const bool charging = battery.isCharging();
    const uint16_t percent = getBatteryPercentage();
    if (static_cast<int>(charging) != lastCharging || percent != lastPercent) {
      lastCharging = charging;
      lastPercent = percent;
      onStatus(charging, percent);
    }
    esp_sleep_enable_timer_wakeup(USB_HOLD_POLL_US);
    gpio_wakeup_enable(powerPin, GPIO_INTR_LOW_LEVEL);
    esp_sleep_enable_gpio_wakeup();
    esp_light_sleep_start();
    gpio_wakeup_disable(powerPin);
    // gpio_wakeup_disable() keeps the LOW_LEVEL type, and a later pinMode() would
    // enable it as an interrupt that storms while the button is held.
    gpio_set_intr_type(powerPin, GPIO_INTR_DISABLE);
    esp_sleep_disable_wakeup_source(ESP_SLEEP_WAKEUP_ALL);
    if (digitalRead(powerPin) == LOW) return true;
  }
  return false;
}
#endif

bool HalPowerManager::readBatteryPercentage(uint16_t& percent) const {
  static const BatteryMonitor battery;
  return battery.readPercentageChecked(percent);
}

bool HalPowerManager::readBatteryMillivolts(uint16_t& mv) const {
  static const BatteryMonitor battery;
  const uint16_t raw = battery.readMillivolts();
  if (raw < 2000 || raw > 5000) return false;
  mv = raw;
  return true;
}

uint16_t HalPowerManager::getBatteryMillivolts() const {
  const unsigned long now = millis();
  if (_batteryMvLastPollMs != 0 && (now - _batteryMvLastPollMs) < BATTERY_POLL_MS) {
    return _batteryCachedMv;
  }

  _batteryMvLastPollMs = now;
  uint16_t mv = 0;
  if (!readBatteryMillivolts(mv)) {
    return _batteryCachedMv;
  }

  if (BoardConfig::ACTIVE.batteryGauge.gaugeAddr != 0 || _batteryCachedMv == 0) {
    _batteryCachedMv = mv;
  } else {
    // Light 3:1 IIR smoothing on ADC-divided boards to tame single-sample jitter
    // while tracking real load voltage drift within a few seconds.
    _batteryCachedMv = static_cast<uint16_t>((static_cast<uint32_t>(_batteryCachedMv) * 3u + mv + 2u) / 4u);
  }
  return _batteryCachedMv;
}

uint16_t HalPowerManager::getBatteryPercentage() const {
  static const BatteryMonitor battery;
  if (BoardConfig::ACTIVE.batteryGauge.gaugeAddr != 0) {
    const unsigned long now = millis();
    if (_batteryLastPollMs != 0 && (now - _batteryLastPollMs) < BATTERY_POLL_MS) {
      return _batteryCachedPercent;
    }

    _batteryLastPollMs = now;
    uint16_t percent = 0;
    if (!battery.readPercentageChecked(percent)) {
      return _batteryCachedPercent;
    }
    _batteryCachedPercent = percent;
    return _batteryCachedPercent;
  }

  // smooth the battery %.
  if (_batteryCachedPercent == 0) {
    _batteryCachedPercent = 10 * battery.readPercentage();
  } else {
    _batteryCachedPercent = (_batteryCachedPercent * 9 + battery.readPercentage() * 10) / 10;
  }
  return _batteryCachedPercent / 10;
}

HalPowerManager::Lock::Lock() {
  if (powerManager.modeMutex == nullptr) return;
  xSemaphoreTake(powerManager.modeMutex, portMAX_DELAY);
  powerManager.lockCount++;
  valid = true;
  xSemaphoreGive(powerManager.modeMutex);
  // Immediately restore normal CPU frequency if currently in low-power mode
  powerManager.setPowerSaving(false);
}

HalPowerManager::Lock::~Lock() {
  if (!valid || powerManager.modeMutex == nullptr) return;
  xSemaphoreTake(powerManager.modeMutex, portMAX_DELAY);
  if (powerManager.lockCount > 0) {
    powerManager.lockCount--;
  }
  xSemaphoreGive(powerManager.modeMutex);
}
