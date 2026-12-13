#pragma once

#include <FreeInkUI.h>

#include <cstddef>
#include <cstdint>

namespace huffman_layouts {

// Special 1-byte action tokens stored in Huffman leaf tables (never collide with UTF-8 text).
inline constexpr char ACT_SHIFT = '\x01';
inline constexpr char ACT_NUM = '\x02';
inline constexpr char ACT_SYM = '\x03';
inline constexpr char ACT_ABC = '\x04';
inline constexpr char ACT_OK = '\x05';
inline constexpr char ACT_URL0 = '\x06';  // inserts "https://"
inline constexpr char ACT_URL1 = '\x07';  // inserts "http://"
inline constexpr char ACT_URL2 = '\x08';  // inserts ".com"
inline constexpr char ACT_URL3 = '\x09';  // inserts ".org"
inline constexpr char ACT_LANG = '\x0A';  // cycles enabled KeyboardLayoutSet

struct SubBranch {
  const char* leaves[4];
  const char* shortLabel;
};

struct Column {
  // Each of the 4 tap-2 slots is either a direct UTF-8 leaf (leaf[i] != nullptr)
  // or a 4-item tap-3 sub-branch (subIdx[i] >= 0).
  const char* leaf[4];
  int8_t subIdx[4];
};

struct AlphaLayout {
  const char* isoTag;  // Compact script/language badge ("EN", "FR", "RU", "HE", "AR", ...)
  Column cols[4];
  const SubBranch* subs;
  uint8_t subCount;
  bool hasCase;      // False for caseless scripts (Hebrew, Arabic)
  bool needsUiFont;  // True when NOTOSANS_18 lacks script glyphs (Hebrew, Arabic -> use UI_12)
  bool isLatin;      // True for Latin-script layouts (Lang slot only shown when multi-layout enabled)
};

// Pure 2-tap number layer (shared across all languages).
extern const char* const NUM_GRID[4][4];

// Extended symbol layer + URL snippet sub-branch (shared across all languages).
extern const Column SYM_COLS[4];
extern const SubBranch SYM_SUBS[4];

// Returns the frequency-tuned 4-ary Huffman alphabet layout for any CrossDeck KeyboardLayoutId.
const AlphaLayout& alphaLayoutFor(freeink::ui::KeyboardLayoutId id);

// Returns the effective leaf token for a slot, swapping `,` -> ACT_LANG on Latin cmd branches
// when multiple keyboard layouts are enabled, and hiding ACT_LANG when only one layout is enabled.
const char* resolveLeafToken(const AlphaLayout& layout, const char* token, bool showLangKey);

// True if token is one of the ACT_* single-byte control markers (0x01..0x0A).
inline bool isActionToken(const char* token) {
  return token && token[0] != '\0' && token[1] == '\0' && static_cast<unsigned char>(token[0]) <= 0x0A;
}

// Uppercases a single UTF-8 letter (ASCII, Latin-1 accents excluding ß, and Cyrillic including
// RU/UK/BE/KK letters) into `out`. Copies unchanged if already uppercase, caseless, or non-letter.
const char* uppercaseUtf8(const char* src, char out[8]);

// Formats a leaf token for visual display (matrix cells & live 4-key action row).
const char* leafDisplayLabel(const char* token, uint8_t shiftMode, const char* langIsoTag, char scratch[10]);

}  // namespace huffman_layouts
