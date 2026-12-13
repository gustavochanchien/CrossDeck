#pragma once

#include <cstdint>

struct CrossPointSettings {
  uint8_t fastUiRefresh = 0;
  uint8_t efficientMode = 0;

  static bool fastUiRefreshSupported() { return true; }

  static CrossPointSettings& getInstance() {
    static CrossPointSettings inst;
    return inst;
  }
};

#define SETTINGS CrossPointSettings::getInstance()
