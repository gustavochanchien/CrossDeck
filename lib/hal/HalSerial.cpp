#include "HalSerial.h"

#include <Arduino.h>
#include <BoardConfig.h>
#include <Logging.h>
#include <SerialTransport.h>
#include <esp_err.h>
#include <esp_task_wdt.h>

#include <algorithm>
#include <atomic>

#if !defined(SIMULATOR) && ARDUINO_USB_MODE && ARDUINO_USB_CDC_ON_BOOT && !FREEINK_DEVICE_STICKY && \
    SOC_USB_SERIAL_JTAG_SUPPORTED
#define HAL_SERIAL_IS_HWCDC 1
#include <hal/usb_serial_jtag_ll.h>
#else
#define HAL_SERIAL_IS_HWCDC 0
#endif

namespace HalSerial {

namespace {
constexpr uint16_t FULL_CHUNK_BYTES = 4096u;
constexpr uint16_t FALLBACK_CHUNK_BYTES = 192u;
constexpr size_t DEFAULT_HWCDC_BUF_BYTES = 256u;
constexpr size_t TRANSFER_RX_BUF_BYTES = 4608u;
constexpr size_t TRANSFER_TX_BUF_BYTES = 2048u;
constexpr uint32_t TRANSFER_TX_TIMEOUT_MS = 250u;

std::atomic<bool> claimed{false};
bool startedByClaim = false;
bool buffersEnlarged = false;

inline void resetWdtIfSubscribed() {
  if (esp_task_wdt_status(nullptr) == ESP_OK) {
    esp_task_wdt_reset();
  }
}

#if HAL_SERIAL_IS_HWCDC
// HWCDC::setRxBufferSize() / setTxBufferSize() delete and recreate the queue/ringbuf.
// Masking the corresponding USB-Serial/JTAG interrupt around the swap prevents the
// ISR from touching a freed handle while resizing in place without re-enumerating USB.
bool resizeHwcdcBuffers(HWCDC& cdc, const size_t rxBytes, const size_t txBytes) {
  usb_serial_jtag_ll_disable_intr_mask(USB_SERIAL_JTAG_INTR_SERIAL_OUT_RECV_PKT);
  bool rxOk = (cdc.setRxBufferSize(rxBytes) == rxBytes);
  if (!rxOk) {
    (void)cdc.setRxBufferSize(DEFAULT_HWCDC_BUF_BYTES);
  }
  usb_serial_jtag_ll_clr_intsts_mask(USB_SERIAL_JTAG_INTR_SERIAL_OUT_RECV_PKT);
  usb_serial_jtag_ll_ena_intr_mask(USB_SERIAL_JTAG_INTR_SERIAL_OUT_RECV_PKT);

  usb_serial_jtag_ll_disable_intr_mask(USB_SERIAL_JTAG_INTR_SERIAL_IN_EMPTY);
  if (cdc.setTxBufferSize(txBytes) != txBytes) {
    (void)cdc.setTxBufferSize(DEFAULT_HWCDC_BUF_BYTES);
  }
  usb_serial_jtag_ll_clr_intsts_mask(USB_SERIAL_JTAG_INTR_SERIAL_IN_EMPTY);
  usb_serial_jtag_ll_ena_intr_mask(USB_SERIAL_JTAG_INTR_SERIAL_IN_EMPTY);
  return rxOk;
}
#endif

// Accesses the board's real USB-C serial object without tripping Logging.h's
// `#define Serial MySerialImpl::instance` proxy.
#if FREEINK_DEVICE_STICKY
inline HardwareSerial& rawTransport() { return Serial0; }
#elif HAL_SERIAL_IS_HWCDC
inline HWCDC& rawTransport() { return logSerial; }
#else
inline auto& rawTransport() { return logSerial; }
#endif
}  // namespace

bool claimForBinaryTransfer(uint16_t& outMaxChunkBytes) {
  outMaxChunkBytes = FULL_CHUNK_BYTES;
  if (claimed.load(std::memory_order_acquire)) {
    return true;
  }

  setSerialLogSuspended(true);
  claimed.store(true, std::memory_order_release);
  startedByClaim = false;
  buffersEnlarged = false;

  auto& transport = rawTransport();

#if FREEINK_DEVICE_STICKY
  // Sticky routes USB-C through a WCH UART0 bridge (boot logs use esp_rom_printf).
  const bool rxOk = (transport.setRxBufferSize(TRANSFER_RX_BUF_BYTES) >= TRANSFER_RX_BUF_BYTES);
  transport.begin(115200);
  startedByClaim = true;
  buffersEnlarged = rxOk;
  if (!rxOk) {
    outMaxChunkBytes = FALLBACK_CHUNK_BYTES;
  }
#elif HAL_SERIAL_IS_HWCDC
#ifndef ENABLE_SERIAL_LOG
  // Slim builds omit boot-time Serial.begin(); size buffers before starting HWCDC.
  const bool rxOk = (transport.setRxBufferSize(TRANSFER_RX_BUF_BYTES) == TRANSFER_RX_BUF_BYTES);
  if (!rxOk) {
    (void)transport.setRxBufferSize(DEFAULT_HWCDC_BUF_BYTES);
  }
  if (transport.setTxBufferSize(TRANSFER_TX_BUF_BYTES) != TRANSFER_TX_BUF_BYTES) {
    (void)transport.setTxBufferSize(DEFAULT_HWCDC_BUF_BYTES);
  }
  transport.begin(115200);
  startedByClaim = true;
  buffersEnlarged = rxOk;
  if (!rxOk) {
    outMaxChunkBytes = FALLBACK_CHUNK_BYTES;
  }
#else
  buffersEnlarged = resizeHwcdcBuffers(transport, TRANSFER_RX_BUF_BYTES, TRANSFER_TX_BUF_BYTES);
  if (!buffersEnlarged) {
    outMaxChunkBytes = FALLBACK_CHUNK_BYTES;
  }
#endif
#if FREEINK_SERIAL_HAS_TX_TIMEOUT
  transport.setTxTimeoutMs(TRANSFER_TX_TIMEOUT_MS);
#endif
#else
#ifndef ENABLE_SERIAL_LOG
  transport.begin(115200);
  startedByClaim = true;
#endif
#endif

  // Drain any stale pre-transfer RX bytes.
  while (transport.available() > 0) {
    (void)transport.read();
  }
  return true;
}

void releaseFromBinaryTransfer() {
  if (!claimed.load(std::memory_order_acquire)) {
    return;
  }

  auto& transport = rawTransport();

#if FREEINK_DEVICE_STICKY
  if (startedByClaim) {
    transport.end();
    startedByClaim = false;
  }
#elif HAL_SERIAL_IS_HWCDC
#if FREEINK_SERIAL_HAS_TX_TIMEOUT
  transport.setTxTimeoutMs(DEFAULT_LOG_TX_TIMEOUT_MS);
#endif
  if (startedByClaim) {
    // Slim builds must tear down HWCDC so deep sleep doesn't retain USB power domains.
    transport.end();
    startedByClaim = false;
  } else if (buffersEnlarged) {
    (void)resizeHwcdcBuffers(transport, DEFAULT_HWCDC_BUF_BYTES, DEFAULT_HWCDC_BUF_BYTES);
  }
#else
  if (startedByClaim) {
    transport.end();
    startedByClaim = false;
  }
#endif

  buffersEnlarged = false;
  claimed.store(false, std::memory_order_release);
  setSerialLogSuspended(false);
}

bool isClaimed() { return claimed.load(std::memory_order_acquire); }

bool isConnected() {
#if HAL_SERIAL_IS_HWCDC
  return static_cast<bool>(rawTransport());
#else
  return claimed.load(std::memory_order_acquire);
#endif
}

size_t readAvailable(uint8_t* dst, const size_t cap) {
  if (!dst || cap == 0 || !claimed.load(std::memory_order_acquire)) return 0;
  auto& transport = rawTransport();
  const int avail = transport.available();
  if (avail <= 0) return 0;
  const size_t want = std::min<size_t>(static_cast<size_t>(avail), cap);
#if HAL_SERIAL_IS_HWCDC
  // Non-blocking bulk drain directly from HWCDC's rx_queue without Stream::timedRead overhead.
  const size_t got = transport.read(dst, want);
  return (got == static_cast<size_t>(-1)) ? 0u : got;
#else
  return transport.readBytes(dst, want);
#endif
}

bool writeAll(const uint8_t* data, const size_t len, const uint32_t deadlineMs) {
  if (!data || len == 0 || !claimed.load(std::memory_order_acquire)) return false;
  auto& transport = rawTransport();
  const unsigned long startMs = millis();
  size_t sent = 0;

  while (sent < len) {
#if HAL_SERIAL_IS_HWCDC
    // If HWCDC is disconnected, write() would drop-oldest inside the TX ring buffer and
    // falsely claim `chunk` bytes written. Wait briefly for host pickup/SOF recovery first.
    if (!transport) {
      BoardConfig::serviceSerialTx();
      if ((millis() - startMs) >= deadlineMs) return false;
      resetWdtIfSubscribed();
      yield();
      continue;
    }
#endif
    const size_t chunk = std::min<size_t>(len - sent, 1024u);
    const size_t n = transport.write(data + sent, chunk);
    if (n > 0) {
      sent += n;
      BoardConfig::serviceSerialTx();
    } else {
      BoardConfig::serviceSerialTx();
      if ((millis() - startMs) >= deadlineMs) return false;
      resetWdtIfSubscribed();
      yield();
    }
  }
  return true;
}

}  // namespace HalSerial
