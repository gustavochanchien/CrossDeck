#pragma once
#include <cstdint>
struct SPISettings {
  SPISettings() = default;
  SPISettings(uint32_t, uint8_t, uint8_t) {}
};
