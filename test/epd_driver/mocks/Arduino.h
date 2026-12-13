#pragma once
// Minimal Arduino surface for compiling FreeInk panel drivers on the host.
// Time and the BUSY pin are driven by the recording fake in FakeEpdBus.h.
#include <cstddef>
#include <cstdint>
#include <cstring>

constexpr int HIGH = 1;
constexpr int LOW = 0;
unsigned long millis();
void delay(unsigned long ms);
void delayMicroseconds(unsigned int us);
int digitalRead(int pin);

#define PROGMEM
