#include "OtaHealthGate.h"

#include <Arduino.h>
#include <Logging.h>
#include <esp_ota_ops.h>

// Arduino-ESP32's initArduino() marks a pending image valid before setup()
// unless this weak hook (C linkage, esp32-hal-misc.c) returns true. Returning
// true leaves the image pending so the bootloader can still roll it back;
// ota_health confirms it once the device is demonstrably working.
extern "C" bool verifyRollbackLater() { return true; }

namespace ota_health {

namespace {

constexpr unsigned long kMinUptimeMs = 1500;
constexpr uint8_t kHealthySamples = 3;

bool pending = false;
bool storageReady = false;
uint8_t healthySamples = 0;

void confirm(const char* reason) {
  // One attempt either way: retrying a failed otadata write every loop would
  // only spam the log. If it failed, the next reset rolls back.
  pending = false;
  const esp_err_t err = esp_ota_mark_app_valid_cancel_rollback();
  if (err != ESP_OK) {
    LOG_ERR("OTA", "Could not confirm new firmware (%s): %s", reason, esp_err_to_name(err));
    return;
  }
  LOG_INF("OTA", "New firmware confirmed healthy (%s); rollback cancelled", reason);
}

}  // namespace

void begin() {
  const esp_partition_t* running = esp_ota_get_running_partition();
  if (running == nullptr) return;
  esp_ota_img_states_t state;

  // A rollback is otherwise silent: the device just comes back on the old
  // version. The bootloader leaves the failed slot marked ABORTED/INVALID in
  // otadata until the next update overwrites it, so this repeats each boot.
  // Read that slot's otadata entry directly: esp_ota_get_last_invalid_partition()
  // also hashes the whole failed image, which added ~700 ms to every C3 boot.
  const esp_partition_t* other = esp_ota_get_next_update_partition(running);
  if (other != nullptr && other != running && esp_ota_get_state_partition(other, &state) == ESP_OK &&
      (state == ESP_OTA_IMG_ABORTED || state == ESP_OTA_IMG_INVALID)) {
    LOG_INF("OTA", "Update in %s did not boot cleanly and was rolled back", other->label);
  }

  if (esp_ota_get_state_partition(running, &state) != ESP_OK) return;
  if (state == ESP_OTA_IMG_PENDING_VERIFY) {
    pending = true;
    LOG_INF("OTA", "New firmware in %s is on probation until it boots cleanly", running->label);
  }
}

void noteStorageReady() { storageReady = true; }

void tick(const bool framePainted) {
  if (!pending) return;
  if (!storageReady || !framePainted || millis() < kMinUptimeMs) {
    healthySamples = 0;
    return;
  }
  if (++healthySamples >= kHealthySamples) confirm("boot");
}

void confirmBeforeReset(const bool framePainted) {
  if (pending && storageReady && framePainted) confirm("before sleep/restart");
}

}  // namespace ota_health
