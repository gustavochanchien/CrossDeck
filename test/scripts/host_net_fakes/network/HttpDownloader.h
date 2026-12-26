#pragma once

// Host fake: only the TLS headroom gates from src/network/HttpDownloader.h.

#include <cstdint>

class HttpDownloader {
 public:
  static constexpr uint32_t MIN_TLS_FREE_HEAP = 40000;
  static constexpr uint32_t MIN_TLS_MAX_ALLOC = 20000;
};
