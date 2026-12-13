#pragma once
// Recording stand-in for freeink::EpdBus. Include from exactly one translation
// unit per test executable: it defines EpdBus's out-of-line members and the
// Arduino time/GPIO functions. No SPI or ISR timing is modelled; the tests
// check the real drivers' command order and state transitions when the panel
// starts late, never starts, or is left in an odd window.
#include <array>
#include <cstdint>
#include <vector>

#include "freeink-sdk/libs/display/FreeInkDisplay/src/bus/EpdBus.h"

namespace fakebus {
struct PlaneWrite {
  uint8_t cmd;
  bool inverted;
  bool partialMode;                // inside PTIN..PTOUT when written
  std::array<uint8_t, 9> window;   // last PTL window set
};

inline unsigned long clockMs = 0;
inline unsigned long refreshAt = 0;     // clock when the last DRF (0x12) was sent
inline uint32_t startDelayMs = 0;       // BUSY asserts this long after DRF
inline bool busyNeverStarts = false;
inline std::vector<uint8_t> commands;
inline std::vector<PlaneWrite> planeWrites;
inline std::vector<uint8_t> fills;      // ram commands passed to fillPlane()
inline std::vector<uint8_t> cdiFirstBytes;
inline std::array<uint8_t, 9> window{};
inline bool partialMode = false;
inline uint8_t lastCmd = 0;
inline const uint8_t* bankAfterVcomCmd = nullptr;  // data pointer sent after register 0x20
inline int resets = 0;
inline int drfCount = 0;

inline void clearLog() {
  commands.clear();
  planeWrites.clear();
  fills.clear();
  cdiFirstBytes.clear();
  bankAfterVcomCmd = nullptr;
  resets = 0;
  drfCount = 0;
}
inline void resetAll() {
  clockMs = refreshAt = 0;
  startDelayMs = 0;
  busyNeverStarts = false;
  partialMode = false;
  window = {};
  lastCmd = 0;
  clearLog();
}
inline int count(uint8_t cmd) {
  int n = 0;
  for (const uint8_t c : commands) n += (c == cmd);
  return n;
}
inline int planeCount(uint8_t cmd) {
  int n = 0;
  for (const auto& w : planeWrites) n += (w.cmd == cmd);
  return n;
}
}  // namespace fakebus

unsigned long millis() { return fakebus::clockMs; }
void delay(unsigned long ms) { fakebus::clockMs += ms; }
void delayMicroseconds(unsigned int) {}
// BUSY_N (active low): LOW while a started waveform runs.
int digitalRead(int) {
  using namespace fakebus;
  const bool started = !busyNeverStarts && clockMs - refreshAt >= startDelayMs;
  return started ? LOW : HIGH;
}

namespace freeink {
EpdBus::Transaction::Transaction(EpdBus& bus) : _bus(&bus) {}
EpdBus::Transaction::~Transaction() = default;
EpdBus::Transaction::Transaction(Transaction&& other) noexcept : _bus(other._bus) {}
EpdBus::Transaction& EpdBus::Transaction::operator=(Transaction&& other) noexcept {
  _bus = other._bus;
  return *this;
}
void EpdBus::Transaction::end() {}
void EpdBus::Transaction::cmd(uint8_t c) { _bus->cmd(c); }
void EpdBus::Transaction::data(uint8_t) {}
uint8_t EpdBus::Transaction::transfer(uint8_t) { return 0; }
void EpdBus::Transaction::writeBytes(const uint8_t*, uint16_t) {}

EpdBus::~EpdBus() = default;
EpdBus::Transaction EpdBus::beginTxn() { return Transaction(*this); }
void EpdBus::reset(uint16_t) { ++fakebus::resets; }
void EpdBus::cmd(uint8_t c) {
  using namespace fakebus;
  lastCmd = c;
  commands.push_back(c);
  if (c == 0x12) {
    refreshAt = clockMs;
    ++drfCount;
  }
  if (c == 0x91) partialMode = true;
  if (c == 0x92) partialMode = false;
}
void EpdBus::data(uint8_t d) {
  using namespace fakebus;
  if (lastCmd == 0x50) {
    cdiFirstBytes.push_back(d);
    lastCmd = 0;  // only the first CDI byte
  }
}
void EpdBus::data(const uint8_t* d, uint16_t) {
  if (fakebus::lastCmd == 0x20) fakebus::bankAfterVcomCmd = d;
}
void EpdBus::cmdData(uint8_t c, const uint8_t* d, uint16_t n) {
  cmd(c);
  if (c == 0x90 && n == 9) {
    for (int i = 0; i < 9; ++i) fakebus::window[i] = d[i];
  }
}
void EpdBus::cmdData2(uint8_t c, uint8_t d0, uint8_t) {
  cmd(c);
  if (c == 0x50) fakebus::cdiFirstBytes.push_back(d0);
}
void EpdBus::waitBusy(const char*) {}
void EpdBus::waitBusy(BusyPolarity, const char*) {}
void EpdBus::waitRefreshComplete(const char*) {}
bool EpdBus::waitForBusyStart(uint32_t timeoutMs, const char*) {
  using namespace fakebus;
  if (busyNeverStarts || startDelayMs > timeoutMs) {
    clockMs += timeoutMs;
    _busyStartTimeouts++;
    return false;
  }
  clockMs = refreshAt + startDelayMs;
  return true;
}
void EpdBus::sendPlaneFlipped(uint8_t c, const uint8_t*, uint16_t, uint16_t) {
  cmd(c);
  fakebus::planeWrites.push_back({c, false, fakebus::partialMode, fakebus::window});
}
void EpdBus::sendPlaneFlippedInverted(uint8_t c, const uint8_t*, uint16_t, uint16_t) {
  cmd(c);
  fakebus::planeWrites.push_back({c, true, fakebus::partialMode, fakebus::window});
}
void EpdBus::fillPlane(uint8_t c, uint8_t, uint16_t, uint16_t) {
  cmd(c);
  fakebus::fills.push_back(c);
}
void EpdBus::readHalfDuplex(uint8_t, uint8_t* out, uint8_t len) {
  for (uint8_t i = 0; i < len; ++i) out[i] = 0;
}
}  // namespace freeink
