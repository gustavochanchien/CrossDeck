#include "HuffmanLayouts.h"

#include <cstring>

namespace huffman_layouts {
namespace {

#define TOK_SHIFT "\x01"
#define TOK_NUM "\x02"
#define TOK_SYM "\x03"
#define TOK_ABC "\x04"
#define TOK_OK "\x05"
#define TOK_URL0 "\x06"
#define TOK_URL1 "\x07"
#define TOK_URL2 "\x08"
#define TOK_URL3 "\x09"
#define TOK_LANG "\x0A"

// ---------------------------------------------------------------------------
// Per-language frequency-tuned 4-ary Huffman tables (all static const in flash)
// ---------------------------------------------------------------------------

// English (QwertyEn): 11 letters at 2 taps + 15 letters + punct/cmds at 3 taps.
constexpr SubBranch EN_SUBS[5] = {
    {{"c", "u", "m", "w"}, "cumw"},
    {{"f", "g", "y", "p"}, "fgyp"},
    {{"b", "v", "k", "j"}, "bvkj"},
    {{"x", "q", "z", "."}, "xqz."},
    {{",", TOK_SHIFT, TOK_NUM, TOK_OK}, "cmd"},
};
constexpr AlphaLayout LAYOUT_EN = {
    "EN",
    {
        {{"e", "t", "a", nullptr}, {-1, -1, -1, 0}},
        {{"o", "i", "n", nullptr}, {-1, -1, -1, 1}},
        {{"s", "h", "r", nullptr}, {-1, -1, -1, 2}},
        {{"d", "l", nullptr, nullptr}, {-1, -1, 3, 4}},
    },
    EN_SUBS,
    5,
    true,
    false,
    true,
};

// French (AzertyFr): 8 top French letters (e a s i t n r u) at 2 taps + 26 remaining & accents at 3 taps.
constexpr SubBranch FR_SUBS[8] = {
    {{"l", "o", "d", "c"}, "lodc"},
    {{"é", "è", "ê", "à"}, "éèêà"},
    {{"p", "m", "v", "q"}, "pmvq"},
    {{"ç", "ù", "î", "ô"}, "çùîô"},
    {{"f", "b", "g", "h"}, "fbgh"},
    {{"j", "x", "y", "z"}, "jxyz"},
    {{"k", "w", ".", ","}, "kw.,"},
    {{TOK_LANG, TOK_SHIFT, TOK_NUM, TOK_OK}, "cmd"},
};
constexpr AlphaLayout LAYOUT_FR = {
    "FR",
    {
        {{"e", "a", nullptr, nullptr}, {-1, -1, 0, 1}},
        {{"s", "i", nullptr, nullptr}, {-1, -1, 2, 3}},
        {{"t", "n", nullptr, nullptr}, {-1, -1, 4, 5}},
        {{"r", "u", nullptr, nullptr}, {-1, -1, 6, 7}},
    },
    FR_SUBS,
    8,
    true,
    false,
    true,
};

// German (QwertzDe): 9 top German letters (e n i s r a t d h) at 2 taps + 21 remaining & äöüß at 3 taps.
constexpr SubBranch DE_SUBS[7] = {
    {{"u", "l", "c", "g"}, "ulcg"},
    {{"m", "o", "b", "w"}, "mobw"},
    {{"ä", "ö", "ü", "ß"}, "äöüß"},
    {{"f", "k", "z", "p"}, "fkzp"},
    {{"v", "j", "y", "x"}, "vjyx"},
    {{"q", ".", ",", "-"}, "q.,-"},
    {{TOK_LANG, TOK_SHIFT, TOK_NUM, TOK_OK}, "cmd"},
};
constexpr AlphaLayout LAYOUT_DE = {
    "DE",
    {
        {{"e", "n", "i", nullptr}, {-1, -1, -1, 0}},
        {{"s", "r", nullptr, nullptr}, {-1, -1, 1, 2}},
        {{"a", "t", nullptr, nullptr}, {-1, -1, 3, 4}},
        {{"d", "h", nullptr, nullptr}, {-1, -1, 5, 6}},
    },
    DE_SUBS,
    7,
    true,
    false,
    true,
};

// Spanish (SpanishEs): 8 top Spanish letters (e a o s r n i d) at 2 taps + remaining & ñ á é í ó ú ü at 3 taps.
constexpr SubBranch ES_SUBS[8] = {
    {{"l", "t", "c", "u"}, "ltcu"},
    {{"á", "é", "í", "ó"}, "áéíó"},
    {{"m", "p", "b", "g"}, "mpbg"},
    {{"ñ", "ú", "ü", "¿"}, "ñúü¿"},
    {{"v", "y", "q", "h"}, "vyqh"},
    {{"f", "z", "j", "x"}, "fzjx"},
    {{"k", "w", ".", ","}, "kw.,"},
    {{TOK_LANG, TOK_SHIFT, TOK_NUM, TOK_OK}, "cmd"},
};
constexpr AlphaLayout LAYOUT_ES = {
    "ES",
    {
        {{"e", "a", nullptr, nullptr}, {-1, -1, 0, 1}},
        {{"o", "s", nullptr, nullptr}, {-1, -1, 2, 3}},
        {{"r", "n", nullptr, nullptr}, {-1, -1, 4, 5}},
        {{"i", "d", nullptr, nullptr}, {-1, -1, 6, 7}},
    },
    ES_SUBS,
    8,
    true,
    false,
    true,
};

// Russian (CyrillicRu): 8 top Russian letters (о е а и н т с р) at 2 taps + remaining 25 letters at 3 taps.
constexpr SubBranch RU_SUBS[8] = {
    {{"в", "л", "к", "м"}, "влкм"},
    {{"ж", "ш", "ю", "ц"}, "жшюц"},
    {{"д", "п", "у", "я"}, "дпуя"},
    {{"щ", "э", "ф", "ъ"}, "щэфъ"},
    {{"ы", "ь", "г", "з"}, "ыьгз"},
    {{"б", "ч", "й", "х"}, "бчйх"},
    {{"ё", ".", ",", "-"}, "ё.,-"},
    {{TOK_LANG, TOK_SHIFT, TOK_NUM, TOK_OK}, "cmd"},
};
constexpr AlphaLayout LAYOUT_RU = {
    "RU",
    {
        {{"о", "е", nullptr, nullptr}, {-1, -1, 0, 1}},
        {{"а", "и", nullptr, nullptr}, {-1, -1, 2, 3}},
        {{"н", "т", nullptr, nullptr}, {-1, -1, 4, 5}},
        {{"с", "р", nullptr, nullptr}, {-1, -1, 6, 7}},
    },
    RU_SUBS,
    8,
    true,
    false,
    false,
};

// Ukrainian (CyrillicUk): 8 top Ukrainian letters (о а н и і т в е) at 2 taps + remaining 25 letters at 3 taps.
constexpr SubBranch UK_SUBS[8] = {
    {{"р", "с", "к", "м"}, "рскм"},
    {{"ж", "ш", "ю", "ц"}, "жшюц"},
    {{"д", "у", "п", "л"}, "дупл"},
    {{"щ", "є", "ї", "ґ"}, "щєїґ"},
    {{"я", "з", "г", "б"}, "язгб"},
    {{"ч", "х", "й", "ь"}, "чхйь"},
    {{"ф", "'", ".", ","}, "ф'.,"},
    {{TOK_LANG, TOK_SHIFT, TOK_NUM, TOK_OK}, "cmd"},
};
constexpr AlphaLayout LAYOUT_UK = {
    "UK",
    {
        {{"о", "а", nullptr, nullptr}, {-1, -1, 0, 1}},
        {{"н", "и", nullptr, nullptr}, {-1, -1, 2, 3}},
        {{"і", "т", nullptr, nullptr}, {-1, -1, 4, 5}},
        {{"в", "е", nullptr, nullptr}, {-1, -1, 6, 7}},
    },
    UK_SUBS,
    8,
    true,
    false,
    false,
};

// Belarusian (CyrillicBe): 8 top Belarusian letters (а е н о і р с т) at 2 taps + remaining 24 letters at 3 taps.
constexpr SubBranch BE_SUBS[8] = {
    {{"в", "к", "л", "м"}, "вклм"},
    {{"ж", "ш", "ю", "ц"}, "жшюц"},
    {{"д", "у", "п", "я"}, "дупя"},
    {{"ы", "э", "ь", "ф"}, "ыэьф"},
    {{"з", "г", "б", "ч"}, "згбч"},
    {{"х", "й", "ў", "ё"}, "хйўё"},
    {{"'", ".", ",", "-"}, "'.,-"},
    {{TOK_LANG, TOK_SHIFT, TOK_NUM, TOK_OK}, "cmd"},
};
constexpr AlphaLayout LAYOUT_BE = {
    "BE",
    {
        {{"а", "е", nullptr, nullptr}, {-1, -1, 0, 1}},
        {{"н", "о", nullptr, nullptr}, {-1, -1, 2, 3}},
        {{"і", "р", nullptr, nullptr}, {-1, -1, 4, 5}},
        {{"с", "т", nullptr, nullptr}, {-1, -1, 6, 7}},
    },
    BE_SUBS,
    8,
    true,
    false,
    false,
};

// Kazakh (CyrillicKk): 6 top letters (а е н т р ы) at 2 taps + all 36 remaining Cyrillic/Kazakh letters at 3 taps.
constexpr SubBranch KK_SUBS[10] = {
    {{"л", "д", "с", "м"}, "лдсм"},
    {{"ә", "і", "ң", "ғ"}, "әіңғ"},
    {{"ж", "ш", "ю", "ц"}, "жшюц"},
    {{"к", "б", "о", "у"}, "кбоу"},
    {{"ү", "ұ", "қ", "ө"}, "үұқө"},
    {{"щ", "э", "ф", "ъ"}, "щэфъ"},
    {{"и", "п", "з", "г"}, "ипзг"},
    {{"й", "в", "я", "ч"}, "йвяч"},
    {{"х", "ь", "ё", "һ"}, "хьёһ"},
    {{TOK_LANG, TOK_SHIFT, TOK_NUM, TOK_OK}, "cmd"},
};
constexpr AlphaLayout LAYOUT_KK = {
    "KK",
    {
        {{"а", nullptr, nullptr, nullptr}, {-1, 0, 1, 2}},
        {{"е", nullptr, nullptr, nullptr}, {-1, 3, 4, 5}},
        {{"н", "т", nullptr, nullptr}, {-1, -1, 6, 7}},
        {{"р", "ы", nullptr, nullptr}, {-1, -1, 8, 9}},
    },
    KK_SUBS,
    10,
    true,
    false,
    false,
};

// Hebrew (HebrewIl): caseless; 10 top letters (י ו ה א ל מ ר ת נ ב) at 2 taps + 17 remaining & finals at 3 taps.
constexpr SubBranch HE_SUBS[6] = {
    {{"ש", "ע", "כ", "ד"}, "שעכד"},
    {{"ס", "פ", "ק", "צ"}, "ספקצ"},
    {{"ח", "ז", "ג", "ט"}, "חזגט"},
    {{"ם", "ן", "ך", "ף"}, "םןךף"},
    {{"ץ", "'", ".", ","}, "ץ'.,"},
    {{TOK_LANG, "/", TOK_NUM, TOK_OK}, "cmd"},
};
constexpr AlphaLayout LAYOUT_HE = {
    "HE",
    {
        {{"י", "ו", "ה", nullptr}, {-1, -1, -1, 0}},
        {{"א", "ל", "מ", nullptr}, {-1, -1, -1, 1}},
        {{"ר", "ת", nullptr, nullptr}, {-1, -1, 2, 3}},
        {{"נ", "ב", nullptr, nullptr}, {-1, -1, 4, 5}},
    },
    HE_SUBS,
    6,
    false,
    true,
    false,
};

// Arabic (ArabicAr): caseless; 8 top letters (ا ل ن م ي و ر ت) at 2 taps + 28 remaining letters at 3 taps.
// Sub-branch short labels separate Arabic letters with spaces so they stay in crisp isolated form.
constexpr SubBranch AR_SUBS[8] = {
    {{"ب", "ع", "د", "س"}, "ب ع د س"},
    {{"أ", "إ", "آ", "ء"}, "أ إ آ ء"},
    {{"ه", "ك", "ح", "ق"}, "ه ك ح ق"},
    {{"ة", "ى", "ؤ", "ئ"}, "ة ى ؤ ئ"},
    {{"ف", "ج", "ش", "ص"}, "ف ج ش ص"},
    {{"ط", "خ", "ذ", "ز"}, "ط خ ذ ز"},
    {{"غ", "ض", "ث", "ظ"}, "غ ض ث ظ"},
    {{TOK_LANG, ".", TOK_NUM, TOK_OK}, "cmd"},
};
constexpr AlphaLayout LAYOUT_AR = {
    "AR",
    {
        {{"ا", "ل", nullptr, nullptr}, {-1, -1, 0, 1}},
        {{"ن", "م", nullptr, nullptr}, {-1, -1, 2, 3}},
        {{"ي", "و", nullptr, nullptr}, {-1, -1, 4, 5}},
        {{"ر", "ت", nullptr, nullptr}, {-1, -1, 6, 7}},
    },
    AR_SUBS,
    8,
    false,
    true,
    false,
};

uint32_t decodeUtf8(const char* s, size_t& len) {
  const auto b0 = static_cast<uint8_t>(s[0]);
  if (b0 < 0x80) {
    len = 1;
    return b0;
  }
  if ((b0 & 0xE0) == 0xC0 && s[1]) {
    len = 2;
    return ((static_cast<uint32_t>(b0 & 0x1F) << 6) | (static_cast<uint8_t>(s[1]) & 0x3F));
  }
  if ((b0 & 0xF0) == 0xE0 && s[1] && s[2]) {
    len = 3;
    return ((static_cast<uint32_t>(b0 & 0x0F) << 12) | ((static_cast<uint32_t>(static_cast<uint8_t>(s[1]) & 0x3F)) << 6) |
            (static_cast<uint8_t>(s[2]) & 0x3F));
  }
  len = 1;
  return b0;
}

void encodeUtf8(const uint32_t cp, char out[8]) {
  if (cp < 0x80) {
    out[0] = static_cast<char>(cp);
    out[1] = '\0';
  } else if (cp < 0x800) {
    out[0] = static_cast<char>(0xC0 | (cp >> 6));
    out[1] = static_cast<char>(0x80 | (cp & 0x3F));
    out[2] = '\0';
  } else {
    out[0] = static_cast<char>(0xE0 | (cp >> 12));
    out[1] = static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
    out[2] = static_cast<char>(0x80 | (cp & 0x3F));
    out[3] = '\0';
  }
}

uint32_t uppercaseCodePoint(const uint32_t cp) {
  if (cp >= 'a' && cp <= 'z') return cp - ('a' - 'A');
  // Latin-1 Supplement lowercase (à..ö, ø..þ; preserve ß = 0xDF).
  if ((cp >= 0x00E0 && cp <= 0x00F6) || (cp >= 0x00F8 && cp <= 0x00FE)) return cp - 0x20;
  // Standard Russian Cyrillic а..я (U+0430..U+044F -> U+0410..U+042F).
  if (cp >= 0x0430 && cp <= 0x044F) return cp - 0x20;
  // Extended Cyrillic lowercase (ё, є, і, ї, ў: U+0450..U+045F -> U+0400..U+040F).
  if (cp >= 0x0450 && cp <= 0x045F) return cp - 0x50;
  // Ukrainian ґ and Kazakh Cyrillic lowercase pairs (odd -> odd - 1).
  switch (cp) {
    case 0x0491:  // ґ -> Ґ
    case 0x0493:  // ғ -> Ғ
    case 0x049B:  // қ -> Қ
    case 0x04A3:  // ң -> Ң
    case 0x04B1:  // ұ -> Ұ
    case 0x04B3:  // ҳ -> Ҳ
    case 0x04BB:  // һ -> Һ
    case 0x04D9:  // ә -> Ә
    case 0x04E9:  // ө -> Ө
      return cp - 1;
    case 0x04AF:  // ү (U+04AF -> U+04AE)
      return 0x04AE;
    default:
      return cp;
  }
}

}  // namespace

const char* const NUM_GRID[4][4] = {
    {"1", "2", "3", "4"},
    {"5", "6", "7", "8"},
    {"9", "0", ".", "-"},
    {"/", ":", TOK_SYM, TOK_ABC},
};

const SubBranch SYM_SUBS[4] = {
    {{"!", "#", "$", "%"}, "!#$%"},
    {{"=", "(", ")", "'"}, "=()'"},
    {{"<", ">", "[", "]"}, "<>[]"},
    {{TOK_URL0, TOK_URL1, TOK_URL2, TOK_URL3}, "url"},
};

const Column SYM_COLS[4] = {
    {{"@", "_", "?", nullptr}, {-1, -1, -1, 0}},
    {{"&", "*", "+", nullptr}, {-1, -1, -1, 1}},
    {{"\"", ",", ";", nullptr}, {-1, -1, -1, 2}},
    {{"~", "\\", TOK_NUM, TOK_ABC}, {-1, -1, -1, -1}},
};

#undef TOK_SHIFT
#undef TOK_NUM
#undef TOK_SYM
#undef TOK_ABC
#undef TOK_OK
#undef TOK_URL0
#undef TOK_URL1
#undef TOK_URL2
#undef TOK_URL3
#undef TOK_LANG

const AlphaLayout& alphaLayoutFor(const freeink::ui::KeyboardLayoutId id) {
  switch (id) {
    case freeink::ui::KeyboardLayoutId::AzertyFr:
      return LAYOUT_FR;
    case freeink::ui::KeyboardLayoutId::QwertzDe:
      return LAYOUT_DE;
    case freeink::ui::KeyboardLayoutId::SpanishEs:
      return LAYOUT_ES;
    case freeink::ui::KeyboardLayoutId::CyrillicRu:
      return LAYOUT_RU;
    case freeink::ui::KeyboardLayoutId::CyrillicUk:
      return LAYOUT_UK;
    case freeink::ui::KeyboardLayoutId::CyrillicBe:
      return LAYOUT_BE;
    case freeink::ui::KeyboardLayoutId::CyrillicKk:
      return LAYOUT_KK;
    case freeink::ui::KeyboardLayoutId::HebrewIl:
      return LAYOUT_HE;
    case freeink::ui::KeyboardLayoutId::ArabicAr:
      return LAYOUT_AR;
    case freeink::ui::KeyboardLayoutId::QwertyEn:
    default:
      return LAYOUT_EN;
  }
}

const char* resolveLeafToken(const AlphaLayout& layout, const char* token, const bool showLangKey) {
  if (!token) return nullptr;
  // On English (where cmd starts with ","), promote "," -> ACT_LANG when multiple layouts are enabled.
  if (&layout == &LAYOUT_EN && showLangKey && token[0] == ',' && token[1] == '\0') {
    return "\x0A";
  }
  // If only one layout is enabled (user turned off all others), replace ACT_LANG with punctuation
  // ("," on KK/AR where comma isn't already on ABC, ";" elsewhere) so the key is never a dead no-op.
  if (!showLangKey && isActionToken(token) && token[0] == ACT_LANG) {
    return (&layout == &LAYOUT_KK || &layout == &LAYOUT_AR) ? "," : ";";
  }
  return token;
}

const char* uppercaseUtf8(const char* src, char out[8]) {
  if (!src || !*src) {
    out[0] = '\0';
    return out;
  }
  size_t len = 0;
  const uint32_t cp = decodeUtf8(src, len);
  // Multi-codepoint strings stay unchanged.
  if (src[len] != '\0') {
    std::strncpy(out, src, 7);
    out[7] = '\0';
    return out;
  }
  encodeUtf8(uppercaseCodePoint(cp), out);
  return out;
}

const char* leafDisplayLabel(const char* token, const uint8_t shiftMode, const char* langIsoTag, char scratch[10]) {
  if (!token) return "";
  if (isActionToken(token)) {
    switch (token[0]) {
      case ACT_SHIFT:
        return shiftMode == 2 ? "CAP*" : (shiftMode == 1 ? "Shf*" : "Shf");
      case ACT_NUM:
        return "123";
      case ACT_SYM:
        return "#+=";
      case ACT_ABC:
        return langIsoTag ? langIsoTag : "ABC";
      case ACT_OK:
        return "OK";
      case ACT_URL0:
        return "https";
      case ACT_URL1:
        return "http";
      case ACT_URL2:
        return ".com";
      case ACT_URL3:
        return ".org";
      case ACT_LANG:
        return langIsoTag ? langIsoTag : "Lang";
      default:
        return "";
    }
  }
  if (shiftMode > 0) {
    return uppercaseUtf8(token, scratch);
  }
  return token;
}

}  // namespace huffman_layouts
