#pragma once
#include <cstdint>
// Only the fields the X3 panel drivers read.
namespace BoardConfig {
struct Profile {
  uint16_t displayWidth = 792;
  uint16_t displayHeight = 528;
  uint32_t displaySpiHz = 10000000;
};
inline Profile ACTIVE;
}  // namespace BoardConfig
