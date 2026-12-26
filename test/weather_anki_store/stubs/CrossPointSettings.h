#pragma once
#include <cstdint>

struct CrossPointSettings {
  uint8_t clockUtcOffsetQ = 48;  // UTC+0 by default
  uint8_t clockTimezone = 255;   // Unset (use legacy offsetQ)
  uint8_t weatherEnabled = 0;    // Opt-in (disabled by default)
};

inline CrossPointSettings SETTINGS;
