#pragma once
#include <cstdint>
#include <string>

class String : public std::string {
 public:
  using std::string::string;
  String(const std::string& s) : std::string(s) {}
  String(std::string&& s) : std::string(std::move(s)) {}
  bool isEmpty() const { return empty(); }
  size_t length() const { return size(); }
};
