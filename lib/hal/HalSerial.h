#pragma once

#include <BoardConfig.h>

#include <cstddef>
#include <cstdint>

#ifndef FREEINK_CAP_USB_MSC
#define FREEINK_CAP_USB_MSC 0
#endif

#ifndef FREEINK_CAP_USB_SERIAL_TRANSFER
#define FREEINK_CAP_USB_SERIAL_TRANSFER (!FREEINK_CAP_USB_MSC)
#endif

// Single hardware owner for leasing the board's physical USB-C serial port
// between logging / serial test hooks and binary USB-Serial file transfer.
// Routes through BoardConfig::serialTransport() (HWCDC on ESP32-C3/OnePage,
// UART0 Serial0 on Seeed Sticky).
namespace HalSerial {

// Load-bearing 1 ms TX timeout used during normal logging so disconnected
// serial prints never stall the main loop.
constexpr uint32_t DEFAULT_LOG_TX_TIMEOUT_MS = 1u;

// Claims the board's USB-C serial transport for exclusive binary framing:
// suspends LOG_* wire output, enlarges HWCDC/UART RX/TX buffers when possible,
// and returns the safe maximum chunk payload size in `outMaxChunkBytes`.
bool claimForBinaryTransfer(uint16_t& outMaxChunkBytes);

// Restores normal serial buffer sizes, TX timeout, and logging state, and
// closes the peripheral again if claimForBinaryTransfer() initialized it
// (e.g. slim builds without ENABLE_SERIAL_LOG, or Sticky UART0).
void releaseFromBinaryTransfer();

// True while binary USB-Serial transfer holds exclusive ownership of the port.
bool isClaimed();

// Returns true when the underlying serial link can accept outbound bytes.
bool isConnected();

// Non-blocking read of up to `cap` available bytes from the claimed transport.
size_t readAvailable(uint8_t* dst, size_t cap);

// Writes `len` bytes to the claimed transport within `deadlineMs`, servicing
// USB-Serial/JTAG TX flushes and resetting the task watchdog while waiting.
bool writeAll(const uint8_t* data, size_t len, uint32_t deadlineMs);

}  // namespace HalSerial
