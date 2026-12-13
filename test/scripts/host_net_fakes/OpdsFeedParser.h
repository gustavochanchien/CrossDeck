#pragma once

// Host fake (compile-only): FreeBooks' Standard Ebooks OPDS search links against this
// API, but the download tests never exercise it. The real parser needs expat.

#include <OpdsEntry.h>

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

class OpdsFeedParser {
 public:
  void setPreferredLanguage(const char*) {}
  void reset() {}
  size_t write(uint8_t) { return 1; }
  size_t write(const uint8_t*, size_t length) { return length; }
  void flush() {}
  bool error() const { return true; }
  std::vector<OpdsEntry> takeEntries() { return {}; }
  const std::string& getNextPageUrl() const { return next_; }

 private:
  std::string next_;
};
