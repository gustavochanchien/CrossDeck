#include "HalEpdTrace.h"

#if CROSSDECK_EPD_TRACE

#include <Arduino.h>
#include <EInkDisplay.h>
#include <HalStorage.h>
#include <Logging.h>

#include <cstdio>
#include <cstring>

namespace {

constexpr char kLogPath[] = "/.crosspoint/epd.log";
// A menu session's worth of frames; oldest lines drop first. QA builds only.
constexpr size_t kRingBytes = 6144;
constexpr unsigned long kFlushIntervalMs = 10000;

char ring[kRingBytes + 1];
size_t ringLen = 0;
bool ringDirty = false;
unsigned long lastFlushMs = 0;

const char* modeName(const int mode) {
  switch (mode) {
    case 0:
      return "FULL";
    case 1:
      return "HALF";
    case 2:
      return "FAST";
    default:
      return "-";
  }
}

void appendLine(const char* line) {
  const size_t n = strnlen(line, kRingBytes - 1);
  if (ringLen + n + 1 > kRingBytes) {
    // Drop whole lines from the front until the new one fits.
    size_t drop = ringLen + n + 1 - kRingBytes;
    while (drop < ringLen && ring[drop - 1] != '\n') ++drop;
    memmove(ring, ring + drop, ringLen - drop);
    ringLen -= drop;
  }
  memcpy(ring + ringLen, line, n);
  ringLen += n;
  ring[ringLen++] = '\n';
  ring[ringLen] = '\0';
  ringDirty = true;
}

}  // namespace

namespace HalEpdTrace {

Scope::Scope(const char* kind, const int mode, const bool turnOff, const EInkDisplay& display)
    : kind_(kind), mode_(mode), turnOff_(turnOff), display_(display), startMs_(millis()) {}

Scope::~Scope() {
  char line[112];
  const char* controller = display_.getControllerName();
  snprintf(line, sizeof(line), "epd t=%lu ctl=%s %s mode=%s off=%d ms=%lu busyStart=%lu startTimeouts=%lu",
           startMs_ / 1000UL, controller ? controller : "?", kind_, modeName(mode_), turnOff_ ? 1 : 0,
           millis() - startMs_, static_cast<unsigned long>(display_.lastBusyStartMs()),
           static_cast<unsigned long>(display_.busyStartTimeouts()));
  appendLine(line);
  LOG_INF("EPD", "%s", line);
}

void flush() {
  if (!ringDirty || millis() - lastFlushMs < kFlushIntervalMs) return;
  lastFlushMs = millis();
  if (Storage.writeFile(kLogPath, String(ring))) ringDirty = false;
}

size_t snapshot(char* buf, const size_t cap) {
  if (!buf || cap == 0) return 0;
  const size_t n = ringLen < cap - 1 ? ringLen : cap - 1;
  memcpy(buf, ring + (ringLen - n), n);
  buf[n] = '\0';
  return n;
}

}  // namespace HalEpdTrace

#else

namespace HalEpdTrace {
void flush() {}
size_t snapshot(char* buf, const size_t cap) {
  if (buf && cap > 0) buf[0] = '\0';
  return 0;
}
}  // namespace HalEpdTrace

#endif
