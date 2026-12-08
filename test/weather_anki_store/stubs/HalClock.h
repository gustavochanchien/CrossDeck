#pragma once
#include <cstdint>

struct HalClock {
  bool available = true;
  uint16_t year = 2026;
  uint8_t month = 12;
  uint8_t day = 7;
  uint8_t hour = 15;
  uint8_t minute = 0;

  bool isAvailable() const { return available; }
  bool getDateTime(uint16_t& y, uint8_t& m, uint8_t& d, uint8_t& h, uint8_t& mi) const {
    if (!available) return false;
    y = year;
    m = month;
    d = day;
    h = hour;
    mi = minute;
    return true;
  }
};

inline HalClock halClock;
