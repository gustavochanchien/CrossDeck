#pragma once

// Host fake: millis()/delay() run on FakeNet's virtual clock.

#include <FakeNet.h>

#include <cstdint>
#include <cstring>

inline unsigned long millis() { return static_cast<unsigned long>(fakenet::clockMs()); }
inline void delay(uint32_t ms) { fakenet::clockMs() += ms; }
inline void yield() {}
