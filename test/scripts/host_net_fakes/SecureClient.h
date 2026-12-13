#pragma once

// Fake freeink::SecureClient for host download tests: an Arduino Client whose
// "peer" is the in-process fakenet::Server (see FakeNet.h), not wolfSSL.

#include <Arduino.h>
#include <Client.h>
#include <FakeNet.h>
#include <WiFiClient.h>

#include <algorithm>
#include <cstring>
#include <functional>
#include <string>
#include <utility>

namespace freeink {

// Tests only speak HTTPS, so plain-HTTP hosts never resolve.
inline bool hostResolves(const char*) { return false; }

class SecureClient : public Client {
 public:
  using AbortCallback = std::function<bool()>;

  SecureClient() = default;
  ~SecureClient() override { stop(); }
  SecureClient(const SecureClient&) = delete;
  SecureClient& operator=(const SecureClient&) = delete;

  void setCACert(const char* rootCA) {
    caSet_ = rootCA != nullptr && rootCA[0] != '\0';
    insecure_ = false;
  }
  void setInsecure() { insecure_ = true; }
  void setTimeout(uint32_t) {}
  void setAbortCallback(AbortCallback cb) { abort_ = std::move(cb); }
  void reserveFullRecord() {}
  bool aborted() const { return aborted_; }
  static bool tls13Available() { return true; }

  int connect(const char* host, uint16_t port) override {
    stop();
    aborted_ = false;
    if (abort_ && abort_()) {
      aborted_ = true;
      return 0;
    }
    auto& srv = fakenet::server();
    if (srv.refuseConnections) return 0;
    host_ = host ? host : "";
    port_ = port;
    open_ = true;
    peerClosed_ = false;
    connectionId_ = ++srv.connections;
    return 1;
  }

  size_t write(uint8_t b) override { return write(&b, 1); }
  size_t write(const uint8_t* buf, size_t size) override {
    if (!open_ || peerClosed_) return 0;
    out_.append(reinterpret_cast<const char*>(buf), size);
    size_t end;
    while ((end = out_.find("\r\n\r\n")) != std::string::npos) {
      const std::string head = out_.substr(0, end);
      out_.erase(0, end + 4);
      serve(head);
    }
    return size;
  }

  int available() override { return open_ ? static_cast<int>(in_.size() - pos_) : 0; }
  int read() override {
    if (available() <= 0) return -1;
    ++fakenet::server().bytesRead;
    return static_cast<uint8_t>(in_[pos_++]);
  }
  int read(uint8_t* buf, size_t size) override {
    const int avail = available();
    if (avail <= 0) return -1;
    const size_t n = std::min(size, static_cast<size_t>(avail));
    std::memcpy(buf, in_.data() + pos_, n);
    pos_ += n;
    fakenet::server().bytesRead += n;
    return static_cast<int>(n);
  }
  int peek() override { return available() > 0 ? static_cast<uint8_t>(in_[pos_]) : -1; }
  void flush() override {}
  void stop() override {
    open_ = false;
    peerClosed_ = false;
    in_.clear();
    out_.clear();
    pos_ = 0;
  }
  // Like a real socket: still "connected" while unread bytes remain after the peer hung up.
  uint8_t connected() override { return open_ && (!peerClosed_ || pos_ < in_.size()) ? 1 : 0; }

 private:
  void serve(const std::string& head) {
    fakenet::Request req;
    req.connectionId = connectionId_;
    req.tlsVerified = caSet_ && !insecure_;
    req.powerSaveGuards = fakenet::powerSaveGuardDepth();
    req.atMs = fakenet::clockMs();

    size_t lineEnd = head.find("\r\n");
    const std::string requestLine = head.substr(0, lineEnd);
    const size_t sp1 = requestLine.find(' ');
    const size_t sp2 = requestLine.rfind(' ');
    req.method = requestLine.substr(0, sp1);
    req.target = requestLine.substr(sp1 + 1, sp2 - sp1 - 1);
    while (lineEnd != std::string::npos) {
      const size_t start = lineEnd + 2;
      lineEnd = head.find("\r\n", start);
      const std::string line = head.substr(start, lineEnd == std::string::npos ? std::string::npos : lineEnd - start);
      const size_t colon = line.find(':');
      if (colon == std::string::npos) continue;
      std::string value = line.substr(colon + 1);
      while (!value.empty() && value.front() == ' ') value.erase(value.begin());
      req.headers.emplace_back(fakenet::lowerAscii(line.substr(0, colon)), value);
    }
    req.host = req.header("host");
    if (req.host.empty()) req.host = host_;

    const fakenet::Response resp = fakenet::server().handle(req);
    bool closeAfter = false;
    const std::string wire = fakenet::serialize(resp, closeAfter);
    in_.erase(0, pos_);
    pos_ = 0;
    in_ += wire;
    if (closeAfter) peerClosed_ = true;
  }

  AbortCallback abort_;
  std::string host_;
  uint16_t port_ = 0;
  std::string in_;
  std::string out_;
  size_t pos_ = 0;
  int connectionId_ = 0;
  bool open_ = false;
  bool peerClosed_ = false;
  bool caSet_ = false;
  bool insecure_ = false;
  bool aborted_ = false;
};

}  // namespace freeink
