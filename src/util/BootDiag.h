#pragma once

#include <cstdint>

// Post-mortem breadcrumbs for field failures (issue #32).
//
// On battery the X3/X4 has no serial console, and deep sleep cuts power to
// the whole chip, so RTC memory is lost too. Anything we want to know about a
// device that "froze at a random moment" has to reach the SD card before it
// happens: which screen was up, how long the session ran, and whether the
// firmware asked for the power-down or the power simply vanished.
//
// The next boot reads that marker, pairs it with esp_reset_reason() and
// appends one line to /.crosspoint/diag.log (also printed to serial, so
// plugging USB in after a failure reports the previous session at once):
//
//   clean + power-on  -> the firmware chose to sleep (button, idle timeout)
//   dirty + power-on  -> power vanished: brownout, flat battery, latch glitch
//   dirty + task-wdt  -> the main loop wedged and the watchdog rebooted
//   dirty + panic     -> a crash, tagged with the screen (or WASM app) it hit
//
// Cost: one 32-byte marker write per screen change, coalesced to at most one
// every 2 s and skipped while nothing changes, so reading (page turns stay on
// one screen) writes nothing. Adapted from InkPointX src/util/BootDiag (MIT).
namespace BootDiag {

enum class Shutdown : uint8_t {
  Unexpected = 0,   // never written on purpose: its presence is the finding
  PowerButton = 1,  // the user's sleep gesture
  IdleTimeout = 2,  // auto-sleep after inactivity
  Restart = 3,      // deliberate ESP.restart(): heap defrag, OTA, SD update
  BootCheck = 4,    // slept again during setup() (wake not confirmed, scheduled refresh)
};

// Reports the previous session, then arms a marker for this one that stays
// "clean" until the main loop starts. Call once, after storage is up.
void begin();

// Records the screen in front. The write is deferred to tick(), off the
// latency-sensitive activity transition.
void noteScreen(const char* screen);

// From the main loop: arms the session as "running" on the first call, and
// flushes a pending screen breadcrumb (coalesced).
void tick();

// The power-down that follows was asked for. Call right before deep sleep or
// an intentional restart.
void markCleanShutdown(Shutdown reason);

}  // namespace BootDiag
