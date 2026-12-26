#pragma once

#include <EInkDisplay.h>

#include <cstddef>
#include <cstdint>

// Per-refresh e-ink trace for QA builds (issue #32), modelled on InkPointX's
// EpdTrace (MIT). One line per HalDisplay refresh: controller, refresh kind
// and mode, power-off flag, elapsed ms, how long BUSY took to assert on the
// last refresh, and BUSY-start timeouts since boot. Lines go to the serial log
// and an in-RAM ring that flush() mirrors to /.crosspoint/epd.log.
//
// Compiled in only with CROSSDECK_EPD_TRACE (the device_qa PlatformIO env).
// Production builds keep no ring and no code: every entry point is a no-op.
namespace HalEpdTrace {

#if CROSSDECK_EPD_TRACE
// Times one refresh call; records the line when it goes out of scope.
class Scope {
 public:
  Scope(const char* kind, int mode, bool turnOff, const EInkDisplay& display);
  ~Scope();
  Scope(const Scope&) = delete;
  Scope& operator=(const Scope&) = delete;

 private:
  const char* kind_;
  int mode_;
  bool turnOff_;
  const EInkDisplay& display_;
  unsigned long startMs_;
};
#endif

// Writes the ring to SD if it changed and the last write was >= 10 s ago.
// Call from the main loop, never from a refresh path.
void flush();

// Copies the ring into buf (NUL-terminated). Returns bytes copied.
size_t snapshot(char* buf, size_t cap);

}  // namespace HalEpdTrace

#if CROSSDECK_EPD_TRACE
#define HAL_EPD_TRACE(kind, mode, turnOff) \
  HalEpdTrace::Scope halEpdTraceScope_((kind), static_cast<int>(mode), (turnOff), einkDisplay)
#else
#define HAL_EPD_TRACE(kind, mode, turnOff) \
  do {                                     \
  } while (0)
#endif
