#include "XtAppHost.h"

#include <ArduinoJson.h>
#include <HalStorage.h>
#if defined(ESP_PLATFORM)
#include <Arduino.h>
#endif

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <lua.hpp>
#include <new>

#include "PocketAiAtlas.h"
#include "PocketAiEngine.h"

extern "C" void lua_xt_strip_debug(lua_State* L);

namespace xtapp {
namespace {

constexpr const char* kHostRegistryKey = "xtapp.host_ptr";
constexpr const char* kCtxMt = "xtapp.ctx";
constexpr const char* kCanvasMt = "xtapp.canvas";
constexpr const char* kFontMt = "xtapp.font";
constexpr const char* kImageMt = "xtapp.image";
constexpr const char* kTextReaderMt = "xtapp.text_reader";
constexpr const char* kTimerMt = "xtapp.timer";
constexpr const char* kLayerMt = "xtapp.layer";

static char kJsonNullSentinel = 0;

struct CanvasUd {
  XtAppHost* host;
};

struct FontUd {
  XtAppHost* host;
  XtFontSlot slot;
};

struct ImageUd {
  int width;
  int height;
  bool released;
  uint8_t* pixels;  // owned via malloc/free
};

struct TextReaderUd {
  XtAppHost* host;
  char name[160];
  size_t offset;
  size_t fileSize;
  uint32_t maxLineBytes;
  bool closed;
  char buf[512];
  size_t bufPos;
  size_t bufLen;
};

struct TimerUd {
  XtAppHost* host;
  int id;
};

struct LayerUd {
  XtAppHost* host;
  int width;
  int height;
  bool released;
};

// Returns 2 if arg 1 is the bound owner table/userdata (colon call), else 1 (dot call).
int argBase(lua_State* L) {
  if (lua_gettop(L) >= 1 && lua_rawequal(L, 1, lua_upvalueindex(1))) {
    return 2;
  }
  return 1;
}

// Binds a C function on the table at stack top with that table as upvalue 1 (for colon/dot detection).
void setMethod(lua_State* L, int tableIdx, const char* name, lua_CFunction fn) {
  const int absIdx = lua_absindex(L, tableIdx);
  lua_pushvalue(L, absIdx);
  lua_pushcclosure(L, fn, 1);
  lua_setfield(L, absIdx, name);
}

// Parses a Licorice color option: 0 or "white" => false (white/paper), omitted or non-zero => true (black/ink).
XtFillShade parseShadeOpt(lua_State* L, int optsIdx, XtFillShade defaultShade = XtFillShade::Black) {
  if (optsIdx <= 0 || !lua_istable(L, optsIdx)) return defaultShade;
  lua_getfield(L, optsIdx, "color");
  XtFillShade shade = defaultShade;
  if (lua_isnumber(L, -1)) {
    const int n = static_cast<int>(lua_tonumber(L, -1));
    if (n == 0)
      shade = XtFillShade::White;
    else if (n == 2)
      shade = XtFillShade::LightGray;
    else if (n == 3)
      shade = XtFillShade::DarkGray;
    else
      shade = XtFillShade::Black;
  } else if (lua_isboolean(L, -1)) {
    shade = (lua_toboolean(L, -1) != 0) ? XtFillShade::Black : XtFillShade::White;
  } else if (lua_isstring(L, -1)) {
    const char* s = lua_tostring(L, -1);
    if (s && (std::strcmp(s, "white") == 0 || std::strcmp(s, "0") == 0)) {
      shade = XtFillShade::White;
    } else if (s && (std::strcmp(s, "light_gray") == 0 || std::strcmp(s, "lightgray") == 0 ||
                     std::strcmp(s, "gray") == 0 || std::strcmp(s, "grey") == 0 || std::strcmp(s, "selection") == 0)) {
      shade = XtFillShade::LightGray;
    } else if (s && (std::strcmp(s, "dark_gray") == 0 || std::strcmp(s, "darkgray") == 0)) {
      shade = XtFillShade::DarkGray;
    } else {
      shade = XtFillShade::Black;
    }
  }
  lua_pop(L, 1);
  return shade;
}

bool parseColorOpt(lua_State* L, int optsIdx, bool defaultBlack = true) {
  if (optsIdx <= 0 || !lua_istable(L, optsIdx)) return defaultBlack;
  lua_getfield(L, optsIdx, "color");
  bool black = defaultBlack;
  if (lua_isnumber(L, -1)) {
    black = (lua_tonumber(L, -1) != 0);
  } else if (lua_isboolean(L, -1)) {
    black = lua_toboolean(L, -1) != 0;
  } else if (lua_isstring(L, -1)) {
    const char* s = lua_tostring(L, -1);
    if (s && (std::strcmp(s, "white") == 0 || std::strcmp(s, "0") == 0)) {
      black = false;
    } else {
      black = true;
    }
  }
  lua_pop(L, 1);
  return black;
}

bool parseBoolOpt(lua_State* L, int optsIdx, const char* key, bool fallback = false) {
  if (optsIdx <= 0 || !lua_istable(L, optsIdx)) return fallback;
  lua_getfield(L, optsIdx, key);
  const bool val = lua_isnil(L, -1) ? fallback : (lua_toboolean(L, -1) != 0);
  lua_pop(L, 1);
  return val;
}

int parseIntOpt(lua_State* L, int optsIdx, const char* key, int fallback) {
  if (optsIdx <= 0 || !lua_istable(L, optsIdx)) return fallback;
  lua_getfield(L, optsIdx, key);
  const int val = lua_isnumber(L, -1) ? static_cast<int>(lua_tointeger(L, -1)) : fallback;
  lua_pop(L, 1);
  return val;
}

int parseThicknessOpt(lua_State* L, int optsIdx) {
  if (optsIdx <= 0 || !lua_istable(L, optsIdx)) return 1;
  int t = parseIntOpt(L, optsIdx, "thickness", -1);
  if (t < 0) t = parseIntOpt(L, optsIdx, "line_width", 1);
  return std::max(1, std::min(16, t));
}

XtFontSlot parseFontOpt(lua_State* L, int optsIdx) {
  if (optsIdx <= 0 || !lua_istable(L, optsIdx)) return XtFontSlot::Medium;
  lua_getfield(L, optsIdx, "font");
  XtFontSlot slot = XtFontSlot::Medium;
  if (auto* f = static_cast<FontUd*>(luaL_testudata(L, -1, kFontMt))) {
    slot = f->slot;
  } else if (lua_isstring(L, -1)) {
    const char* s = lua_tostring(L, -1);
    if (s) {
      if (std::strcmp(s, "small") == 0)
        slot = XtFontSlot::Small;
      else if (std::strcmp(s, "large") == 0)
        slot = XtFontSlot::Large;
    }
  } else if (lua_isnumber(L, -1)) {
    const int px = static_cast<int>(lua_tointeger(L, -1));
    if (px <= 21)
      slot = XtFontSlot::Small;
    else if (px >= 32)
      slot = XtFontSlot::Large;
  }
  lua_pop(L, 1);
  return slot;
}

// Parses flat {x1,y1,x2,y2,...} or nested {{x1,y1},{x2,y2},...} into xs, ys.
bool parsePointList(lua_State* L, int idx, std::vector<int>& xs, std::vector<int>& ys) {
  if (!lua_istable(L, idx)) return false;
  const lua_Integer n = luaL_len(L, idx);
  if (n <= 0) return false;

  lua_rawgeti(L, idx, 1);
  const bool nested = lua_istable(L, -1);
  lua_pop(L, 1);

  if (nested) {
    const int count = static_cast<int>(std::min<lua_Integer>(n, 256));
    xs.reserve(static_cast<size_t>(count));
    ys.reserve(static_cast<size_t>(count));
    for (int i = 1; i <= count; ++i) {
      lua_rawgeti(L, idx, i);
      if (lua_istable(L, -1)) {
        lua_rawgeti(L, -1, 1);
        lua_rawgeti(L, -2, 2);
        if (lua_isnumber(L, -2) && lua_isnumber(L, -1)) {
          xs.push_back(static_cast<int>(lua_tonumber(L, -2)));
          ys.push_back(static_cast<int>(lua_tonumber(L, -1)));
        }
        lua_pop(L, 2);
      }
      lua_pop(L, 1);
    }
  } else {
    const int pairs = static_cast<int>(std::min<lua_Integer>(n / 2, 256));
    xs.reserve(static_cast<size_t>(pairs));
    ys.reserve(static_cast<size_t>(pairs));
    for (int i = 0; i < pairs; ++i) {
      lua_rawgeti(L, idx, i * 2 + 1);
      lua_rawgeti(L, idx, i * 2 + 2);
      if (lua_isnumber(L, -2) && lua_isnumber(L, -1)) {
        xs.push_back(static_cast<int>(lua_tonumber(L, -2)));
        ys.push_back(static_cast<int>(lua_tonumber(L, -1)));
      }
      lua_pop(L, 2);
    }
  }
  return !xs.empty();
}

// --- Encoding & crypto utilities (self-contained, portable across host & ESP32) ---

std::string base64Encode(const uint8_t* data, size_t len) {
  static constexpr char kTab[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
  std::string out;
  out.reserve(((len + 2) / 3) * 4);
  for (size_t i = 0; i < len; i += 3) {
    const uint32_t a = data[i];
    const uint32_t b = (i + 1 < len) ? data[i + 1] : 0;
    const uint32_t c = (i + 2 < len) ? data[i + 2] : 0;
    const uint32_t triple = (a << 16) | (b << 8) | c;
    out.push_back(kTab[(triple >> 18) & 0x3F]);
    out.push_back(kTab[(triple >> 12) & 0x3F]);
    out.push_back((i + 1 < len) ? kTab[(triple >> 6) & 0x3F] : '=');
    out.push_back((i + 2 < len) ? kTab[triple & 0x3F] : '=');
  }
  return out;
}

bool base64Decode(const char* in, size_t len, std::string& out) {
  auto val = [](unsigned char c) -> int {
    if (c >= 'A' && c <= 'Z') return c - 'A';
    if (c >= 'a' && c <= 'z') return c - 'a' + 26;
    if (c >= '0' && c <= '9') return c - '0' + 52;
    if (c == '+' || c == '-') return 62;
    if (c == '/' || c == '_') return 63;
    return -1;
  };
  out.clear();
  out.reserve((len * 3) / 4);
  uint32_t buf = 0;
  int bits = 0;
  for (size_t i = 0; i < len; ++i) {
    const unsigned char c = static_cast<unsigned char>(in[i]);
    if (c == '=' || std::isspace(c)) continue;
    const int v = val(c);
    if (v < 0) return false;
    buf = (buf << 6) | static_cast<uint32_t>(v);
    bits += 6;
    if (bits >= 8) {
      bits -= 8;
      out.push_back(static_cast<char>((buf >> bits) & 0xFF));
    }
  }
  return true;
}

std::string hexEncode(const uint8_t* data, size_t len) {
  static constexpr char kHex[] = "0123456789abcdef";
  std::string out;
  out.reserve(len * 2);
  for (size_t i = 0; i < len; ++i) {
    out.push_back(kHex[(data[i] >> 4) & 0x0F]);
    out.push_back(kHex[data[i] & 0x0F]);
  }
  return out;
}

bool hexDecode(const char* in, size_t len, std::string& out) {
  auto nyb = [](unsigned char c) -> int {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
  };
  if ((len & 1u) != 0) return false;
  out.clear();
  out.reserve(len / 2);
  for (size_t i = 0; i < len; i += 2) {
    const int hi = nyb(static_cast<unsigned char>(in[i]));
    const int lo = nyb(static_cast<unsigned char>(in[i + 1]));
    if (hi < 0 || lo < 0) return false;
    out.push_back(static_cast<char>((hi << 4) | lo));
  }
  return true;
}

std::string urlEncode(const char* in, size_t len) {
  static constexpr char kHex[] = "0123456789ABCDEF";
  std::string out;
  out.reserve(len);
  for (size_t i = 0; i < len; ++i) {
    const unsigned char c = static_cast<unsigned char>(in[i]);
    if (std::isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~') {
      out.push_back(static_cast<char>(c));
    } else {
      out.push_back('%');
      out.push_back(kHex[(c >> 4) & 0x0F]);
      out.push_back(kHex[c & 0x0F]);
    }
  }
  return out;
}

std::string urlDecode(const char* in, size_t len) {
  auto nyb = [](unsigned char c) -> int {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
  };
  std::string out;
  out.reserve(len);
  for (size_t i = 0; i < len; ++i) {
    if (in[i] == '%' && i + 2 < len) {
      const int hi = nyb(static_cast<unsigned char>(in[i + 1]));
      const int lo = nyb(static_cast<unsigned char>(in[i + 2]));
      if (hi >= 0 && lo >= 0) {
        out.push_back(static_cast<char>((hi << 4) | lo));
        i += 2;
        continue;
      }
    } else if (in[i] == '+') {
      out.push_back(' ');
      continue;
    }
    out.push_back(in[i]);
  }
  return out;
}

inline uint32_t rotr32(uint32_t x, uint32_t n) { return (x >> n) | (x << (32u - n)); }
inline uint32_t rotl32(uint32_t x, uint32_t n) { return (x << n) | (x >> (32u - n)); }

std::string sha256Hex(const uint8_t* data, size_t len) {
  static constexpr uint32_t kK[64] = {
      0x428a2f98u, 0x71374491u, 0xb5c0fbcfu, 0xe9b5dba5u, 0x3956c25bu, 0x59f111f1u, 0x923f82a4u, 0xab1c5ed5u,
      0xd807aa98u, 0x12835b01u, 0x243185beu, 0x550c7dc3u, 0x72be5d74u, 0x80deb1feu, 0x9bdc06a7u, 0xc19bf174u,
      0xe49b69c1u, 0xefbe4786u, 0x0fc19dc6u, 0x240ca1ccu, 0x2de92c6fu, 0x4a7484aau, 0x5cb0a9dcu, 0x76f988dau,
      0x983e5152u, 0xa831c66du, 0xb00327c8u, 0xbf597fc7u, 0xc6e00bf3u, 0xd5a79147u, 0x06ca6351u, 0x14292967u,
      0x27b70a85u, 0x2e1b2138u, 0x4d2c6dfcu, 0x53380d13u, 0x650a7354u, 0x766a0abbu, 0x81c2c92eu, 0x92722c85u,
      0xa2bfe8a1u, 0xa81a664bu, 0xc24b8b70u, 0xc76c51a3u, 0xd192e819u, 0xd6990624u, 0xf40e3585u, 0x106aa070u,
      0x19a4c116u, 0x1e376c08u, 0x2748774cu, 0x34b0bcb5u, 0x391c0cb3u, 0x4ed8aa4au, 0x5b9cca4fu, 0x682e6ff3u,
      0x748f82eeu, 0x78a5636fu, 0x84c87814u, 0x8cc70208u, 0x90befffau, 0xa4506cebu, 0xbef9a3f7u, 0xc67178f2u,
  };
  uint32_t h[8] = {0x6a09e667u, 0xbb67ae85u, 0x3c6ef372u, 0xa54ff53au,
                   0x510e527fu, 0x9b05688cu, 0x1f83d9abu, 0x5be0cd19u};

  auto processBlock = [&](const uint8_t blk[64]) {
    uint32_t w[64];
    for (int i = 0; i < 16; ++i) {
      w[i] = (static_cast<uint32_t>(blk[i * 4]) << 24) | (static_cast<uint32_t>(blk[i * 4 + 1]) << 16) |
             (static_cast<uint32_t>(blk[i * 4 + 2]) << 8) | static_cast<uint32_t>(blk[i * 4 + 3]);
    }
    for (int i = 16; i < 64; ++i) {
      const uint32_t s0 = rotr32(w[i - 15], 7) ^ rotr32(w[i - 15], 18) ^ (w[i - 15] >> 3);
      const uint32_t s1 = rotr32(w[i - 2], 17) ^ rotr32(w[i - 2], 19) ^ (w[i - 2] >> 10);
      w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }
    uint32_t a = h[0], b = h[1], c = h[2], d = h[3], e = h[4], f = h[5], g = h[6], hh = h[7];
    for (int i = 0; i < 64; ++i) {
      const uint32_t S1 = rotr32(e, 6) ^ rotr32(e, 11) ^ rotr32(e, 25);
      const uint32_t ch = (e & f) ^ ((~e) & g);
      const uint32_t t1 = hh + S1 + ch + kK[i] + w[i];
      const uint32_t S0 = rotr32(a, 2) ^ rotr32(a, 13) ^ rotr32(a, 22);
      const uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
      const uint32_t t2 = S0 + maj;
      hh = g;
      g = f;
      f = e;
      e = d + t1;
      d = c;
      c = b;
      b = a;
      a = t1 + t2;
    }
    h[0] += a;
    h[1] += b;
    h[2] += c;
    h[3] += d;
    h[4] += e;
    h[5] += f;
    h[6] += g;
    h[7] += hh;
  };

  size_t pos = 0;
  while (pos + 64 <= len) {
    processBlock(data + pos);
    pos += 64;
  }
  uint8_t tail[128] = {};
  const size_t rem = len - pos;
  if (rem > 0) std::memcpy(tail, data + pos, rem);
  tail[rem] = 0x80;
  const size_t padLen = (rem < 56) ? 64 : 128;
  const uint64_t bitLen = static_cast<uint64_t>(len) * 8u;
  for (int i = 0; i < 8; ++i) {
    tail[padLen - 8 + i] = static_cast<uint8_t>((bitLen >> (56 - i * 8)) & 0xFFu);
  }
  processBlock(tail);
  if (padLen == 128) processBlock(tail + 64);

  uint8_t digest[32];
  for (int i = 0; i < 8; ++i) {
    digest[i * 4] = static_cast<uint8_t>((h[i] >> 24) & 0xFFu);
    digest[i * 4 + 1] = static_cast<uint8_t>((h[i] >> 16) & 0xFFu);
    digest[i * 4 + 2] = static_cast<uint8_t>((h[i] >> 8) & 0xFFu);
    digest[i * 4 + 3] = static_cast<uint8_t>(h[i] & 0xFFu);
  }
  return hexEncode(digest, sizeof(digest));
}

std::string sha1Hex(const uint8_t* data, size_t len) {
  uint32_t h[5] = {0x67452301u, 0xEFCDAB89u, 0x98BADCFEu, 0x10325476u, 0xC3D2E1F0u};
  auto processBlock = [&](const uint8_t blk[64]) {
    uint32_t w[80];
    for (int i = 0; i < 16; ++i) {
      w[i] = (static_cast<uint32_t>(blk[i * 4]) << 24) | (static_cast<uint32_t>(blk[i * 4 + 1]) << 16) |
             (static_cast<uint32_t>(blk[i * 4 + 2]) << 8) | static_cast<uint32_t>(blk[i * 4 + 3]);
    }
    for (int i = 16; i < 80; ++i) {
      w[i] = rotl32(w[i - 3] ^ w[i - 8] ^ w[i - 14] ^ w[i - 16], 1);
    }
    uint32_t a = h[0], b = h[1], c = h[2], d = h[3], e = h[4];
    for (int i = 0; i < 80; ++i) {
      uint32_t f = 0, k = 0;
      if (i < 20) {
        f = (b & c) | ((~b) & d);
        k = 0x5A827999u;
      } else if (i < 40) {
        f = b ^ c ^ d;
        k = 0x6ED9EBA1u;
      } else if (i < 60) {
        f = (b & c) | (b & d) | (c & d);
        k = 0x8F1BBCDCu;
      } else {
        f = b ^ c ^ d;
        k = 0xCA62C1D6u;
      }
      const uint32_t tmp = rotl32(a, 5) + f + e + k + w[i];
      e = d;
      d = c;
      c = rotl32(b, 30);
      b = a;
      a = tmp;
    }
    h[0] += a;
    h[1] += b;
    h[2] += c;
    h[3] += d;
    h[4] += e;
  };
  size_t pos = 0;
  while (pos + 64 <= len) {
    processBlock(data + pos);
    pos += 64;
  }
  uint8_t tail[128] = {};
  const size_t rem = len - pos;
  if (rem > 0) std::memcpy(tail, data + pos, rem);
  tail[rem] = 0x80;
  const size_t padLen = (rem < 56) ? 64 : 128;
  const uint64_t bitLen = static_cast<uint64_t>(len) * 8u;
  for (int i = 0; i < 8; ++i) {
    tail[padLen - 8 + i] = static_cast<uint8_t>((bitLen >> (56 - i * 8)) & 0xFFu);
  }
  processBlock(tail);
  if (padLen == 128) processBlock(tail + 64);

  uint8_t digest[20];
  for (int i = 0; i < 5; ++i) {
    digest[i * 4] = static_cast<uint8_t>((h[i] >> 24) & 0xFFu);
    digest[i * 4 + 1] = static_cast<uint8_t>((h[i] >> 16) & 0xFFu);
    digest[i * 4 + 2] = static_cast<uint8_t>((h[i] >> 8) & 0xFFu);
    digest[i * 4 + 3] = static_cast<uint8_t>(h[i] & 0xFFu);
  }
  return hexEncode(digest, sizeof(digest));
}

// --- Lua <-> ArduinoJson conversion ---

void pushJsonVariant(lua_State* L, JsonVariantConst v, bool nullAsSentinel, int depth = 0) {
  if (depth > 16 || v.isNull()) {
    if (nullAsSentinel) {
      lua_pushlightuserdata(L, &kJsonNullSentinel);
    } else {
      lua_pushnil(L);
    }
    return;
  }
  if (v.is<bool>()) {
    lua_pushboolean(L, v.as<bool>() ? 1 : 0);
  } else if (v.is<int32_t>() || v.is<int64_t>()) {
    const int64_t iv = v.as<int64_t>();
    if (iv >= LUA_MININTEGER && iv <= LUA_MAXINTEGER) {
      lua_pushinteger(L, static_cast<lua_Integer>(iv));
    } else {
      lua_pushnumber(L, static_cast<lua_Number>(iv));
    }
  } else if (v.is<double>() || v.is<float>()) {
    lua_pushnumber(L, static_cast<lua_Number>(v.as<double>()));
  } else if (v.is<const char*>()) {
    const char* s = v.as<const char*>();
    lua_pushstring(L, s ? s : "");
  } else if (v.is<JsonArrayConst>()) {
    lua_newtable(L);
    lua_Integer idx = 1;
    for (JsonVariantConst item : v.as<JsonArrayConst>()) {
      pushJsonVariant(L, item, nullAsSentinel, depth + 1);
      lua_rawseti(L, -2, idx++);
    }
  } else if (v.is<JsonObjectConst>()) {
    lua_newtable(L);
    for (JsonPairConst kv : v.as<JsonObjectConst>()) {
      pushJsonVariant(L, kv.value(), nullAsSentinel, depth + 1);
      lua_setfield(L, -2, kv.key().c_str());
    }
  } else {
    lua_pushnil(L);
  }
}

bool isLuaArray(lua_State* L, int idx, lua_Integer& outMax) {
  const int absIdx = lua_absindex(L, idx);
  lua_Integer count = 0;
  lua_Integer maxIdx = 0;
  lua_pushnil(L);
  while (lua_next(L, absIdx) != 0) {
    lua_pop(L, 1);  // pop value
    if (!lua_isinteger(L, -1)) {
      lua_pop(L, 1);
      return false;
    }
    const lua_Integer k = lua_tointeger(L, -1);
    if (k <= 0) {
      lua_pop(L, 1);
      return false;
    }
    if (k > maxIdx) maxIdx = k;
    ++count;
  }
  if (count == 0) {
    outMax = 0;
    return false;
  }
  if (maxIdx > count * 2) return false;
  outMax = maxIdx;
  return true;
}

void luaToJson(lua_State* L, int idx, JsonVariant dst, int depth = 0) {
  if (depth > 16) {
    dst.set(nullptr);
    return;
  }
  const int absIdx = lua_absindex(L, idx);
  const int t = lua_type(L, absIdx);
  switch (t) {
    case LUA_TNIL:
      dst.set(nullptr);
      break;
    case LUA_TBOOLEAN:
      dst.set(lua_toboolean(L, absIdx) != 0);
      break;
    case LUA_TNUMBER:
      if (lua_isinteger(L, absIdx)) {
        dst.set(static_cast<int32_t>(lua_tointeger(L, absIdx)));
      } else {
        dst.set(static_cast<double>(lua_tonumber(L, absIdx)));
      }
      break;
    case LUA_TSTRING: {
      size_t len = 0;
      const char* s = lua_tolstring(L, absIdx, &len);
      dst.set(std::string(s ? s : "", len));
      break;
    }
    case LUA_TLIGHTUSERDATA:
      if (lua_touserdata(L, absIdx) == &kJsonNullSentinel) {
        dst.set(nullptr);
      }
      break;
    case LUA_TTABLE: {
      lua_Integer maxIdx = 0;
      if (isLuaArray(L, absIdx, maxIdx)) {
        JsonArray arr = dst.to<JsonArray>();
        for (lua_Integer i = 1; i <= maxIdx; ++i) {
          lua_rawgeti(L, absIdx, i);
          luaToJson(L, -1, arr.add<JsonVariant>(), depth + 1);
          lua_pop(L, 1);
        }
      } else {
        JsonObject obj = dst.to<JsonObject>();
        lua_pushnil(L);
        while (lua_next(L, absIdx) != 0) {
          if (lua_type(L, -2) == LUA_TSTRING) {
            const char* key = lua_tostring(L, -2);
            if (key) {
              luaToJson(L, -1, obj[key].to<JsonVariant>(), depth + 1);
            }
          } else if (lua_isinteger(L, -2)) {
            char numKey[24];
            std::snprintf(numKey, sizeof(numKey), "%d", static_cast<int>(lua_tointeger(L, -2)));
            luaToJson(L, -1, obj[numKey].to<JsonVariant>(), depth + 1);
          }
          lua_pop(L, 1);
        }
      }
      break;
    }
    default:
      dst.set(nullptr);
      break;
  }
}

void pushClockTable(lua_State* L, const XtClockNow& t) {
  lua_newtable(L);
  lua_pushboolean(L, t.valid ? 1 : 0);
  lua_setfield(L, -2, "valid");
  lua_pushinteger(L, t.year);
  lua_setfield(L, -2, "year");
  lua_pushinteger(L, t.month);
  lua_setfield(L, -2, "month");
  lua_pushinteger(L, t.day);
  lua_setfield(L, -2, "day");
  lua_pushinteger(L, t.weekday);
  lua_setfield(L, -2, "weekday");
  lua_pushinteger(L, t.hour);
  lua_setfield(L, -2, "hour");
  lua_pushinteger(L, t.minute);
  lua_setfield(L, -2, "minute");
  lua_pushinteger(L, t.second);
  lua_setfield(L, -2, "second");
  // Clamp to 32-bit safe integer range (epoch_sec fits in int32 until 2038).
  lua_pushinteger(L, static_cast<lua_Integer>(t.epochSec));
  lua_setfield(L, -2, "epoch_sec");
  lua_pushinteger(L, static_cast<lua_Integer>(t.localSec));
  lua_setfield(L, -2, "local_sec");
  lua_pushboolean(L, t.hour12 ? 1 : 0);
  lua_setfield(L, -2, "hour12");
}

void pushBatteryTable(lua_State* L, const XtBatteryInfo& b) {
  lua_newtable(L);
  lua_pushinteger(L, b.percent);
  lua_setfield(L, -2, "percent");
  lua_pushboolean(L, b.charging ? 1 : 0);
  lua_setfield(L, -2, "charging");
  lua_pushinteger(L, b.voltageMv);
  lua_setfield(L, -2, "voltage_mv");
  lua_pushinteger(L, b.temperatureC);
  lua_setfield(L, -2, "temperature_c");
}

void pushReaderBookTable(lua_State* L, const XtReaderBook& b) {
  lua_newtable(L);
  lua_pushlstring(L, b.id.data(), b.id.size());
  lua_setfield(L, -2, "id");
  lua_pushlstring(L, b.title.data(), b.title.size());
  lua_setfield(L, -2, "title");
  lua_pushlstring(L, b.author.data(), b.author.size());
  lua_setfield(L, -2, "author");
  lua_pushlstring(L, b.format.data(), b.format.size());
  lua_setfield(L, -2, "format");
  lua_pushinteger(L, b.percent);
  lua_setfield(L, -2, "percent");
  lua_pushinteger(L, static_cast<lua_Integer>(b.readSec));
  lua_setfield(L, -2, "read_sec");
  lua_pushinteger(L, static_cast<lua_Integer>(b.avgWpm));
  lua_setfield(L, -2, "avg_wpm");
  lua_pushinteger(L, static_cast<lua_Integer>(b.secondsLeft));
  lua_setfield(L, -2, "seconds_left");
}

std::string truncateTextForWidth(const XtAppPlatform& plat, const std::string& text, XtFontSlot font, bool bold,
                                 int maxW) {
  if (maxW <= 0 || plat.measureTextWidth(text.c_str(), font, bold) <= maxW) return text;
  const int ellW = plat.measureTextWidth("...", font, bold);
  if (ellW >= maxW) return "...";
  std::string out = text;
  while (!out.empty()) {
    // Pop one UTF-8 codepoint from end.
    size_t cut = out.size() - 1;
    while (cut > 0 && (static_cast<unsigned char>(out[cut]) & 0xC0u) == 0x80u) {
      --cut;
    }
    out.resize(cut);
    if (plat.measureTextWidth(out.c_str(), font, bold) + ellW <= maxW) {
      out += "...";
      return out;
    }
  }
  return "...";
}

}  // namespace

XtAppHost::XtAppHost(XtAppPlatform& platform, XtAppManifest manifest, XtHostLimits limits)
    : platform_(platform), manifest_(std::move(manifest)), limits_(limits) {
  alloc_.limit = limits_.memoryLimitBytes;
  rngState_ = 0x9E3779B9u ^ platform_.millis();
  if (rngState_ == 0) rngState_ = 0xA5A55A5Au;
}

XtAppHost::~XtAppHost() {
  if (L_) {
    lua_close(L_);
    L_ = nullptr;
  }
}

void* XtAppHost::luaAlloc(void* ud, void* ptr, size_t osize, size_t nsize) {
  auto* tracker = static_cast<AllocTracker*>(ud);
  const size_t oldBytes = (ptr == nullptr) ? 0 : osize;
  if (nsize == 0) {
    if (ptr) {
      std::free(ptr);
      if (tracker->used >= oldBytes)
        tracker->used -= oldBytes;
      else
        tracker->used = 0;
    }
    return nullptr;
  }
  if (nsize > oldBytes && (nsize - oldBytes) > (tracker->limit - tracker->used)) {
    return nullptr;
  }
#if defined(ESP_PLATFORM) && !defined(BOARD_HAS_PSRAM)
  if (nsize > oldBytes) {
    const size_t delta = nsize - oldBytes;
    const size_t freeHeap = ESP.getFreeHeap();
    constexpr size_t kMinSystemReserve = 8 * 1024;
    if (freeHeap <= kMinSystemReserve + delta) {
      return nullptr;
    }
  }
#endif
  void* p = std::realloc(ptr, nsize);
  if (!p) return nullptr;
  tracker->used = (tracker->used >= oldBytes) ? (tracker->used - oldBytes + nsize) : nsize;
  if (tracker->used > tracker->peak) tracker->peak = tracker->used;
  return p;
}

void XtAppHost::watchdogHook(lua_State* L, lua_Debug*) {
  XtAppHost* self = fromState(L);
  if (!self) return;
  self->hookInstructions_ += self->limits_.instructionHookStep;
  const uint32_t elapsed = self->platform_.millis() - self->callStartMs_;
  if (self->hookInstructions_ >= self->limits_.maxInstructionsPerCall || elapsed >= self->limits_.maxCallbackMs) {
    luaL_error(L, "execution timeout");
  }
}

XtAppHost* XtAppHost::fromState(lua_State* L) {
  lua_getfield(L, LUA_REGISTRYINDEX, kHostRegistryKey);
  auto* self = static_cast<XtAppHost*>(lua_touserdata(L, -1));
  lua_pop(L, 1);
  return self;
}

void XtAppHost::armWatchdog() {
  hookInstructions_ = 0;
  callStartMs_ = platform_.millis();
  lua_sethook(L_, &XtAppHost::watchdogHook, LUA_MASKCOUNT, static_cast<int>(limits_.instructionHookStep));
}

void XtAppHost::disarmWatchdog() {
  if (L_) lua_sethook(L_, nullptr, 0, 0);
}

bool XtAppHost::protectedCall(const int nargs, const int nresults, const char* stage) {
  armWatchdog();
  const int rc = lua_pcall(L_, nargs, nresults, 0);
  disarmWatchdog();
  if (rc != LUA_OK) {
    const char* err = lua_tostring(L_, -1);
    lastError_ = std::string(stage) + ": " + (err ? err : "lua error");
    platform_.logMessage(lastError_);
    lua_pop(L_, 1);
    return false;
  }
  return true;
}

bool XtAppHost::start(const std::string& entryOverride) {
  if (L_) {
    lua_close(L_);
    L_ = nullptr;
  }
  alloc_.used = 0;
  alloc_.peak = 0;
  lastError_.clear();
  dirty_ = true;
  fullRefreshRequested_ = false;
  quitRequested_ = false;
  timers_.clear();
  pendingCallbacks_.clear();
  ctxClearedKeys_.clear();

  L_ = lua_newstate(&XtAppHost::luaAlloc, &alloc_);
  if (!L_) {
    lastError_ = "OOM creating Lua VM";
    return false;
  }

  // Keep GC proactive on 400 KB SRAM ESP32-C3 so parser temporaries are reclaimed
  // continuously during compilation instead of spiking heap.
  lua_gc(L_, LUA_GCSETPAUSE, 105);
  lua_gc(L_, LUA_GCSETSTEPMUL, 400);

  lua_pushlightuserdata(L_, this);
  lua_setfield(L_, LUA_REGISTRYINDEX, kHostRegistryKey);

  registerGlobals();
  registerMetatables();
  buildContextTable();
  loadStateIntoContext();
  lua_gc(L_, LUA_GCCOLLECT, 0);

  // Set global `ctx` (and global `g` for API 0.8 apps).
  lua_rawgeti(L_, LUA_REGISTRYINDEX, ctxRef_);
  lua_setglobal(L_, "ctx");
  if (manifest_.apiMajor < 2) {
    lua_rawgeti(L_, LUA_REGISTRYINDEX, canvasRef_);
    lua_setglobal(L_, "g");
  }

  const std::string entryRel = entryOverride.empty() ? manifest_.entry : entryOverride;
  const std::string chunkName = "@" + entryRel;
  const int loadRc = loadScriptChunk(L_, entryRel, chunkName);
  if (loadRc == LUA_ERRFILE) {
    lastError_ = "Failed to load script: " + entryRel;
    lua_close(L_);
    L_ = nullptr;
    return false;
  }
  if (loadRc != LUA_OK) {
    const char* err = lua_tostring(L_, -1);
    lastError_ = std::string("compile: ") + (err ? err : "syntax error");
    lua_pop(L_, 1);
    lua_close(L_);
    L_ = nullptr;
    return false;
  }
  lua_gc(L_, LUA_GCCOLLECT, 0);

  if (!protectedCall(0, 0, "load")) {
    lua_close(L_);
    L_ = nullptr;
    return false;
  }
  lua_gc(L_, LUA_GCCOLLECT, 0);

  lastTickMs_ = platform_.millis();
  if (!invokeGlobalCallback("on_load", false)) {
    return false;
  }
  lua_gc(L_, LUA_GCCOLLECT, 0);
  dirty_ = true;
  return true;
}

int XtAppHost::loadScriptChunk(lua_State* L, const std::string& relPath, const std::string& chunkName) {
  static constexpr uint32_t kLuaBytecodeAbiTag =
      (static_cast<uint32_t>(LUA_VERSION_NUM) << 16) |
      ((static_cast<uint32_t>(sizeof(lua_Integer)) & 0xFu) << 12) |
      ((static_cast<uint32_t>(sizeof(lua_Number)) & 0xFu) << 8) |
      ((static_cast<uint32_t>(sizeof(void*)) & 0xFu) << 4) | 1u;

  auto streamReader = [](lua_State*, void* ud, size_t* size) -> const char* {
    auto* s = static_cast<XtScriptStream*>(ud);
    size_t n = 0;
    const char* ptr = s->read(n);
    *size = n;
    return ptr;
  };

  // Fast path: load up-to-date cached `.luac` bytecode directly (skips lexer/parser peak RAM).
  if (auto cached = platform_.openAppScriptCacheStream(relPath, kLuaBytecodeAbiTag)) {
    const int cacheRc = lua_load(L, streamReader, cached.get(), chunkName.c_str(), "b");
    cached.reset();
    if (cacheRc == LUA_OK) {
      return LUA_OK;
    }
    lua_pop(L, 1);
    platform_.invalidateAppScriptCache(relPath);
  }

  auto stream = platform_.openAppScriptStream(relPath);
  if (!stream) {
    return LUA_ERRFILE;
  }
  const int loadRc = lua_load(L, streamReader, stream.get(), chunkName.c_str(), "bt");
  stream.reset();
  if (loadRc != LUA_OK) {
    return loadRc;
  }
  lua_xt_strip_debug(L);

  // Persist stripped bytecode cache for `.lua` scripts so subsequent launches skip parsing.
  if (auto writer = platform_.createAppScriptCacheWriter(relPath, kLuaBytecodeAbiTag)) {
    auto dumpWriter = [](lua_State*, const void* p, size_t sz, void* ud) -> int {
      auto* w = static_cast<XtScriptCacheWriter*>(ud);
      return w->write(p, sz) ? 0 : 1;
    };
    if (lua_dump(L, dumpWriter, writer.get(), 1) == 0) {
      writer->commit();
    }
  }
  return LUA_OK;
}

bool XtAppHost::invokeGlobalCallback(const char* name, const bool passCanvas) {
  if (!L_) return false;
  lua_getglobal(L_, name);
  if (!lua_isfunction(L_, -1)) {
    lua_pop(L_, 1);
    return true;
  }
  lua_rawgeti(L_, LUA_REGISTRYINDEX, ctxRef_);
  int nargs = 1;
  if (passCanvas) {
    lua_rawgeti(L_, LUA_REGISTRYINDEX, canvasRef_);
    nargs = 2;
  }
  return protectedCall(nargs, 0, name);
}

bool XtAppHost::draw() {
  if (!L_) return false;
  if (manifest_.apiMajor < 2) {
    lua_rawgeti(L_, LUA_REGISTRYINDEX, canvasRef_);
    lua_setglobal(L_, "g");
  }
  const bool ok = invokeGlobalCallback("on_draw", true);
  dirty_ = false;
  return ok;
}

bool XtAppHost::handleInput(const XtInputEvent& ev) {
  if (!L_) return false;
  lua_getglobal(L_, "on_input");
  if (!lua_isfunction(L_, -1)) {
    lua_pop(L_, 1);
    return false;
  }
  lua_rawgeti(L_, LUA_REGISTRYINDEX, ctxRef_);

  lua_newtable(L_);
  const char* typeStr =
      (ev.type == XtInputEvent::Type::Key) ? "key" : ((ev.type == XtInputEvent::Type::Touch) ? "touch" : "pointer");
  lua_pushstring(L_, typeStr);
  lua_setfield(L_, -2, "type");
  if (!ev.phase.empty()) {
    lua_pushlstring(L_, ev.phase.data(), ev.phase.size());
    lua_setfield(L_, -2, "phase");
    lua_pushlstring(L_, ev.phase.data(), ev.phase.size());
    lua_setfield(L_, -2, "state");
  }
  if (!ev.gesture.empty()) {
    lua_pushlstring(L_, ev.gesture.data(), ev.gesture.size());
    lua_setfield(L_, -2, "gesture");
  }
  if (!ev.key.empty()) {
    lua_pushlstring(L_, ev.key.data(), ev.key.size());
    lua_setfield(L_, -2, "key");
  }
  lua_pushinteger(L_, ev.x);
  lua_setfield(L_, -2, "x");
  lua_pushinteger(L_, ev.y);
  lua_setfield(L_, -2, "y");
  lua_pushinteger(L_, ev.downX);
  lua_setfield(L_, -2, "down_x");
  lua_pushinteger(L_, ev.downY);
  lua_setfield(L_, -2, "down_y");
  lua_pushinteger(L_, static_cast<lua_Integer>(ev.timeMs ? ev.timeMs : platform_.millis()));
  lua_setfield(L_, -2, "time_ms");
  lua_pushinteger(L_, static_cast<lua_Integer>(ev.durationMs));
  lua_setfield(L_, -2, "duration_ms");

  if (!protectedCall(2, 1, "on_input")) {
    return false;
  }
  bool handled = true;
  if (lua_isboolean(L_, -1) && lua_toboolean(L_, -1) == 0) {
    handled = false;
  }
  lua_pop(L_, 1);
  return handled;
}

bool XtAppHost::pollTimers() {
  if (!L_) return false;
  const uint32_t now = platform_.millis();
  bool ran = false;

  // Fire due ctx:after timers (snapshot due indices because callbacks may add new timers).
  std::vector<int> dueRefs;
  for (auto& t : timers_) {
    if (!t.cancelled && t.funcRef != LUA_NOREF && static_cast<int32_t>(now - t.fireAtMs) >= 0) {
      t.cancelled = true;
      dueRefs.push_back(t.funcRef);
      t.funcRef = LUA_NOREF;
    }
  }
  timers_.erase(std::remove_if(timers_.begin(), timers_.end(), [](const ScheduledTimer& t) { return t.cancelled; }),
                timers_.end());

  for (const int ref : dueRefs) {
    lua_rawgeti(L_, LUA_REGISTRYINDEX, ref);
    luaL_unref(L_, LUA_REGISTRYINDEX, ref);
    if (lua_isfunction(L_, -1)) {
      lua_rawgeti(L_, LUA_REGISTRYINDEX, ctxRef_);
      protectedCall(1, 0, "after");
      ran = true;
    } else {
      lua_pop(L_, 1);
    }
  }

  if (tickIntervalMs_ > 0 && (now - lastTickMs_) >= tickIntervalMs_) {
    lastTickMs_ = now;
    invokeGlobalCallback("on_tick", false);
    ran = true;
  }
  return ran;
}

bool XtAppHost::resume() { return invokeGlobalCallback("on_resume", false); }

void XtAppHost::stop() {
  if (!L_) return;
  invokeGlobalCallback("on_leave", false);
  saveStateNow();
  for (auto& t : timers_) {
    if (t.funcRef != LUA_NOREF) luaL_unref(L_, LUA_REGISTRYINDEX, t.funcRef);
  }
  timers_.clear();
  for (auto& cb : pendingCallbacks_) {
    if (cb.funcRef != LUA_NOREF) luaL_unref(L_, LUA_REGISTRYINDEX, cb.funcRef);
  }
  pendingCallbacks_.clear();
  lua_close(L_);
  L_ = nullptr;
}

int XtAppHost::registerPendingCallback(const int funcIndex) {
  if (!lua_isfunction(L_, funcIndex)) return 0;
  lua_pushvalue(L_, funcIndex);
  const int ref = luaL_ref(L_, LUA_REGISTRYINDEX);
  const int token = nextCallbackToken_++;
  pendingCallbacks_.push_back({token, ref});
  return token;
}

void XtAppHost::releasePendingCallback(const int token) {
  for (auto it = pendingCallbacks_.begin(); it != pendingCallbacks_.end(); ++it) {
    if (it->token == token) {
      if (it->funcRef != LUA_NOREF && L_) luaL_unref(L_, LUA_REGISTRYINDEX, it->funcRef);
      pendingCallbacks_.erase(it);
      return;
    }
  }
}

bool XtAppHost::deliverTextResult(const int callbackToken, const bool accepted, const std::string& text) {
  if (!L_ || callbackToken <= 0) return false;
  int ref = LUA_NOREF;
  for (auto it = pendingCallbacks_.begin(); it != pendingCallbacks_.end(); ++it) {
    if (it->token == callbackToken) {
      ref = it->funcRef;
      pendingCallbacks_.erase(it);
      break;
    }
  }
  if (ref == LUA_NOREF) return false;
  lua_gc(L_, LUA_GCCOLLECT, 0);
  lua_rawgeti(L_, LUA_REGISTRYINDEX, ref);
  luaL_unref(L_, LUA_REGISTRYINDEX, ref);
  if (!lua_isfunction(L_, -1)) {
    lua_pop(L_, 1);
    return false;
  }
  lua_rawgeti(L_, LUA_REGISTRYINDEX, ctxRef_);
  if (accepted) {
    lua_pushlstring(L_, text.data(), text.size());
  } else {
    lua_pushnil(L_);
  }
  const bool ok = protectedCall(2, 0, "input.text");
  dirty_ = true;
  return ok;
}

bool XtAppHost::deliverConfirmResult(const int callbackToken, const bool confirmed) {
  if (!L_ || callbackToken <= 0) return false;
  int ref = LUA_NOREF;
  for (auto it = pendingCallbacks_.begin(); it != pendingCallbacks_.end(); ++it) {
    if (it->token == callbackToken) {
      ref = it->funcRef;
      pendingCallbacks_.erase(it);
      break;
    }
  }
  if (ref == LUA_NOREF) return false;
  lua_gc(L_, LUA_GCCOLLECT, 0);
  lua_rawgeti(L_, LUA_REGISTRYINDEX, ref);
  luaL_unref(L_, LUA_REGISTRYINDEX, ref);
  if (!lua_isfunction(L_, -1)) {
    lua_pop(L_, 1);
    return false;
  }
  lua_rawgeti(L_, LUA_REGISTRYINDEX, ctxRef_);
  lua_pushboolean(L_, confirmed ? 1 : 0);
  const bool ok = protectedCall(2, 0, "dialog.confirm");
  dirty_ = true;
  return ok;
}

bool XtAppHost::saveStateNow() {
  if (!L_ || ctxRef_ == LUA_NOREF) return false;
  lua_rawgeti(L_, LUA_REGISTRYINDEX, ctxRef_);
  lua_getfield(L_, -1, "state");
  if (!lua_istable(L_, -1)) {
    lua_pop(L_, 2);
    return true;
  }
  JsonDocument doc;
  luaToJson(L_, -1, doc.to<JsonVariant>());
  lua_pop(L_, 2);
  std::string json;
  serializeJson(doc, json);
  return platform_.saveStateJson(json);
}

void XtAppHost::loadStateIntoContext() {
  lua_rawgeti(L_, LUA_REGISTRYINDEX, ctxRef_);
  std::string raw;
  bool loaded = false;
  if (platform_.loadStateJson(raw) && !raw.empty()) {
    JsonDocument doc;
    if (deserializeJson(doc, raw.c_str(), raw.size()) == DeserializationError::Ok && doc.is<JsonObject>()) {
      pushJsonVariant(L_, doc.as<JsonVariantConst>(), /*nullAsSentinel=*/false);
      loaded = true;
    }
  }
  if (!loaded) {
    lua_newtable(L_);
  }
  lua_setfield(L_, -2, "state");
  lua_pop(L_, 1);
}

void XtAppHost::registerGlobals() {
  // Open ONLY safe standard libraries (no io, os, debug, package/dlopen).
  luaL_requiref(L_, LUA_GNAME, luaopen_base, 1);
  lua_pop(L_, 1);
  luaL_requiref(L_, LUA_TABLIBNAME, luaopen_table, 1);
  lua_pop(L_, 1);
  luaL_requiref(L_, LUA_STRLIBNAME, luaopen_string, 1);
  lua_pop(L_, 1);
  luaL_requiref(L_, LUA_MATHLIBNAME, luaopen_math, 1);
  lua_pop(L_, 1);
  luaL_requiref(L_, LUA_UTF8LIBNAME, luaopen_utf8, 1);
  lua_pop(L_, 1);
  luaL_requiref(L_, LUA_COLIBNAME, luaopen_coroutine, 1);
  lua_pop(L_, 1);

  // Remove unsafe / host-managed base globals.
  lua_pushnil(L_);
  lua_setglobal(L_, "dofile");
  lua_pushnil(L_);
  lua_setglobal(L_, "loadfile");
  lua_pushnil(L_);
  lua_setglobal(L_, "collectgarbage");

  // Create sandboxed package.loaded + require().
  lua_newtable(L_);  // package
  lua_newtable(L_);  // loaded
  lua_pushvalue(L_, -1);
  packageLoadedRef_ = luaL_ref(L_, LUA_REGISTRYINDEX);
  lua_setfield(L_, -2, "loaded");
  lua_setglobal(L_, "package");

  lua_pushcfunction(L_, &XtAppHost::l_require);
  lua_setglobal(L_, "require");
}

void XtAppHost::registerMetatables() {
  // Canvas userdata metatable
  luaL_newmetatable(L_, kCanvasMt);
  lua_newtable(L_);
  static const luaL_Reg canvasMethods[] = {
      {"size", &XtAppHost::l_canvas_size},
      {"clear", &XtAppHost::l_canvas_clear},
      {"rect", &XtAppHost::l_canvas_rect},
      {"round_rect", &XtAppHost::l_canvas_round_rect},
      {"line", &XtAppHost::l_canvas_line},
      {"polyline", &XtAppHost::l_canvas_polyline},
      {"polygon", &XtAppHost::l_canvas_polygon},
      {"circle", &XtAppHost::l_canvas_circle},
      {"arc", &XtAppHost::l_canvas_arc},
      {"text", &XtAppHost::l_canvas_text},
      {"text_box", &XtAppHost::l_canvas_text_box},
      {"measure", &XtAppHost::l_canvas_measure},
      {"measure_text", &XtAppHost::l_canvas_measure},
      {"image", &XtAppHost::l_canvas_image},
      {"image_file", &XtAppHost::l_canvas_image_file},
      {"moon", &XtAppHost::l_canvas_moon},
      {"fill_pattern", &XtAppHost::l_canvas_pattern_rect},
      {"pattern_rect", &XtAppHost::l_canvas_pattern_rect},
      {nullptr, nullptr},
  };
  luaL_setfuncs(L_, canvasMethods, 0);
  lua_setfield(L_, -2, "__index");
  lua_pop(L_, 1);

  // Font userdata metatable
  luaL_newmetatable(L_, kFontMt);
  lua_pushcfunction(L_, &XtAppHost::l_font_index);
  lua_setfield(L_, -2, "__index");
  lua_pop(L_, 1);

  // Image userdata metatable
  luaL_newmetatable(L_, kImageMt);
  lua_pushcfunction(L_, &XtAppHost::l_image_index);
  lua_setfield(L_, -2, "__index");
  lua_pushcfunction(L_, &XtAppHost::l_image_gc);
  lua_setfield(L_, -2, "__gc");
  lua_pop(L_, 1);

  // Text reader userdata metatable
  luaL_newmetatable(L_, kTextReaderMt);
  lua_newtable(L_);
  static const luaL_Reg readerMethods[] = {
      {"read_line", &XtAppHost::l_reader_read_line},
      {"seek", &XtAppHost::l_reader_seek},
      {"close", &XtAppHost::l_reader_close},
      {nullptr, nullptr},
  };
  luaL_setfuncs(L_, readerMethods, 0);
  lua_setfield(L_, -2, "__index");
  lua_pushcfunction(L_, &XtAppHost::l_reader_close);
  lua_setfield(L_, -2, "__gc");
  lua_pop(L_, 1);

  // Timer handle metatable
  luaL_newmetatable(L_, kTimerMt);
  lua_newtable(L_);
  lua_pushcfunction(L_, &XtAppHost::l_timer_cancel);
  lua_setfield(L_, -2, "cancel");
  lua_setfield(L_, -2, "__index");
  lua_pop(L_, 1);

  // Layer handle metatable
  luaL_newmetatable(L_, kLayerMt);
  lua_newtable(L_);
  lua_pushcfunction(L_, &XtAppHost::l_layer_draw);
  lua_setfield(L_, -2, "draw");
  lua_pushcfunction(L_, &XtAppHost::l_layer_draw);
  lua_setfield(L_, -2, "draw_with");
  lua_pushcfunction(L_, &XtAppHost::l_layer_release);
  lua_setfield(L_, -2, "release");
  lua_setfield(L_, -2, "__index");
  lua_pop(L_, 1);

  // Allocate reusable canvas userdata
  auto* canvas = static_cast<CanvasUd*>(lua_newuserdatauv(L_, sizeof(CanvasUd), 0));
  canvas->host = this;
  luaL_setmetatable(L_, kCanvasMt);
  canvasRef_ = luaL_ref(L_, LUA_REGISTRYINDEX);

  // Allocate reusable font userdata for small/medium/large
  const XtFontSlot slots[3] = {XtFontSlot::Small, XtFontSlot::Medium, XtFontSlot::Large};
  for (int i = 0; i < 3; ++i) {
    auto* f = static_cast<FontUd*>(lua_newuserdatauv(L_, sizeof(FontUd), 0));
    f->host = this;
    f->slot = slots[i];
    luaL_setmetatable(L_, kFontMt);
    fontRefs_[i] = luaL_ref(L_, LUA_REGISTRYINDEX);
  }
}

void XtAppHost::buildContextTable() {
  // Use a lazy __index metamethod so unused ctx.* subtables and C closures are
  // never allocated in Lua SRAM (~15-20 KB saved on every app on ESP32-C3).
  luaL_newmetatable(L_, kCtxMt);
  lua_pushcfunction(L_, &XtAppHost::l_ctx_index);
  lua_setfield(L_, -2, "__index");
  lua_pushcfunction(L_, &XtAppHost::l_ctx_newindex);
  lua_setfield(L_, -2, "__newindex");
  lua_pop(L_, 1);

  lua_newtable(L_);  // ctx
  luaL_setmetatable(L_, kCtxMt);
  ctxRef_ = luaL_ref(L_, LUA_REGISTRYINDEX);
}

int XtAppHost::l_ctx_newindex(lua_State* L) {
  XtAppHost* self = fromState(L);
  if (self && lua_type(L, 2) == LUA_TSTRING) {
    const char* key = lua_tostring(L, 2);
    if (key) {
      if (lua_isnil(L, 3)) {
        if (std::find(self->ctxClearedKeys_.begin(), self->ctxClearedKeys_.end(), key) == self->ctxClearedKeys_.end()) {
          self->ctxClearedKeys_.emplace_back(key);
        }
      } else {
        auto it = std::find(self->ctxClearedKeys_.begin(), self->ctxClearedKeys_.end(), key);
        if (it != self->ctxClearedKeys_.end()) self->ctxClearedKeys_.erase(it);
      }
    }
  }
  lua_pushvalue(L, 2);
  lua_pushvalue(L, 3);
  lua_rawset(L, 1);
  return 0;
}

int XtAppHost::l_ctx_index(lua_State* L) {
  XtAppHost* self = fromState(L);
  const char* key = lua_tostring(L, 2);
  if (!self || !key) {
    lua_pushnil(L);
    return 1;
  }
  if (std::find(self->ctxClearedKeys_.begin(), self->ctxClearedKeys_.end(), key) != self->ctxClearedKeys_.end()) {
    lua_pushnil(L);
    return 1;
  }

  auto cacheAndReturn = [&]() -> int {
    lua_pushvalue(L, 2);
    lua_pushvalue(L, -2);
    lua_rawset(L, 1);  // ctx[key] = value
    return 1;
  };

  auto pushCtxMethod = [&](lua_CFunction fn) -> int {
    lua_pushvalue(L, 1);  // upvalue 1 = ctx
    lua_pushcclosure(L, fn, 1);
    return cacheAndReturn();
  };

  if (std::strcmp(key, "api") == 0) {
    lua_newtable(L);
    const bool api2 = (self->manifest_.apiMajor >= 2);
    lua_pushinteger(L, api2 ? 2 : 0);
    lua_setfield(L, -2, "major");
    lua_pushinteger(L, api2 ? 33 : 8);
    lua_setfield(L, -2, "minor");
    return cacheAndReturn();
  }
  if (std::strcmp(key, "capabilities") == 0) {
    lua_newtable(L);
    lua_pushboolean(L, self->platform_.hasPointer() ? 1 : 0);
    lua_setfield(L, -2, "pointer");
    lua_pushboolean(L, 1);
    lua_setfield(L, -2, "dialog");
    lua_pushboolean(L, 1);
    lua_setfield(L, -2, "pattern");
    lua_pushboolean(L, 1);
    lua_setfield(L, -2, "display_full_refresh");
    lua_pushboolean(L, 1);
    lua_setfield(L, -2, "ui_round_rect");
    lua_pushboolean(L, 1);
    lua_setfield(L, -2, "ui_text_layout");
    lua_pushboolean(L, self->manifest_.permReader ? 1 : 0);
    lua_setfield(L, -2, "reader");
    lua_pushboolean(L, self->manifest_.permNet ? 1 : 0);
    lua_setfield(L, -2, "net");
    lua_pushboolean(L, 0);
    lua_setfield(L, -2, "ttf");
    lua_pushboolean(L, 0);
    lua_setfield(L, -2, "ui");
    lua_pushboolean(L, 0);
    lua_setfield(L, -2, "frontlight");
    lua_pushboolean(L, 0);
    lua_setfield(L, -2, "image_decode");
    lua_pushboolean(L, 1);
    lua_setfield(L, -2, "ai");
    lua_pushboolean(L, 1);
    lua_setfield(L, -2, "library");
    return cacheAndReturn();
  }
  if (std::strcmp(key, "fonts") == 0) {
    lua_newtable(L);
    lua_rawgeti(L, LUA_REGISTRYINDEX, self->fontRefs_[0]);
    lua_setfield(L, -2, "small");
    lua_rawgeti(L, LUA_REGISTRYINDEX, self->fontRefs_[1]);
    lua_setfield(L, -2, "medium");
    lua_rawgeti(L, LUA_REGISTRYINDEX, self->fontRefs_[2]);
    lua_setfield(L, -2, "large");
    setMethod(L, -1, "size", &XtAppHost::l_fonts_size);
    return cacheAndReturn();
  }
  if (std::strcmp(key, "clock") == 0) {
    lua_newtable(L);
    setMethod(L, -1, "now", &XtAppHost::l_clock_now);
    setMethod(L, -1, "millis", &XtAppHost::l_clock_millis);
    return cacheAndReturn();
  }
  if (std::strcmp(key, "device") == 0) {
    lua_newtable(L);
    setMethod(L, -1, "battery", &XtAppHost::l_device_battery);
    setMethod(L, -1, "display", &XtAppHost::l_device_display);
    setMethod(L, -1, "shake", &XtAppHost::l_device_shake);
    setMethod(L, -1, "accel", &XtAppHost::l_device_accel);
    lua_pushboolean(L, self->platform_.hasImu() ? 1 : 0);
    lua_setfield(L, -2, "has_imu");
    lua_pushstring(L, "CrossDeck");
    lua_setfield(L, -2, "firmware");
    const std::string model = self->platform_.deviceModel();
    lua_pushlstring(L, model.data(), model.size());
    lua_setfield(L, -2, "model");
    lua_pushlstring(L, self->manifest_.id.data(), self->manifest_.id.size());
    lua_setfield(L, -2, "id_for_app");
    return cacheAndReturn();
  }
  if (std::strcmp(key, "storage") == 0 || std::strcmp(key, "files") == 0) {
    const bool addPath = (key[0] == 'f');
    lua_newtable(L);
    setMethod(L, -1, "read", &XtAppHost::l_storage_read);
    setMethod(L, -1, "write", &XtAppHost::l_storage_write);
    setMethod(L, -1, "exists", &XtAppHost::l_storage_exists);
    setMethod(L, -1, "size", &XtAppHost::l_storage_size);
    setMethod(L, -1, "remove", &XtAppHost::l_storage_remove);
    setMethod(L, -1, "list", &XtAppHost::l_storage_list);
    setMethod(L, -1, "usage", &XtAppHost::l_storage_usage);
    if (addPath) {
      const std::string p = "/AppFiles/" + self->manifest_.id;
      lua_pushlstring(L, p.data(), p.size());
      lua_setfield(L, -2, "path");
    }
    return cacheAndReturn();
  }
  if (std::strcmp(key, "package") == 0 || std::strcmp(key, "data") == 0) {
    lua_newtable(L);
    setMethod(L, -1, "exists", &XtAppHost::l_package_exists);
    setMethod(L, -1, "size", &XtAppHost::l_package_size);
    setMethod(L, -1, "read", &XtAppHost::l_package_read);
    setMethod(L, -1, "read_text", &XtAppHost::l_package_read);
    setMethod(L, -1, "open_text", &XtAppHost::l_package_open_text);
    // Share the single table between ctx.package and ctx.data.
    lua_pushliteral(L, "package");
    lua_pushvalue(L, -2);
    lua_rawset(L, 1);
    lua_pushliteral(L, "data");
    lua_pushvalue(L, -2);
    lua_rawset(L, 1);
    return 1;
  }
  if (std::strcmp(key, "json") == 0) {
    lua_newtable(L);
    setMethod(L, -1, "decode", &XtAppHost::l_json_decode);
    setMethod(L, -1, "encode", &XtAppHost::l_json_encode);
    lua_pushlightuserdata(L, &kJsonNullSentinel);
    lua_setfield(L, -2, "null");
    return cacheAndReturn();
  }
  if (std::strcmp(key, "qr") == 0) {
    lua_newtable(L);
    setMethod(L, -1, "encode", &XtAppHost::l_qr_encode);
    return cacheAndReturn();
  }
  if (std::strcmp(key, "base64") == 0) {
    lua_newtable(L);
    setMethod(L, -1, "encode", &XtAppHost::l_base64_encode);
    setMethod(L, -1, "decode", &XtAppHost::l_base64_decode);
    return cacheAndReturn();
  }
  if (std::strcmp(key, "hex") == 0) {
    lua_newtable(L);
    setMethod(L, -1, "encode", &XtAppHost::l_hex_encode);
    setMethod(L, -1, "decode", &XtAppHost::l_hex_decode);
    return cacheAndReturn();
  }
  if (std::strcmp(key, "url") == 0) {
    lua_newtable(L);
    setMethod(L, -1, "encode", &XtAppHost::l_url_encode);
    setMethod(L, -1, "decode", &XtAppHost::l_url_decode);
    return cacheAndReturn();
  }
  if (std::strcmp(key, "hash") == 0) {
    lua_newtable(L);
    setMethod(L, -1, "sha256", &XtAppHost::l_hash_sha256);
    setMethod(L, -1, "sha1", &XtAppHost::l_hash_sha1);
    return cacheAndReturn();
  }
  if (std::strcmp(key, "random") == 0) {
    lua_newtable(L);
    setMethod(L, -1, "uuid", &XtAppHost::l_random_uuid);
    return cacheAndReturn();
  }
  if (std::strcmp(key, "reader") == 0) {
    if (!self->manifest_.permReader) {
      lua_pushnil(L);
      return 1;
    }
    lua_newtable(L);
    setMethod(L, -1, "summary", &XtAppHost::l_reader_summary);
    setMethod(L, -1, "current", &XtAppHost::l_reader_current);
    setMethod(L, -1, "books", &XtAppHost::l_reader_books);
    setMethod(L, -1, "all_books", &XtAppHost::l_reader_books);
    return cacheAndReturn();
  }
  if (std::strcmp(key, "dialog") == 0) {
    lua_newtable(L);
    setMethod(L, -1, "confirm", &XtAppHost::l_dialog_confirm);
    setMethod(L, -1, "toast", &XtAppHost::l_dialog_toast);
    return cacheAndReturn();
  }
  if (std::strcmp(key, "input") == 0) {
    lua_newtable(L);
    lua_pushboolean(L, self->platform_.hasPointer() ? 1 : 0);
    lua_setfield(L, -2, "pointer");
    lua_pushinteger(L, 360);
    lua_setfield(L, -2, "keyboard_h");
    setMethod(L, -1, "text", &XtAppHost::l_input_text);
    return cacheAndReturn();
  }
  if (std::strcmp(key, "net") == 0) {
    if (!self->manifest_.permNet) {
      lua_pushnil(L);
      return 1;
    }
    lua_newtable(L);
    setMethod(L, -1, "keep_wifi", &XtAppHost::l_net_keep_wifi);
    setMethod(L, -1, "status", &XtAppHost::l_net_status);
    setMethod(L, -1, "connect", &XtAppHost::l_net_connect);
    setMethod(L, -1, "request", &XtAppHost::l_net_request);
    setMethod(L, -1, "download", &XtAppHost::l_net_download);
    return cacheAndReturn();
  }
  if (std::strcmp(key, "library") == 0) {
    lua_newtable(L);
    setMethod(L, -1, "open", &XtAppHost::l_library_open);
    setMethod(L, -1, "list", &XtAppHost::l_library_list);
    setMethod(L, -1, "exists", &XtAppHost::l_library_exists);
    setMethod(L, -1, "stat", &XtAppHost::l_library_stat);
    setMethod(L, -1, "remove", &XtAppHost::l_library_remove);
    setMethod(L, -1, "mkdir", &XtAppHost::l_library_mkdir);
    setMethod(L, -1, "mark_read", &XtAppHost::l_library_mark_read);
    setMethod(L, -1, "free_mb", &XtAppHost::l_library_free_mb);
    setMethod(L, -1, "probe_image", &XtAppHost::l_library_probe_image);
    setMethod(L, -1, "convert_page_bmp", &XtAppHost::l_library_convert_page_bmp);
    setMethod(L, -1, "build_xtc", &XtAppHost::l_library_build_xtc);
    setMethod(L, -1, "xtc_complete", &XtAppHost::l_library_xtc_complete);
    return cacheAndReturn();
  }
  if (std::strcmp(key, "lockscreen") == 0) {
    if (!self->manifest_.lockscreenEnabled) {
      lua_pushnil(L);
      return 1;
    }
    lua_newtable(L);
    setMethod(L, -1, "set_default", &XtAppHost::l_lockscreen_set_default);
    setMethod(L, -1, "clear_default", &XtAppHost::l_lockscreen_clear_default);
    setMethod(L, -1, "is_default", &XtAppHost::l_lockscreen_is_default);
    return cacheAndReturn();
  }
  if (std::strcmp(key, "lock") == 0) {
    if (!self->isLockscreenSession_ && !self->manifest_.lockscreenEnabled) {
      lua_pushnil(L);
      return 1;
    }
    lua_newtable(L);
    lua_pushlstring(L, self->lockscreenReason_.data(), self->lockscreenReason_.size());
    lua_setfield(L, -2, "reason");
    lua_pushboolean(L, self->lockscreenNetAvailable_ ? 1 : 0);
    lua_setfield(L, -2, "net");
    setMethod(L, -1, "set_interval", &XtAppHost::l_lock_set_interval);
    setMethod(L, -1, "done", &XtAppHost::l_lock_done);
    return cacheAndReturn();
  }
  if (std::strcmp(key, "display") == 0) {
    lua_newtable(L);
    setMethod(L, -1, "full_refresh", &XtAppHost::l_display_full_refresh);
    setMethod(L, -1, "request_refresh", &XtAppHost::l_display_full_refresh);
    return cacheAndReturn();
  }
  if (std::strcmp(key, "screen") == 0) {
    lua_newtable(L);
    setMethod(L, -1, "set_orientation", &XtAppHost::l_screen_set_orientation);
    return cacheAndReturn();
  }
  if (std::strcmp(key, "layers") == 0) {
    lua_newtable(L);
    setMethod(L, -1, "create", &XtAppHost::l_layers_create);
    return cacheAndReturn();
  }
  if (std::strcmp(key, "perf") == 0) {
    lua_newtable(L);
    setMethod(L, -1, "info", &XtAppHost::l_perf_info);
    return cacheAndReturn();
  }
  if (std::strcmp(key, "sys") == 0) {
    lua_newtable(L);
    setMethod(L, -1, "battery", &XtAppHost::l_device_battery);
    setMethod(L, -1, "clock", &XtAppHost::l_clock_now);
    setMethod(L, -1, "epoch_sec", &XtAppHost::l_sys_epoch_sec);
    setMethod(L, -1, "local_sec", &XtAppHost::l_sys_local_sec);
    setMethod(L, -1, "millis", &XtAppHost::l_clock_millis);
    setMethod(L, -1, "uptime_ms", &XtAppHost::l_clock_millis);
    setMethod(L, -1, "status", &XtAppHost::l_sys_status);
    return cacheAndReturn();
  }
  if (std::strcmp(key, "system") == 0) {
    lua_newtable(L);
    setMethod(L, -1, "set_as_lockscreen_app", &XtAppHost::l_lockscreen_set_default);
    setMethod(L, -1, "can_open", &XtAppHost::l_system_can_open);
    setMethod(L, -1, "open", &XtAppHost::l_system_open);
    setMethod(L, -1, "list_photos", &XtAppHost::l_system_list_photos);
    setMethod(L, -1, "read_notes", &XtAppHost::l_system_read_notes);
    return cacheAndReturn();
  }
  if (std::strcmp(key, "ai") == 0) {
    lua_newtable(L);
    setMethod(L, -1, "list_models", &XtAppHost::l_ai_list_models);
    setMethod(L, -1, "search", &XtAppHost::l_ai_search);
    setMethod(L, -1, "generate", &XtAppHost::l_ai_generate);
    return cacheAndReturn();
  }

  // Top-level ctx methods (lazily bound on first access)
  if (std::strcmp(key, "invalidate") == 0 || std::strcmp(key, "request_refresh") == 0)
    return pushCtxMethod(&XtAppHost::l_ctx_invalidate);
  if (std::strcmp(key, "after") == 0) return pushCtxMethod(&XtAppHost::l_ctx_after);
  if (std::strcmp(key, "set_tick") == 0 || std::strcmp(key, "set_tick_rate") == 0)
    return pushCtxMethod(&XtAppHost::l_ctx_set_tick);
  if (std::strcmp(key, "defer_full_refresh") == 0) return pushCtxMethod(&XtAppHost::l_ctx_defer_full_refresh);
  if (std::strcmp(key, "quit") == 0) return pushCtxMethod(&XtAppHost::l_ctx_quit);
  if (std::strcmp(key, "gc") == 0) return pushCtxMethod(&XtAppHost::l_ctx_gc);
  if (std::strcmp(key, "unload") == 0) return pushCtxMethod(&XtAppHost::l_ctx_unload);
  if (std::strcmp(key, "save_state") == 0 || std::strcmp(key, "save") == 0)
    return pushCtxMethod(&XtAppHost::l_ctx_save_state);
  if (std::strcmp(key, "log") == 0) return pushCtxMethod(&XtAppHost::l_ctx_log);

  lua_pushnil(L);
  return 1;
}

// =========================================================================
// require()
// =========================================================================

int XtAppHost::l_require(lua_State* L) {
  XtAppHost* self = fromState(L);
  const char* modName = luaL_checkstring(L, 1);
  if (!self || !modName || !modName[0]) {
    return luaL_error(L, "module not found");
  }

  lua_rawgeti(L, LUA_REGISTRYINDEX, self->packageLoadedRef_);
  const int loadedIdx = lua_gettop(L);
  lua_getfield(L, loadedIdx, modName);
  if (!lua_isnil(L, -1)) {
    return 1;
  }
  lua_pop(L, 1);

  int loadStatus = LUA_ERRFILE;
  bool badPath = false;
  bool missingFile = false;
  {
    std::string rel(modName);
    for (char& ch : rel) {
      if (ch == '.') ch = '/';
    }
    if (!isSafeRelativeName(rel, true)) {
      badPath = true;
    } else {
      rel += ".lua";
      const std::string chunkName = "@" + rel;
      lua_gc(L, LUA_GCCOLLECT, 0);
      loadStatus = self->loadScriptChunk(L, rel, chunkName);
      if (loadStatus == LUA_ERRFILE) {
        missingFile = true;
      }
    }
  }
  if (badPath) {
    return luaL_error(L, "module '%s' not found (invalid path)", modName);
  }
  if (missingFile) {
    return luaL_error(L, "module '%s' not found", modName);
  }
  if (loadStatus != LUA_OK) {
    return lua_error(L);
  }
  lua_gc(L, LUA_GCCOLLECT, 0);
  // SD read + Lua compile + bytecode cache write can take several hundred ms;
  // do not charge native I/O time against the Lua callback watchdog.
  self->callStartMs_ = self->platform_.millis();

  lua_pushstring(L, modName);
  lua_call(L, 1, 1);
  if (lua_isnil(L, -1)) {
    lua_pop(L, 1);
    lua_pushboolean(L, 1);
  }
  lua_pushvalue(L, -1);
  lua_setfield(L, loadedIdx, modName);
  lua_gc(L, LUA_GCCOLLECT, 0);
  self->callStartMs_ = self->platform_.millis();
  return 1;
}

// =========================================================================
// Canvas userdata methods (`g`)
// =========================================================================

int XtAppHost::l_canvas_size(lua_State* L) {
  auto* ud = static_cast<CanvasUd*>(luaL_checkudata(L, 1, kCanvasMt));
  lua_pushinteger(L, ud->host->platform_.screenWidth());
  lua_pushinteger(L, ud->host->platform_.screenHeight());
  return 2;
}

int XtAppHost::l_canvas_clear(lua_State* L) {
  auto* ud = static_cast<CanvasUd*>(luaL_checkudata(L, 1, kCanvasMt));
  bool black = false;
  if (lua_gettop(L) >= 2) {
    if (lua_isnumber(L, 2))
      black = (lua_tonumber(L, 2) != 0);
    else if (lua_isboolean(L, 2))
      black = (lua_toboolean(L, 2) != 0);
    else if (lua_isstring(L, 2))
      black = (std::strcmp(lua_tostring(L, 2), "black") == 0);
  }
  ud->host->platform_.clear(black);
  return 0;
}

int XtAppHost::l_canvas_rect(lua_State* L) {
  auto* ud = static_cast<CanvasUd*>(luaL_checkudata(L, 1, kCanvasMt));
  const int x = static_cast<int>(luaL_checknumber(L, 2));
  const int y = static_cast<int>(luaL_checknumber(L, 3));
  const int w = static_cast<int>(luaL_checknumber(L, 4));
  const int h = static_cast<int>(luaL_checknumber(L, 5));
  const int opts = (lua_gettop(L) >= 6 && lua_istable(L, 6)) ? 6 : 0;
  const bool fill = parseBoolOpt(L, opts, "fill", false);
  const int thickness = parseThicknessOpt(L, opts);
  const XtFillShade shade = parseShadeOpt(L, opts, XtFillShade::Black);
  if (fill && (shade == XtFillShade::LightGray || shade == XtFillShade::DarkGray)) {
    ud->host->platform_.drawShadedRect(x, y, w, h, true, thickness, shade);
  } else {
    ud->host->platform_.drawRect(x, y, w, h, fill, thickness, shade != XtFillShade::White);
  }
  return 0;
}

int XtAppHost::l_canvas_round_rect(lua_State* L) {
  auto* ud = static_cast<CanvasUd*>(luaL_checkudata(L, 1, kCanvasMt));
  const int x = static_cast<int>(luaL_checknumber(L, 2));
  const int y = static_cast<int>(luaL_checknumber(L, 3));
  const int w = static_cast<int>(luaL_checknumber(L, 4));
  const int h = static_cast<int>(luaL_checknumber(L, 5));
  const int r = static_cast<int>(luaL_optnumber(L, 6, 4));
  const int opts = (lua_gettop(L) >= 7 && lua_istable(L, 7)) ? 7 : 0;
  const bool fill = parseBoolOpt(L, opts, "fill", false);
  const int thickness = parseThicknessOpt(L, opts);
  const XtFillShade shade = parseShadeOpt(L, opts, XtFillShade::Black);
  if (fill && (shade == XtFillShade::LightGray || shade == XtFillShade::DarkGray)) {
    ud->host->platform_.drawShadedRoundRect(x, y, w, h, r, true, thickness, shade);
  } else {
    ud->host->platform_.drawRoundRect(x, y, w, h, r, fill, thickness, shade != XtFillShade::White);
  }
  return 0;
}

int XtAppHost::l_canvas_line(lua_State* L) {
  auto* ud = static_cast<CanvasUd*>(luaL_checkudata(L, 1, kCanvasMt));
  const int x1 = static_cast<int>(luaL_checknumber(L, 2));
  const int y1 = static_cast<int>(luaL_checknumber(L, 3));
  const int x2 = static_cast<int>(luaL_checknumber(L, 4));
  const int y2 = static_cast<int>(luaL_checknumber(L, 5));
  const int opts = (lua_gettop(L) >= 6 && lua_istable(L, 6)) ? 6 : 0;
  const int thickness = parseThicknessOpt(L, opts);
  const bool black = parseColorOpt(L, opts, true);
  ud->host->platform_.drawLine(x1, y1, x2, y2, thickness, black);
  return 0;
}

int XtAppHost::l_canvas_polyline(lua_State* L) {
  auto* ud = static_cast<CanvasUd*>(luaL_checkudata(L, 1, kCanvasMt));
  std::vector<int> xs, ys;
  if (!parsePointList(L, 2, xs, ys) || xs.size() < 2) return 0;
  const int opts = (lua_gettop(L) >= 3 && lua_istable(L, 3)) ? 3 : 0;
  const int thickness = parseThicknessOpt(L, opts);
  const bool black = parseColorOpt(L, opts, true);
  ud->host->platform_.drawPolyline(xs.data(), ys.data(), static_cast<int>(xs.size()), thickness, black);
  return 0;
}

int XtAppHost::l_canvas_polygon(lua_State* L) {
  auto* ud = static_cast<CanvasUd*>(luaL_checkudata(L, 1, kCanvasMt));
  std::vector<int> xs, ys;
  if (!parsePointList(L, 2, xs, ys) || xs.size() < 3) return 0;
  const int opts = (lua_gettop(L) >= 3 && lua_istable(L, 3)) ? 3 : 0;
  const bool fill = parseBoolOpt(L, opts, "fill", false);
  const int thickness = parseThicknessOpt(L, opts);
  const bool black = parseColorOpt(L, opts, true);
  ud->host->platform_.drawPolygon(xs.data(), ys.data(), static_cast<int>(xs.size()), fill, thickness, black);
  return 0;
}

int XtAppHost::l_canvas_circle(lua_State* L) {
  auto* ud = static_cast<CanvasUd*>(luaL_checkudata(L, 1, kCanvasMt));
  const int cx = static_cast<int>(luaL_checknumber(L, 2));
  const int cy = static_cast<int>(luaL_checknumber(L, 3));
  const int r = static_cast<int>(luaL_checknumber(L, 4));
  const int opts = (lua_gettop(L) >= 5 && lua_istable(L, 5)) ? 5 : 0;
  const bool fill = parseBoolOpt(L, opts, "fill", false);
  const int thickness = parseThicknessOpt(L, opts);
  const bool black = parseColorOpt(L, opts, true);
  ud->host->platform_.drawCircle(cx, cy, r, fill, thickness, black);
  return 0;
}

int XtAppHost::l_canvas_arc(lua_State* L) {
  auto* ud = static_cast<CanvasUd*>(luaL_checkudata(L, 1, kCanvasMt));
  const int cx = static_cast<int>(luaL_checknumber(L, 2));
  const int cy = static_cast<int>(luaL_checknumber(L, 3));
  const int r = static_cast<int>(luaL_checknumber(L, 4));
  const float a0 = static_cast<float>(luaL_checknumber(L, 5));
  const float a1 = static_cast<float>(luaL_checknumber(L, 6));
  const int opts = (lua_gettop(L) >= 7 && lua_istable(L, 7)) ? 7 : 0;
  const int thickness = parseThicknessOpt(L, opts);
  const bool black = parseColorOpt(L, opts, true);
  ud->host->platform_.drawArc(cx, cy, r, a0, a1, thickness, black);
  return 0;
}

int XtAppHost::l_canvas_text(lua_State* L) {
  auto* ud = static_cast<CanvasUd*>(luaL_checkudata(L, 1, kCanvasMt));
  const int x = static_cast<int>(luaL_checknumber(L, 2));
  const int y = static_cast<int>(luaL_checknumber(L, 3));
  size_t len = 0;
  const char* raw = luaL_checklstring(L, 4, &len);
  const int opts = (lua_gettop(L) >= 5 && lua_istable(L, 5)) ? 5 : 0;

  const XtFontSlot font = parseFontOpt(L, opts);
  const bool black = parseColorOpt(L, opts, true);
  const bool bold = parseBoolOpt(L, opts, "bold", false);
  const int maxW = parseIntOpt(L, opts, "max_w", 0);

  std::string text(raw, len);
  if (maxW > 0) {
    text = truncateTextForWidth(ud->host->platform_, text, font, bold, maxW);
  }

  int drawX = x;
  if (opts > 0) {
    lua_getfield(L, opts, "align");
    if (lua_isstring(L, -1)) {
      const char* align = lua_tostring(L, -1);
      if (align) {
        const int w = ud->host->platform_.measureTextWidth(text.c_str(), font, bold);
        if (std::strcmp(align, "center") == 0) {
          drawX = x - w / 2;
        } else if (std::strcmp(align, "right") == 0) {
          drawX = x - w;
        }
      }
    }
    lua_pop(L, 1);
  }

  ud->host->platform_.drawText(drawX, y, text.c_str(), font, black, bold);
  return 0;
}

int XtAppHost::l_canvas_text_box(lua_State* L) {
  auto* ud = static_cast<CanvasUd*>(luaL_checkudata(L, 1, kCanvasMt));
  const int x = static_cast<int>(luaL_checknumber(L, 2));
  const int y = static_cast<int>(luaL_checknumber(L, 3));
  const int w = static_cast<int>(luaL_checknumber(L, 4));
  const int h = static_cast<int>(luaL_checknumber(L, 5));
  size_t len = 0;
  const char* raw = luaL_checklstring(L, 6, &len);
  const int opts = (lua_gettop(L) >= 7 && lua_istable(L, 7)) ? 7 : 0;

  if (w <= 0 || h <= 0) {
    lua_pushinteger(L, 0);
    return 1;
  }

  const XtFontSlot font = parseFontOpt(L, opts);
  const bool black = parseColorOpt(L, opts, true);
  const bool bold = parseBoolOpt(L, opts, "bold", false);
  const XtFontMetrics fm = ud->host->platform_.fontMetrics(font);
  const int lineH = std::max(8, parseIntOpt(L, opts, "line_height", fm.lineHeight));

  int alignMode = 0;  // 0=left, 1=center, 2=right
  if (opts > 0) {
    lua_getfield(L, opts, "align");
    if (lua_isstring(L, -1)) {
      const char* a = lua_tostring(L, -1);
      if (a && std::strcmp(a, "center") == 0)
        alignMode = 1;
      else if (a && std::strcmp(a, "right") == 0)
        alignMode = 2;
    }
    lua_pop(L, 1);
  }

  auto emitLine = [&](const std::string& line, int curY) {
    if (line.empty()) return;
    int drawX = x;
    if (alignMode != 0) {
      const int lw = ud->host->platform_.measureTextWidth(line.c_str(), font, bold);
      if (alignMode == 1)
        drawX = x + std::max(0, (w - lw) / 2);
      else
        drawX = x + std::max(0, w - lw);
    }
    ud->host->platform_.drawText(drawX, curY, line.c_str(), font, black, bold);
  };

  int curY = y;
  size_t pos = 0;
  while (pos <= len && curY + lineH <= y + h) {
    size_t nl = pos;
    while (nl < len && raw[nl] != '\n') ++nl;
    const std::string para(raw + pos, nl - pos);
    pos = nl + 1;

    std::string line;
    size_t i = 0;
    while (i < para.size() && curY + lineH <= y + h) {
      while (i < para.size() && (para[i] == ' ' || para[i] == '\t' || para[i] == '\r')) ++i;
      if (i >= para.size()) break;
      size_t j = i;
      while (j < para.size() && para[j] != ' ' && para[j] != '\t' && para[j] != '\r') ++j;
      const std::string word = para.substr(i, j - i);
      i = j;

      const std::string cand = line.empty() ? word : (line + " " + word);
      if (!line.empty() && ud->host->platform_.measureTextWidth(cand.c_str(), font, bold) > w) {
        emitLine(line, curY);
        curY += lineH;
        if (curY + lineH > y + h) {
          line.clear();
          break;
        }
        line = word;
      } else {
        line = cand;
      }
    }
    if (!line.empty() && curY + lineH <= y + h) {
      emitLine(line, curY);
      curY += lineH;
    } else if (para.empty() && curY + lineH <= y + h) {
      curY += lineH;
    }
  }

  lua_pushinteger(L, curY - y);
  return 1;
}

int XtAppHost::l_canvas_measure(lua_State* L) {
  auto* ud = static_cast<CanvasUd*>(luaL_checkudata(L, 1, kCanvasMt));
  const char* s = luaL_checkstring(L, 2);
  const int opts = (lua_gettop(L) >= 3 && lua_istable(L, 3)) ? 3 : 0;
  const XtFontSlot font = parseFontOpt(L, opts);
  const bool bold = parseBoolOpt(L, opts, "bold", false);
  const int w = ud->host->platform_.measureTextWidth(s, font, bold);
  const int h = ud->host->platform_.fontMetrics(font).lineHeight;
  lua_pushinteger(L, w);
  lua_pushinteger(L, h);
  return 2;
}

int XtAppHost::l_canvas_image(lua_State* L) {
  auto* ud = static_cast<CanvasUd*>(luaL_checkudata(L, 1, kCanvasMt));
  auto* img = static_cast<ImageUd*>(luaL_testudata(L, 2, kImageMt));
  if (!img || img->released || !img->pixels || img->width <= 0 || img->height <= 0) {
    lua_pushnil(L);
    lua_pushstring(L, "invalid_argument");
    return 2;
  }
  const int x = static_cast<int>(luaL_checknumber(L, 3));
  const int y = static_cast<int>(luaL_checknumber(L, 4));
  const int opts = (lua_gettop(L) >= 5 && lua_istable(L, 5)) ? 5 : 0;
  const int dstW = std::max(1, parseIntOpt(L, opts, "w", img->width));
  const int dstH = std::max(1, parseIntOpt(L, opts, "h", img->height));
  ud->host->platform_.drawMonoImage(x, y, dstW, dstH, img->width, img->height, img->pixels);
  lua_pushboolean(L, 1);
  return 1;
}

int XtAppHost::l_canvas_image_file(lua_State* L) {
  auto* ud = static_cast<CanvasUd*>(luaL_checkudata(L, 1, kCanvasMt));
  const char* path = luaL_checkstring(L, 2);
  const int x = static_cast<int>(luaL_checknumber(L, 3));
  const int y = static_cast<int>(luaL_checknumber(L, 4));
  const int w = std::max(1, static_cast<int>(luaL_checknumber(L, 5)));
  const int h = std::max(1, static_cast<int>(luaL_checknumber(L, 6)));
  const bool ok = ud->host->platform_.drawImageFile(path ? path : "", x, y, w, h);
  // Reset watchdog after SD image decode so photo cards never trip execution timeout.
  ud->host->callStartMs_ = ud->host->platform_.millis();
  lua_pushboolean(L, ok ? 1 : 0);
  return 1;
}

int XtAppHost::l_canvas_moon(lua_State* L) {
  auto* ud = static_cast<CanvasUd*>(luaL_checkudata(L, 1, kCanvasMt));
  const int cx = static_cast<int>(luaL_checknumber(L, 2));
  const int cy = static_cast<int>(luaL_checknumber(L, 3));
  const int r = std::clamp(static_cast<int>(luaL_checknumber(L, 4)), 6, 240);
  const float phase = static_cast<float>(luaL_checknumber(L, 5));
  ud->host->platform_.drawMoon(cx, cy, r, phase);
  // Reset watchdog after native pixel-loop moon render so large moons never trip timeout.
  ud->host->callStartMs_ = ud->host->platform_.millis();
  return 0;
}

int XtAppHost::l_canvas_pattern_rect(lua_State* L) {
  auto* ud = static_cast<CanvasUd*>(luaL_checkudata(L, 1, kCanvasMt));
  const int x = static_cast<int>(luaL_checknumber(L, 2));
  const int y = static_cast<int>(luaL_checknumber(L, 3));
  const int w = static_cast<int>(luaL_checknumber(L, 4));
  const int h = static_cast<int>(luaL_checknumber(L, 5));
  int pattern = 1;
  int opts = 0;
  if (lua_gettop(L) >= 6) {
    if (lua_isnumber(L, 6)) {
      pattern = static_cast<int>(lua_tointeger(L, 6));
      if (lua_gettop(L) >= 7 && lua_istable(L, 7)) opts = 7;
    } else if (lua_istable(L, 6)) {
      opts = 6;
      pattern = parseIntOpt(L, opts, "pattern", 1);
    }
  }
  const bool black = parseColorOpt(L, opts, true);
  ud->host->platform_.drawPatternRect(x, y, w, h, pattern, black);
  return 0;
}

// =========================================================================
// Font / Image / TextReader / Timer / Layer userdata
// =========================================================================

int XtAppHost::l_font_measure(lua_State* L) {
  auto* f = static_cast<FontUd*>(luaL_checkudata(L, 1, kFontMt));
  const char* s = luaL_checkstring(L, 2);
  const int w = f->host->platform_.measureTextWidth(s, f->slot, false);
  const int h = f->host->platform_.fontMetrics(f->slot).lineHeight;
  lua_pushinteger(L, w);
  lua_pushinteger(L, h);
  return 2;
}

int XtAppHost::l_font_index(lua_State* L) {
  auto* f = static_cast<FontUd*>(luaL_checkudata(L, 1, kFontMt));
  const char* key = luaL_checkstring(L, 2);
  if (std::strcmp(key, "measure") == 0) {
    lua_pushcfunction(L, &XtAppHost::l_font_measure);
    return 1;
  }
  const XtFontMetrics fm = f->host->platform_.fontMetrics(f->slot);
  if (std::strcmp(key, "line_height") == 0) {
    lua_pushinteger(L, fm.lineHeight);
    return 1;
  }
  if (std::strcmp(key, "ascent") == 0) {
    lua_pushinteger(L, fm.ascent);
    return 1;
  }
  if (std::strcmp(key, "name") == 0) {
    lua_pushstring(L, fm.name);
    return 1;
  }
  lua_pushnil(L);
  return 1;
}

int XtAppHost::l_fonts_size(lua_State* L) {
  XtAppHost* self = fromState(L);
  const int base = argBase(L);
  const int px = static_cast<int>(luaL_optnumber(L, base, 24));
  int slotIdx = 1;
  if (px <= 21)
    slotIdx = 0;
  else if (px >= 32)
    slotIdx = 2;
  lua_rawgeti(L, LUA_REGISTRYINDEX, self->fontRefs_[slotIdx]);
  return 1;
}

int XtAppHost::l_image_release(lua_State* L) {
  auto* img = static_cast<ImageUd*>(luaL_checkudata(L, 1, kImageMt));
  if (img->pixels) {
    std::free(img->pixels);
    img->pixels = nullptr;
  }
  img->released = true;
  return 0;
}

int XtAppHost::l_image_gc(lua_State* L) { return l_image_release(L); }

int XtAppHost::l_image_index(lua_State* L) {
  auto* img = static_cast<ImageUd*>(luaL_checkudata(L, 1, kImageMt));
  const char* key = luaL_checkstring(L, 2);
  if (std::strcmp(key, "width") == 0) {
    lua_pushinteger(L, img->width);
    return 1;
  }
  if (std::strcmp(key, "height") == 0) {
    lua_pushinteger(L, img->height);
    return 1;
  }
  if (std::strcmp(key, "release") == 0) {
    lua_pushcfunction(L, &XtAppHost::l_image_release);
    return 1;
  }
  lua_pushnil(L);
  return 1;
}

int XtAppHost::l_reader_read_line(lua_State* L) {
  auto* r = static_cast<TextReaderUd*>(luaL_checkudata(L, 1, kTextReaderMt));
  if (r->closed || !r->host) {
    lua_pushnil(L);
    return 1;
  }

  std::string line;
  bool gotAny = false;
  while (true) {
    if (r->bufPos >= r->bufLen) {
      if (r->offset >= r->fileSize) break;
      std::string chunk;
      if (!r->host->platform_.packageReadChunk(r->name, r->offset, sizeof(r->buf), chunk) || chunk.empty()) {
        break;
      }
      r->bufLen = std::min(chunk.size(), sizeof(r->buf));
      std::memcpy(r->buf, chunk.data(), r->bufLen);
      r->bufPos = 0;
      r->offset += r->bufLen;
    }

    const char ch = r->buf[r->bufPos++];
    gotAny = true;
    if (ch == '\n') break;
    if (ch == '\r') continue;
    if (line.size() < r->maxLineBytes) {
      line.push_back(ch);
    }
  }

  if (!gotAny && line.empty()) {
    lua_pushnil(L);
    return 1;
  }
  lua_pushlstring(L, line.data(), line.size());
  return 1;
}

int XtAppHost::l_reader_seek(lua_State* L) {
  auto* r = static_cast<TextReaderUd*>(luaL_checkudata(L, 1, kTextReaderMt));
  if (r->closed) {
    lua_pushboolean(L, 0);
    return 1;
  }
  const lua_Integer pos = luaL_checkinteger(L, 2);
  if (pos < 0 || static_cast<size_t>(pos) > r->fileSize) {
    lua_pushboolean(L, 0);
    return 1;
  }
  r->offset = static_cast<size_t>(pos);
  r->bufPos = 0;
  r->bufLen = 0;
  lua_pushboolean(L, 1);
  return 1;
}

int XtAppHost::l_reader_close(lua_State* L) {
  auto* r = static_cast<TextReaderUd*>(luaL_checkudata(L, 1, kTextReaderMt));
  r->closed = true;
  r->bufPos = 0;
  r->bufLen = 0;
  return 0;
}

int XtAppHost::l_timer_cancel(lua_State* L) {
  auto* t = static_cast<TimerUd*>(luaL_checkudata(L, 1, kTimerMt));
  if (!t->host) return 0;
  for (auto& s : t->host->timers_) {
    if (s.id == t->id) {
      s.cancelled = true;
      if (s.funcRef != LUA_NOREF) {
        luaL_unref(L, LUA_REGISTRYINDEX, s.funcRef);
        s.funcRef = LUA_NOREF;
      }
      break;
    }
  }
  return 0;
}

int XtAppHost::l_layers_create(lua_State* L) {
  XtAppHost* self = fromState(L);
  const int base = argBase(L);
  const int w = static_cast<int>(luaL_optinteger(L, base, self->platform_.screenWidth()));
  const int h = static_cast<int>(luaL_optinteger(L, base + 1, self->platform_.screenHeight()));
  auto* ly = static_cast<LayerUd*>(lua_newuserdatauv(L, sizeof(LayerUd), 0));
  ly->host = self;
  ly->width = w;
  ly->height = h;
  ly->released = false;
  luaL_setmetatable(L, kLayerMt);
  return 1;
}

int XtAppHost::l_layer_draw(lua_State* L) {
  auto* ly = static_cast<LayerUd*>(luaL_checkudata(L, 1, kLayerMt));
  if (!ly->released && ly->host && lua_isfunction(L, 2)) {
    lua_pushvalue(L, 2);
    lua_rawgeti(L, LUA_REGISTRYINDEX, ly->host->canvasRef_);
    lua_call(L, 1, 0);
  }
  return 0;
}

int XtAppHost::l_layer_release(lua_State* L) {
  auto* ly = static_cast<LayerUd*>(luaL_checkudata(L, 1, kLayerMt));
  ly->released = true;
  return 0;
}

// =========================================================================
// ctx.clock / ctx.device / ctx.sys / ctx.system
// =========================================================================

int XtAppHost::l_clock_now(lua_State* L) {
  XtAppHost* self = fromState(L);
  pushClockTable(L, self->platform_.clockNow());
  return 1;
}

int XtAppHost::l_clock_millis(lua_State* L) {
  XtAppHost* self = fromState(L);
  // Keep within positive 31-bit int range for LUA_32BITS safety.
  lua_pushinteger(L, static_cast<lua_Integer>(self->platform_.millis() & 0x7FFFFFFFu));
  return 1;
}

int XtAppHost::l_device_battery(lua_State* L) {
  XtAppHost* self = fromState(L);
  pushBatteryTable(L, self->platform_.battery());
  return 1;
}

int XtAppHost::l_device_display(lua_State* L) {
  XtAppHost* self = fromState(L);
  lua_newtable(L);
  lua_pushinteger(L, self->platform_.screenWidth());
  lua_setfield(L, -2, "width");
  lua_pushinteger(L, self->platform_.screenHeight());
  lua_setfield(L, -2, "height");
  lua_pushinteger(L, 2);
  lua_setfield(L, -2, "gray_levels");
  return 1;
}

int XtAppHost::l_sys_epoch_sec(lua_State* L) {
  XtAppHost* self = fromState(L);
  lua_pushinteger(L, static_cast<lua_Integer>(self->platform_.clockNow().epochSec));
  return 1;
}

int XtAppHost::l_sys_local_sec(lua_State* L) {
  XtAppHost* self = fromState(L);
  lua_pushinteger(L, static_cast<lua_Integer>(self->platform_.clockNow().localSec));
  return 1;
}

int XtAppHost::l_sys_status(lua_State* L) {
  XtAppHost* self = fromState(L);
  const XtWifiStatus ws = self->platform_.wifiStatus();
  lua_newtable(L);
  lua_pushboolean(L, 0);
  lua_setfield(L, -2, "bt_on");
  lua_pushboolean(L, ws.connected ? 1 : 0);
  lua_setfield(L, -2, "wifi_connected");
  lua_pushlstring(L, ws.ssid.data(), ws.ssid.size());
  lua_setfield(L, -2, "wifi_ssid");
  return 1;
}

int XtAppHost::l_system_can_open(lua_State* L) {
  lua_pushboolean(L, 0);
  return 1;
}

int XtAppHost::l_system_open(lua_State* L) {
  lua_pushboolean(L, 0);
  return 1;
}

int XtAppHost::l_system_list_photos(lua_State* L) {
  XtAppHost* self = fromState(L);
  const auto photos = self->platform_.listPhotos();
  lua_newtable(L);
  lua_Integer idx = 1;
  for (const auto& p : photos) {
    lua_pushlstring(L, p.data(), p.size());
    lua_rawseti(L, -2, idx++);
  }
  return 1;
}

int XtAppHost::l_system_read_notes(lua_State* L) {
  XtAppHost* self = fromState(L);
  bool installed = false;
  const auto notes = self->platform_.readExternalNotes(installed);
  lua_newtable(L);
  lua_pushboolean(L, installed ? 1 : 0);
  lua_setfield(L, -2, "installed");
  lua_newtable(L);
  lua_Integer idx = 1;
  for (const auto& n : notes) {
    lua_newtable(L);
    lua_pushlstring(L, n.title.data(), n.title.size());
    lua_setfield(L, -2, "title");
    lua_pushlstring(L, n.text.data(), n.text.size());
    lua_setfield(L, -2, "text");
    lua_rawseti(L, -2, idx++);
  }
  lua_setfield(L, -2, "items");
  return 1;
}

// =========================================================================
// ctx.storage / ctx.files (strictly sandboxed to plain filenames)
// =========================================================================

static bool checkStorageName(lua_State* L, int idx, std::string& out) {
  if (!lua_isstring(L, idx)) return false;
  size_t len = 0;
  const char* s = lua_tolstring(L, idx, &len);
  out.assign(s ? s : "", len);
  if (!isSafeRelativeName(out, /*allowSlash=*/false)) return false;
  if (out[0] == '.') return false;
  return true;
}

int XtAppHost::l_storage_read(lua_State* L) {
  XtAppHost* self = fromState(L);
  const int base = argBase(L);
  std::string name;
  if (!checkStorageName(L, base, name)) {
    lua_pushnil(L);
    lua_pushstring(L, "invalid_argument");
    return 2;
  }
  std::string data;
  if (!self->platform_.storageRead(name, data)) {
    lua_pushnil(L);
    lua_pushstring(L, "not_found");
    return 2;
  }
  lua_pushlstring(L, data.data(), data.size());
  return 1;
}

int XtAppHost::l_storage_write(lua_State* L) {
  XtAppHost* self = fromState(L);
  const int base = argBase(L);
  std::string name;
  if (!checkStorageName(L, base, name) || !lua_isstring(L, base + 1)) {
    lua_pushnil(L);
    lua_pushstring(L, "invalid_argument");
    return 2;
  }
  size_t len = 0;
  const char* raw = lua_tolstring(L, base + 1, &len);
  if (!self->platform_.storageWrite(name, std::string(raw ? raw : "", len))) {
    lua_pushnil(L);
    lua_pushstring(L, "io_error");
    return 2;
  }
  lua_pushboolean(L, 1);
  return 1;
}

int XtAppHost::l_storage_exists(lua_State* L) {
  XtAppHost* self = fromState(L);
  const int base = argBase(L);
  std::string name;
  if (!checkStorageName(L, base, name)) {
    lua_pushboolean(L, 0);
    return 1;
  }
  lua_pushboolean(L, self->platform_.storageExists(name) ? 1 : 0);
  return 1;
}

int XtAppHost::l_storage_size(lua_State* L) {
  XtAppHost* self = fromState(L);
  const int base = argBase(L);
  std::string name;
  if (!checkStorageName(L, base, name) || !self->platform_.storageExists(name)) {
    lua_pushnil(L);
    lua_pushstring(L, "not_found");
    return 2;
  }
  lua_pushinteger(L, static_cast<lua_Integer>(self->platform_.storageSize(name)));
  return 1;
}

int XtAppHost::l_storage_remove(lua_State* L) {
  XtAppHost* self = fromState(L);
  const int base = argBase(L);
  std::string name;
  if (!checkStorageName(L, base, name)) {
    lua_pushboolean(L, 0);
    return 1;
  }
  lua_pushboolean(L, self->platform_.storageRemove(name) ? 1 : 0);
  return 1;
}

int XtAppHost::l_storage_list(lua_State* L) {
  XtAppHost* self = fromState(L);
  const auto files = self->platform_.storageList();
  lua_newtable(L);
  lua_Integer idx = 1;
  for (const auto& f : files) {
    lua_pushlstring(L, f.data(), f.size());
    lua_rawseti(L, -2, idx++);
  }
  return 1;
}

int XtAppHost::l_storage_usage(lua_State* L) {
  XtAppHost* self = fromState(L);
  const auto files = self->platform_.storageList();
  size_t total = 0;
  for (const auto& f : files) total += self->platform_.storageSize(f);
  lua_newtable(L);
  lua_pushinteger(L, static_cast<lua_Integer>(total));
  lua_setfield(L, -2, "used_bytes");
  lua_pushinteger(L, static_cast<lua_Integer>(files.size()));
  lua_setfield(L, -2, "file_count");
  lua_pushinteger(L, 134217728);
  lua_setfield(L, -2, "max_bytes");
  lua_pushinteger(L, 512);
  lua_setfield(L, -2, "max_files");
  return 1;
}

// =========================================================================
// ctx.package / ctx.data (<app_dir>/data/<name>)
// =========================================================================

static bool checkPackageName(lua_State* L, int idx, std::string& out) {
  if (!lua_isstring(L, idx)) return false;
  size_t len = 0;
  const char* s = lua_tolstring(L, idx, &len);
  out.assign(s ? s : "", len);
  return isSafeRelativeName(out, /*allowSlash=*/true);
}

int XtAppHost::l_package_exists(lua_State* L) {
  XtAppHost* self = fromState(L);
  const int base = argBase(L);
  std::string name;
  if (!checkPackageName(L, base, name)) {
    lua_pushboolean(L, 0);
    return 1;
  }
  lua_pushboolean(L, self->platform_.packageExists(name) ? 1 : 0);
  return 1;
}

int XtAppHost::l_package_size(lua_State* L) {
  XtAppHost* self = fromState(L);
  const int base = argBase(L);
  std::string name;
  if (!checkPackageName(L, base, name) || !self->platform_.packageExists(name)) {
    lua_pushnil(L);
    lua_pushstring(L, "not_found");
    return 2;
  }
  lua_pushinteger(L, static_cast<lua_Integer>(self->platform_.packageSize(name)));
  return 1;
}

int XtAppHost::l_package_read(lua_State* L) {
  XtAppHost* self = fromState(L);
  const int base = argBase(L);
  std::string name;
  if (!checkPackageName(L, base, name)) {
    lua_pushnil(L);
    lua_pushstring(L, "invalid_argument");
    return 2;
  }
  std::string data;
  if (!self->platform_.packageRead(name, data)) {
    lua_pushnil(L);
    lua_pushstring(L, "not_found");
    return 2;
  }
  lua_pushlstring(L, data.data(), data.size());
  return 1;
}

int XtAppHost::l_package_open_text(lua_State* L) {
  XtAppHost* self = fromState(L);
  const int base = argBase(L);
  std::string name;
  if (!checkPackageName(L, base, name) || name.size() >= sizeof(TextReaderUd::name)) {
    lua_pushnil(L);
    lua_pushstring(L, "invalid_argument");
    return 2;
  }
  if (!self->platform_.packageExists(name)) {
    lua_pushnil(L);
    lua_pushstring(L, "not_found");
    return 2;
  }
  const int opts = (lua_gettop(L) >= base + 1 && lua_istable(L, base + 1)) ? (base + 1) : 0;
  const uint32_t maxLine = static_cast<uint32_t>(std::max(64, parseIntOpt(L, opts, "max_line_bytes", 2048)));

  auto* r = static_cast<TextReaderUd*>(lua_newuserdatauv(L, sizeof(TextReaderUd), 0));
  std::memset(r, 0, sizeof(TextReaderUd));
  r->host = self;
  std::memcpy(r->name, name.data(), name.size());
  r->name[name.size()] = '\0';
  r->offset = 0;
  r->fileSize = self->platform_.packageSize(name);
  r->maxLineBytes = maxLine;
  r->closed = false;
  luaL_setmetatable(L, kTextReaderMt);
  return 1;
}

// =========================================================================
// ctx.json / ctx.qr / ctx.base64 / ctx.hex / ctx.url / ctx.hash / ctx.random
// =========================================================================

int XtAppHost::l_json_decode(lua_State* L) {
  const int base = argBase(L);
  size_t len = 0;
  const char* s = luaL_checklstring(L, base, &len);
  if (len >= 512u) {
    lua_gc(L, LUA_GCCOLLECT, 0);
    s = luaL_checklstring(L, base, &len);
  }
  JsonDocument doc;
  const auto err = deserializeJson(doc, s, len);
  if (err != DeserializationError::Ok) {
    lua_pushnil(L);
    lua_pushstring(L, err.c_str());
    return 2;
  }
  pushJsonVariant(L, doc.as<JsonVariantConst>(), /*nullAsSentinel=*/true);
  return 1;
}

int XtAppHost::l_json_encode(lua_State* L) {
  const int base = argBase(L);
  JsonDocument doc;
  luaToJson(L, base, doc.to<JsonVariant>());
  std::string out;
  serializeJson(doc, out);
  lua_pushlstring(L, out.data(), out.size());
  return 1;
}

int XtAppHost::l_qr_encode(lua_State* L) {
  XtAppHost* self = fromState(L);
  const int base = argBase(L);
  size_t len = 0;
  const char* text = luaL_checklstring(L, base, &len);
  XtQrBitmap bmp;
  if (!self->platform_.encodeQr(std::string(text, len), bmp) || bmp.width <= 0 || bmp.height <= 0 ||
      bmp.modules.size() < static_cast<size_t>(bmp.width) * static_cast<size_t>(bmp.height)) {
    lua_pushnil(L);
    lua_pushstring(L, "qr_failed");
    return 2;
  }
  const size_t nbytes = static_cast<size_t>(bmp.width) * static_cast<size_t>(bmp.height);
  auto* buf = static_cast<uint8_t*>(std::malloc(nbytes));
  if (!buf) {
    lua_pushnil(L);
    lua_pushstring(L, "oom");
    return 2;
  }
  std::memcpy(buf, bmp.modules.data(), nbytes);
  auto* img = static_cast<ImageUd*>(lua_newuserdatauv(L, sizeof(ImageUd), 0));
  img->width = bmp.width;
  img->height = bmp.height;
  img->released = false;
  img->pixels = buf;
  luaL_setmetatable(L, kImageMt);
  return 1;
}

int XtAppHost::l_base64_encode(lua_State* L) {
  const int base = argBase(L);
  size_t len = 0;
  const char* s = luaL_checklstring(L, base, &len);
  const std::string enc = base64Encode(reinterpret_cast<const uint8_t*>(s), len);
  lua_pushlstring(L, enc.data(), enc.size());
  return 1;
}

int XtAppHost::l_base64_decode(lua_State* L) {
  const int base = argBase(L);
  size_t len = 0;
  const char* s = luaL_checklstring(L, base, &len);
  std::string out;
  if (!base64Decode(s, len, out)) {
    lua_pushnil(L);
    lua_pushstring(L, "invalid_base64");
    return 2;
  }
  lua_pushlstring(L, out.data(), out.size());
  return 1;
}

int XtAppHost::l_hex_encode(lua_State* L) {
  const int base = argBase(L);
  size_t len = 0;
  const char* s = luaL_checklstring(L, base, &len);
  const std::string enc = hexEncode(reinterpret_cast<const uint8_t*>(s), len);
  lua_pushlstring(L, enc.data(), enc.size());
  return 1;
}

int XtAppHost::l_hex_decode(lua_State* L) {
  const int base = argBase(L);
  size_t len = 0;
  const char* s = luaL_checklstring(L, base, &len);
  std::string out;
  if (!hexDecode(s, len, out)) {
    lua_pushnil(L);
    lua_pushstring(L, "invalid_hex");
    return 2;
  }
  lua_pushlstring(L, out.data(), out.size());
  return 1;
}

int XtAppHost::l_url_encode(lua_State* L) {
  const int base = argBase(L);
  size_t len = 0;
  const char* s = luaL_checklstring(L, base, &len);
  const std::string enc = urlEncode(s, len);
  lua_pushlstring(L, enc.data(), enc.size());
  return 1;
}

int XtAppHost::l_url_decode(lua_State* L) {
  const int base = argBase(L);
  size_t len = 0;
  const char* s = luaL_checklstring(L, base, &len);
  const std::string dec = urlDecode(s, len);
  lua_pushlstring(L, dec.data(), dec.size());
  return 1;
}

int XtAppHost::l_hash_sha256(lua_State* L) {
  const int base = argBase(L);
  size_t len = 0;
  const char* s = luaL_checklstring(L, base, &len);
  const std::string h = sha256Hex(reinterpret_cast<const uint8_t*>(s), len);
  lua_pushlstring(L, h.data(), h.size());
  return 1;
}

int XtAppHost::l_hash_sha1(lua_State* L) {
  const int base = argBase(L);
  size_t len = 0;
  const char* s = luaL_checklstring(L, base, &len);
  const std::string h = sha1Hex(reinterpret_cast<const uint8_t*>(s), len);
  lua_pushlstring(L, h.data(), h.size());
  return 1;
}

int XtAppHost::l_random_uuid(lua_State* L) {
  XtAppHost* self = fromState(L);
  auto nextByte = [&]() -> uint8_t {
    uint32_t x = self->rngState_ ^ (self->platform_.millis() * 2654435761u);
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    self->rngState_ = x ? x : 0x6D2B79F5u;
    return static_cast<uint8_t>(x & 0xFFu);
  };
  uint8_t b[16];
  for (uint8_t& byte : b) byte = nextByte();
  b[6] = static_cast<uint8_t>((b[6] & 0x0Fu) | 0x40u);  // v4
  b[8] = static_cast<uint8_t>((b[8] & 0x3Fu) | 0x80u);  // variant 1
  char uuid[40];
  std::snprintf(uuid, sizeof(uuid), "%02x%02x%02x%02x-%02x%02x-%02x%02x-%02x%02x-%02x%02x%02x%02x%02x%02x", b[0], b[1],
                b[2], b[3], b[4], b[5], b[6], b[7], b[8], b[9], b[10], b[11], b[12], b[13], b[14], b[15]);
  lua_pushstring(L, uuid);
  return 1;
}

// =========================================================================
// ctx.reader / ctx.dialog / ctx.input / ctx.net / ctx.lockscreen
// =========================================================================

int XtAppHost::l_reader_summary(lua_State* L) {
  XtAppHost* self = fromState(L);
  const XtReaderSummary s = self->platform_.readerSummary();
  lua_newtable(L);
  lua_pushinteger(L, static_cast<lua_Integer>(s.streakDays));
  lua_setfield(L, -2, "streak_days");
  lua_pushinteger(L, static_cast<lua_Integer>(s.streakDays));
  lua_setfield(L, -2, "streak");
  lua_pushinteger(L, static_cast<lua_Integer>(s.longestStreakDays));
  lua_setfield(L, -2, "longest_streak");
  lua_pushinteger(L, static_cast<lua_Integer>(s.totalSec));
  lua_setfield(L, -2, "total_sec");
  lua_pushinteger(L, static_cast<lua_Integer>(s.totalSec));
  lua_setfield(L, -2, "seconds");
  lua_pushinteger(L, static_cast<lua_Integer>(s.todaySec));
  lua_setfield(L, -2, "today_sec");
  lua_pushinteger(L, static_cast<lua_Integer>(s.weekSec));
  lua_setfield(L, -2, "week_sec");
  lua_pushinteger(L, static_cast<lua_Integer>(s.monthSec));
  lua_setfield(L, -2, "month_sec");
  lua_pushinteger(L, static_cast<lua_Integer>(s.yearSec));
  lua_setfield(L, -2, "year_sec");
  lua_pushinteger(L, static_cast<lua_Integer>(s.booksCount));
  lua_setfield(L, -2, "books");
  lua_pushinteger(L, static_cast<lua_Integer>(s.pagesRead));
  lua_setfield(L, -2, "pages");
  lua_pushinteger(L, static_cast<lua_Integer>(s.wordsRead));
  lua_setfield(L, -2, "words");
  lua_pushinteger(L, static_cast<lua_Integer>(s.avgWpm));
  lua_setfield(L, -2, "avg_wpm");
  lua_pushinteger(L, static_cast<lua_Integer>(s.pagesPerHour));
  lua_setfield(L, -2, "pages_per_hour");
  lua_pushinteger(L, static_cast<lua_Integer>(s.activeDays));
  lua_setfield(L, -2, "active_days");
  lua_pushinteger(L, static_cast<lua_Integer>(s.goalMinutes));
  lua_setfield(L, -2, "goal_min");
  lua_pushinteger(L, static_cast<lua_Integer>(s.sessions));
  lua_setfield(L, -2, "sessions");
  return 1;
}

int XtAppHost::l_reader_current(lua_State* L) {
  XtAppHost* self = fromState(L);
  const XtReaderSummary s = self->platform_.readerSummary();
  if (!s.hasCurrent) {
    lua_pushnil(L);
    return 1;
  }
  pushReaderBookTable(L, s.current);
  return 1;
}

int XtAppHost::l_reader_books(lua_State* L) {
  XtAppHost* self = fromState(L);
  const auto books = self->platform_.readerBooks();
  lua_newtable(L);
  lua_Integer idx = 1;
  for (const auto& b : books) {
    pushReaderBookTable(L, b);
    lua_rawseti(L, -2, idx++);
  }
  return 1;
}

int XtAppHost::l_dialog_confirm(lua_State* L) {
  XtAppHost* self = fromState(L);
  const int base = argBase(L);
  if (!lua_istable(L, base)) return luaL_argerror(L, base, "table expected");
  lua_getfield(L, base, "title");
  const std::string title = lua_isstring(L, -1) ? lua_tostring(L, -1) : "Confirm";
  lua_pop(L, 1);
  lua_getfield(L, base, "text");
  const std::string text = lua_isstring(L, -1) ? lua_tostring(L, -1) : "";
  lua_pop(L, 1);
  const int token = self->registerPendingCallback(base + 1);
  self->platform_.requestConfirm(title, text, token);
  lua_pushboolean(L, 1);
  return 1;
}

int XtAppHost::l_dialog_toast(lua_State* L) {
  XtAppHost* self = fromState(L);
  const int base = argBase(L);
  const char* msg = luaL_optstring(L, base, "");
  self->platform_.showToast(msg);
  return 0;
}

int XtAppHost::l_input_text(lua_State* L) {
  XtAppHost* self = fromState(L);
  const int base = argBase(L);
  if (!lua_istable(L, base)) return luaL_argerror(L, base, "table expected");
  lua_getfield(L, base, "title");
  const std::string title = lua_isstring(L, -1) ? lua_tostring(L, -1) : "Input";
  lua_pop(L, 1);
  lua_getfield(L, base, "text");
  const std::string text = lua_isstring(L, -1) ? lua_tostring(L, -1) : "";
  lua_pop(L, 1);
  const size_t maxBytes = static_cast<size_t>(std::max(1, parseIntOpt(L, base, "max_bytes", 256)));
  const int token = self->registerPendingCallback(base + 1);
  self->platform_.requestTextInput(title, text, maxBytes, token);
  lua_pushboolean(L, 1);
  return 1;
}

int XtAppHost::l_net_keep_wifi(lua_State* L) {
  XtAppHost* self = fromState(L);
  const int base = argBase(L);
  const lua_Number ms = luaL_checknumber(L, base);
  self->platform_.keepWifi(ms > 0 ? static_cast<uint32_t>(ms) : 0u);
  return 0;
}

int XtAppHost::l_net_status(lua_State* L) {
  XtAppHost* self = fromState(L);
  const XtWifiStatus ws = self->platform_.wifiStatus();
  lua_newtable(L);
  lua_pushboolean(L, ws.connected ? 1 : 0);
  lua_setfield(L, -2, "connected");
  lua_pushlstring(L, ws.ssid.data(), ws.ssid.size());
  lua_setfield(L, -2, "ssid");
  lua_pushinteger(L, ws.rssi);
  lua_setfield(L, -2, "rssi");
  lua_pushlstring(L, ws.ip.data(), ws.ip.size());
  lua_setfield(L, -2, "ip");
  lua_newtable(L);
  lua_Integer idx = 1;
  for (const auto& s : ws.savedSsids) {
    lua_pushlstring(L, s.data(), s.size());
    lua_rawseti(L, -2, idx++);
  }
  lua_setfield(L, -2, "saved");
  return 1;
}

int XtAppHost::l_net_connect(lua_State* L) {
  XtAppHost* self = fromState(L);
  const int base = argBase(L);
  if (!self->manifest_.permNet) {
    lua_pushboolean(L, 0);
    lua_pushstring(L, "permission_denied");
    return 2;
  }
  const uint32_t timeoutMs =
      (lua_gettop(L) >= base && lua_isnumber(L, base))
          ? static_cast<uint32_t>(std::clamp<lua_Number>(lua_tonumber(L, base), 1500, 15000))
          : 10000u;
  lua_gc(L, LUA_GCCOLLECT, 0);
  const bool ok = self->platform_.connectWifi(timeoutMs);
  if (ok) {
    lua_pushboolean(L, 1);
    return 1;
  }
  const XtWifiStatus ws = self->platform_.wifiStatus();
  const char* reason = "wifi_timeout";
  if (ws.savedSsids.empty()) {
    reason = "no_saved_wifi";
  } else {
#if defined(ESP_PLATFORM) && !defined(BOARD_HAS_PSRAM)
    if (ESP.getFreeHeap() < 20 * 1024u) {
      reason = "low_memory";
    }
#endif
  }
  lua_pushboolean(L, 0);
  lua_pushstring(L, reason);
  return 2;
}

int XtAppHost::l_net_request(lua_State* L) {
  XtAppHost* self = fromState(L);
  const int base = argBase(L);
  if (!lua_istable(L, base)) return luaL_argerror(L, base, "table expected");

  XtHttpRequest req;
  lua_getfield(L, base, "url");
  if (!lua_isstring(L, -1)) {
    lua_pop(L, 1);
    return luaL_error(L, "bad url (string expected)");
  }
  req.url = lua_tostring(L, -1);
  lua_pop(L, 1);

  if (req.url.rfind("http://", 0) != 0 && req.url.rfind("https://", 0) != 0) {
    lua_pushnil(L);
    lua_pushstring(L, "invalid_argument");
    return 2;
  }

  lua_getfield(L, base, "method");
  if (lua_isstring(L, -1)) req.method = lua_tostring(L, -1);
  lua_pop(L, 1);
  for (char& ch : req.method) ch = static_cast<char>(std::toupper(static_cast<unsigned char>(ch)));

  lua_getfield(L, base, "body");
  if (lua_isstring(L, -1)) {
    size_t blen = 0;
    const char* b = lua_tolstring(L, -1, &blen);
    req.body.assign(b, blen);
  }
  lua_pop(L, 1);

  req.timeoutMs = std::max(1000, std::min(60000, parseIntOpt(L, base, "timeout_ms", 15000)));

  lua_getfield(L, base, "headers");
  if (lua_istable(L, -1)) {
    lua_pushnil(L);
    while (lua_next(L, -2) != 0) {
      if (lua_isstring(L, -2) && lua_isstring(L, -1)) {
        req.headers.emplace_back(lua_tostring(L, -2), lua_tostring(L, -1));
      }
      lua_pop(L, 1);
    }
  }
  lua_pop(L, 1);

  lua_getfield(L, base, "json_filter");
  if (lua_istable(L, -1)) {
    JsonDocument filterDoc;
    luaToJson(L, -1, filterDoc.to<JsonVariant>());
    serializeJson(filterDoc, req.jsonFilterJson);
  }
  lua_pop(L, 1);

  const int maxItemsOpt = parseIntOpt(L, base, "max_items", 0);
  if (maxItemsOpt > 0) req.maxItems = maxItemsOpt;

  const std::string savedFilter = req.jsonFilterJson;
  const int savedMaxItems = req.maxItems;

  lua_gc(L, LUA_GCCOLLECT, 0);
  XtHttpResponse resp;
  const bool ok = self->platform_.httpRequest(req, resp);
  // Release request buffers immediately once the HTTP call finishes.
  req = XtHttpRequest{};

  // Apply filter + max_items post-filtering when platform returned raw JSON (idempotent if already filtered).
  if (ok && !resp.body.empty() && (!savedFilter.empty() || savedMaxItems > 0)) {
    std::string filtered;
    if (filterJsonString(resp.body, savedFilter, savedMaxItems, filtered)) {
      resp.body = std::move(filtered);
    }
  }

  // Reset Lua callback watchdog so slow network calls don't trigger a false timeout.
  self->callStartMs_ = self->platform_.millis();
  self->hookInstructions_ = 0;

  if (lua_isfunction(L, base + 1)) {
    lua_gc(L, LUA_GCCOLLECT, 0);
    bool bodyOom = false;
    const size_t bodyHeadroom = resp.body.size() + 2048u;
    if (!resp.body.empty()) {
      if (self->alloc_.used + bodyHeadroom > self->alloc_.limit) {
        bodyOom = true;
      }
#if defined(ESP_PLATFORM) && !defined(BOARD_HAS_PSRAM)
      if (ESP.getFreeHeap() <= bodyHeadroom + 4 * 1024u) {
        bodyOom = true;
      }
#endif
    }
    if (bodyOom) {
      resp.body.clear();
      resp.body.shrink_to_fit();
      resp.headers.clear();
      resp.headers.shrink_to_fit();
      resp.error = "low_memory";
    }
    lua_pushvalue(L, base + 1);
    lua_rawgeti(L, LUA_REGISTRYINDEX, self->ctxRef_);
    lua_newtable(L);
    lua_pushboolean(L, (ok && !bodyOom) ? 1 : 0);
    lua_setfield(L, -2, "ok");
    lua_pushinteger(L, resp.status);
    lua_setfield(L, -2, "status");
    lua_pushlstring(L, resp.body.data(), resp.body.size());
    // Free C++ response body immediately so C++ and Lua never hold duplicate copies.
    resp.body.clear();
    resp.body.shrink_to_fit();
    lua_setfield(L, -2, "body");
    if (!resp.error.empty()) {
      lua_pushlstring(L, resp.error.data(), resp.error.size());
      lua_setfield(L, -2, "error");
    }
    lua_newtable(L);
    for (const auto& kv : resp.headers) {
      lua_pushlstring(L, kv.second.data(), kv.second.size());
      lua_setfield(L, -2, kv.first.c_str());
    }
    resp.headers.clear();
    resp.headers.shrink_to_fit();
    lua_setfield(L, -2, "headers");
    self->protectedCall(2, 0, "net.request");
  }

  // Return lightweight job handle with cancel().
  lua_newtable(L);
  lua_pushcfunction(L, [](lua_State*) -> int { return 0; });
  lua_setfield(L, -2, "cancel");
  return 1;
}

namespace {

void truncateJsonDocArrays(JsonDocument& doc, const int maxItems) {
  if (maxItems <= 0) return;
  const size_t limit = static_cast<size_t>(maxItems);
  if (doc.is<JsonArray>()) {
    JsonArray arr = doc.as<JsonArray>();
    while (arr.size() > limit) {
      arr.remove(arr.size() - 1);
    }
  } else if (doc.is<JsonObject>()) {
    for (JsonPair kv : doc.as<JsonObject>()) {
      if (kv.value().is<JsonArray>()) {
        JsonArray arr = kv.value().as<JsonArray>();
        while (arr.size() > limit) {
          arr.remove(arr.size() - 1);
        }
      }
    }
  }
}

void pushU64ToLua(lua_State* L, const uint64_t v) {
  if (v <= static_cast<uint64_t>(LUA_MAXINTEGER)) {
    lua_pushinteger(L, static_cast<lua_Integer>(v));
  } else {
    lua_pushnumber(L, static_cast<lua_Number>(v));
  }
}

void pushDownloadResultTable(lua_State* L, const XtDownloadResult& res) {
  lua_newtable(L);
  lua_pushboolean(L, res.ok ? 1 : 0);
  lua_setfield(L, -2, "ok");
  lua_pushinteger(L, res.status);
  lua_setfield(L, -2, "status");
  pushU64ToLua(L, res.bytes);
  lua_setfield(L, -2, "bytes");
  pushU64ToLua(L, res.totalBytes);
  lua_setfield(L, -2, "total_bytes");
  lua_pushlstring(L, res.path.data(), res.path.size());
  lua_setfield(L, -2, "path");
  lua_pushboolean(L, res.resumed ? 1 : 0);
  lua_setfield(L, -2, "resumed");
  lua_pushboolean(L, res.cancelled ? 1 : 0);
  lua_setfield(L, -2, "cancelled");
  if (!res.error.empty()) {
    lua_pushlstring(L, res.error.data(), res.error.size());
    lua_setfield(L, -2, "error");
  }
}

void pushXtcBuildResultTable(lua_State* L, const XtXtcBuildResult& res) {
  lua_newtable(L);
  lua_pushboolean(L, res.ok ? 1 : 0);
  lua_setfield(L, -2, "ok");
  lua_pushinteger(L, static_cast<lua_Integer>(res.pages));
  lua_setfield(L, -2, "pages");
  lua_pushlstring(L, res.path.data(), res.path.size());
  lua_setfield(L, -2, "path");
  lua_pushboolean(L, res.cancelled ? 1 : 0);
  lua_setfield(L, -2, "cancelled");
  if (!res.error.empty()) {
    lua_pushlstring(L, res.error.data(), res.error.size());
    lua_setfield(L, -2, "error");
  }
}

}  // namespace

bool isValidLibraryPath(const std::string& path, const bool allowRoot, std::string& normalizedOut) {
  normalizedOut.clear();
  if (path.empty() || path.size() > 240u) return false;
  for (const unsigned char ch : path) {
    if (ch < 0x20 || ch == 0x7F || ch == '\\' || ch == ':') return false;
  }
  if (path.find("..") != std::string::npos) return false;

  std::string p = path;
  if (allowRoot && (p == "/Books/" || p == "/Manga/")) {
    p.pop_back();
  }
  if (p == "/Books" || p == "/Manga") {
    if (!allowRoot) return false;
    normalizedOut = std::move(p);
    return true;
  }

  size_t prefixLen = 0;
  if (p.rfind("/Books/", 0) == 0) {
    prefixLen = 7;
  } else if (p.rfind("/Manga/", 0) == 0) {
    prefixLen = 7;
  } else {
    return false;
  }

  if (p.size() <= prefixLen) return false;
  size_t segStart = prefixLen;
  for (size_t i = prefixLen; i <= p.size(); ++i) {
    const bool atEnd = (i == p.size());
    if (atEnd || p[i] == '/') {
      const size_t segLen = i - segStart;
      if (segLen == 0) return false;  // empty segment, "//", or trailing "/"
      if (segLen == 1 && p[segStart] == '.') return false;
      if (segLen == 2 && p[segStart] == '.' && p[segStart + 1] == '.') return false;
      segStart = i + 1;
    }
  }
  normalizedOut = std::move(p);
  return true;
}

bool isValidMediaOrDownloadPath(const std::string& path, std::string& normalizedOut) {
  normalizedOut.clear();
  if (path.empty() || path.size() > 240u) return false;
  if (path.rfind("data:", 0) == 0) {
    const std::string name = path.substr(5);
    if (!isSafeRelativeName(name, /*allowSlash=*/false) || name[0] == '.') return false;
    normalizedOut = path;
    return true;
  }
  if (path.rfind("tmp/", 0) == 0) {
    const std::string name = path.substr(4);
    if (!isSafeRelativeName(name, /*allowSlash=*/false) || name[0] == '.') return false;
    normalizedOut = path;
    return true;
  }
  return isValidLibraryPath(path, /*allowRoot=*/false, normalizedOut);
}

bool filterJsonString(const std::string& rawJson, const std::string& filterJson, const int maxItems,
                      std::string& outCompactJson) {
  outCompactJson.clear();
  if (rawJson.empty()) return false;
  JsonDocument doc;
  if (!filterJson.empty()) {
    JsonDocument filterDoc;
    if (deserializeJson(filterDoc, filterJson.c_str(), filterJson.size()) != DeserializationError::Ok) {
      return false;
    }
    if (deserializeJson(doc, rawJson.c_str(), rawJson.size(), DeserializationOption::Filter(filterDoc)) !=
        DeserializationError::Ok) {
      return false;
    }
  } else {
    if (deserializeJson(doc, rawJson.c_str(), rawJson.size()) != DeserializationError::Ok) {
      return false;
    }
  }
  truncateJsonDocArrays(doc, maxItems);
  serializeJson(doc, outCompactJson);
  return true;
}

bool verifyZipFileOnStorage(const std::string& path) {
  HalFile f;
  if (!Storage.openFileForRead("XTAPP", path, f)) return false;
#if defined(ESP_PLATFORM)
  const uint64_t sz = f.fileSize64();
#else
  const uint64_t sz = static_cast<uint64_t>(f.fileSize());
#endif
  if (sz < 26u) {
    f.close();
    return false;
  }
  uint8_t magic[4] = {};
  if (f.read(magic, 4) != 4 || magic[0] != 0x50 || magic[1] != 0x4B || magic[2] != 0x03 || magic[3] != 0x04) {
    f.close();
    return false;
  }

  constexpr uint64_t kEocdTailMax = 66ULL * 1024ULL;
  const uint64_t startOff = (sz > kEocdTailMax) ? (sz - kEocdTailMax) : 0ULL;
#if defined(ESP_PLATFORM)
  const bool seekOk = f.seek64(startOff);
#else
  const bool seekOk = f.seekSet(static_cast<size_t>(startOff));
#endif
  if (!seekOk) {
    f.close();
    return false;
  }

  uint8_t buf[515];  // 3-byte carry overlap + 512-byte read chunk
  size_t carry = 0;
  uint64_t pos = startOff;
  bool foundEocd = false;
  while (pos < sz) {
    const int n = f.read(buf + carry, 512);
    if (n <= 0) break;
    const size_t total = carry + static_cast<size_t>(n);
    const uint64_t bufStartOff = pos - carry;
    if (total >= 4) {
      for (size_t i = 0; i + 4 <= total; ++i) {
        if (buf[i] == 0x50 && buf[i + 1] == 0x4B && buf[i + 2] == 0x05 && buf[i + 3] == 0x06) {
          const uint64_t sigOff = bufStartOff + i;
          if (sigOff + 22ULL <= sz) {
            foundEocd = true;
            break;
          }
        }
      }
    }
    if (foundEocd) break;
    pos += static_cast<uint64_t>(n);
    if (total >= 3) {
      std::memmove(buf, buf + total - 3, 3);
      carry = 3;
    } else {
      carry = total;
    }
  }
  f.close();
  return foundEocd;
}

int XtAppHost::l_net_download(lua_State* L) {
  XtAppHost* self = fromState(L);
  const int base = argBase(L);
  if (!lua_istable(L, base)) return luaL_argerror(L, base, "table expected");
  const bool hasCb = lua_isfunction(L, base + 1);

  auto finishWithResult = [&](const XtDownloadResult& res) -> int {
    pushDownloadResultTable(L, res);
    if (hasCb) {
      const int resIdx = lua_gettop(L);
      lua_pushvalue(L, base + 1);
      lua_rawgeti(L, LUA_REGISTRYINDEX, self->ctxRef_);
      lua_pushvalue(L, resIdx);
      self->protectedCall(2, 0, "net.download");
    }
    return 1;
  };

  if (!self->manifest_.permNet) {
    XtDownloadResult res;
    res.error = "permission_denied";
    return finishWithResult(res);
  }

  XtDownloadRequest req;
  lua_getfield(L, base, "url");
  if (lua_isstring(L, -1)) req.url = lua_tostring(L, -1);
  lua_pop(L, 1);

  std::string rawDest;
  lua_getfield(L, base, "dest");
  if (lua_isstring(L, -1)) rawDest = lua_tostring(L, -1);
  lua_pop(L, 1);

  if ((req.url.rfind("http://", 0) != 0 && req.url.rfind("https://", 0) != 0) ||
      !isValidMediaOrDownloadPath(rawDest, req.dest)) {
    XtDownloadResult res;
    res.error = "invalid_argument";
    return finishWithResult(res);
  }

  lua_getfield(L, base, "headers");
  if (lua_istable(L, -1)) {
    lua_pushnil(L);
    while (lua_next(L, -2) != 0) {
      if (lua_isstring(L, -2) && lua_isstring(L, -1)) {
        req.headers.emplace_back(lua_tostring(L, -2), lua_tostring(L, -1));
      }
      lua_pop(L, 1);
    }
  }
  lua_pop(L, 1);

  req.timeoutMs = std::clamp(parseIntOpt(L, base, "timeout_ms", 30000), 2000, 120000);
  req.resume = parseBoolOpt(L, base, "resume", false);
  req.verifyZip = parseBoolOpt(L, base, "verify_zip", false);

  lua_getfield(L, base, "min_bytes");
  if (lua_isnumber(L, -1)) {
    const double v = static_cast<double>(lua_tonumber(L, -1));
    req.minBytes = (v > 0.0) ? static_cast<uint64_t>(v) : 0ULL;
  }
  lua_pop(L, 1);

  lua_getfield(L, base, "max_bytes");
  if (lua_isnumber(L, -1)) {
    const double v = static_cast<double>(lua_tonumber(L, -1));
    if (v >= 1.0) {
      req.maxBytes = std::min<uint64_t>(static_cast<uint64_t>(v), 512ULL * 1024ULL * 1024ULL);
    }
  }
  lua_pop(L, 1);

  const bool isAppPrivate = (req.dest.rfind("data:", 0) == 0 || req.dest.rfind("tmp/", 0) == 0);
  const int defaultReserve = isAppPrivate ? 2 : 16;
  req.reserveMb = static_cast<uint32_t>(std::clamp(parseIntOpt(L, base, "reserve_mb", defaultReserve), 0, 1024));

  lua_getfield(L, base, "label");
  if (lua_isstring(L, -1)) req.label = lua_tostring(L, -1);
  lua_pop(L, 1);

  lua_gc(L, LUA_GCCOLLECT, 0);
  XtDownloadResult res;
  res.path = req.dest;
  self->platform_.httpDownload(req, res);
  if (res.path.empty()) res.path = req.dest;

  // Reset Lua callback watchdog so multi-second downloads do not trip timeout.
  self->callStartMs_ = self->platform_.millis();
  self->hookInstructions_ = 0;

  return finishWithResult(res);
}

// =========================================================================
// ctx.library (strictly sandboxed to /Books, /Manga, and app media/tmp)
// =========================================================================

int XtAppHost::l_library_open(lua_State* L) {
  XtAppHost* self = fromState(L);
  const int base = argBase(L);
  const char* raw = luaL_optstring(L, base, "");
  std::string path;
  if (!isValidLibraryPath(raw ? raw : "", /*allowRoot=*/false, path)) {
    lua_pushboolean(L, 0);
    return 1;
  }
  const bool ok = self->platform_.libraryOpen(path);
  if (ok) {
    self->quitRequested_ = true;
  }
  lua_pushboolean(L, ok ? 1 : 0);
  return 1;
}

int XtAppHost::l_library_list(lua_State* L) {
  XtAppHost* self = fromState(L);
  const int base = argBase(L);
  const char* raw = luaL_optstring(L, base, "");
  std::string dir;
  lua_newtable(L);
  if (!isValidLibraryPath(raw ? raw : "", /*allowRoot=*/true, dir)) {
    return 1;
  }
  const auto entries = self->platform_.libraryList(dir);
  lua_Integer idx = 1;
  for (const auto& e : entries) {
    lua_newtable(L);
    lua_pushlstring(L, e.name.data(), e.name.size());
    lua_setfield(L, -2, "name");
    lua_pushlstring(L, e.path.data(), e.path.size());
    lua_setfield(L, -2, "path");
    lua_pushboolean(L, e.isDir ? 1 : 0);
    lua_setfield(L, -2, "is_dir");
    pushU64ToLua(L, e.size);
    lua_setfield(L, -2, "size");
    lua_pushboolean(L, e.isRead ? 1 : 0);
    lua_setfield(L, -2, "is_read");
    lua_rawseti(L, -2, idx++);
  }
  return 1;
}

int XtAppHost::l_library_exists(lua_State* L) {
  XtAppHost* self = fromState(L);
  const int base = argBase(L);
  const char* raw = luaL_optstring(L, base, "");
  std::string path;
  if (!isValidLibraryPath(raw ? raw : "", /*allowRoot=*/true, path)) {
    lua_pushboolean(L, 0);
    return 1;
  }
  lua_pushboolean(L, self->platform_.libraryExists(path) ? 1 : 0);
  return 1;
}

int XtAppHost::l_library_stat(lua_State* L) {
  XtAppHost* self = fromState(L);
  const int base = argBase(L);
  const char* raw = luaL_optstring(L, base, "");
  XtLibraryStat st;
  std::string path;
  if (isValidLibraryPath(raw ? raw : "", /*allowRoot=*/true, path)) {
    st = self->platform_.libraryStat(path);
  }
  lua_newtable(L);
  lua_pushboolean(L, st.exists ? 1 : 0);
  lua_setfield(L, -2, "exists");
  lua_pushboolean(L, st.isDir ? 1 : 0);
  lua_setfield(L, -2, "is_dir");
  pushU64ToLua(L, st.size);
  lua_setfield(L, -2, "size");
  lua_pushboolean(L, st.isRead ? 1 : 0);
  lua_setfield(L, -2, "is_read");
  return 1;
}

int XtAppHost::l_library_remove(lua_State* L) {
  XtAppHost* self = fromState(L);
  const int base = argBase(L);
  const char* raw = luaL_optstring(L, base, "");
  std::string path;
  if (!isValidLibraryPath(raw ? raw : "", /*allowRoot=*/false, path)) {
    lua_pushboolean(L, 0);
    return 1;
  }
  lua_pushboolean(L, self->platform_.libraryRemove(path) ? 1 : 0);
  return 1;
}

int XtAppHost::l_library_mkdir(lua_State* L) {
  XtAppHost* self = fromState(L);
  const int base = argBase(L);
  const char* raw = luaL_optstring(L, base, "");
  std::string dir;
  if (!isValidLibraryPath(raw ? raw : "", /*allowRoot=*/true, dir)) {
    lua_pushboolean(L, 0);
    return 1;
  }
  lua_pushboolean(L, self->platform_.libraryMkdir(dir) ? 1 : 0);
  return 1;
}

int XtAppHost::l_library_mark_read(lua_State* L) {
  XtAppHost* self = fromState(L);
  const int base = argBase(L);
  const char* raw = luaL_optstring(L, base, "");
  std::string path;
  if (!isValidLibraryPath(raw ? raw : "", /*allowRoot=*/false, path)) {
    lua_pushboolean(L, 0);
    return 1;
  }
  const bool isRead = (lua_gettop(L) >= base + 1) ? (lua_toboolean(L, base + 1) != 0) : true;
  lua_pushboolean(L, self->platform_.libraryMarkRead(path, isRead) ? 1 : 0);
  return 1;
}

int XtAppHost::l_library_free_mb(lua_State* L) {
  XtAppHost* self = fromState(L);
  lua_pushinteger(L, static_cast<lua_Integer>(self->platform_.libraryFreeMb()));
  return 1;
}

int XtAppHost::l_library_probe_image(lua_State* L) {
  XtAppHost* self = fromState(L);
  const int base = argBase(L);
  const char* raw = luaL_optstring(L, base, "");
  XtImageProbe probe;
  probe.format = "unknown";
  std::string path;
  if (isValidMediaOrDownloadPath(raw ? raw : "", path)) {
    probe = self->platform_.libraryProbeImage(path);
    if (probe.format.empty()) probe.format = "unknown";
  }
  lua_newtable(L);
  lua_pushboolean(L, probe.ok ? 1 : 0);
  lua_setfield(L, -2, "ok");
  lua_pushlstring(L, probe.format.data(), probe.format.size());
  lua_setfield(L, -2, "format");
  lua_pushinteger(L, probe.width);
  lua_setfield(L, -2, "width");
  lua_pushinteger(L, probe.height);
  lua_setfield(L, -2, "height");
  lua_pushboolean(L, probe.decodable ? 1 : 0);
  lua_setfield(L, -2, "decodable");
  lua_pushboolean(L, probe.fullRes ? 1 : 0);
  lua_setfield(L, -2, "full_res");
  lua_pushboolean(L, probe.oversized ? 1 : 0);
  lua_setfield(L, -2, "oversized");
  return 1;
}

int XtAppHost::l_library_convert_page_bmp(lua_State* L) {
  XtAppHost* self = fromState(L);
  const int base = argBase(L);
  const char* rawSrc = luaL_optstring(L, base, "");
  const char* rawDst = luaL_optstring(L, base + 1, "");
  std::string src;
  std::string dst;
  if (!isValidMediaOrDownloadPath(rawSrc ? rawSrc : "", src) ||
      !isValidMediaOrDownloadPath(rawDst ? rawDst : "", dst)) {
    lua_pushboolean(L, 0);
    return 1;
  }
  const int defW = std::max(16, self->platform_.screenWidth());
  const int defH = std::max(16, self->platform_.screenHeight());
  const int maxW = std::clamp(static_cast<int>(luaL_optinteger(L, base + 2, defW)), 16, 4096);
  const int maxH = std::clamp(static_cast<int>(luaL_optinteger(L, base + 3, defH)), 16, 4096);
  lua_gc(L, LUA_GCCOLLECT, 0);
  const bool ok = self->platform_.libraryConvertPageBmp(src, dst, maxW, maxH);
  self->callStartMs_ = self->platform_.millis();
  self->hookInstructions_ = 0;
  lua_pushboolean(L, ok ? 1 : 0);
  return 1;
}

int XtAppHost::l_library_build_xtc(lua_State* L) {
  XtAppHost* self = fromState(L);
  const int base = argBase(L);
  if (!lua_istable(L, base)) return luaL_argerror(L, base, "table expected");

  XtXtcBuildRequest req;
  std::string rawOut;
  lua_getfield(L, base, "output");
  if (lua_isstring(L, -1)) rawOut = lua_tostring(L, -1);
  lua_pop(L, 1);

  if (!isValidLibraryPath(rawOut, /*allowRoot=*/false, req.output)) {
    XtXtcBuildResult res;
    res.error = "invalid_output";
    pushXtcBuildResultTable(L, res);
    return 1;
  }

  lua_getfield(L, base, "pages");
  if (!lua_istable(L, -1)) {
    lua_pop(L, 1);
    XtXtcBuildResult res;
    res.path = req.output;
    res.error = "invalid_pages";
    pushXtcBuildResultTable(L, res);
    return 1;
  }
  const lua_Integer n = luaL_len(L, -1);
  if (n <= 0 || n > 512) {
    lua_pop(L, 1);
    XtXtcBuildResult res;
    res.path = req.output;
    res.error = "invalid_pages";
    pushXtcBuildResultTable(L, res);
    return 1;
  }
  req.pages.reserve(static_cast<size_t>(n));
  for (lua_Integer i = 1; i <= n; ++i) {
    lua_rawgeti(L, -1, i);
    const char* rawPage = lua_isstring(L, -1) ? lua_tostring(L, -1) : nullptr;
    std::string pagePath;
    const bool valid = rawPage && isValidMediaOrDownloadPath(rawPage, pagePath);
    lua_pop(L, 1);
    if (!valid) {
      lua_pop(L, 1);
      XtXtcBuildResult res;
      res.path = req.output;
      res.error = "invalid_page_path";
      pushXtcBuildResultTable(L, res);
      return 1;
    }
    req.pages.push_back(std::move(pagePath));
  }
  lua_pop(L, 1);

  lua_getfield(L, base, "title");
  if (lua_isstring(L, -1)) req.title = lua_tostring(L, -1);
  lua_pop(L, 1);

  lua_getfield(L, base, "author");
  if (lua_isstring(L, -1)) req.author = lua_tostring(L, -1);
  lua_pop(L, 1);

  req.width = static_cast<uint16_t>(std::clamp(parseIntOpt(L, base, "width", 0), 0, 4096));
  req.height = static_cast<uint16_t>(std::clamp(parseIntOpt(L, base, "height", 0), 0, 4096));
  req.hd = parseBoolOpt(L, base, "hd", false);

  lua_gc(L, LUA_GCCOLLECT, 0);
  XtXtcBuildResult res;
  res.path = req.output;
  self->platform_.libraryBuildXtc(req, res);
  if (res.path.empty()) res.path = req.output;

  self->callStartMs_ = self->platform_.millis();
  self->hookInstructions_ = 0;

  pushXtcBuildResultTable(L, res);
  return 1;
}

int XtAppHost::l_library_xtc_complete(lua_State* L) {
  XtAppHost* self = fromState(L);
  const int base = argBase(L);
  const char* raw = luaL_optstring(L, base, "");
  std::string path;
  if (!isValidLibraryPath(raw ? raw : "", /*allowRoot=*/false, path)) {
    lua_pushboolean(L, 0);
    return 1;
  }
  const uint16_t expectedPages =
      static_cast<uint16_t>(std::clamp<lua_Integer>(luaL_optinteger(L, base + 1, 0), 0, 65535));
  const uint16_t minWidth = static_cast<uint16_t>(std::clamp<lua_Integer>(luaL_optinteger(L, base + 2, 0), 0, 65535));
  lua_pushboolean(L, self->platform_.libraryXtcComplete(path, expectedPages, minWidth) ? 1 : 0);
  return 1;
}

int XtAppHost::l_lockscreen_set_default(lua_State* L) {
  XtAppHost* self = fromState(L);
  const int base = argBase(L);
  uint32_t intervalSec = self->manifest_.lockscreenIntervalSec;
  if (lua_gettop(L) >= base && lua_isnumber(L, base)) {
    const lua_Integer raw = lua_tointeger(L, base);
    if (raw >= 60) intervalSec = static_cast<uint32_t>(std::min<lua_Integer>(raw, 86400));
  }
  const bool ok = self->platform_.setDefaultLockscreen(self->manifest_.id, intervalSec);
  lua_pushboolean(L, ok ? 1 : 0);
  return 1;
}

int XtAppHost::l_lockscreen_clear_default(lua_State* L) {
  XtAppHost* self = fromState(L);
  const bool ok = self->platform_.clearDefaultLockscreen(self->manifest_.id);
  lua_pushboolean(L, ok ? 1 : 0);
  return 1;
}

int XtAppHost::l_lockscreen_is_default(lua_State* L) {
  XtAppHost* self = fromState(L);
  lua_pushboolean(L, self->platform_.isDefaultLockscreen(self->manifest_.id) ? 1 : 0);
  return 1;
}

int XtAppHost::l_lock_set_interval(lua_State* L) {
  XtAppHost* self = fromState(L);
  const int base = argBase(L);
  const lua_Integer raw = luaL_optinteger(L, base, static_cast<lua_Integer>(self->manifest_.lockscreenIntervalSec));
  if (raw <= 0) {
    self->requestedLockIntervalSec_ = 0;
  } else {
    const uint32_t clamped =
        static_cast<uint32_t>(std::max<lua_Integer>(60, std::min<lua_Integer>(86400, raw)));
    self->requestedLockIntervalSec_ = clamped;
  }
  lua_pushboolean(L, 1);
  return 1;
}

int XtAppHost::l_lock_done(lua_State* L) {
  XtAppHost* self = fromState(L);
  self->lockDone_ = true;
  lua_pushboolean(L, 1);
  return 1;
}

int XtAppHost::l_device_shake(lua_State* L) {
  XtAppHost* self = fromState(L);
  float ax = 0.0f, ay = 0.0f, az = 0.0f;
  const bool shook = self->platform_.pollShake(ax, ay, az);
  lua_pushboolean(L, shook ? 1 : 0);
  return 1;
}

int XtAppHost::l_device_accel(lua_State* L) {
  XtAppHost* self = fromState(L);
  float ax = 0.0f, ay = 0.0f, az = 0.0f;
  self->platform_.pollShake(ax, ay, az);
  lua_newtable(L);
  lua_pushnumber(L, ax);
  lua_setfield(L, -2, "x");
  lua_pushnumber(L, ay);
  lua_setfield(L, -2, "y");
  lua_pushnumber(L, az);
  lua_setfield(L, -2, "z");
  return 1;
}

// =========================================================================
// Top-level ctx helpers
// =========================================================================

int XtAppHost::l_ctx_invalidate(lua_State* L) {
  XtAppHost* self = fromState(L);
  const int base = argBase(L);
  self->dirty_ = true;
  if (lua_isstring(L, base) && std::strcmp(lua_tostring(L, base), "full") == 0) {
    self->fullRefreshRequested_ = true;
  }
  return 0;
}

int XtAppHost::l_ctx_after(lua_State* L) {
  XtAppHost* self = fromState(L);
  const int base = argBase(L);
  const int ms = std::max(0, static_cast<int>(luaL_checknumber(L, base)));
  luaL_checktype(L, base + 1, LUA_TFUNCTION);
  lua_pushvalue(L, base + 1);
  const int ref = luaL_ref(L, LUA_REGISTRYINDEX);
  const int id = self->nextTimerId_++;
  self->timers_.push_back({id, self->platform_.millis() + static_cast<uint32_t>(ms), ref, false});

  auto* td = static_cast<TimerUd*>(lua_newuserdatauv(L, sizeof(TimerUd), 0));
  td->host = self;
  td->id = id;
  luaL_setmetatable(L, kTimerMt);
  return 1;
}

int XtAppHost::l_ctx_set_tick(lua_State* L) {
  XtAppHost* self = fromState(L);
  const int base = argBase(L);
  const int ms = static_cast<int>(luaL_optnumber(L, base, 0));
  self->tickIntervalMs_ = (ms > 0) ? static_cast<uint32_t>(ms) : 0u;
  self->lastTickMs_ = self->platform_.millis();
  return 0;
}

int XtAppHost::l_ctx_defer_full_refresh(lua_State* L) {
  XtAppHost* self = fromState(L);
  const int base = argBase(L);
  self->deferFullRefresh_ = static_cast<int>(luaL_optinteger(L, base, 0));
  return 0;
}

int XtAppHost::l_ctx_quit(lua_State* L) {
  XtAppHost* self = fromState(L);
  self->quitRequested_ = true;
  return 0;
}

int XtAppHost::l_ctx_gc(lua_State* L) {
  XtAppHost* self = fromState(L);
  lua_gc(L, LUA_GCCOLLECT, 0);
  lua_pushinteger(L, static_cast<lua_Integer>(self->alloc_.used / 1024));
  return 1;
}

int XtAppHost::l_ctx_unload(lua_State* L) {
  XtAppHost* self = fromState(L);
  const int base = argBase(L);
  const char* modName = luaL_checkstring(L, base);
  if (self && modName && modName[0] && self->packageLoadedRef_ != LUA_NOREF) {
    lua_rawgeti(L, LUA_REGISTRYINDEX, self->packageLoadedRef_);
    lua_pushnil(L);
    lua_setfield(L, -2, modName);
    lua_pop(L, 1);
  }
  lua_gc(L, LUA_GCCOLLECT, 0);
  if (self) self->callStartMs_ = self->platform_.millis();
  return 0;
}

int XtAppHost::l_ctx_save_state(lua_State* L) {
  XtAppHost* self = fromState(L);
  lua_pushboolean(L, self->saveStateNow() ? 1 : 0);
  return 1;
}

int XtAppHost::l_ctx_log(lua_State* L) {
  XtAppHost* self = fromState(L);
  const int base = argBase(L);
  const int top = lua_gettop(L);
  std::string msg;
  for (int i = base; i <= top; ++i) {
    if (i > base) msg.push_back(' ');
    size_t len = 0;
    const char* s = luaL_tolstring(L, i, &len);
    if (s) msg.append(s, len);
    lua_pop(L, 1);
  }
  self->platform_.logMessage(msg);
  return 0;
}

int XtAppHost::l_display_full_refresh(lua_State* L) {
  XtAppHost* self = fromState(L);
  self->dirty_ = true;
  self->fullRefreshRequested_ = true;
  return 0;
}

int XtAppHost::l_screen_set_orientation(lua_State* L) {
  XtAppHost* self = fromState(L);
  const int base = argBase(L);
  const char* orient = luaL_optstring(L, base, "portrait");
  self->platform_.setOrientation(orient);
  return 0;
}

int XtAppHost::l_perf_info(lua_State* L) {
  XtAppHost* self = fromState(L);
  lua_newtable(L);
  lua_pushinteger(L, static_cast<lua_Integer>(self->alloc_.used));
  lua_setfield(L, -2, "heap_used");
  lua_pushinteger(L, static_cast<lua_Integer>(self->alloc_.peak));
  lua_setfield(L, -2, "heap_peak");
  lua_pushinteger(L, static_cast<lua_Integer>(self->alloc_.limit));
  lua_setfield(L, -2, "heap_limit");
  return 1;
}

// =========================================================================
// ctx.ai (Native PocketAI Engine + 0-Byte BM25+ Atlas)
// =========================================================================

namespace {

constexpr const char* kAiDir = "/.crossink/ai";
constexpr const char* kAiNotesDir = "/.crossink/ai/notes";
constexpr const char* kAiClippingsDir = "/.crosspoint/clippings";
constexpr const char* kAiAppNotesDir = "/.crossink/apps/pocketai/data/notes";
constexpr const char* kAiMyClippingsPath = "/My Clippings.txt";
constexpr const char* kAiTokenizerPath = "/.crossink/ai/tokenizer.ttk1";
constexpr size_t kAiComposedCap = 768u;
constexpr size_t kAiResponseCap = 1024u;

bool aiEndsWithIgnoreCase(const char* str, const char* suffix) {
  if (!str || !suffix) return false;
  const size_t sl = std::strlen(str);
  const size_t fl = std::strlen(suffix);
  if (sl < fl) return false;
  const char* tail = str + (sl - fl);
  for (size_t i = 0; i < fl; ++i) {
    char a = tail[i];
    char b = suffix[i];
    if (a >= 'A' && a <= 'Z') a = static_cast<char>(a - 'A' + 'a');
    if (b >= 'A' && b <= 'Z') b = static_cast<char>(b - 'A' + 'a');
    if (a != b) return false;
  }
  return true;
}

struct AiModelInfo {
  std::string name;
  std::string path;
  size_t sizeBytes = 0;
};

std::vector<AiModelInfo> scanAiModels() {
  std::vector<AiModelInfo> out;
  if (!Storage.exists(kAiDir)) return out;
  HalFile dir = Storage.open(kAiDir, O_RDONLY);
  if (!dir || !dir.isDirectory()) return out;
  for (int guard = 0; guard < 64 && out.size() < 24; ++guard) {
    HalFile entry = dir.openNextFile();
    if (!entry) break;
    const bool isDir = entry.isDirectory();
    char nameBuf[128] = {};
    entry.getName(nameBuf, sizeof(nameBuf));
    const size_t sz = isDir ? 0u : entry.fileSize();
    entry.close();
    if (isDir || !nameBuf[0] || nameBuf[0] == '.') continue;
    if (!aiEndsWithIgnoreCase(nameBuf, ".ttb2")) continue;
    AiModelInfo mi;
    mi.name = nameBuf;
    mi.path = std::string(kAiDir) + "/" + mi.name;
    mi.sizeBytes = sz;
    out.push_back(std::move(mi));
  }
  dir.close();
  std::sort(out.begin(), out.end(), [](const AiModelInfo& a, const AiModelInfo& b) {
    const bool aDefault = (a.name == "model.ttb2");
    const bool bDefault = (b.name == "model.ttb2");
    if (aDefault != bDefault) return aDefault;
    const bool a15 = (a.name.find("1.5M") != std::string::npos);
    const bool b15 = (b.name.find("1.5M") != std::string::npos);
    if (a15 != b15) return a15;
    return a.name < b.name;
  });
  return out;
}

struct AiHalReaderCtx {
  HalFile* file = nullptr;
  size_t curPos = 0;
};

size_t aiHalReadAt(void* ctx, const size_t offset, uint8_t* dst, const size_t len) {
  auto* rc = static_cast<AiHalReaderCtx*>(ctx);
  if (!rc || !rc->file || !rc->file->isOpen() || !dst) return 0;
  if (rc->curPos != offset) {
    if (!rc->file->seekSet(offset)) return 0;
    rc->curPos = offset;
  }
  const int got = rc->file->read(dst, len);
  if (got <= 0) return 0;
  rc->curPos += static_cast<size_t>(got);
  return static_cast<size_t>(got);
}

size_t aiHalStreamNext(void* ctx, char* dst, const size_t cap) {
  auto* file = static_cast<HalFile*>(ctx);
  if (!file || !file->isOpen() || !dst || cap == 0u) return 0;
  const int got = file->read(dst, cap);
  return (got > 0) ? static_cast<size_t>(got) : 0u;
}

void runAiVaultSearch(pocketai::PocketAiAtlas& atlas, const char* query, const size_t queryLen,
                      const std::string& appRootDir) {
  if (!query || queryLen == 0u) return;
  if (atlas.beginQuery(query, queryLen) == 0u) return;

  struct VaultSource {
    std::string path;
    std::string label;
    bool isClippings = false;
  };
  std::vector<VaultSource> sources;
  sources.reserve(24);
  std::vector<std::string> visitedDirs;
  visitedDirs.reserve(4);

  auto collectDir = [&](const std::string& dirPath) {
    if (dirPath.empty() || !Storage.exists(dirPath.c_str())) return;
    for (const auto& seen : visitedDirs) {
      if (seen == dirPath) return;
    }
    visitedDirs.push_back(dirPath);

    HalFile dir = Storage.open(dirPath.c_str(), O_RDONLY);
    if (!dir || !dir.isDirectory()) return;
    for (int guard = 0; guard < 64 && sources.size() < 32u; ++guard) {
      HalFile entry = dir.openNextFile();
      if (!entry) break;
      const bool isDir = entry.isDirectory();
      char nameBuf[128] = {};
      entry.getName(nameBuf, sizeof(nameBuf));
      entry.close();
      if (isDir || !nameBuf[0] || nameBuf[0] == '.') continue;
      if (aiEndsWithIgnoreCase(nameBuf, ".txt") || aiEndsWithIgnoreCase(nameBuf, ".md")) {
        VaultSource vs;
        vs.path = dirPath + "/" + nameBuf;
        vs.label = nameBuf;
        vs.isClippings = false;
        sources.push_back(std::move(vs));
      }
    }
    dir.close();
  };

  collectDir(kAiNotesDir);
  collectDir(kAiClippingsDir);
  collectDir(kAiAppNotesDir);
  if (!appRootDir.empty()) {
    collectDir(appRootDir + "/data/notes");
  }

  if (Storage.exists(kAiMyClippingsPath)) {
    VaultSource vs;
    vs.path = kAiMyClippingsPath;
    vs.label = "My Clippings";
    vs.isClippings = true;
    sources.push_back(std::move(vs));
  }

  for (const auto& src : sources) {
    HalFile f;
    if (!Storage.openFileForRead("XTAPP", src.path, f)) continue;
    pocketai::TextStreamReader sr{&aiHalStreamNext, &f};
    atlas.observeStreamPass1(sr, src.isClippings);
    f.close();
  }

  atlas.beginScorePass();
  uint32_t chunkIdx = 0;
  for (const auto& src : sources) {
    HalFile f;
    if (!Storage.openFileForRead("XTAPP", src.path, f)) continue;
    pocketai::TextStreamReader sr{&aiHalStreamNext, &f};
    atlas.scoreStreamPass2(src.label.c_str(), sr, chunkIdx, src.isClippings);
    f.close();
  }
}

void pushAiResultTable(lua_State* L, const std::string& text, const std::string& vault, const uint32_t tokens,
                       const double tokS, const uint32_t elapsedMs, const uint32_t heapKb, const uint32_t freeHeapKb,
                       const std::string& model, const uint32_t kLoops, const bool cancelled, const std::string& err) {
  lua_newtable(L);
  lua_pushlstring(L, text.data(), text.size());
  lua_setfield(L, -2, "text");
  lua_pushlstring(L, vault.data(), vault.size());
  lua_setfield(L, -2, "vault");
  lua_pushinteger(L, static_cast<lua_Integer>(tokens));
  lua_setfield(L, -2, "tokens");
  lua_pushnumber(L, tokS);
  lua_setfield(L, -2, "tok_s");
  lua_pushinteger(L, static_cast<lua_Integer>(elapsedMs));
  lua_setfield(L, -2, "elapsed_ms");
  lua_pushinteger(L, static_cast<lua_Integer>(heapKb));
  lua_setfield(L, -2, "heap_kb");
  lua_pushinteger(L, static_cast<lua_Integer>(freeHeapKb));
  lua_setfield(L, -2, "free_heap_kb");
  lua_pushlstring(L, model.data(), model.size());
  lua_setfield(L, -2, "model");
  lua_pushinteger(L, static_cast<lua_Integer>(kLoops));
  lua_setfield(L, -2, "k_loops");
  lua_pushboolean(L, cancelled ? 1 : 0);
  lua_setfield(L, -2, "cancelled");
  if (!err.empty()) {
    lua_pushlstring(L, err.data(), err.size());
    lua_setfield(L, -2, "err");
  }
}

}  // namespace

int XtAppHost::l_ai_list_models(lua_State* L) {
  const auto models = scanAiModels();
  lua_newtable(L);
  lua_Integer idx = 1;
  for (const auto& m : models) {
    lua_newtable(L);
    lua_pushlstring(L, m.name.data(), m.name.size());
    lua_setfield(L, -2, "name");
    lua_pushlstring(L, m.path.data(), m.path.size());
    lua_setfield(L, -2, "path");
    const size_t kb = (m.sizeBytes > 0u) ? ((m.sizeBytes + 1023u) / 1024u) : 0u;
    lua_pushinteger(L, static_cast<lua_Integer>(kb));
    lua_setfield(L, -2, "size_kb");
    lua_rawseti(L, -2, idx++);
  }
  return 1;
}

int XtAppHost::l_ai_search(lua_State* L) {
  XtAppHost* self = fromState(L);
  const int base = argBase(L);
  size_t qLen = 0;
  const char* query = luaL_optlstring(L, base, "", &qLen);
  const int rawMax = static_cast<int>(luaL_optinteger(L, base + 1, static_cast<lua_Integer>(pocketai::kAtlasTopK)));
  const size_t maxHits = static_cast<size_t>(std::clamp(rawMax, 1, static_cast<int>(pocketai::kAtlasTopK)));

  lua_newtable(L);
  if (!self || !query || qLen == 0u) return 1;

  auto atlas = makeUniqueNoThrow<pocketai::PocketAiAtlas>();
  if (!atlas) return 1;

  runAiVaultSearch(*atlas, query, qLen, self->manifest_.rootDir);
  lua_Integer outIdx = 1;
  for (size_t i = 0; i < maxHits && i < pocketai::kAtlasTopK; ++i) {
    const auto& p = atlas->topPassage(i);
    if (!p.valid) continue;
    lua_newtable(L);
    lua_pushstring(L, p.source);
    lua_setfield(L, -2, "title");
    lua_pushstring(L, p.snippet);
    lua_setfield(L, -2, "snippet");
    lua_pushnumber(L, static_cast<lua_Number>(p.score));
    lua_setfield(L, -2, "score");
    lua_rawseti(L, -2, outIdx++);
  }
  self->callStartMs_ = self->platform_.millis();
  self->hookInstructions_ = 0;
  return 1;
}

int XtAppHost::l_ai_generate(lua_State* L) {
  XtAppHost* self = fromState(L);
  const int base = argBase(L);
  if (!lua_istable(L, base)) return luaL_argerror(L, base, "table expected");

  std::string reqModel;
  lua_getfield(L, base, "model");
  if (lua_isstring(L, -1)) reqModel = lua_tostring(L, -1);
  lua_pop(L, 1);

  std::string prompt;
  lua_getfield(L, base, "prompt");
  if (lua_isstring(L, -1)) {
    size_t plen = 0;
    const char* p = lua_tolstring(L, -1, &plen);
    if (p) prompt.assign(p, plen);
  }
  lua_pop(L, 1);

  const uint32_t kLoops = static_cast<uint32_t>(std::clamp(parseIntOpt(L, base, "k_loops", 1), 1, 4));
  const uint32_t maxTokens = static_cast<uint32_t>(std::clamp(parseIntOpt(L, base, "max_tokens", 48), 1, 128));
  const bool useVault = parseBoolOpt(L, base, "use_vault", true);
  lua_getfield(L, base, "temperature");
  const double temperature = lua_isnumber(L, -1) ? static_cast<double>(lua_tonumber(L, -1)) : 0.0;
  lua_pop(L, 1);
  (void)temperature;

  const uint32_t startMs = self->platform_.millis();
  if (prompt.empty()) {
    pushAiResultTable(L, "", "", 0, 0.0, 0, 0, self->platform_.freeHeapKb(), reqModel, kLoops, false, "empty_prompt");
    return 1;
  }

  // Reclaim Lua garbage before native engine allocation so C3 SRAM headroom is maximized.
  lua_gc(L, LUA_GCCOLLECT, 0);

  // Step 1: Optional 0-byte BM25+ Atlas retrieval (freed before opening PocketAiEngine).
  std::string vaultSummary;
  std::string genPrompt = prompt;
  if (useVault) {
    auto atlas = makeUniqueNoThrow<pocketai::PocketAiAtlas>();
    if (atlas) {
      runAiVaultSearch(*atlas, prompt.data(), prompt.size(), self->manifest_.rootDir);
      for (size_t i = 0; i < pocketai::kAtlasTopK; ++i) {
        const auto& p = atlas->topPassage(i);
        if (!p.valid) continue;
        if (!vaultSummary.empty()) vaultSummary.push_back('\n');
        vaultSummary.push_back('[');
        vaultSummary.append(p.source);
        vaultSummary.append("] ");
        vaultSummary.append(p.snippet);
      }
      auto composed = makeUniqueNoThrow<char[]>(kAiComposedCap);
      if (composed) {
        const size_t n = atlas->formatContextPrompt(prompt.c_str(), composed.get(), kAiComposedCap);
        if (n > 0u) {
          genPrompt.assign(composed.get(), n);
        }
      }
    }
  }

  // Step 2: Resolve requested or default .ttb2 model inside /.crossink/ai/.
  std::string modelName;
  std::string modelPath;
  if (reqModel.empty()) {
    const auto models = scanAiModels();
    if (!models.empty()) {
      modelName = models[0].name;
      modelPath = models[0].path;
    }
  } else {
    const std::string aiPrefix = std::string(kAiDir) + "/";
    if (reqModel.rfind(aiPrefix, 0) == 0) {
      modelName = reqModel.substr(aiPrefix.size());
    } else {
      modelName = reqModel;
    }
    if (isSafeRelativeName(modelName, false) && aiEndsWithIgnoreCase(modelName.c_str(), ".ttb2")) {
      modelPath = aiPrefix + modelName;
    }
  }

  if (modelPath.empty() || !Storage.exists(modelPath.c_str())) {
    const uint32_t elapsedMs = self->platform_.millis() - startMs;
    self->callStartMs_ = self->platform_.millis();
    self->hookInstructions_ = 0;
    pushAiResultTable(L, "", vaultSummary, 0, 0.0, elapsedMs, 0, self->platform_.freeHeapKb(), modelName, kLoops, false,
                      "no_model");
    return 1;
  }

  HalFile modelFile;
  if (!Storage.openFileForRead("XTAPP", modelPath, modelFile)) {
    const uint32_t elapsedMs = self->platform_.millis() - startMs;
    self->callStartMs_ = self->platform_.millis();
    self->hookInstructions_ = 0;
    pushAiResultTable(L, "", vaultSummary, 0, 0.0, elapsedMs, 0, self->platform_.freeHeapKb(), modelName, kLoops, false,
                      "open_model_failed");
    return 1;
  }

  // Step 3: Allocate PocketAiEngine on demand via makeUniqueNoThrow.
  auto engine = makeUniqueNoThrow<pocketai::PocketAiEngine>();
  if (!engine) {
    modelFile.close();
    const uint32_t elapsedMs = self->platform_.millis() - startMs;
    self->callStartMs_ = self->platform_.millis();
    self->hookInstructions_ = 0;
    pushAiResultTable(L, "", vaultSummary, 0, 0.0, elapsedMs, 0, self->platform_.freeHeapKb(), modelName, kLoops, false,
                      "oom");
    return 1;
  }

  AiHalReaderCtx modelCtx{&modelFile, 0};
  pocketai::Reader modelReader{&aiHalReadAt, &modelCtx, modelFile.fileSize()};

  HalFile tokFile;
  AiHalReaderCtx tokCtx{};
  pocketai::Reader tokReader{};
  const pocketai::Reader* tokReaderPtr = nullptr;
  if (Storage.exists(kAiTokenizerPath) && Storage.openFileForRead("XTAPP", kAiTokenizerPath, tokFile)) {
    tokCtx.file = &tokFile;
    tokCtx.curPos = 0;
    tokReader = pocketai::Reader{&aiHalReadAt, &tokCtx, tokFile.fileSize()};
    tokReaderPtr = &tokReader;
  }

  pocketai::EngineConfig cfg;
  cfg.kLoops = kLoops;
  cfg.maxSeq = 96;
  cfg.heapBudgetBytes = pocketai::kDefaultC3HeapBudget;
#if defined(ESP_PLATFORM) && !defined(BOARD_HAS_PSRAM)
  {
    const size_t freeNow = ESP.getFreeHeap();
    constexpr size_t kSystemReserve = 20u * 1024u;
    if (freeNow > kSystemReserve) {
      cfg.heapBudgetBytes = std::min<size_t>(pocketai::kDefaultC3HeapBudget, freeNow - kSystemReserve);
    }
  }
#endif
  cfg.streamBufBytes = 8192;
  cfg.allowPsramCache = true;
  cfg.repetitionPenalty = 1.15f;

  const bool opened = engine->open(modelReader, cfg, tokReaderPtr);
  if (tokFile.isOpen()) tokFile.close();

  if (!opened) {
    const std::string errStr =
        (engine->lastError() && engine->lastError()[0]) ? std::string(engine->lastError()) : "model_init_failed";
    engine->close();
    engine.reset();
    modelFile.close();
    const uint32_t elapsedMs = self->platform_.millis() - startMs;
    self->callStartMs_ = self->platform_.millis();
    self->hookInstructions_ = 0;
    pushAiResultTable(L, "", vaultSummary, 0, 0.0, elapsedMs, 0, self->platform_.freeHeapKb(), modelName, kLoops, false,
                      errStr);
    return 1;
  }

  struct GenSink {
    XtAppPlatform* platform = nullptr;
    std::string response;
  } sink{&self->platform_, {}};
  sink.response.reserve(256);

  pocketai::TokenCallback tokCb{
      [](void* ctx, uint16_t /*tokenId*/, const char* text, size_t textLen, uint32_t /*stepIdx*/) -> bool {
        auto* s = static_cast<GenSink*>(ctx);
        if (!s) return false;
        for (size_t i = 0; i < textLen && s->response.size() < kAiResponseCap; ++i) {
          const unsigned char c = static_cast<unsigned char>(text[i]);
          if (c == '\n' || c == '\t' || (c >= 0x20u && c <= 0x7Eu)) {
            s->response.push_back((c == '\t') ? ' ' : static_cast<char>(c));
          }
        }
        return !(s->platform && s->platform->aiYieldAndCheckCancel());
      },
      &sink,
  };

  pocketai::YieldHook yieldHook{
      [](void* ctx) -> bool {
        auto* p = static_cast<XtAppPlatform*>(ctx);
        return p ? p->aiYieldAndCheckCancel() : false;
      },
      &self->platform_,
  };

  const uint32_t genStartMs = self->platform_.millis();
  pocketai::GenStats stats;
  const bool ok = engine->generateText(genPrompt.data(), genPrompt.size(), maxTokens, tokCb, yieldHook, stats);
  const uint32_t genElapsedMs = self->platform_.millis() - genStartMs;

  const uint32_t engineHeapKb = static_cast<uint32_t>(engine->allocatedHeapBytes() / 1024u);
  const uint32_t activeK = engine->activeKLoops();
  std::string errStr;
  if (!ok) {
    errStr = (engine->lastError() && engine->lastError()[0]) ? std::string(engine->lastError()) : "inference_error";
  }

  // Immediately release engine buffers & SD file before returning to Lua.
  engine->close();
  engine.reset();
  modelFile.close();

  const uint32_t totalElapsedMs = self->platform_.millis() - startMs;
  const double tokS =
      (genElapsedMs > 0u && stats.generatedTokens > 0u)
          ? (static_cast<double>(stats.generatedTokens) * 1000.0 / static_cast<double>(genElapsedMs))
          : 0.0;
  const uint32_t freeHeapKb = self->platform_.freeHeapKb();

  // Reset Lua callback watchdog so long native inference does not trigger a false timeout.
  self->callStartMs_ = self->platform_.millis();
  self->hookInstructions_ = 0;

  pushAiResultTable(L, sink.response, vaultSummary, stats.generatedTokens, tokS, totalElapsedMs, engineHeapKb,
                    freeHeapKb, modelName, activeK, stats.cancelled, errStr);
  return 1;
}

}  // namespace xtapp
