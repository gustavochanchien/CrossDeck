#pragma once

#include <string>

#include "Epub.h"

namespace serialization {

inline void writeString(HalFile&, const std::string&) {}
inline bool readString(HalFile&, std::string& out, size_t = 65536) {
  out.clear();
  return true;
}

}  // namespace serialization
