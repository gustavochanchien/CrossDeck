#pragma once

// Host fake: heap figures come from fakenet::heap() so tests can starve TLS headroom.

#include <FakeNet.h>

#include <cstdint>

class EspClass {
 public:
  uint32_t getFreeHeap() const { return fakenet::heap().freeHeap; }
  uint32_t getMaxAllocHeap() const { return fakenet::heap().maxAlloc; }
};

inline EspClass ESP;
