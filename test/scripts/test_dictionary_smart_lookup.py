#!/usr/bin/env python3
"""Host ASan/UBSan tests for smart dictionary lookup (#98):
- Internal apostrophe normalization (U+2019 <-> ASCII ')
- French/Italian elision prefix fallback with exact-match priority
- 2-3 word phrase candidate probing and candidate ordering inside one LookupSession
"""

from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]
dict_cpp = (ROOT / "src/util/Dictionary.cpp").read_text(encoding="utf-8")
dict_h = (ROOT / "src/util/Dictionary.h").read_text(encoding="utf-8")


def extract_block(source: str, signature: str, semicolon: bool = False) -> str:
  start = source.index(signature)
  opening = source.index("{", start)
  depth = 1
  end = opening + 1
  while depth:
    depth += (source[end] == "{") - (source[end] == "}")
    end += 1
  return source[start : end + int(semicolon)]


location = extract_block(dict_h, "struct DictLocation {", True)
entry = extract_block(dict_h, "struct DictEntry {", True)
entry_list = extract_block(dict_h, "class DictEntryList {", True)
marker = next(line for line in dict_h.splitlines() if "DICTIONARY_PLAIN_HEADWORD_MARKER =" in line)

methods = "\n".join(
    extract_block(dict_cpp, sig)
    for sig in (
        "bool DictEntryList::appendUnique",
        "std::string Dictionary::cleanWord",
        "void Dictionary::stemVariants",
        "std::string Dictionary::lowerCased",
        "bool Dictionary::probeExactOrSynonym",
        "bool Dictionary::probeWordInSession",
        "bool Dictionary::readGroupDefinitions",
        "bool Dictionary::lookup",
        "bool Dictionary::lookupWithContext",
    )
)

HARNESS = (
    r"""
#include <algorithm>
#include <cassert>
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

#include <CjkBreaks.h>
#include <Memory.h>
#include <Utf8.h>
#include "util/DictionarySmartLookup.h"

#define LOG_ERR(...) ((void)0)
#define LOG_INF(...) ((void)0)

constexpr size_t DEFINITION_HEAP_HEADROOM_BYTES = 8192;

struct HalMemory {
  struct Heap {
    size_t freeBytes, largestBlockBytes;
  };
  static inline Heap heap{256 * 1024, 256 * 1024};
  static Heap getDefaultHeap() { return heap; }
};

static bool isWordByte(unsigned char c) { return c >= 0x80 || std::isalnum(c) != 0; }

struct EspStub {
  size_t getMaxAllocHeap() { return 256 * 1024; }
} ESP;

struct TxtToHtml {
  static size_t escapedHtmlSize(std::string_view text) { return text.size(); }
  static void appendEscapedHtml(std::string& out, std::string_view text) { out.append(text); }
};

"""
    + location
    + "\n"
    + marker
    + "\n"
    + entry
    + "\n"
    + entry_list
    + r"""

class Dictionary {
 public:
  enum class LookupResult { Found, NotFound, LowMemory, Decompress, ReadError };
  struct LookupCandidate {
    std::string query;
    std::string headword;
  };
  static constexpr size_t MAX_SMART_CANDIDATES = 5;
  struct LookupSession {};
  static constexpr uint32_t MAX_DEFINITION_BYTES = 64 * 1024;

  bool hasSyn = false;
  bool htmlDefinitions = false;
  unsigned openSessions = 0;
  std::map<std::string, std::string> entries;
  std::unique_ptr<DictEntryList> entryList = std::make_unique<DictEntryList>();

  bool isOpen() const { return true; }
  bool openSession(LookupSession&) {
    ++openSessions;
    return true;
  }

  void locateAll(LookupSession&, const char* word, DictEntryList& out, bool* readError) {
    if (readError) *readError = false;
    auto it = entries.find(word);
    if (it == entries.end()) return;
    // Encode the map entry index + 1 into DictLocation::offset.
    uint32_t idx = 1;
    for (auto jt = entries.begin(); jt != it; ++jt) ++idx;
    DictLocation loc{idx, static_cast<uint32_t>(it->second.size()), true, false};
    out.appendUnique(it->first.c_str(), loc);
  }

  bool locateSynonyms(LookupSession&, const char*, DictEntryList&, bool* readError) {
    if (readError) *readError = false;
    return false;
  }

  bool readDefinition(const DictLocation& loc, std::string& out, LookupResult* outResult = nullptr,
                      bool append = false, bool* = nullptr) {
    uint32_t idx = 1;
    for (const auto& kv : entries) {
      if (idx == loc.offset) {
        if (!append) out.clear();
        out += kv.second;
        if (outResult) *outResult = LookupResult::Found;
        return true;
      }
      ++idx;
    }
    if (outResult) *outResult = LookupResult::NotFound;
    return false;
  }

  static std::string cleanWord(const char*);
  static void stemVariants(const std::string&, std::vector<std::string>&);
  static std::string lowerCased(const std::string&);
  bool probeExactOrSynonym(LookupSession&, const std::string&, DictEntryList&, std::string&, bool&, bool&);
  bool probeWordInSession(LookupSession&, const std::string&, bool, DictEntryList&, std::string&, bool&, bool&);
  bool readGroupDefinitions(const DictEntryList&, bool, std::string&, LookupResult*);
  bool lookup(const char*, std::string&, std::string&, LookupResult* = nullptr);
  bool lookupWithContext(const char*, const DictLookupContext&, std::string&, std::string&,
                         std::vector<LookupCandidate>&, LookupResult* = nullptr);
};

"""
    + methods
    + r"""

int main() {
  // 1. Apostrophe normalization (U+2019 <-> ASCII ') with exact-first priority.
  {
    Dictionary dict;
    dict.entries["don't"] = "do not";
    dict.entries["c\u2019est"] = "it is";

    std::string def, hw;
    assert(dict.lookup("don\u2019t", def, hw));
    assert(hw == "don't" && def == "do not");

    assert(dict.lookup("c'est", def, hw));
    assert(hw == "c\u2019est" && def == "it is");
  }

  // 2. Elision stripping fallback: exact match wins over stripped base; absent elided form resolves base.
  {
    Dictionary dict;
    dict.entries["d'accord"] = "agreed";
    dict.entries["accord"] = "agreement";
    dict.entries["homme"] = "man";
    dict.entries["une"] = "a / one";
    dict.entries["on"] = "one / we";
    dict.entries["histoire"] = "story";

    std::string def, hw;
    // Exact entry "d'accord" beats stripped "accord" even with curly apostrophe.
    assert(dict.lookup("d\u2019accord", def, hw));
    assert(hw == "d'accord" && def == "agreed");

    // Stripped French elisions (straight and curly apostrophes).
    assert(dict.lookup("l'homme", def, hw));
    assert(hw == "homme" && def == "man");

    assert(dict.lookup("L\u2019homme", def, hw));
    assert(hw == "homme" && def == "man");

    assert(dict.lookup("d\u2019une", def, hw));
    assert(hw == "une" && def == "a / one");

    assert(dict.lookup("qu'on", def, hw));
    assert(hw == "on" && def == "one / we");

    // Elision + plural stem fallback (d'histoires -> histoires -> histoire).
    assert(dict.lookup("d\u2019histoires", def, hw));
    assert(hw == "histoire" && def == "story");
  }

  // 3. Automatic 2-3 word phrase probing inside ONE single LookupSession.
  {
    Dictionary dict;
    dict.entries["give"] = "to transfer";
    dict.entries["give up"] = "to surrender";
    dict.entries["give up on"] = "to lose faith in";
    dict.entries["never give up"] = "persist";

    DictLookupContext ctx;
    ctx.before[0] = "never";
    ctx.after[0] = "up";
    ctx.after[1] = "on";

    std::string def, hw;
    std::vector<Dictionary::LookupCandidate> candidates;
    dict.openSessions = 0;
    assert(dict.lookupWithContext("give", ctx, def, hw, candidates));
    assert(dict.openSessions == 1);  // Strictly ONE LookupSession!

    // Priority order: centered 3-word ("never give up"), forward 3-word ("give up on"),
    // forward 2-word ("give up"), single word ("give").
    assert(candidates.size() == 4);
    assert(candidates[0].headword == "never give up");
    assert(candidates[1].headword == "give up on");
    assert(candidates[2].headword == "give up");
    assert(candidates[3].headword == "give");
    assert(hw == "never give up" && def == "persist");
  }

  // 4. Single-word match with no matching phrases returns 1 candidate cleanly.
  {
    Dictionary dict;
    dict.entries["break"] = "to shatter";

    DictLookupContext ctx;
    ctx.before[0] = "please";
    ctx.after[0] = "glass";

    std::string def, hw;
    std::vector<Dictionary::LookupCandidate> candidates;
    assert(dict.lookupWithContext("break", ctx, def, hw, candidates));
    assert(candidates.size() == 1);
    assert(candidates[0].headword == "break");
    assert(hw == "break" && def == "to shatter");
  }

  // 5. Phrase boundary helpers reject punctuation-separated neighbors.
  {
    assert(dictsmart::endsWithPhraseBoundary("end."));
    assert(dictsmart::endsWithPhraseBoundary("wait,"));
    assert(dictsmart::endsWithPhraseBoundary("done\xE2\x80\x9D"));
    assert(!dictsmart::endsWithPhraseBoundary("give"));
    assert(dictsmart::startsWithPhraseBoundary("(note"));
    assert(!dictsmart::startsWithPhraseBoundary("up"));
  }

  printf("Smart dictionary lookup tests PASSED\n");
  return 0;
}
"""
)


def main() -> None:
  with tempfile.TemporaryDirectory(prefix="crossdeck-dict-smart-") as tmp:
    src = Path(tmp) / "test_dictionary_smart_lookup.cpp"
    exe = Path(tmp) / "test_dictionary_smart_lookup"
    src.write_text(HARNESS, encoding="utf-8")
    subprocess.run(
        [
            "c++",
            "-std=c++20",
            "-Wall",
            "-Wextra",
            "-Werror",
            "-fsanitize=address,undefined",
            f"-I{ROOT / 'src'}",
            f"-I{ROOT / 'lib' / 'Memory'}",
            f"-I{ROOT / 'lib' / 'Epub' / 'Epub'}",
            f"-I{ROOT / 'lib' / 'Utf8'}",
            str(src),
            str(ROOT / "src" / "util" / "DictionarySmartLookup.cpp"),
            str(ROOT / "lib" / "Utf8" / "Utf8.cpp"),
            str(ROOT / "lib" / "Epub" / "Epub" / "CjkBreaks.cpp"),
            str(ROOT / "lib" / "Epub" / "Epub" / "hyphenation" / "HyphenationCommon.cpp"),
            "-o",
            str(exe),
        ],
        check=True,
    )
    subprocess.run([str(exe)], check=True)


if __name__ == "__main__":
  main()
