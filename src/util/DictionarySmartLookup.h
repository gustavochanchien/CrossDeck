#pragma once

#include <cstddef>
#include <string>
#include <vector>

// Neighboring word context captured around a single selected word so
// Dictionary::lookupWithContext() can probe 2- and 3-word phrases/idioms inside
// one open LookupSession without extra SD file handles.
struct DictLookupContext {
  std::string before[2];
  std::string after[2];

  bool empty() const {
    return before[0].empty() && before[1].empty() && after[0].empty() && after[1].empty();
  }

  std::string pack() const;
  static DictLookupContext unpack(const std::string& packed);
};

namespace dictsmart {

inline constexpr size_t MAX_PHRASE_TOKEN_BYTES = 32;
inline constexpr size_t MAX_PHRASE_CANDIDATES = 6;

bool endsWithPhraseBoundary(const char* raw);
bool startsWithPhraseBoundary(const char* raw);
std::string normalizeApostrophesToAscii(const std::string& word);
std::string normalizeApostrophesToCurly(const std::string& word);
std::string alternateApostropheForm(const std::string& word);
void elisionVariants(const std::string& word, std::vector<std::string>& out);
void buildPhraseCandidates(const std::string& cleanedWord, const DictLookupContext& ctx,
                           std::string (*cleanFn)(const char*), std::vector<std::string>& out);

}  // namespace dictsmart
