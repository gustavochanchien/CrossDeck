#pragma once

#include <cctype>
#include <cstddef>
#include <string>

namespace kosyncSidecar {

inline constexpr size_t kKosyncDocIdLen = 32;
inline constexpr size_t kMaxSidecarBytes = 2048;

inline bool isValidKosyncDocId(const char* s, const size_t len) {
  if (!s || len != kKosyncDocIdLen) return false;
  for (size_t i = 0; i < len; ++i) {
    const unsigned char c = static_cast<unsigned char>(s[i]);
    if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) {
      return false;
    }
  }
  return true;
}

// Lightweight top-level JSON string extractor for `"kosync_doc_id": "<32-hex>"`.
// Avoids instantiating ArduinoJson templates in SyncEngine while properly
// skipping string literals, escapes, and nested objects/arrays so substrings
// inside unrelated values cannot spoof the key.
inline std::string extractKosyncDocIdFromJson(const std::string& json) {
  const size_t n = json.size();
  size_t i = 0;

  auto skipWs = [&]() {
    while (i < n && (json[i] == ' ' || json[i] == '\t' || json[i] == '\r' || json[i] == '\n')) ++i;
  };

  auto readJsonString = [&](std::string& out) -> bool {
    out.clear();
    if (i >= n || json[i] != '"') return false;
    ++i;
    while (i < n) {
      const char c = json[i++];
      if (c == '"') return true;
      if (c == '\\') {
        if (i >= n) return false;
        const char esc = json[i++];
        switch (esc) {
          case '"':
          case '\\':
          case '/':
            out.push_back(esc);
            break;
          case 'b':
            out.push_back('\b');
            break;
          case 'f':
            out.push_back('\f');
            break;
          case 'n':
            out.push_back('\n');
            break;
          case 'r':
            out.push_back('\r');
            break;
          case 't':
            out.push_back('\t');
            break;
          case 'u':
            if (i + 4 > n) return false;
            i += 4;
            out.push_back('?');
            break;
          default:
            return false;
        }
      } else {
        if (out.size() < 64) out.push_back(c);
      }
    }
    return false;
  };

  auto skipValue = [&]() -> bool {
    skipWs();
    if (i >= n) return false;
    if (json[i] == '"') {
      std::string dummy;
      return readJsonString(dummy);
    }
    if (json[i] == '{' || json[i] == '[') {
      int depth = 0;
      bool inStr = false;
      while (i < n) {
        const char c = json[i++];
        if (inStr) {
          if (c == '\\' && i < n) {
            ++i;
          } else if (c == '"') {
            inStr = false;
          }
        } else if (c == '"') {
          inStr = true;
        } else if (c == '{' || c == '[') {
          ++depth;
        } else if (c == '}' || c == ']') {
          if (--depth == 0) return true;
        }
      }
      return false;
    }
    while (i < n && json[i] != ',' && json[i] != '}' && json[i] != ']' && json[i] != ' ' && json[i] != '\t' &&
           json[i] != '\r' && json[i] != '\n') {
      ++i;
    }
    return true;
  };

  skipWs();
  if (i >= n || json[i] != '{') return "";
  ++i;

  std::string key;
  std::string val;
  while (i < n) {
    skipWs();
    if (i < n && json[i] == '}') return "";
    if (!readJsonString(key)) return "";
    skipWs();
    if (i >= n || json[i] != ':') return "";
    ++i;
    skipWs();

    if (key == "kosync_doc_id") {
      if (!readJsonString(val)) return "";
      return isValidKosyncDocId(val.c_str(), val.size()) ? val : "";
    }
    if (!skipValue()) return "";
    skipWs();
    if (i < n && json[i] == ',') {
      ++i;
    } else if (i < n && json[i] == '}') {
      return "";
    } else {
      return "";
    }
  }
  return "";
}

}  // namespace kosyncSidecar
