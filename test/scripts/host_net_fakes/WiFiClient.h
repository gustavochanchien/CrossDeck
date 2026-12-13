#pragma once

// Host fake: plain-HTTP transport that never connects (the download tests are HTTPS-only).

#include <Client.h>

class WiFiClient : public Client {
 public:
  void setTimeout(uint32_t) {}
  void setConnectionTimeout(uint32_t) {}
  int connect(const char*, uint16_t) override { return 0; }
  size_t write(uint8_t) override { return 0; }
  size_t write(const uint8_t*, size_t) override { return 0; }
  int available() override { return 0; }
  int read() override { return -1; }
  int read(uint8_t*, size_t) override { return -1; }
  int peek() override { return -1; }
  void flush() override {}
  void stop() override {}
  uint8_t connected() override { return 0; }
};
