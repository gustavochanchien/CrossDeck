#pragma once
// PersistableStore.cpp links the credential helpers; WeatherAnkiStoreTest never calls them.
#include <Arduino.h>

#include <cstddef>
#include <string>

namespace obfuscation {
inline bool isCurrentFormat(const char*) { return true; }
inline String obfuscateToBase64(const std::string& plaintext) { return String(plaintext); }
inline std::string deobfuscateFromBase64(const char*, size_t, bool* ok, bool* tooLong) {
  if (ok) *ok = false;
  if (tooLong) *tooLong = false;
  return {};
}
}  // namespace obfuscation
