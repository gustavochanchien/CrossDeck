#pragma once

// Keeps a freshly installed firmware image on probation until it proves it can
// boot to a working screen, so a broken update rolls back instead of
// stranding the device.
//
// How it works: after an OTA or SD update, the bootloader starts the new image
// in ESP_OTA_IMG_PENDING_VERIFY. If the chip resets while the image is still
// pending (crash, watchdog, brownout, or even a deep-sleep wake), the
// bootloader marks it aborted and boots the previous image. Arduino-ESP32
// normally cancels that rollback in initArduino(), before setup() runs; this
// module defers it (verifyRollbackLater) and confirms only once:
//   - the SD card mounted,
//   - the UI painted at least one frame, and
//   - the main loop ran kHealthySamples times after kMinUptimeMs of uptime.
//
// Everything here runs on the main loop task.
namespace ota_health {

// Call once in setup(), before anything can sleep or restart.
void begin();

// Call once the SD card has mounted.
void noteStorageReady();

// Call on every loop() iteration.
void tick(bool framePainted);

// Call right before an intentional deep sleep or restart. Reaching one from a
// working UI is proof enough, and confirming here stops the wake or reboot
// from being treated as a failed boot. Does nothing while the image is
// unproven (no SD card, nothing painted), so a bad image still rolls back.
void confirmBeforeReset(bool framePainted);

}  // namespace ota_health
