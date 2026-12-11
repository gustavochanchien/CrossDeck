#pragma once
#include <cstdint>
#include <ctime>

struct HalClock {
  bool available = true;
  uint16_t year = 2026;
  uint8_t month = 12;
  uint8_t day = 7;
  uint8_t hour = 15;
  uint8_t minute = 0;

  bool isAvailable() const { return available; }
  bool localTime(struct tm& out) const {
    if (!available) return false;
    out = {};
    out.tm_year = static_cast<int>(year) - 1900;
    out.tm_mon = static_cast<int>(month) - 1;
    out.tm_mday = static_cast<int>(day);
    out.tm_hour = static_cast<int>(hour);
    out.tm_min = static_cast<int>(minute);
    return true;
  }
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
