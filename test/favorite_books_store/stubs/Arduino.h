#pragma once
// Host stand-in for the Arduino String the store's JSON path uses.
#include <cstddef>
#include <cstdint>
#include <string>

class String : public std::string {
 public:
  using std::string::string;
  String() = default;
  String(const std::string& s) : std::string(s) {}
  String(std::string&& s) : std::string(std::move(s)) {}
  bool isEmpty() const { return empty(); }
  size_t length() const { return size(); }
  size_t write(uint8_t c) {
    push_back(static_cast<char>(c));
    return 1;
  }
  size_t write(const uint8_t* s, size_t n) {
    append(reinterpret_cast<const char*>(s), n);
    return n;
  }
};
