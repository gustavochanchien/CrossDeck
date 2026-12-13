#pragma once
#include <HalStorage.h>

#include <iostream>
#include <limits>

namespace serialization {
template <typename T>
void writePod(std::ostream& os, const T& value) {
  os.write(reinterpret_cast<const char*>(&value), sizeof(T));
}

template <typename T>
void writePod(HalFile& file, const T& value) {
  file.write(reinterpret_cast<const uint8_t*>(&value), sizeof(T));
}

template <typename T>
bool tryWritePod(HalFile& file, const T& value) {
  return file.write(reinterpret_cast<const uint8_t*>(&value), sizeof(T)) == sizeof(T);
}

template <typename T>
void readPod(std::istream& is, T& value) {
  is.read(reinterpret_cast<char*>(&value), sizeof(T));
}

template <typename T>
void readPod(HalFile& file, T& value) {
  file.read(reinterpret_cast<uint8_t*>(&value), sizeof(T));
}

template <typename T>
bool tryReadPod(HalFile& file, T& value) {
  return file.read(reinterpret_cast<uint8_t*>(&value), sizeof(T)) == sizeof(T);
}

inline void writeString(std::ostream& os, const std::string& s) {
  const uint32_t len = s.size();
  writePod(os, len);
  os.write(s.data(), len);
}

inline void writeString(HalFile& file, const std::string& s) {
  const uint32_t len = s.size();
  writePod(file, len);
  if (len > 0) {
    file.write(reinterpret_cast<const uint8_t*>(s.data()), len);
  }
}

inline bool tryWriteString(HalFile& file, const std::string& s) {
  const uint32_t len = s.size();
  return tryWritePod(file, len) && (len == 0 || file.write(reinterpret_cast<const uint8_t*>(s.data()), len) == len);
}

inline constexpr size_t DEFAULT_MAX_STRING_LENGTH = 65536;

inline bool readString(std::istream& is, std::string& s, const size_t maxLength = DEFAULT_MAX_STRING_LENGTH) {
  s.clear();
  uint32_t len = 0;
  is.read(reinterpret_cast<char*>(&len), sizeof(len));
  if (!is || static_cast<size_t>(len) > maxLength || static_cast<size_t>(len) > s.max_size()) {
    return false;
  }
  s.resize(len);
  if (len > 0) {
    is.read(&s[0], len);
    if (!is) {
      s.clear();
      return false;
    }
  }
  return true;
}

inline bool tryReadString(HalFile& file, std::string& s, const size_t maxLength) {
  s.clear();
  uint32_t len = 0;
  if (!tryReadPod(file, len)) return false;
  const int remaining = file.available();
  if (static_cast<size_t>(len) > maxLength || static_cast<size_t>(len) > s.max_size() ||
      len > static_cast<uint32_t>(std::numeric_limits<int>::max()) || remaining < 0 ||
      len > static_cast<uint32_t>(remaining)) {
    return false;
  }
  s.resize(len);
  if (len > 0 && static_cast<size_t>(file.read(&s[0], len)) != len) {
    s.clear();
    return false;
  }
  return true;
}

inline bool readString(HalFile& file, std::string& s, const size_t maxLength = DEFAULT_MAX_STRING_LENGTH) {
  return tryReadString(file, s, maxLength);
}
}  // namespace serialization
