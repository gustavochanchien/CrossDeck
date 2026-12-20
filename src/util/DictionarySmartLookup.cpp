#include "DictionarySmartLookup.h"

#include <cctype>
#include <cstring>

namespace {
constexpr char kSep = '\x1F';

void pushUnique(std::vector<std::string>& out, std::string candidate) {
  if (candidate.empty() || out.size() >= dictsmart::MAX_PHRASE_CANDIDATES) return;
  for (const auto& existing : out) {
    if (existing == candidate) return;
  }
  out.push_back(std::move(candidate));
}
}  // namespace

std::string DictLookupContext::pack() const {
  if (empty()) return {};
  std::string out;
  out.reserve(before[0].size() + before[1].size() + after[0].size() + after[1].size() + 3);
  out += before[0];
  out.push_back(kSep);
  out += before[1];
  out.push_back(kSep);
  out += after[0];
  out.push_back(kSep);
  out += after[1];
  return out;
}

DictLookupContext DictLookupContext::unpack(const std::string& packed) {
  DictLookupContext ctx;
  if (packed.empty()) return ctx;
  std::string* slots[4] = {&ctx.before[0], &ctx.before[1], &ctx.after[0], &ctx.after[1]};
  size_t pos = 0;
  for (int i = 0; i < 4 && pos <= packed.size(); i++) {
    const size_t next = packed.find(kSep, pos);
    if (next == std::string::npos) {
      *slots[i] = packed.substr(pos);
      break;
    }
    *slots[i] = packed.substr(pos, next - pos);
    pos = next + 1;
  }
  return ctx;
}

namespace dictsmart {

bool endsWithPhraseBoundary(const char* raw) {
  if (!raw || raw[0] == '\0') return true;
  const size_t len = strlen(raw);
  const unsigned char last = static_cast<unsigned char>(raw[len - 1]);
  if (last == '.' || last == '!' || last == '?' || last == ';' || last == ':' || last == ',' || last == ')' ||
      last == ']' || last == '}' || last == '"' || last == '\n' || last == '\r') {
    return true;
  }
  if (len >= 3) {
    const unsigned char a = static_cast<unsigned char>(raw[len - 3]);
    const unsigned char b = static_cast<unsigned char>(raw[len - 2]);
    const unsigned char c = static_cast<unsigned char>(raw[len - 1]);
    if (a == 0xE2 && b == 0x80 && (c == 0x94 || c == 0x9D || c == 0xA6)) return true;
    if (a == 0xE3 && b == 0x80 && (c == 0x81 || c == 0x82)) return true;
    if (a == 0xEF && b == 0xBC && (c == 0x8C || c == 0x8E || c == 0x9B || c == 0x9A || c == 0x81 || c == 0x9F)) {
      return true;
    }
  }
  return false;
}

bool startsWithPhraseBoundary(const char* raw) {
  if (!raw || raw[0] == '\0') return true;
  const unsigned char first = static_cast<unsigned char>(raw[0]);
  return first == '(' || first == '[' || first == '{' || first == '"' || first == '\n' || first == '\r';
}

std::string normalizeApostrophesToAscii(const std::string& word) {
  std::string out;
  out.reserve(word.size());
  for (size_t i = 0; i < word.size();) {
    if (i + 2 < word.size() && static_cast<unsigned char>(word[i]) == 0xE2 &&
        static_cast<unsigned char>(word[i + 1]) == 0x80 &&
        (static_cast<unsigned char>(word[i + 2]) == 0x99 || static_cast<unsigned char>(word[i + 2]) == 0x98)) {
      out.push_back('\'');
      i += 3;
    } else {
      out.push_back(word[i]);
      i += 1;
    }
  }
  return out;
}

std::string normalizeApostrophesToCurly(const std::string& word) {
  std::string out;
  out.reserve(word.size() + 4);
  for (const char c : word) {
    if (c == '\'') {
      out.append("\xE2\x80\x99", 3);
    } else {
      out.push_back(c);
    }
  }
  return out;
}

std::string alternateApostropheForm(const std::string& word) {
  const std::string ascii = normalizeApostrophesToAscii(word);
  if (ascii != word) return ascii;
  if (word.find('\'') != std::string::npos) {
    return normalizeApostrophesToCurly(word);
  }
  return {};
}

void elisionVariants(const std::string& word, std::vector<std::string>& out) {
  out.clear();
  if (word.size() < 3) return;
  const std::string ascii = normalizeApostrophesToAscii(word);
  const size_t apos = ascii.find('\'');
  if (apos == std::string::npos || apos == 0 || apos + 1 >= ascii.size() || apos > 4) return;

  char prefix[5] = {};
  for (size_t i = 0; i < apos; i++) {
    const unsigned char c = static_cast<unsigned char>(ascii[i]);
    if (c >= 0x80) return;
    prefix[i] = static_cast<char>(std::tolower(c));
  }
  prefix[apos] = '\0';

  static constexpr const char* kElisions[] = {"l", "d", "m", "t", "s", "n", "c", "j", "qu", "un"};
  bool matched = false;
  for (const char* elision : kElisions) {
    if (strcmp(prefix, elision) == 0) {
      matched = true;
      break;
    }
  }
  if (!matched) return;

  std::string base = ascii.substr(apos + 1);
  if (!base.empty()) {
    out.push_back(std::move(base));
  }
}

void buildPhraseCandidates(const std::string& cleanedWord, const DictLookupContext& ctx,
                           std::string (*cleanFn)(const char*), std::vector<std::string>& out) {
  out.clear();
  if (cleanedWord.empty()) return;
  out.reserve(MAX_PHRASE_CANDIDATES);

  auto cleanToken = [&](const std::string& raw) -> std::string {
    if (raw.empty()) return {};
    std::string c = cleanFn(raw.c_str());
    if (c.empty() || c.size() > MAX_PHRASE_TOKEN_BYTES) return {};
    return c;
  };

  const std::string b1 = cleanToken(ctx.before[0]);
  const std::string b2 = b1.empty() ? std::string() : cleanToken(ctx.before[1]);
  const std::string a1 = cleanToken(ctx.after[0]);
  const std::string a2 = a1.empty() ? std::string() : cleanToken(ctx.after[1]);

  if (cleanedWord.size() <= MAX_PHRASE_TOKEN_BYTES) {
    if (!b1.empty() && !a1.empty()) pushUnique(out, b1 + " " + cleanedWord + " " + a1);
    if (!a1.empty() && !a2.empty()) pushUnique(out, cleanedWord + " " + a1 + " " + a2);
    if (!b2.empty() && !b1.empty()) pushUnique(out, b2 + " " + b1 + " " + cleanedWord);
    if (!a1.empty()) pushUnique(out, cleanedWord + " " + a1);
    if (!b1.empty()) pushUnique(out, b1 + " " + cleanedWord);
  }
  pushUnique(out, cleanedWord);
}

}  // namespace dictsmart
