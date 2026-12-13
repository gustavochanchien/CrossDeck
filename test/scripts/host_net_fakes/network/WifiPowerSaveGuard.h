#pragma once

// Host fake: counts live guards so tests can check power-save is off during transfers.

#include <FakeNet.h>

struct WifiPowerSaveGuard {
  WifiPowerSaveGuard() { ++fakenet::powerSaveGuardDepth(); }
  ~WifiPowerSaveGuard() { --fakenet::powerSaveGuardDepth(); }
  WifiPowerSaveGuard(const WifiPowerSaveGuard&) = delete;
  WifiPowerSaveGuard& operator=(const WifiPowerSaveGuard&) = delete;
};
