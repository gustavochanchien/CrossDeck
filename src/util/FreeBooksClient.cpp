#include "FreeBooksClient.h"

#include "CompactSort.h"

#include <HalStorage.h>
#include <Logging.h>
#include <StreamingJsonParser.h>

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <memory>

#ifndef FREEBOOKS_HOST_TEST
#include <Arduino.h>
#include <Esp.h>
#include <Memory.h>
#include <OpdsFeedParser.h>
#include <SecureHttpClient.h>
#include <TlsTrust.h>

#include "network/HttpDownloader.h"
#include "network/WifiPowerSaveGuard.h"
#endif

namespace freebooks {

namespace {

constexpr size_t kMaxResultsPerSource = 16;
constexpr size_t kZipEocdMinBytes = 22U;
constexpr size_t kZipMaxCommentBytes = 65535U;
constexpr size_t kZipTailChunkBytes = 1024U;
constexpr size_t kMaxPartialMetaBytes = 1024U;

constexpr TopicSpec kCuratedTopics[] = {
    // Curated collections
    {"Essential Classics", "Harvard Classics & canonical literature", CategoryGroup::CURATED, "harvard classics",
     "classics"},
    {"Best Books Ever", "Most-read public-domain masterpieces", CategoryGroup::CURATED, "best books ever", "classic"},
    {"Short Stories", "Anthologies, tales & quick reads", CategoryGroup::CURATED, "short stories", "short stories"},
    {"Banned & Bold", "Historically challenged classic works", CategoryGroup::CURATED, "banned books",
     "classic literature"},
    // Fiction
    {"Science Fiction", "Wells, Verne, Shelley & early sci-fi", CategoryGroup::FICTION, "science fiction",
     "science fiction"},
    {"Fantasy & Myth", "Legends, fairy tales & mythic worlds", CategoryGroup::FICTION, "fantasy", "fantasy"},
    {"Mystery & Detective", "Sherlock Holmes, Poe & whodunits", CategoryGroup::FICTION, "detective", "detective"},
    {"Adventure & Sea", "Treasure islands, voyages & quests", CategoryGroup::FICTION, "adventure", "adventure"},
    {"Horror & Gothic", "Dracula, Lovecraft & ghost stories", CategoryGroup::FICTION, "horror", "horror"},
    {"Romance", "Austen, Bronte & romantic classics", CategoryGroup::FICTION, "romance", "romance"},
    {"Historical Fiction", "Epics & dramas set across eras", CategoryGroup::FICTION, "historical fiction",
     "historical fiction"},
    {"Humor & Satire", "Twain, Wilde, Swift & sharp wit", CategoryGroup::FICTION, "humor", "humor"},
    {"Children & Fables", "Alice, Aesop & timeless stories", CategoryGroup::FICTION, "children", "children"},
    // Non-Fiction
    {"Philosophy & Ethics", "Plato, Marcus Aurelius & thinkers", CategoryGroup::NON_FICTION, "philosophy",
     "philosophy"},
    {"History & Antiquity", "Ancient worlds, wars & chronicles", CategoryGroup::NON_FICTION, "history", "history"},
    {"Biography & Memoirs", "Lives, letters & autobiographies", CategoryGroup::NON_FICTION, "biography", "biography"},
    {"Science & Nature", "Darwin, physics, astronomy & biology", CategoryGroup::NON_FICTION, "science", "science"},
    {"Psychology & Mind", "Human behavior, thought & society", CategoryGroup::NON_FICTION, "psychology", "psychology"},
    {"Poetry & Drama", "Shakespeare, Homer & classic verse", CategoryGroup::NON_FICTION, "poetry", "poetry"},
    {"Travel & Exploration", "Expeditions, journals & geography", CategoryGroup::NON_FICTION, "travel", "travel"},
};

uint16_t readLE16(const uint8_t* p) {
  return static_cast<uint16_t>(p[0]) | (static_cast<uint16_t>(p[1]) << 8);
}

uint32_t readLE32(const uint8_t* p) {
  return static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8) | (static_cast<uint32_t>(p[2]) << 16) |
         (static_cast<uint32_t>(p[3]) << 24);
}

bool endsWithIgnoreCase(const std::string& s, const char* suffix) {
  const size_t slen = std::strlen(suffix);
  if (s.size() < slen) return false;
  const size_t off = s.size() - slen;
  for (size_t i = 0; i < slen; ++i) {
    char a = s[off + i];
    char b = suffix[i];
    if (a >= 'A' && a <= 'Z') a = static_cast<char>(a + 32);
    if (b >= 'A' && b <= 'Z') b = static_cast<char>(b + 32);
    if (a != b) return false;
  }
  return true;
}

bool containsIgnoreCase(const std::string& haystack, const char* needle) {
  const size_t nlen = std::strlen(needle);
  if (nlen == 0) return true;
  if (haystack.size() < nlen) return false;
  for (size_t i = 0; i + nlen <= haystack.size(); ++i) {
    bool match = true;
    for (size_t j = 0; j < nlen; ++j) {
      char a = haystack[i + j];
      char b = needle[j];
      if (a >= 'A' && a <= 'Z') a = static_cast<char>(a + 32);
      if (b >= 'A' && b <= 'Z') b = static_cast<char>(b + 32);
      if (a != b) {
        match = false;
        break;
      }
    }
    if (match) return true;
  }
  return false;
}

bool startsWithIgnoreCase(const std::string& s, const char* prefix) {
  const size_t plen = std::strlen(prefix);
  if (s.size() < plen) return false;
  for (size_t i = 0; i < plen; ++i) {
    char a = s[i];
    char b = prefix[i];
    if (a >= 'A' && a <= 'Z') a = static_cast<char>(a + 32);
    if (b >= 'A' && b <= 'Z') b = static_cast<char>(b + 32);
    if (a != b) return false;
  }
  return true;
}

uint16_t parseYearFromString(const char* val, size_t len) {
  int year = 0;
  int digits = 0;
  for (size_t i = 0; i < len; ++i) {
    if (val[i] >= '0' && val[i] <= '9') {
      year = year * 10 + (val[i] - '0');
      digits++;
      if (digits == 4) break;
    } else if (digits > 0) {
      break;
    }
  }
  if (digits == 4 && year >= 1000 && year <= 2999) {
    return static_cast<uint16_t>(year);
  }
  return 0;
}

uint64_t parseU64(const char* val, size_t len) {
  uint64_t out = 0;
  for (size_t i = 0; i < len; ++i) {
    if (val[i] < '0' || val[i] > '9') break;
    const uint64_t d = static_cast<uint64_t>(val[i] - '0');
    if (out > (UINT64_MAX - d) / 10ULL) return UINT64_MAX;
    out = out * 10ULL + d;
  }
  return out;
}

bool parseStrictU64(const char* p, const char* end, uint64_t& out) {
  if (!p || p >= end) return false;
  uint64_t v = 0;
  for (const char* cur = p; cur < end; ++cur) {
    if (*cur < '0' || *cur > '9') return false;
    const uint64_t d = static_cast<uint64_t>(*cur - '0');
    if (v > (UINT64_MAX - d) / 10ULL) return false;
    v = v * 10ULL + d;
  }
  out = v;
  return true;
}

std::string trimWhitespace(const std::string& s) {
  size_t b = 0;
  while (b < s.size() && std::isspace(static_cast<unsigned char>(s[b]))) ++b;
  size_t e = s.size();
  while (e > b && std::isspace(static_cast<unsigned char>(s[e - 1]))) --e;
  return s.substr(b, e - b);
}

std::string lowercaseAscii(const std::string& s) {
  std::string out;
  out.reserve(s.size());
  for (unsigned char c : s) {
    if (c >= 'A' && c <= 'Z') {
      out.push_back(static_cast<char>(c + 32));
    } else {
      out.push_back(static_cast<char>(c));
    }
  }
  return out;
}

bool isWikisourceMetaNamespace(const std::string& title) {
  static constexpr const char* kSkippedPrefixes[] = {
      "Author:", "Portal:", "Index:", "Page:", "Category:", "Wikisource:", "Template:", "Help:", "File:",
  };
  for (const char* p : kSkippedPrefixes) {
    if (startsWithIgnoreCase(title, p)) return true;
  }
  return false;
}

// ---------------------------------------------------------------------------
// SAX parser 1: Gutendex (/books/)
// ---------------------------------------------------------------------------
class GutendexSax {
 public:
  GutendexSax(SearchResponse& out, size_t maxResults)
      : out_(out),
        maxResults_(std::max<size_t>(1, std::min<size_t>(maxResults, kMaxResultsPerSource))),
        parser_(new (std::nothrow) StreamingJsonParser(
            JsonCallbacks{this, onKey, onString, onNumber, onBool, onNull, onObjStart, onObjEnd, onArrStart,
                          onArrEnd, onStringPrefix})) {}

  bool valid() const { return parser_ != nullptr; }
  bool hasError() const { return !parser_ || parser_->hasError(); }
  void feed(const char* data, size_t len) {
    if (parser_) parser_->feed(data, len);
  }
  bool ok() const { return sawRoot_ && sawResultsArray_ && !hasError(); }

 private:
  enum class Scope : uint8_t {
    ROOT,
    RESULTS_ARR,
    BOOK_OBJ,
    AUTHORS_ARR,
    AUTHOR_OBJ,
    SUBJECTS_ARR,
    BOOKSHELVES_ARR,
    LANGS_ARR,
    FORMATS_OBJ,
    SKIP,
  };

  SearchResponse& out_;
  size_t maxResults_;
  std::unique_ptr<StreamingJsonParser> parser_;
  std::vector<Scope> stack_;
  std::string pendingKey_;
  bool sawRoot_ = false;
  bool sawResultsArray_ = false;

  BookSummary cur_;
  bool curCopyright_ = false;
  bool curHasCopyright_ = false;
  std::string curBookshelf_;

  Scope topScope() const { return stack_.empty() ? Scope::ROOT : stack_.back(); }

  void resetCur() {
    cur_ = BookSummary{};
    cur_.source = Source::GUTENBERG;
    curCopyright_ = false;
    curHasCopyright_ = false;
    curBookshelf_.clear();
  }

  void commitCur() {
    if (out_.books.size() >= maxResults_) return;
    if (curHasCopyright_ && curCopyright_) return;  // Public-domain books only
    if (cur_.title.empty() || !isSafeGutenbergId(cur_.id)) return;
    if (!isSafeHttpsUrl(cur_.epubUrl)) return;
    if (cur_.subject.empty() && !curBookshelf_.empty()) {
      cur_.subject = curBookshelf_;
    }
    if (cur_.epubNoImagesUrl.empty()) {
      cur_.epubNoImagesUrl = buildGutenbergNoImagesUrl(cur_.id);
    }
    out_.books.push_back(std::move(cur_));
  }

  static void onKey(void* ctx, const char* key, size_t len) {
    static_cast<GutendexSax*>(ctx)->pendingKey_.assign(key, len);
  }

  static void onString(void* ctx, const char* val, size_t len) {
    auto* s = static_cast<GutendexSax*>(ctx);
    const Scope sc = s->topScope();
    if (sc == Scope::ROOT) {
      if (s->pendingKey_ == "next" && len > 0) {
        std::string nextUrl(val, std::min<size_t>(len, 512));
        if (isSafeHttpsUrl(nextUrl)) {
          s->out_.hasNextPage = true;
          s->out_.nextPageUrl = std::move(nextUrl);
        }
      }
    } else if (sc == Scope::BOOK_OBJ) {
      if (s->pendingKey_ == "title" && len > 0) {
        s->cur_.title.assign(val, std::min<size_t>(len, 140));
      }
    } else if (sc == Scope::AUTHOR_OBJ) {
      if (s->pendingKey_ == "name" && s->cur_.author.empty() && len > 0) {
        s->cur_.author = normalizeAuthorName(std::string(val, std::min<size_t>(len, 100)));
      }
    } else if (sc == Scope::SUBJECTS_ARR) {
      if (s->cur_.subject.empty() && len > 0) {
        s->cur_.subject.assign(val, std::min<size_t>(len, 120));
      }
    } else if (sc == Scope::BOOKSHELVES_ARR) {
      if (s->curBookshelf_.empty() && len > 0) {
        std::string shelf(val, std::min<size_t>(len, 100));
        if (startsWithIgnoreCase(shelf, "Category: ")) {
          shelf.erase(0, 10);
        } else if (startsWithIgnoreCase(shelf, "Browsing: ")) {
          shelf.erase(0, 10);
        }
        s->curBookshelf_ = std::move(shelf);
      }
    } else if (sc == Scope::LANGS_ARR) {
      if (s->cur_.language.empty() && len > 0) {
        s->cur_.language.assign(val, std::min<size_t>(len, 12));
      }
    } else if (sc == Scope::FORMATS_OBJ) {
      if (startsWithIgnoreCase(s->pendingKey_, "application/epub+zip") && len > 0) {
        const std::string rawUrl(val, std::min<size_t>(len, 384));
        const std::string upgraded = upgradeGutenbergHttpToHttps(rawUrl);
        if (isSafeHttpsUrl(upgraded)) {
          if (containsIgnoreCase(upgraded, "noimages")) {
            s->cur_.epubNoImagesUrl = upgraded;
            if (s->cur_.epubUrl.empty()) s->cur_.epubUrl = upgraded;
          } else {
            s->cur_.epubUrl = upgraded;
          }
        }
      }
    }
    s->pendingKey_.clear();
  }

  static void onNumber(void* ctx, const char* val, size_t len) {
    auto* s = static_cast<GutendexSax*>(ctx);
    const Scope sc = s->topScope();
    if (sc == Scope::ROOT && s->pendingKey_ == "count") {
      s->out_.totalEstimate = static_cast<int>(std::min<uint64_t>(parseU64(val, len), 2000000000ULL));
    } else if (sc == Scope::BOOK_OBJ) {
      if (s->pendingKey_ == "id") {
        s->cur_.id.assign(val, std::min<size_t>(len, 12));
      } else if (s->pendingKey_ == "download_count") {
        s->cur_.downloads = static_cast<uint32_t>(std::min<uint64_t>(parseU64(val, len), UINT32_MAX));
      }
    }
    s->pendingKey_.clear();
  }

  static void onBool(void* ctx, bool val) {
    auto* s = static_cast<GutendexSax*>(ctx);
    if (s->topScope() == Scope::BOOK_OBJ && s->pendingKey_ == "copyright") {
      s->curHasCopyright_ = true;
      s->curCopyright_ = val;
    }
    s->pendingKey_.clear();
  }

  static void onNull(void* ctx) { static_cast<GutendexSax*>(ctx)->pendingKey_.clear(); }
  static void onStringPrefix(void* ctx, const char*, size_t) { static_cast<GutendexSax*>(ctx)->pendingKey_.clear(); }

  static void onObjStart(void* ctx) {
    auto* s = static_cast<GutendexSax*>(ctx);
    if (s->stack_.empty()) {
      s->sawRoot_ = true;
      s->stack_.push_back(Scope::ROOT);
    } else {
      const Scope parent = s->topScope();
      if (parent == Scope::RESULTS_ARR) {
        s->resetCur();
        s->stack_.push_back(Scope::BOOK_OBJ);
      } else if (parent == Scope::AUTHORS_ARR) {
        s->stack_.push_back(Scope::AUTHOR_OBJ);
      } else if (parent == Scope::BOOK_OBJ && s->pendingKey_ == "formats") {
        s->stack_.push_back(Scope::FORMATS_OBJ);
      } else {
        s->stack_.push_back(Scope::SKIP);
      }
    }
    s->pendingKey_.clear();
  }

  static void onObjEnd(void* ctx) {
    auto* s = static_cast<GutendexSax*>(ctx);
    if (!s->stack_.empty()) {
      const Scope ended = s->stack_.back();
      s->stack_.pop_back();
      if (ended == Scope::BOOK_OBJ) {
        s->commitCur();
      }
    }
    s->pendingKey_.clear();
  }

  static void onArrStart(void* ctx) {
    auto* s = static_cast<GutendexSax*>(ctx);
    const Scope parent = s->topScope();
    if (parent == Scope::ROOT && s->pendingKey_ == "results") {
      s->sawResultsArray_ = true;
      s->stack_.push_back(Scope::RESULTS_ARR);
    } else if (parent == Scope::BOOK_OBJ && s->pendingKey_ == "authors") {
      s->stack_.push_back(Scope::AUTHORS_ARR);
    } else if (parent == Scope::BOOK_OBJ && s->pendingKey_ == "subjects") {
      s->stack_.push_back(Scope::SUBJECTS_ARR);
    } else if (parent == Scope::BOOK_OBJ && s->pendingKey_ == "bookshelves") {
      s->stack_.push_back(Scope::BOOKSHELVES_ARR);
    } else if (parent == Scope::BOOK_OBJ && s->pendingKey_ == "languages") {
      s->stack_.push_back(Scope::LANGS_ARR);
    } else {
      s->stack_.push_back(Scope::SKIP);
    }
    s->pendingKey_.clear();
  }

  static void onArrEnd(void* ctx) {
    auto* s = static_cast<GutendexSax*>(ctx);
    if (!s->stack_.empty()) s->stack_.pop_back();
    s->pendingKey_.clear();
  }
};

// ---------------------------------------------------------------------------
// SAX parser 2: Internet Archive advancedsearch.php
// ---------------------------------------------------------------------------
class ArchiveSearchSax {
 public:
  ArchiveSearchSax(SearchResponse& out, size_t maxResults)
      : out_(out),
        maxResults_(std::max<size_t>(1, std::min<size_t>(maxResults, kMaxResultsPerSource))),
        parser_(new (std::nothrow) StreamingJsonParser(
            JsonCallbacks{this, onKey, onString, onNumber, onBool, onNull, onObjStart, onObjEnd, onArrStart,
                          onArrEnd, onStringPrefix})) {}

  bool valid() const { return parser_ != nullptr; }
  bool hasError() const { return !parser_ || parser_->hasError(); }
  void feed(const char* data, size_t len) {
    if (parser_) parser_->feed(data, len);
  }
  bool ok() const { return sawResponse_ && sawDocs_ && !hasError(); }

 private:
  enum class Scope : uint8_t {
    ROOT,
    RESPONSE_OBJ,
    DOCS_ARR,
    DOC_OBJ,
    TITLE_ARR,
    CREATOR_ARR,
    SUBJECT_ARR,
    LANG_ARR,
    SKIP,
  };

  SearchResponse& out_;
  size_t maxResults_;
  std::unique_ptr<StreamingJsonParser> parser_;
  std::vector<Scope> stack_;
  std::string pendingKey_;
  bool sawResponse_ = false;
  bool sawDocs_ = false;
  int startOffset_ = 0;

  BookSummary cur_;

  Scope topScope() const { return stack_.empty() ? Scope::ROOT : stack_.back(); }

  void resetCur() {
    cur_ = BookSummary{};
    cur_.source = Source::ARCHIVE;
  }

  void commitCur() {
    if (out_.books.size() >= maxResults_) return;
    if (!isSafeArchiveIdentifier(cur_.id) || cur_.title.empty()) return;
    cur_.epubUrl = buildArchiveDownloadUrl(cur_.id, cur_.id + ".epub");
    if (cur_.language.empty()) cur_.language = "en";
    out_.books.push_back(std::move(cur_));
  }

  static void onKey(void* ctx, const char* key, size_t len) {
    static_cast<ArchiveSearchSax*>(ctx)->pendingKey_.assign(key, len);
  }

  static void onString(void* ctx, const char* val, size_t len) {
    auto* s = static_cast<ArchiveSearchSax*>(ctx);
    const Scope sc = s->topScope();
    if (sc == Scope::DOC_OBJ) {
      if (s->pendingKey_ == "identifier") {
        s->cur_.id.assign(val, std::min<size_t>(len, 120));
      } else if (s->pendingKey_ == "title" && s->cur_.title.empty() && len > 0) {
        s->cur_.title.assign(val, std::min<size_t>(len, 140));
      } else if (s->pendingKey_ == "creator" && s->cur_.author.empty() && len > 0) {
        s->cur_.author = normalizeAuthorName(std::string(val, std::min<size_t>(len, 100)));
      } else if (s->pendingKey_ == "year" && s->cur_.year == 0) {
        s->cur_.year = parseYearFromString(val, len);
      } else if (s->pendingKey_ == "language" && s->cur_.language.empty() && len > 0) {
        s->cur_.language.assign(val, std::min<size_t>(len, 16));
      } else if (s->pendingKey_ == "subject" && s->cur_.subject.empty() && len > 0) {
        s->cur_.subject.assign(val, std::min<size_t>(len, 120));
      }
    } else if (sc == Scope::TITLE_ARR) {
      if (s->cur_.title.empty() && len > 0) {
        s->cur_.title.assign(val, std::min<size_t>(len, 140));
      }
    } else if (sc == Scope::CREATOR_ARR) {
      if (s->cur_.author.empty() && len > 0) {
        s->cur_.author = normalizeAuthorName(std::string(val, std::min<size_t>(len, 100)));
      }
    } else if (sc == Scope::SUBJECT_ARR) {
      if (s->cur_.subject.empty() && len > 0) {
        s->cur_.subject.assign(val, std::min<size_t>(len, 120));
      }
    } else if (sc == Scope::LANG_ARR) {
      if (s->cur_.language.empty() && len > 0) {
        s->cur_.language.assign(val, std::min<size_t>(len, 16));
      }
    }
    s->pendingKey_.clear();
  }

  static void onNumber(void* ctx, const char* val, size_t len) {
    auto* s = static_cast<ArchiveSearchSax*>(ctx);
    const Scope sc = s->topScope();
    if (sc == Scope::RESPONSE_OBJ) {
      if (s->pendingKey_ == "numFound") {
        s->out_.totalEstimate = static_cast<int>(std::min<uint64_t>(parseU64(val, len), 2000000000ULL));
      } else if (s->pendingKey_ == "start") {
        s->startOffset_ = static_cast<int>(std::min<uint64_t>(parseU64(val, len), 2000000000ULL));
      }
    } else if (sc == Scope::DOC_OBJ) {
      if (s->pendingKey_ == "year" && s->cur_.year == 0) {
        s->cur_.year = parseYearFromString(val, len);
      } else if (s->pendingKey_ == "downloads") {
        s->cur_.downloads = static_cast<uint32_t>(std::min<uint64_t>(parseU64(val, len), UINT32_MAX));
      }
    }
    s->pendingKey_.clear();
  }

  static void onBool(void* ctx, bool) { static_cast<ArchiveSearchSax*>(ctx)->pendingKey_.clear(); }
  static void onNull(void* ctx) { static_cast<ArchiveSearchSax*>(ctx)->pendingKey_.clear(); }
  static void onStringPrefix(void* ctx, const char*, size_t) {
    static_cast<ArchiveSearchSax*>(ctx)->pendingKey_.clear();
  }

  static void onObjStart(void* ctx) {
    auto* s = static_cast<ArchiveSearchSax*>(ctx);
    if (s->stack_.empty()) {
      s->stack_.push_back(Scope::ROOT);
    } else {
      const Scope parent = s->topScope();
      if (parent == Scope::ROOT && s->pendingKey_ == "response") {
        s->sawResponse_ = true;
        s->stack_.push_back(Scope::RESPONSE_OBJ);
      } else if (parent == Scope::DOCS_ARR) {
        s->resetCur();
        s->stack_.push_back(Scope::DOC_OBJ);
      } else {
        s->stack_.push_back(Scope::SKIP);
      }
    }
    s->pendingKey_.clear();
  }

  static void onObjEnd(void* ctx) {
    auto* s = static_cast<ArchiveSearchSax*>(ctx);
    if (!s->stack_.empty()) {
      const Scope ended = s->stack_.back();
      s->stack_.pop_back();
      if (ended == Scope::DOC_OBJ) {
        s->commitCur();
      } else if (ended == Scope::RESPONSE_OBJ) {
        s->out_.hasNextPage = (s->startOffset_ + static_cast<int>(s->out_.books.size()) < s->out_.totalEstimate);
      }
    }
    s->pendingKey_.clear();
  }

  static void onArrStart(void* ctx) {
    auto* s = static_cast<ArchiveSearchSax*>(ctx);
    const Scope parent = s->topScope();
    if (parent == Scope::RESPONSE_OBJ && s->pendingKey_ == "docs") {
      s->sawDocs_ = true;
      s->stack_.push_back(Scope::DOCS_ARR);
    } else if (parent == Scope::DOC_OBJ && s->pendingKey_ == "title") {
      s->stack_.push_back(Scope::TITLE_ARR);
    } else if (parent == Scope::DOC_OBJ && s->pendingKey_ == "creator") {
      s->stack_.push_back(Scope::CREATOR_ARR);
    } else if (parent == Scope::DOC_OBJ && s->pendingKey_ == "subject") {
      s->stack_.push_back(Scope::SUBJECT_ARR);
    } else if (parent == Scope::DOC_OBJ && s->pendingKey_ == "language") {
      s->stack_.push_back(Scope::LANG_ARR);
    } else {
      s->stack_.push_back(Scope::SKIP);
    }
    s->pendingKey_.clear();
  }

  static void onArrEnd(void* ctx) {
    auto* s = static_cast<ArchiveSearchSax*>(ctx);
    if (!s->stack_.empty()) s->stack_.pop_back();
    s->pendingKey_.clear();
  }
};

// ---------------------------------------------------------------------------
// SAX parser 3: Internet Archive /metadata/<id>/files
// ---------------------------------------------------------------------------
class ArchiveFilesSax {
 public:
  ArchiveFilesSax(const std::string& identifier, std::string& outUrl, uint64_t& outSize)
      : id_(identifier),
        outUrl_(outUrl),
        outSize_(outSize),
        parser_(new (std::nothrow) StreamingJsonParser(
            JsonCallbacks{this, onKey, onString, onNumber, onBool, onNull, onObjStart, onObjEnd, onArrStart,
                          onArrEnd, onStringPrefix})) {}

  bool valid() const { return parser_ != nullptr; }
  bool hasError() const { return !parser_ || parser_->hasError(); }
  void feed(const char* data, size_t len) {
    if (parser_) parser_->feed(data, len);
  }
  bool ok() const { return sawResultArr_ && !hasError() && !bestName_.empty(); }

 private:
  enum class Scope : uint8_t { ROOT, RESULT_ARR, FILE_OBJ, SKIP };

  const std::string& id_;
  std::string& outUrl_;
  uint64_t& outSize_;
  std::unique_ptr<StreamingJsonParser> parser_;
  std::vector<Scope> stack_;
  std::string pendingKey_;
  bool sawResultArr_ = false;

  std::string curName_;
  std::string curFormat_;
  uint64_t curSize_ = 0;
  bool curPrivate_ = false;

  int bestRank_ = -1;
  std::string bestName_;
  uint64_t bestSize_ = 0;

  Scope topScope() const { return stack_.empty() ? Scope::ROOT : stack_.back(); }

  void resetCur() {
    curName_.clear();
    curFormat_.clear();
    curSize_ = 0;
    curPrivate_ = false;
  }

  void commitCur() {
    if (curPrivate_) return;
    if (!isSafeArchiveFilename(curName_)) return;
    if (!endsWithIgnoreCase(curName_, ".epub")) return;
    if (containsIgnoreCase(curName_, "encrypted") || containsIgnoreCase(curName_, ".lcp") ||
        containsIgnoreCase(curFormat_, "encrypted") || containsIgnoreCase(curFormat_, "lcp")) {
      return;
    }

    int rank = 1;
    if (containsIgnoreCase(curFormat_, "epub")) rank = 2;
    if (curName_ == id_ + ".epub") {
      rank = 4;
    } else if (curName_.find('/') == std::string::npos && !containsIgnoreCase(curName_, "_images")) {
      rank = std::max(rank, 3);
    }

    if (rank > bestRank_) {
      bestRank_ = rank;
      bestName_ = curName_;
      bestSize_ = curSize_;
      outUrl_ = buildArchiveDownloadUrl(id_, bestName_);
      outSize_ = bestSize_;
    }
  }

  static void onKey(void* ctx, const char* key, size_t len) {
    static_cast<ArchiveFilesSax*>(ctx)->pendingKey_.assign(key, len);
  }

  static void onString(void* ctx, const char* val, size_t len) {
    auto* s = static_cast<ArchiveFilesSax*>(ctx);
    if (s->topScope() == Scope::FILE_OBJ) {
      if (s->pendingKey_ == "name") {
        s->curName_.assign(val, std::min<size_t>(len, 192));
      } else if (s->pendingKey_ == "format") {
        s->curFormat_.assign(val, std::min<size_t>(len, 48));
      } else if (s->pendingKey_ == "size") {
        s->curSize_ = parseU64(val, len);
      } else if (s->pendingKey_ == "private") {
        if (len == 4 && (val[0] == 't' || val[0] == 'T')) s->curPrivate_ = true;
      }
    }
    s->pendingKey_.clear();
  }

  static void onNumber(void* ctx, const char* val, size_t len) {
    auto* s = static_cast<ArchiveFilesSax*>(ctx);
    if (s->topScope() == Scope::FILE_OBJ && s->pendingKey_ == "size") {
      s->curSize_ = parseU64(val, len);
    }
    s->pendingKey_.clear();
  }

  static void onBool(void* ctx, bool val) {
    auto* s = static_cast<ArchiveFilesSax*>(ctx);
    if (s->topScope() == Scope::FILE_OBJ && s->pendingKey_ == "private" && val) {
      s->curPrivate_ = true;
    }
    s->pendingKey_.clear();
  }

  static void onNull(void* ctx) { static_cast<ArchiveFilesSax*>(ctx)->pendingKey_.clear(); }
  static void onStringPrefix(void* ctx, const char*, size_t) {
    static_cast<ArchiveFilesSax*>(ctx)->pendingKey_.clear();
  }

  static void onObjStart(void* ctx) {
    auto* s = static_cast<ArchiveFilesSax*>(ctx);
    if (s->stack_.empty()) {
      s->stack_.push_back(Scope::ROOT);
    } else if (s->topScope() == Scope::RESULT_ARR) {
      s->resetCur();
      s->stack_.push_back(Scope::FILE_OBJ);
    } else {
      s->stack_.push_back(Scope::SKIP);
    }
    s->pendingKey_.clear();
  }

  static void onObjEnd(void* ctx) {
    auto* s = static_cast<ArchiveFilesSax*>(ctx);
    if (!s->stack_.empty()) {
      const Scope ended = s->stack_.back();
      s->stack_.pop_back();
      if (ended == Scope::FILE_OBJ) s->commitCur();
    }
    s->pendingKey_.clear();
  }

  static void onArrStart(void* ctx) {
    auto* s = static_cast<ArchiveFilesSax*>(ctx);
    if (s->topScope() == Scope::ROOT && s->pendingKey_ == "result") {
      s->sawResultArr_ = true;
      s->stack_.push_back(Scope::RESULT_ARR);
    } else {
      s->stack_.push_back(Scope::SKIP);
    }
    s->pendingKey_.clear();
  }

  static void onArrEnd(void* ctx) {
    auto* s = static_cast<ArchiveFilesSax*>(ctx);
    if (!s->stack_.empty()) s->stack_.pop_back();
    s->pendingKey_.clear();
  }
};

// ---------------------------------------------------------------------------
// SAX parser 4: Wikisource MediaWiki query (list=search & list=categorymembers)
// ---------------------------------------------------------------------------
class WikisourceSax {
 public:
  WikisourceSax(SearchResponse& out, size_t maxResults)
      : out_(out),
        maxResults_(std::max<size_t>(1, std::min<size_t>(maxResults, kMaxResultsPerSource))),
        parser_(new (std::nothrow) StreamingJsonParser(
            JsonCallbacks{this, onKey, onString, onNumber, onBool, onNull, onObjStart, onObjEnd, onArrStart,
                          onArrEnd, onStringPrefix})) {}

  bool valid() const { return parser_ != nullptr; }
  bool hasError() const { return !parser_ || parser_->hasError(); }
  void feed(const char* data, size_t len) {
    if (parser_) parser_->feed(data, len);
  }
  bool ok() const { return sawQuery_ && !hasError(); }

  void finalize() {
    compact::stableSort(out_.books.begin(), out_.books.end(), [](const BookSummary& a, const BookSummary& b) {
      const bool aSub = a.title.find('/') != std::string::npos;
      const bool bSub = b.title.find('/') != std::string::npos;
      return (!aSub && bSub);
    });
    if (out_.books.size() > maxResults_) {
      out_.books.resize(maxResults_);
    }
  }

 private:
  enum class Scope : uint8_t {
    ROOT,
    CONTINUE_OBJ,
    QUERY_OBJ,
    SEARCHINFO_OBJ,
    ITEMS_ARR,
    ITEM_OBJ,
    SKIP,
  };

  SearchResponse& out_;
  size_t maxResults_;
  std::unique_ptr<StreamingJsonParser> parser_;
  std::vector<Scope> stack_;
  std::string pendingKey_;
  bool sawQuery_ = false;

  BookSummary cur_;
  int curNs_ = 0;

  Scope topScope() const { return stack_.empty() ? Scope::ROOT : stack_.back(); }

  void resetCur() {
    cur_ = BookSummary{};
    cur_.source = Source::WIKISOURCE;
    cur_.language = "en";
    curNs_ = 0;
  }

  void commitCur() {
    if (out_.books.size() >= maxResults_ * 2) return;
    if (curNs_ != 0 || cur_.title.empty() || isWikisourceMetaNamespace(cur_.title)) return;
    const std::string epubUrl = buildWikisourceEpubUrl(cur_.title, "en");
    if (!isSafeHttpsUrl(epubUrl)) return;
    if (cur_.id.empty()) cur_.id = cur_.title;
    cur_.epubUrl = epubUrl;
    out_.books.push_back(std::move(cur_));
  }

  static void onKey(void* ctx, const char* key, size_t len) {
    static_cast<WikisourceSax*>(ctx)->pendingKey_.assign(key, len);
  }

  static void onString(void* ctx, const char* val, size_t len) {
    auto* s = static_cast<WikisourceSax*>(ctx);
    const Scope sc = s->topScope();
    if (sc == Scope::ITEM_OBJ) {
      if (s->pendingKey_ == "title" && len > 0) {
        s->cur_.title.assign(val, std::min<size_t>(len, 140));
      } else if (s->pendingKey_ == "snippet" && len > 0) {
        s->cur_.subject = stripHtmlTags(std::string(val, std::min<size_t>(len, 240)), 140);
      }
    } else if (sc == Scope::CONTINUE_OBJ && (s->pendingKey_ == "sroffset" || s->pendingKey_ == "cmcontinue")) {
      if (len > 0) s->out_.hasNextPage = true;
    }
    s->pendingKey_.clear();
  }

  static void onNumber(void* ctx, const char* val, size_t len) {
    auto* s = static_cast<WikisourceSax*>(ctx);
    const Scope sc = s->topScope();
    if (sc == Scope::SEARCHINFO_OBJ && s->pendingKey_ == "totalhits") {
      s->out_.totalEstimate = static_cast<int>(std::min<uint64_t>(parseU64(val, len), 2000000000ULL));
    } else if (sc == Scope::CONTINUE_OBJ && s->pendingKey_ == "sroffset") {
      s->out_.hasNextPage = true;
    } else if (sc == Scope::ITEM_OBJ) {
      if (s->pendingKey_ == "ns") {
        s->curNs_ = static_cast<int>(parseU64(val, len));
      } else if (s->pendingKey_ == "pageid") {
        s->cur_.id.assign(val, std::min<size_t>(len, 16));
      }
    }
    s->pendingKey_.clear();
  }

  static void onBool(void* ctx, bool) { static_cast<WikisourceSax*>(ctx)->pendingKey_.clear(); }
  static void onNull(void* ctx) { static_cast<WikisourceSax*>(ctx)->pendingKey_.clear(); }
  static void onStringPrefix(void* ctx, const char*, size_t) { static_cast<WikisourceSax*>(ctx)->pendingKey_.clear(); }

  static void onObjStart(void* ctx) {
    auto* s = static_cast<WikisourceSax*>(ctx);
    if (s->stack_.empty()) {
      s->stack_.push_back(Scope::ROOT);
    } else {
      const Scope parent = s->topScope();
      if (parent == Scope::ROOT && s->pendingKey_ == "query") {
        s->sawQuery_ = true;
        s->stack_.push_back(Scope::QUERY_OBJ);
      } else if (parent == Scope::ROOT && s->pendingKey_ == "continue") {
        s->stack_.push_back(Scope::CONTINUE_OBJ);
      } else if (parent == Scope::QUERY_OBJ && s->pendingKey_ == "searchinfo") {
        s->stack_.push_back(Scope::SEARCHINFO_OBJ);
      } else if (parent == Scope::ITEMS_ARR) {
        s->resetCur();
        s->stack_.push_back(Scope::ITEM_OBJ);
      } else {
        s->stack_.push_back(Scope::SKIP);
      }
    }
    s->pendingKey_.clear();
  }

  static void onObjEnd(void* ctx) {
    auto* s = static_cast<WikisourceSax*>(ctx);
    if (!s->stack_.empty()) {
      const Scope ended = s->stack_.back();
      s->stack_.pop_back();
      if (ended == Scope::ITEM_OBJ) s->commitCur();
    }
    s->pendingKey_.clear();
  }

  static void onArrStart(void* ctx) {
    auto* s = static_cast<WikisourceSax*>(ctx);
    const Scope parent = s->topScope();
    if (parent == Scope::QUERY_OBJ && (s->pendingKey_ == "search" || s->pendingKey_ == "categorymembers")) {
      s->stack_.push_back(Scope::ITEMS_ARR);
    } else {
      s->stack_.push_back(Scope::SKIP);
    }
    s->pendingKey_.clear();
  }

  static void onArrEnd(void* ctx) {
    auto* s = static_cast<WikisourceSax*>(ctx);
    if (!s->stack_.empty()) s->stack_.pop_back();
    s->pendingKey_.clear();
  }
};

}  // namespace

// ---------------------------------------------------------------------------
// Pure helpers
// ---------------------------------------------------------------------------

const char* sourceName(Source src) {
  switch (src) {
    case Source::ALL:
      return "All Sources";
    case Source::GUTENBERG:
      return "Project Gutenberg";
    case Source::ARCHIVE:
      return "Internet Archive";
    case Source::WIKISOURCE:
      return "Wikisource";
    case Source::STANDARD_EBOOKS:
      return "Standard Ebooks";
    default:
      return "All Sources";
  }
}

const char* sourceShortTag(Source src) {
  switch (src) {
    case Source::ALL:
      return "ALL";
    case Source::GUTENBERG:
      return "GUT";
    case Source::ARCHIVE:
      return "ARC";
    case Source::WIKISOURCE:
      return "WIKI";
    case Source::STANDARD_EBOOKS:
      return "SE";
    default:
      return "BOOK";
  }
}

const char* sourceKey(Source src) {
  switch (src) {
    case Source::ALL:
      return "all";
    case Source::GUTENBERG:
      return "gutenberg";
    case Source::ARCHIVE:
      return "archive";
    case Source::WIKISOURCE:
      return "wikisource";
    case Source::STANDARD_EBOOKS:
      return "standard_ebooks";
    default:
      return "all";
  }
}

Source parseSourceKey(const std::string& key) {
  if (key == "gutenberg") return Source::GUTENBERG;
  if (key == "archive") return Source::ARCHIVE;
  if (key == "wikisource") return Source::WIKISOURCE;
  if (key == "standard_ebooks") return Source::STANDARD_EBOOKS;
  return Source::ALL;
}

Source cycleSource(Source current, int delta) {
  const int n = static_cast<int>(Source::COUNT);
  int idx = static_cast<int>(current) + delta;
  while (idx < 0) idx += n;
  return static_cast<Source>(idx % n);
}

const TopicSpec* curatedTopics(size_t& outCount) {
  outCount = sizeof(kCuratedTopics) / sizeof(kCuratedTopics[0]);
  return kCuratedTopics;
}

const char* categoryGroupName(CategoryGroup group) {
  switch (group) {
    case CategoryGroup::ALL:
      return "All";
    case CategoryGroup::FICTION:
      return "Fiction";
    case CategoryGroup::NON_FICTION:
      return "Non-Fic";
    case CategoryGroup::CURATED:
      return "Curated";
    default:
      return "All";
  }
}

const char* popularChartTitle(PopularChart chart) {
  switch (chart) {
    case PopularChart::MOST_POPULAR:
      return "Most Popular Classics";
    case PopularChart::RECENTLY_ADDED:
      return "Recently Added";
    case PopularChart::ESSENTIAL_CANON:
      return "Essential Canon";
    case PopularChart::SHORT_READS:
      return "Short Stories & Tales";
    default:
      return "Most Popular Classics";
  }
}

const char* popularChartSubtitle(PopularChart chart) {
  switch (chart) {
    case PopularChart::MOST_POPULAR:
      return "All-time most downloaded public-domain EPUBs";
    case PopularChart::RECENTLY_ADDED:
      return "Newest digitized releases & fresh additions";
    case PopularChart::ESSENTIAL_CANON:
      return "Harvard Classics & foundational world literature";
    case PopularChart::SHORT_READS:
      return "Quick novellas, anthologies & short fiction";
    default:
      return "All-time most downloaded public-domain EPUBs";
  }
}

std::string urlEncode(const std::string& raw) {
  static constexpr char kHex[] = "0123456789ABCDEF";
  std::string out;
  out.reserve(raw.size() + 16);
  for (unsigned char c : raw) {
    if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '_' ||
        c == '.' || c == '~') {
      out.push_back(static_cast<char>(c));
    } else if (c == ' ') {
      out.append("%20");
    } else {
      out.push_back('%');
      out.push_back(kHex[(c >> 4) & 0xF]);
      out.push_back(kHex[c & 0xF]);
    }
  }
  return out;
}

std::string urlEncodePathPreserveSlashes(const std::string& raw) {
  static constexpr char kHex[] = "0123456789ABCDEF";
  std::string out;
  out.reserve(raw.size() + 16);
  for (unsigned char c : raw) {
    if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '_' ||
        c == '.' || c == '~' || c == '/') {
      out.push_back(static_cast<char>(c));
    } else {
      out.push_back('%');
      out.push_back(kHex[(c >> 4) & 0xF]);
      out.push_back(kHex[c & 0xF]);
    }
  }
  return out;
}

std::string sanitizePathComponent(const std::string& raw, size_t maxLen) {
  std::string out;
  out.reserve(std::min(raw.size(), maxLen));
  bool prevSpace = false;
  for (unsigned char c : raw) {
    if (out.size() >= maxLen) break;
    if (c < 0x20 || c >= 0x7F || c == '/' || c == '\\' || c == ':' || c == '*' || c == '?' || c == '"' || c == '<' ||
        c == '>' || c == '|') {
      if (!out.empty() && !prevSpace) {
        out.push_back(' ');
        prevSpace = true;
      }
      continue;
    }
    if (c == ' ') {
      if (!out.empty() && !prevSpace) {
        out.push_back(' ');
        prevSpace = true;
      }
      continue;
    }
    out.push_back(static_cast<char>(c));
    prevSpace = false;
  }
  while (!out.empty() && (out.front() == ' ' || out.front() == '.')) out.erase(out.begin());
  while (!out.empty() && (out.back() == ' ' || out.back() == '.')) out.pop_back();
  size_t pos = 0;
  while ((pos = out.find("..", pos)) != std::string::npos) {
    out.replace(pos, 2, "_");
  }
  if (out.empty()) return "Untitled";
  return out;
}

std::string normalizeAuthorName(const std::string& raw) {
  std::string s = trimWhitespace(raw);
  if (s.empty()) return {};

  const size_t lastComma = s.rfind(',');
  if (lastComma != std::string::npos) {
    const std::string tail = trimWhitespace(s.substr(lastComma + 1));
    bool looksLikeDates = !tail.empty();
    bool hasDigit = false;
    for (char c : tail) {
      if (c >= '0' && c <= '9') {
        hasDigit = true;
      } else if (c != '-' && c != ' ' && c != '.' && c != '?' && c != 'c' && c != 'b' && c != 'd') {
        looksLikeDates = false;
        break;
      }
    }
    if (looksLikeDates && hasDigit) {
      s = trimWhitespace(s.substr(0, lastComma));
    }
  }

  const size_t comma = s.find(',');
  if (comma != std::string::npos && s.find(',', comma + 1) == std::string::npos) {
    const std::string last = trimWhitespace(s.substr(0, comma));
    const std::string first = trimWhitespace(s.substr(comma + 1));
    if (!first.empty() && !last.empty() && first.size() <= 48 && last.size() <= 48) {
      return first + " " + last;
    }
  }
  return s;
}

std::string stripHtmlTags(const std::string& raw, size_t maxLen) {
  std::string out;
  out.reserve(std::min(raw.size(), maxLen));
  bool inTag = false;
  bool prevSpace = false;

  for (size_t i = 0; i < raw.size() && out.size() < maxLen; ++i) {
    const char c = raw[i];
    if (c == '<') {
      inTag = true;
      continue;
    }
    if (inTag) {
      if (c == '>') inTag = false;
      continue;
    }
    if (c == '&') {
      if (raw.compare(i, 5, "&amp;") == 0) {
        out.push_back('&');
        i += 4;
        prevSpace = false;
        continue;
      }
      if (raw.compare(i, 6, "&quot;") == 0) {
        out.push_back('"');
        i += 5;
        prevSpace = false;
        continue;
      }
      if (raw.compare(i, 6, "&#039;") == 0 || raw.compare(i, 6, "&apos;") == 0) {
        out.push_back('\'');
        i += 5;
        prevSpace = false;
        continue;
      }
      if (raw.compare(i, 4, "&lt;") == 0) {
        out.push_back('<');
        i += 3;
        prevSpace = false;
        continue;
      }
      if (raw.compare(i, 4, "&gt;") == 0) {
        out.push_back('>');
        i += 3;
        prevSpace = false;
        continue;
      }
      if (raw.compare(i, 6, "&nbsp;") == 0) {
        if (!out.empty() && !prevSpace) {
          out.push_back(' ');
          prevSpace = true;
        }
        i += 5;
        continue;
      }
    }
    if (std::isspace(static_cast<unsigned char>(c))) {
      if (!out.empty() && !prevSpace) {
        out.push_back(' ');
        prevSpace = true;
      }
      continue;
    }
    out.push_back(c);
    prevSpace = false;
  }
  while (!out.empty() && out.back() == ' ') out.pop_back();
  return out;
}

std::string escapeLuceneQuery(const std::string& raw) {
  std::string out;
  out.reserve(raw.size());
  bool prevSpace = false;
  for (unsigned char c : raw) {
    if (c < 0x20 || c >= 0x7F || c == '"' || c == '\\' || c == '+' || c == '-' || c == '&' || c == '|' || c == '!' ||
        c == '(' || c == ')' || c == '{' || c == '}' || c == '[' || c == ']' || c == '^' || c == '~' || c == '*' ||
        c == '?' || c == ':' || c == '/') {
      if (!out.empty() && !prevSpace) {
        out.push_back(' ');
        prevSpace = true;
      }
      continue;
    }
    if (c == ' ') {
      if (!out.empty() && !prevSpace) {
        out.push_back(' ');
        prevSpace = true;
      }
      continue;
    }
    out.push_back(static_cast<char>(c));
    prevSpace = false;
  }
  while (!out.empty() && out.back() == ' ') out.pop_back();
  return out;
}

std::string formatDownloadCount(uint32_t downloads) {
  char buf[24];
  if (downloads >= 1000000U) {
    std::snprintf(buf, sizeof(buf), "%.1fM", static_cast<double>(downloads) / 1000000.0);
  } else if (downloads >= 1000U) {
    std::snprintf(buf, sizeof(buf), "%.1fk", static_cast<double>(downloads) / 1000.0);
  } else {
    std::snprintf(buf, sizeof(buf), "%u", static_cast<unsigned>(downloads));
  }
  return buf;
}

std::string formatByteSize(uint64_t bytes) {
  char buf[24];
  if (bytes >= 1024ULL * 1024ULL * 1024ULL) {
    std::snprintf(buf, sizeof(buf), "%.1f GB", static_cast<double>(bytes) / (1024.0 * 1024.0 * 1024.0));
  } else if (bytes >= 1024ULL * 1024ULL) {
    std::snprintf(buf, sizeof(buf), "%.1f MB", static_cast<double>(bytes) / (1024.0 * 1024.0));
  } else if (bytes >= 1024ULL) {
    std::snprintf(buf, sizeof(buf), "%u KB", static_cast<unsigned>((bytes + 512ULL) / 1024ULL));
  } else {
    std::snprintf(buf, sizeof(buf), "%u B", static_cast<unsigned>(bytes));
  }
  return buf;
}

bool isSafeHttpsUrl(const std::string& url) {
  if (url.size() < 12 || url.size() > 512) return false;
  if (url.compare(0, 8, "https://") != 0) return false;
  for (size_t i = 8; i < url.size(); ++i) {
    const unsigned char c = static_cast<unsigned char>(url[i]);
    if (c <= 0x20 || c >= 0x7F || c == '\\') return false;
  }
  const size_t slashPos = url.find('/', 8);
  const size_t queryPos = url.find('?', 8);
  const size_t endHost = std::min(slashPos, queryPos);
  const std::string authority = url.substr(8, endHost == std::string::npos ? std::string::npos : endHost - 8);
  if (authority.empty() || authority.find('@') != std::string::npos) return false;
  const size_t colonPos = authority.find(':');
  const std::string host = (colonPos == std::string::npos) ? authority : authority.substr(0, colonPos);
  if (host.empty() || host.find('.') == std::string::npos) return false;
  if (host.front() == '.' || host.back() == '.') return false;
  return true;
}

bool isSafeGutenbergId(const std::string& id) {
  if (id.empty() || id.size() > 10) return false;
  for (char c : id) {
    if (c < '0' || c > '9') return false;
  }
  return true;
}

bool isSafeArchiveIdentifier(const std::string& id) {
  if (id.empty() || id.size() > 120 || id[0] == '.') return false;
  if (id.find("..") != std::string::npos) return false;
  for (unsigned char c : id) {
    if (!((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-' || c == '_' ||
          c == '.')) {
      return false;
    }
  }
  return true;
}

bool isSafeArchiveFilename(const std::string& name) {
  if (name.empty() || name.size() > 192 || name[0] == '.' || name[0] == '/') return false;
  if (name.find("..") != std::string::npos) return false;
  for (unsigned char c : name) {
    if (c < 0x20 || c >= 0x7F || c == '\\' || c == '?' || c == '#') return false;
  }
  return true;
}

bool isSafeHttpHeaderValue(const std::string& val) {
  if (val.empty() || val.size() > 160) return false;
  for (unsigned char c : val) {
    if (c < 0x20 || c >= 0x7F) return false;
  }
  return true;
}

bool isValidEpubHeader(const uint8_t* bytes, size_t len) {
  return bytes != nullptr && len >= 4 && bytes[0] == 'P' && bytes[1] == 'K' && bytes[2] == 0x03 && bytes[3] == 0x04;
}

std::string upgradeGutenbergHttpToHttps(const std::string& url) {
  if (startsWithIgnoreCase(url, "http://www.gutenberg.org/")) {
    return "https://www.gutenberg.org/" + url.substr(25);
  }
  if (startsWithIgnoreCase(url, "http://gutenberg.org/")) {
    return "https://www.gutenberg.org/" + url.substr(21);
  }
  return url;
}

bool parseContentRangeHeader(const std::string& value, uint64_t& outFirst, uint64_t& outLast, uint64_t& outTotal) {
  const std::string trimmed = trimWhitespace(value);
  if (!startsWithIgnoreCase(trimmed, "bytes ")) return false;
  const char* p = trimmed.data() + 6;
  const char* end = trimmed.data() + trimmed.size();
  while (p < end && *p == ' ') ++p;
  const char* dash = static_cast<const char*>(std::memchr(p, '-', static_cast<size_t>(end - p)));
  if (!dash) return false;
  const char* slash = static_cast<const char*>(std::memchr(dash + 1, '/', static_cast<size_t>(end - (dash + 1))));
  if (!slash) return false;

  uint64_t first = 0, last = 0, total = 0;
  if (!parseStrictU64(p, dash, first) || !parseStrictU64(dash + 1, slash, last) ||
      !parseStrictU64(slash + 1, end, total)) {
    return false;
  }
  if (first > last || last >= total) return false;
  outFirst = first;
  outLast = last;
  outTotal = total;
  return true;
}

bool findZipEndOfCentralDirectory(const uint8_t* tail, size_t tailLen, uint64_t tailFileOffset, uint64_t fileSize,
                                  uint64_t& outCdOffset, uint32_t& outCdSize, uint16_t& outEntryCount) {
  if (!tail || tailLen < kZipEocdMinBytes || fileSize < kMinValidEpubBytes) return false;
  if (tailFileOffset + tailLen > fileSize) return false;

  // Scan backwards for PK\x05\x06 EOCD signature whose comment length reaches EOF exactly.
  for (size_t i = tailLen - kZipEocdMinBytes + 1; i > 0; --i) {
    const size_t pos = i - 1;
    if (tail[pos] != 'P' || tail[pos + 1] != 'K' || tail[pos + 2] != 0x05 || tail[pos + 3] != 0x06) continue;
    const uint16_t diskNum = readLE16(tail + pos + 4);
    const uint16_t cdDisk = readLE16(tail + pos + 6);
    const uint16_t totalEntries = readLE16(tail + pos + 10);
    const uint32_t cdSize = readLE32(tail + pos + 12);
    const uint32_t cdOffset = readLE32(tail + pos + 16);
    const uint16_t commentLen = readLE16(tail + pos + 20);

    const uint64_t eocdAbsPos = tailFileOffset + pos;
    if (eocdAbsPos + kZipEocdMinBytes + commentLen != fileSize) continue;
    if (diskNum != 0 || cdDisk != 0) continue;  // Multi-disk ZIPs are invalid EPUBs
    if (totalEntries < 2) continue;             // Every valid EPUB has >= 2 ZIP entries
    if (cdSize == 0) continue;
    if (static_cast<uint64_t>(cdOffset) + static_cast<uint64_t>(cdSize) > eocdAbsPos) continue;

    outCdOffset = cdOffset;
    outCdSize = cdSize;
    outEntryCount = totalEntries;
    return true;
  }
  return false;
}

std::string serializePartialMeta(const PartialMeta& meta) {
  std::string out = "v=1\n";
  if (isSafeHttpsUrl(meta.url)) {
    out += "url=" + meta.url + "\n";
  }
  out += "total=" + std::to_string(meta.totalBytes) + "\n";
  if (isSafeHttpHeaderValue(meta.validator)) {
    out += "validator=" + meta.validator + "\n";
  }
  return out;
}

bool parsePartialMeta(const std::string& text, PartialMeta& out) {
  out = PartialMeta{};
  bool sawVersion = false;
  size_t pos = 0;
  while (pos < text.size()) {
    size_t nl = text.find('\n', pos);
    if (nl == std::string::npos) nl = text.size();
    std::string line = text.substr(pos, nl - pos);
    if (!line.empty() && line.back() == '\r') line.pop_back();
    pos = (nl < text.size()) ? (nl + 1) : text.size();

    const size_t eq = line.find('=');
    if (eq == std::string::npos || eq == 0) continue;
    const std::string k = line.substr(0, eq);
    const std::string v = line.substr(eq + 1);
    if (k == "v" && v == "1") {
      sawVersion = true;
    } else if (k == "url" && isSafeHttpsUrl(v)) {
      out.url = v;
    } else if (k == "total") {
      uint64_t t = 0;
      if (parseStrictU64(v.data(), v.data() + v.size(), t) && t <= kMaxEpubBytes) {
        out.totalBytes = t;
      }
    } else if (k == "validator" && isSafeHttpHeaderValue(v)) {
      out.validator = v;
    }
  }
  return sawVersion && isSafeHttpsUrl(out.url);
}

std::string buildBookEpubPath(const std::string& author, const std::string& title, bool noImages) {
  const std::string cleanTitle = sanitizePathComponent(title, 44);
  const std::string cleanAuthor = author.empty() ? std::string() : sanitizePathComponent(author, 28);
  std::string base =
      (cleanAuthor.empty() || cleanAuthor == "Untitled") ? cleanTitle : (cleanAuthor + " - " + cleanTitle);
  if (noImages) base += " (Text)";
  return "/Books/FreeBooks/" + base + ".epub";
}

std::string buildPartPath(const std::string& destPath) { return destPath + ".part"; }

std::string buildPartMetaPath(const std::string& destPath) { return destPath + ".part.meta"; }

// ---------------------------------------------------------------------------
// SD-backed EPUB validation & partial download helpers
// ---------------------------------------------------------------------------

bool validateEpubFile(const std::string& path) {
  if (path.empty()) return false;
  HalFile f;
  if (!Storage.openFileForRead("FREEBOOKS", path.c_str(), f)) return false;
  const uint64_t fileSize = f.fileSize64();
  if (fileSize < kMinValidEpubBytes || fileSize > kMaxEpubBytes) {
    f.close();
    return false;
  }

  uint8_t head[4];
  if (f.read(head, sizeof(head)) != static_cast<int>(sizeof(head)) || !isValidEpubHeader(head, sizeof(head))) {
    f.close();
    return false;
  }

  // Scan tail backwards in 1 KB overlapping windows (max 65557 bytes per ZIP spec) for EOCD.
  const uint64_t maxSearch = std::min<uint64_t>(fileSize, kZipEocdMinBytes + kZipMaxCommentBytes);
  const uint64_t minOffset = fileSize - maxSearch;
  uint8_t tailBuf[kZipTailChunkBytes];
  uint64_t cdOffset = 0;
  uint32_t cdSize = 0;
  uint16_t entryCount = 0;
  bool foundEocd = false;

  uint64_t windowEnd = fileSize;
  while (windowEnd > minOffset && !foundEocd) {
    const uint64_t span = std::min<uint64_t>(kZipTailChunkBytes, windowEnd - minOffset);
    const uint64_t windowStart = windowEnd - span;
    if (!f.seek64(windowStart)) break;
    const int n = f.read(tailBuf, static_cast<size_t>(span));
    if (n <= 0) break;
    if (findZipEndOfCentralDirectory(tailBuf, static_cast<size_t>(n), windowStart, fileSize, cdOffset, cdSize,
                                     entryCount)) {
      foundEocd = true;
      break;
    }
    if (windowStart <= minOffset) break;
    // Overlap by kZipEocdMinBytes - 1 so an EOCD straddling a 1 KB chunk boundary is never missed.
    windowEnd = windowStart + (kZipEocdMinBytes - 1);
  }

  if (!foundEocd) {
    f.close();
    return false;
  }

  // Verify the Central Directory header magic PK\x01\x02 at cdOffset.
  uint8_t cdHead[4];
  const bool cdOk = f.seek64(cdOffset) && f.read(cdHead, sizeof(cdHead)) == static_cast<int>(sizeof(cdHead)) &&
                    cdHead[0] == 'P' && cdHead[1] == 'K' && cdHead[2] == 0x01 && cdHead[3] == 0x02;
  f.close();
  return cdOk;
}

bool inspectPartialDownload(const std::string& destPath, PartialInfo& out) {
  out = PartialInfo{};
  out.partPath = buildPartPath(destPath);
  out.metaPath = buildPartMetaPath(destPath);

  if (!Storage.exists(out.partPath.c_str())) {
    if (Storage.exists(out.metaPath.c_str())) {
      Storage.remove(out.metaPath.c_str());
    }
    return false;
  }

  HalFile f;
  if (!Storage.openFileForRead("FREEBOOKS", out.partPath.c_str(), f)) return false;
  const uint64_t sz = f.fileSize64();
  uint8_t head[4] = {0, 0, 0, 0};
  const int nHead = (sz >= 4) ? f.read(head, sizeof(head)) : 0;
  f.close();

  if (sz == 0 || sz > kMaxEpubBytes || (sz >= 4 && (nHead != 4 || !isValidEpubHeader(head, 4)))) {
    // Empty, oversized, or non-ZIP partial (e.g. HTML error response): clean up immediately.
    removePartialDownload(destPath);
    return false;
  }

  out.exists = true;
  out.downloadedBytes = sz;

  std::string rawMeta;
  if (Storage.readFileToString("FREEBOOKS", out.metaPath, kMaxPartialMetaBytes, rawMeta)) {
    PartialMeta meta;
    if (parsePartialMeta(rawMeta, meta)) {
      out.url = std::move(meta.url);
      out.totalBytes = meta.totalBytes;
      out.validator = std::move(meta.validator);
    }
  }
  return true;
}

bool savePartialMeta(const std::string& destPath, const PartialMeta& meta) {
  if (!isSafeHttpsUrl(meta.url)) return false;
  const std::string metaPath = buildPartMetaPath(destPath);
  const std::string tmpPath = metaPath + ".tmp";
  const std::string payload = serializePartialMeta(meta);

  HalFile f;
  if (!Storage.openFileForWrite("FREEBOOKS", tmpPath.c_str(), f)) return false;
  const size_t w = f.write(reinterpret_cast<const uint8_t*>(payload.data()), payload.size());
  f.flush();
  f.close();
  if (w != payload.size()) {
    Storage.remove(tmpPath.c_str());
    return false;
  }
  if (!Storage.replaceFile(tmpPath.c_str(), metaPath.c_str())) {
    Storage.remove(tmpPath.c_str());
    return false;
  }
  return true;
}

void removePartialDownload(const std::string& destPath) {
  const std::string partPath = buildPartPath(destPath);
  const std::string metaPath = buildPartMetaPath(destPath);
  const std::string metaTmpPath = metaPath + ".tmp";
  if (Storage.exists(partPath.c_str())) Storage.remove(partPath.c_str());
  if (Storage.exists(metaPath.c_str())) Storage.remove(metaPath.c_str());
  if (Storage.exists(metaTmpPath.c_str())) Storage.remove(metaTmpPath.c_str());
}

// ---------------------------------------------------------------------------
// URL builders
// ---------------------------------------------------------------------------

std::string buildGutendexSearchUrl(const std::string& query, int page, const std::string& language) {
  const int safePage = std::max(1, page);
  std::string url = "https://gutendex.com/books/?mime_type=application%2Fepub%2Bzip&page=" + std::to_string(safePage);
  if (!language.empty()) url += "&languages=" + urlEncode(language);
  if (!query.empty()) url += "&search=" + urlEncode(query);
  return url;
}

std::string buildGutendexPopularUrl(int page, const std::string& language) {
  return buildGutendexSearchUrl("", page, language);
}

std::string buildGutendexRecentUrl(int page, const std::string& language) {
  return buildGutendexSearchUrl("", page, language) + "&sort=descending";
}

std::string buildGutendexTopicUrl(const std::string& topic, int page, const std::string& language) {
  const int safePage = std::max(1, page);
  std::string url = "https://gutendex.com/books/?mime_type=application%2Fepub%2Bzip&page=" + std::to_string(safePage);
  if (!language.empty()) url += "&languages=" + urlEncode(language);
  if (!topic.empty()) url += "&topic=" + urlEncode(topic);
  return url;
}

std::string buildGutenbergNoImagesUrl(const std::string& gutenbergId) {
  if (!isSafeGutenbergId(gutenbergId)) return {};
  return "https://www.gutenberg.org/ebooks/" + gutenbergId + ".epub.noimages";
}

namespace {
constexpr const char* kArchiveOpenFilter =
    "mediatype:texts AND format:EPUB AND -access-restricted-item:true AND -collection:inlibrary AND "
    "-collection:printdisabled AND -collection:lending";

std::string buildArchiveQueryUrl(const std::string& luceneExpr, int rows, int page,
                                 const char* sortExpr = "downloads+desc") {
  const int safeRows = std::max(1, std::min(rows, static_cast<int>(kMaxResultsPerSource)));
  const int safePage = std::max(1, page);
  return "https://archive.org/advancedsearch.php?q=" + urlEncode(luceneExpr) +
         "&fl%5B%5D=identifier&fl%5B%5D=title&fl%5B%5D=creator&fl%5B%5D=year&fl%5B%5D=downloads"
         "&fl%5B%5D=language&fl%5B%5D=subject&sort%5B%5D=" +
         std::string(sortExpr) + "&rows=" + std::to_string(safeRows) + "&page=" + std::to_string(safePage) +
         "&output=json";
}
}  // namespace

std::string buildArchiveSearchUrl(const std::string& query, int rows, int page) {
  const std::string safeQ = escapeLuceneQuery(query);
  std::string expr = kArchiveOpenFilter;
  if (!safeQ.empty()) {
    expr = "(" + safeQ + ") AND " + expr;
  }
  return buildArchiveQueryUrl(expr, rows, page);
}

std::string buildArchivePopularUrl(int rows, int page) { return buildArchiveQueryUrl(kArchiveOpenFilter, rows, page); }

std::string buildArchiveRecentUrl(int rows, int page) {
  return buildArchiveQueryUrl(kArchiveOpenFilter, rows, page, "publicdate+desc");
}

std::string buildArchiveTopicUrl(const std::string& subject, int rows, int page) {
  const std::string safeSub = escapeLuceneQuery(subject);
  std::string expr = kArchiveOpenFilter;
  if (!safeSub.empty()) {
    expr = "subject:(" + safeSub + ") AND " + expr;
  }
  return buildArchiveQueryUrl(expr, rows, page);
}

std::string buildArchiveFilesMetadataUrl(const std::string& identifier) {
  if (!isSafeArchiveIdentifier(identifier)) return {};
  return "https://archive.org/metadata/" + identifier + "/files";
}

std::string buildArchiveDownloadUrl(const std::string& identifier, const std::string& filename) {
  if (!isSafeArchiveIdentifier(identifier) || !isSafeArchiveFilename(filename)) return {};
  return "https://archive.org/download/" + identifier + "/" + urlEncodePathPreserveSlashes(filename);
}

std::string buildWikisourceSearchUrl(const std::string& query, int limit, int offset) {
  const int safeLimit = std::max(1, std::min(limit, static_cast<int>(kMaxResultsPerSource)));
  const int safeOffset = std::max(0, offset);
  return "https://en.wikisource.org/w/api.php?action=query&list=search&srnamespace=0&srlimit=" +
         std::to_string(safeLimit) + "&sroffset=" + std::to_string(safeOffset) + "&srsearch=" + urlEncode(query) +
         "&format=json";
}

std::string buildWikisourceFeaturedUrl(int limit, bool newestFirst) {
  const int safeLimit = std::max(1, std::min(limit, static_cast<int>(kMaxResultsPerSource)));
  std::string url =
      "https://en.wikisource.org/w/api.php?action=query&list=categorymembers"
      "&cmtitle=Category:Featured_texts&cmnamespace=0&cmlimit=" +
      std::to_string(safeLimit);
  if (newestFirst) {
    url += "&cmsort=timestamp&cmdir=desc";
  }
  url += "&format=json";
  return url;
}

std::string buildWikisourceEpubUrl(const std::string& pageTitle, const std::string& lang) {
  if (pageTitle.empty() || pageTitle.size() > 160) return {};
  std::string normalized = pageTitle;
  for (char& c : normalized) {
    if (c == ' ') c = '_';
  }
  const std::string safeLang = lang.empty() ? "en" : lang;
  return "https://ws-export.wmcloud.org/?format=epub&lang=" + urlEncode(safeLang) + "&page=" + urlEncode(normalized);
}

std::string buildStandardEbooksBrowseUrl() { return "https://standardebooks.org/feeds/opds/new-releases"; }

std::string buildStandardEbooksSearchUrl(const std::string& query) {
  if (query.empty()) return buildStandardEbooksBrowseUrl();
  return "https://standardebooks.org/feeds/opds/all?query=" + urlEncode(query);
}

// ---------------------------------------------------------------------------
// Public SAX parser wrappers & merger
// ---------------------------------------------------------------------------

bool parseGutendexJson(const std::string& json, SearchResponse& out, size_t maxResults) {
  out = SearchResponse{};
  GutendexSax sax(out, maxResults);
  if (!sax.valid()) return false;
  sax.feed(json.data(), json.size());
  return sax.ok();
}

bool parseArchiveSearchJson(const std::string& json, SearchResponse& out, size_t maxResults) {
  out = SearchResponse{};
  ArchiveSearchSax sax(out, maxResults);
  if (!sax.valid()) return false;
  sax.feed(json.data(), json.size());
  return sax.ok();
}

bool parseArchiveFilesJson(const std::string& json, const std::string& identifier, std::string& outEpubUrl,
                           uint64_t& outSizeBytes) {
  outEpubUrl.clear();
  outSizeBytes = 0;
  if (!isSafeArchiveIdentifier(identifier)) return false;
  ArchiveFilesSax sax(identifier, outEpubUrl, outSizeBytes);
  if (!sax.valid()) return false;
  sax.feed(json.data(), json.size());
  return sax.ok() && isSafeHttpsUrl(outEpubUrl);
}

bool parseWikisourceJson(const std::string& json, SearchResponse& out, size_t maxResults) {
  out = SearchResponse{};
  WikisourceSax sax(out, maxResults);
  if (!sax.valid()) return false;
  sax.feed(json.data(), json.size());
  if (!sax.ok()) return false;
  sax.finalize();
  return true;
}

void mergeMultiSourceResults(const std::vector<BookSummary>& standardEbooks, const std::vector<BookSummary>& gutenberg,
                             const std::vector<BookSummary>& archive, const std::vector<BookSummary>& wikisource,
                             std::vector<BookSummary>& outMerged, size_t maxTotal) {
  outMerged.clear();
  if (maxTotal == 0) return;
  outMerged.reserve(std::min<size_t>(
      maxTotal, standardEbooks.size() + gutenberg.size() + archive.size() + wikisource.size()));

  const std::vector<BookSummary>* buckets[4] = {&standardEbooks, &gutenberg, &archive, &wikisource};
  size_t cursors[4] = {0, 0, 0, 0};

  auto isDuplicate = [&](const BookSummary& cand) -> bool {
    const std::string candTitle = lowercaseAscii(sanitizePathComponent(cand.title, 44));
    const std::string candAuthor = lowercaseAscii(sanitizePathComponent(cand.author, 28));
    for (const auto& existing : outMerged) {
      if (existing.source == cand.source && existing.id == cand.id) return true;
      if (existing.source == cand.source &&
          lowercaseAscii(sanitizePathComponent(existing.title, 44)) == candTitle &&
          lowercaseAscii(sanitizePathComponent(existing.author, 28)) == candAuthor) {
        return true;
      }
    }
    return false;
  };

  bool progressed = true;
  while (progressed && outMerged.size() < maxTotal) {
    progressed = false;
    for (int b = 0; b < 4 && outMerged.size() < maxTotal; ++b) {
      while (cursors[b] < buckets[b]->size()) {
        const auto& item = (*buckets[b])[cursors[b]++];
        if (!isDuplicate(item)) {
          outMerged.push_back(item);
          progressed = true;
          break;
        }
      }
    }
  }
}

// ---------------------------------------------------------------------------
// Live ESP32 HTTPS implementation (with resumable Range/If-Range hardening)
// ---------------------------------------------------------------------------
#ifndef FREEBOOKS_HOST_TEST

namespace {

constexpr uint32_t kHttpTimeoutMs = 40000;
constexpr int kMaxRedirects = 5;
constexpr int kMaxDownloadAttempts = 12;
constexpr int kMaxConsecutiveStalls = 4;
constexpr size_t kFlushIntervalBytes = 128U * 1024U;

bool hasTlsHeadroom(std::string& outError) {
  const uint32_t freeHeap = ESP.getFreeHeap();
  const uint32_t maxAlloc = ESP.getMaxAllocHeap();
  if (freeHeap < HttpDownloader::MIN_TLS_FREE_HEAP || maxAlloc < HttpDownloader::MIN_TLS_MAX_ALLOC) {
    char buf[96];
    std::snprintf(buf, sizeof(buf), "Low memory for HTTPS (%u KB free, max %u KB)",
                  static_cast<unsigned>(freeHeap / 1024), static_cast<unsigned>(maxAlloc / 1024));
    outError = buf;
    LOG_ERR("FREEBOOKS", "%s", buf);
    return false;
  }
  return true;
}

bool checkSdSpace(uint64_t additionalBytes, std::string& outError) {
  const uint64_t total = Storage.sdTotalBytes();
  uint64_t used = 0;
  if (total == 0 || !Storage.sdUsedBytes(used)) {
    return true;  // Unknown capacity: allow download and rely on write failure guards
  }
  const uint64_t freeBytes = (total > used) ? (total - used) : 0ULL;
  if (freeBytes < kSdReserveBytes || (freeBytes - kSdReserveBytes) < additionalBytes) {
    outError = "Not enough SD space (need " + formatByteSize(additionalBytes) + ", " + formatByteSize(freeBytes) +
               " free; 16 MB reserve)";
    LOG_ERR("FREEBOOKS", "%s", outError.c_str());
    return false;
  }
  return true;
}

std::string extractOrigin(const std::string& url) {
  const size_t schemeEnd = url.find("://");
  if (schemeEnd == std::string::npos) return {};
  const size_t hostStart = schemeEnd + 3;
  if (hostStart >= url.size()) return {};
  const size_t pathStart = url.find('/', hostStart);
  return pathStart == std::string::npos ? url : url.substr(0, pathStart);
}

std::string httpErrorString(const char* op, int status) {
  char buf[96];
  if (status == 401 || status == 403) {
    std::snprintf(buf, sizeof(buf), "%s unauthorized (HTTP %d)", op, status);
  } else if (status == 404 || status == 410) {
    std::snprintf(buf, sizeof(buf), "%s not found (HTTP %d)", op, status);
  } else if (status == 429) {
    std::snprintf(buf, sizeof(buf), "%s rate-limited (429). Wait a moment and retry.", op);
  } else if (status > 0) {
    std::snprintf(buf, sizeof(buf), "%s failed (HTTP %d)", op, status);
  } else {
    std::snprintf(buf, sizeof(buf), "%s interrupted (TLS/network, %u KB free)", op,
                  static_cast<unsigned>(ESP.getFreeHeap() / 1024));
  }
  return buf;
}

void configureClient(freeink::SecureHttpClient& http) {
  http.setTimeout(kHttpTimeoutMs);
  tlstrust::configureClient(http);
  http.setUserAgent("CrossDeck-ESP32-" CROSSPOINT_VERSION);
  http.setReuse(false);
  http.setReserveFullRecord(true);
  http.setFollowRedirects(0);  // Manual redirect loop enforces HTTPS-only & origin-scoped credentials
}

bool sleepWithCancel(uint32_t waitMs, const std::function<bool()>& shouldCancel) {
  for (uint32_t waited = 0; waited < waitMs; waited += 25) {
    if (shouldCancel && shouldCancel()) return false;
    delay(25);
  }
  return !(shouldCancel && shouldCancel());
}

template <typename MakeSaxFn>
bool fetchJsonStream(const std::string& url, const char* opName, MakeSaxFn&& makeSax, std::string& outError,
                     const std::function<bool()>& shouldCancel) {
  outError.clear();
  if (!isSafeHttpsUrl(url)) {
    outError = "Refused unsafe request URL";
    return false;
  }

  WifiPowerSaveGuard psGuard;
  int lastStatus = 0;

  for (int attempt = 0; attempt < 2; ++attempt) {
    if (shouldCancel && shouldCancel()) {
      outError = "Cancelled";
      return false;
    }
    if (attempt > 0) {
      const uint32_t waitMs = (lastStatus == 429) ? 2500u : 500u;
      if (!sleepWithCancel(waitMs, shouldCancel)) {
        outError = "Cancelled";
        return false;
      }
    }
    if (!hasTlsHeadroom(outError)) return false;

    std::string currentUrl = url;
    auto sax = makeSax();
    if (!sax || !sax->valid()) {
      outError = "Out of memory initializing JSON parser";
      return false;
    }

    bool sinkError = false;
    int status = 0;

    for (int hop = 0; hop <= kMaxRedirects; ++hop) {
      freeink::SecureHttpClient http;
      if (!http.begin(currentUrl)) {
        outError = "Invalid request URL";
        return false;
      }
      configureClient(http);
      http.addHeader("Accept", "application/json");
      http.addHeader("Accept-Encoding", "identity");

      LOG_DBG("FREEBOOKS", "GET %s (heap=%u, maxAlloc=%u)", currentUrl.c_str(),
              static_cast<unsigned>(ESP.getFreeHeap()), static_cast<unsigned>(ESP.getMaxAllocHeap()));

      status = http.GET(
          [&](const uint8_t* data, size_t len) {
            if (shouldCancel && shouldCancel()) return false;
            const int st = http.getStatus();
            if (st < 200 || st >= 300) return true;
            sax->feed(reinterpret_cast<const char*>(data), len);
            if (sax->hasError()) {
              sinkError = true;
              return false;
            }
            return true;
          },
          [&]() { return shouldCancel && shouldCancel(); });

      if (http.aborted() || (shouldCancel && shouldCancel())) {
        http.end();
        outError = "Cancelled";
        return false;
      }

      if (status == 301 || status == 302 || status == 303 || status == 307 || status == 308) {
        const std::string loc = http.getHeader("location");
        http.end();
        if (hop == kMaxRedirects) {
          // A redirect loop will not resolve on retry.
          outError = "Too many redirects";
          return false;
        }
        std::string nextUrl;
        if (loc.empty() || !freeink::SecureHttpClient::resolveUrl(currentUrl, loc, nextUrl) ||
            !isSafeHttpsUrl(nextUrl)) {
          outError = "Blocked unsafe redirect";
          return false;
        }
        currentUrl = std::move(nextUrl);
        continue;
      }

      const bool complete = http.responseComplete();
      http.end();
      lastStatus = status > 0 ? status : 0;
      // A 2xx whose body was cut short is a dropped connection, not an HTTP error.
      if (status >= 200 && status < 300 && !complete) lastStatus = 0;
      if (status >= 200 && status < 300 && complete && !sinkError && sax->ok()) {
        return true;
      }
      break;
    }

    if (status >= 400 && status < 500 && status != 408 && status != 429) break;
    if (sinkError) break;
  }

  outError = httpErrorString(opName, lastStatus);
  return false;
}

bool fetchStandardEbooksOpds(const std::string& url, const std::string& patronEmail, SearchResponse& out,
                             size_t maxResults, std::string& outError, const std::function<bool()>& shouldCancel) {
  out = SearchResponse{};
  outError.clear();
  if (patronEmail.empty()) {
    outError = "Standard Ebooks OPDS needs a Patrons Circle email. Press Confirm on Source to set it.";
    return false;
  }
  if (!isSafeHttpsUrl(url)) {
    outError = "Invalid Standard Ebooks URL";
    return false;
  }
  if (!hasTlsHeadroom(outError)) return false;

  WifiPowerSaveGuard psGuard;
  const std::string startOrigin = extractOrigin(url);
  std::string currentUrl = url;
  int status = 0;

  std::unique_ptr<OpdsFeedParser> parser(new (std::nothrow) OpdsFeedParser());
  if (!parser) {
    outError = "Out of memory initializing OPDS parser";
    return false;
  }
  parser->setPreferredLanguage("en");

  for (int hop = 0; hop <= kMaxRedirects; ++hop) {
    if (shouldCancel && shouldCancel()) {
      outError = "Cancelled";
      return false;
    }
    freeink::SecureHttpClient http;
    if (!http.begin(currentUrl)) {
      outError = "Invalid Standard Ebooks URL";
      return false;
    }
    configureClient(http);
    http.addHeader("Accept", "application/opds+json, application/atom+xml;q=0.9");
    http.addHeader("Accept-Encoding", "identity");
    if (extractOrigin(currentUrl) == startOrigin) {
      http.setBasicAuth(patronEmail, "");
    }

    parser->reset();
    status = http.GET(
        [&](const uint8_t* data, size_t len) {
          if (shouldCancel && shouldCancel()) return false;
          const int st = http.getStatus();
          if (st < 200 || st >= 300) return true;
          parser->write(data, len);
          return !parser->error();
        },
        [&]() { return shouldCancel && shouldCancel(); });

    if (http.aborted() || (shouldCancel && shouldCancel())) {
      http.end();
      outError = "Cancelled";
      return false;
    }

    if (status == 301 || status == 302 || status == 303 || status == 307 || status == 308) {
      const std::string loc = http.getHeader("location");
      http.end();
      std::string nextUrl;
      if (loc.empty() || !freeink::SecureHttpClient::resolveUrl(currentUrl, loc, nextUrl) ||
          !isSafeHttpsUrl(nextUrl)) {
        outError = "Blocked unsafe redirect";
        return false;
      }
      currentUrl = std::move(nextUrl);
      continue;
    }

    const bool complete = http.responseComplete();
    http.end();
    if (status == 401 || status == 403) {
      outError = "Standard Ebooks OPDS rejected email (HTTP 401). Check your Patrons Circle email.";
      return false;
    }
    if (status < 200 || status >= 300 || !complete || parser->error()) {
      outError = httpErrorString("Standard Ebooks", status > 0 ? status : 0);
      return false;
    }

    parser->flush();
    auto entries = parser->takeEntries();
    out.books.reserve(std::min(entries.size(), maxResults));
    for (auto& e : entries) {
      if (out.books.size() >= maxResults) break;
      if (e.type != OpdsEntryType::BOOK || e.purchase || e.lcpLicense || e.indirect) continue;
      std::string absHref;
      if (!freeink::SecureHttpClient::resolveUrl(currentUrl, e.href, absHref) || !isSafeHttpsUrl(absHref)) continue;
      BookSummary b;
      b.source = Source::STANDARD_EBOOKS;
      b.id = e.id.empty() ? absHref : e.id;
      b.title = e.title;
      b.author = normalizeAuthorName(e.author);
      b.subject = e.description;
      b.language = "en";
      b.epubUrl = std::move(absHref);
      out.books.push_back(std::move(b));
    }
    out.totalEstimate = static_cast<int>(out.books.size());
    const std::string nextHref = parser->getNextPageUrl();
    if (!nextHref.empty()) {
      std::string absNext;
      if (freeink::SecureHttpClient::resolveUrl(currentUrl, nextHref, absNext) && isSafeHttpsUrl(absNext)) {
        out.hasNextPage = true;
        out.nextPageUrl = std::move(absNext);
      }
    }
    return true;
  }

  outError = "Too many redirects from Standard Ebooks";
  return false;
}

bool fetchSingleSourceSearch(Source src, const std::string& query, int page, const std::string& sePatronEmail,
                             size_t maxResults, SearchResponse& out, std::string& outError,
                             const std::function<bool()>& shouldCancel) {
  if (src == Source::GUTENBERG) {
    const std::string url = buildGutendexSearchUrl(query, page, "en");
    return fetchJsonStream(
        url, "Gutenberg",
        [&]() {
          out = SearchResponse{};
          return std::unique_ptr<GutendexSax>(new (std::nothrow) GutendexSax(out, maxResults));
        },
        outError, shouldCancel);
  }
  if (src == Source::ARCHIVE) {
    const std::string url = buildArchiveSearchUrl(query, static_cast<int>(maxResults), page);
    return fetchJsonStream(
        url, "Internet Archive",
        [&]() {
          out = SearchResponse{};
          return std::unique_ptr<ArchiveSearchSax>(new (std::nothrow) ArchiveSearchSax(out, maxResults));
        },
        outError, shouldCancel);
  }
  if (src == Source::WIKISOURCE) {
    const int offset = std::max(0, page - 1) * static_cast<int>(maxResults);
    const std::string url = buildWikisourceSearchUrl(query, static_cast<int>(maxResults), offset);
    const bool ok = fetchJsonStream(
        url, "Wikisource",
        [&]() {
          out = SearchResponse{};
          return std::unique_ptr<WikisourceSax>(new (std::nothrow) WikisourceSax(out, maxResults));
        },
        outError, shouldCancel);
    if (ok) {
      compact::stableSort(out.books.begin(), out.books.end(), [](const BookSummary& a, const BookSummary& b) {
        return (a.title.find('/') == std::string::npos) && (b.title.find('/') != std::string::npos);
      });
      if (out.books.size() > maxResults) out.books.resize(maxResults);
    }
    return ok;
  }
  if (src == Source::STANDARD_EBOOKS) {
    return fetchStandardEbooksOpds(buildStandardEbooksSearchUrl(query), sePatronEmail, out, maxResults, outError,
                                   shouldCancel);
  }
  outError = "Unsupported source";
  return false;
}

}  // namespace

bool searchBooks(Source source, const std::string& query, int page, const std::string& sePatronEmail,
                 SearchResponse& out, std::string& outError, const std::function<bool()>& shouldCancel,
                 const std::function<void(const char*)>& onStage) {
  out = SearchResponse{};
  outError.clear();

  if (source != Source::ALL) {
    if (onStage) onStage(sourceName(source));
    return fetchSingleSourceSearch(source, query, page, sePatronEmail, 10, out, outError, shouldCancel);
  }

  SearchResponse gutRes, arcRes, wikiRes, seRes;
  std::string gutErr, arcErr, wikiErr, seErr;
  int succeeded = 0;
  std::vector<const char*> failedNames;

  if (!sePatronEmail.empty()) {
    if (onStage) onStage("Searching Standard Ebooks...");
    if (fetchSingleSourceSearch(Source::STANDARD_EBOOKS, query, page, sePatronEmail, 5, seRes, seErr, shouldCancel)) {
      succeeded++;
    } else if (shouldCancel && shouldCancel()) {
      outError = "Cancelled";
      return false;
    } else {
      failedNames.push_back("StdEbooks");
    }
  }

  if (onStage) onStage("Searching Project Gutenberg...");
  if (fetchSingleSourceSearch(Source::GUTENBERG, query, page, "", 7, gutRes, gutErr, shouldCancel)) {
    succeeded++;
  } else if (shouldCancel && shouldCancel()) {
    outError = "Cancelled";
    return false;
  } else {
    failedNames.push_back("Gutenberg");
  }

  if (onStage) onStage("Searching Internet Archive...");
  if (fetchSingleSourceSearch(Source::ARCHIVE, query, page, "", 6, arcRes, arcErr, shouldCancel)) {
    succeeded++;
  } else if (shouldCancel && shouldCancel()) {
    outError = "Cancelled";
    return false;
  } else {
    failedNames.push_back("Archive");
  }

  if (onStage) onStage("Searching Wikisource...");
  if (fetchSingleSourceSearch(Source::WIKISOURCE, query, page, "", 5, wikiRes, wikiErr, shouldCancel)) {
    succeeded++;
  } else if (shouldCancel && shouldCancel()) {
    outError = "Cancelled";
    return false;
  } else {
    failedNames.push_back("Wikisource");
  }

  if (succeeded == 0) {
    outError = !gutErr.empty() ? gutErr : (!arcErr.empty() ? arcErr : "All book sources unreachable");
    return false;
  }

  mergeMultiSourceResults(seRes.books, gutRes.books, arcRes.books, wikiRes.books, out.books, 18);
  out.totalEstimate = seRes.totalEstimate + gutRes.totalEstimate + arcRes.totalEstimate + wikiRes.totalEstimate;
  out.hasNextPage = gutRes.hasNextPage || arcRes.hasNextPage || wikiRes.hasNextPage || seRes.hasNextPage;
  if (!failedNames.empty()) {
    out.partialWarning = "Skipped: ";
    for (size_t i = 0; i < failedNames.size(); ++i) {
      if (i > 0) out.partialWarning += ", ";
      out.partialWarning += failedNames[i];
    }
  }
  return true;
}

bool fetchPopularBooks(Source source, int page, const std::string& sePatronEmail, SearchResponse& out,
                       std::string& outError, const std::function<bool()>& shouldCancel, PopularChart chart) {
  out = SearchResponse{};
  outError.clear();

  if (chart == PopularChart::ESSENTIAL_CANON) {
    const TopicSpec canon{"Essential Classics", "", CategoryGroup::CURATED, "harvard classics", "classics"};
    return fetchTopicBooks(source, canon, page, sePatronEmail, out, outError, shouldCancel);
  }
  if (chart == PopularChart::SHORT_READS) {
    const TopicSpec shorts{"Short Stories", "", CategoryGroup::CURATED, "short stories", "short stories"};
    return fetchTopicBooks(source, shorts, page, sePatronEmail, out, outError, shouldCancel);
  }

  const bool recent = (chart == PopularChart::RECENTLY_ADDED);
  const Source effective = (source == Source::ALL) ? Source::GUTENBERG : source;
  if (effective == Source::GUTENBERG) {
    const std::string url = recent ? buildGutendexRecentUrl(page, "en") : buildGutendexPopularUrl(page, "en");
    return fetchJsonStream(
        url, "Gutenberg",
        [&]() {
          out = SearchResponse{};
          return std::unique_ptr<GutendexSax>(new (std::nothrow) GutendexSax(out, 12));
        },
        outError, shouldCancel);
  }
  if (effective == Source::ARCHIVE) {
    const std::string url = recent ? buildArchiveRecentUrl(10, page) : buildArchivePopularUrl(10, page);
    return fetchJsonStream(
        url, "Internet Archive",
        [&]() {
          out = SearchResponse{};
          return std::unique_ptr<ArchiveSearchSax>(new (std::nothrow) ArchiveSearchSax(out, 10));
        },
        outError, shouldCancel);
  }
  if (effective == Source::WIKISOURCE) {
    const std::string url = buildWikisourceFeaturedUrl(12, recent);
    const bool ok = fetchJsonStream(
        url, "Wikisource",
        [&]() {
          out = SearchResponse{};
          return std::unique_ptr<WikisourceSax>(new (std::nothrow) WikisourceSax(out, 12));
        },
        outError, shouldCancel);
    if (ok) {
      out.totalEstimate = static_cast<int>(out.books.size());
    }
    return ok;
  }
  if (effective == Source::STANDARD_EBOOKS) {
    const std::string url = recent ? buildStandardEbooksBrowseUrl() : "https://standardebooks.org/feeds/opds/all";
    return fetchStandardEbooksOpds(url, sePatronEmail, out, 12, outError, shouldCancel);
  }
  outError = "Unsupported source";
  return false;
}

bool fetchTopicBooks(Source source, const TopicSpec& topic, int page, const std::string& sePatronEmail,
                     SearchResponse& out, std::string& outError, const std::function<bool()>& shouldCancel) {
  out = SearchResponse{};
  outError.clear();

  if (source == Source::ARCHIVE) {
    const std::string url = buildArchiveTopicUrl(topic.archiveSubject, 10, page);
    return fetchJsonStream(
        url, "Internet Archive",
        [&]() {
          out = SearchResponse{};
          return std::unique_ptr<ArchiveSearchSax>(new (std::nothrow) ArchiveSearchSax(out, 10));
        },
        outError, shouldCancel);
  }
  if (source == Source::WIKISOURCE) {
    return searchBooks(Source::WIKISOURCE, topic.gutendexTopic, page, sePatronEmail, out, outError, shouldCancel);
  }
  if (source == Source::STANDARD_EBOOKS) {
    return fetchStandardEbooksOpds(buildStandardEbooksSearchUrl(topic.gutendexTopic), sePatronEmail, out, 12, outError,
                                   shouldCancel);
  }
  const std::string url = buildGutendexTopicUrl(topic.gutendexTopic, page, "en");
  return fetchJsonStream(
      url, "Gutenberg",
      [&]() {
        out = SearchResponse{};
        return std::unique_ptr<GutendexSax>(new (std::nothrow) GutendexSax(out, 12));
      },
      outError, shouldCancel);
}

bool resolveArchiveEpubUrl(const std::string& identifier, std::string& outUrl, uint64_t& outSizeBytes,
                           std::string& outError, const std::function<bool()>& shouldCancel) {
  outUrl.clear();
  outSizeBytes = 0;
  outError.clear();
  const std::string metaUrl = buildArchiveFilesMetadataUrl(identifier);
  if (metaUrl.empty()) {
    outError = "Invalid Internet Archive identifier";
    return false;
  }

  return fetchJsonStream(
             metaUrl, "Archive metadata",
             [&]() {
               outUrl.clear();
               outSizeBytes = 0;
               return std::unique_ptr<ArchiveFilesSax>(
                   new (std::nothrow) ArchiveFilesSax(identifier, outUrl, outSizeBytes));
             },
             outError, shouldCancel) &&
         isSafeHttpsUrl(outUrl);
}

bool downloadEpubToFile(const BookSummary& book, bool noImages, bool resumeAllowed, const std::string& sePatronEmail,
                        const std::string& destPath, uint64_t& outSavedBytes, std::string& outError,
                        const std::function<void(size_t downloaded, size_t total)>& onProgress,
                        const std::function<bool()>& shouldCancel, const std::function<void(const char*)>& onStage,
                        const std::function<bool()>& ensureWifiConnected) {
  outSavedBytes = 0;
  outError.clear();

  const std::string partPath = buildPartPath(destPath);
  const size_t slash = destPath.rfind('/');
  if (slash != std::string::npos && slash > 0) {
    if (!Storage.ensureDirectoryExists(destPath.substr(0, slash).c_str())) {
      outError = "Failed creating /Books/FreeBooks folder";
      return false;
    }
  }

  // Resolve target URL (for Archive books, inspect /metadata/<id>/files first unless resuming a saved exact URL).
  std::string downloadUrl = (noImages && !book.epubNoImagesUrl.empty()) ? book.epubNoImagesUrl : book.epubUrl;
  PartialInfo existing;
  if (resumeAllowed) {
    inspectPartialDownload(destPath, existing);
  } else {
    removePartialDownload(destPath);
  }

  if (book.source == Source::ARCHIVE && isSafeArchiveIdentifier(book.id)) {
    if (resumeAllowed && existing.exists && isSafeHttpsUrl(existing.url)) {
      downloadUrl = existing.url;
    } else {
      if (onStage) onStage("Resolving Internet Archive EPUB file...");
      std::string resolvedUrl;
      uint64_t resolvedSize = 0;
      std::string metaErr;
      if (resolveArchiveEpubUrl(book.id, resolvedUrl, resolvedSize, metaErr, shouldCancel) &&
          isSafeHttpsUrl(resolvedUrl)) {
        downloadUrl = resolvedUrl;
      } else if (shouldCancel && shouldCancel()) {
        outError = "Download paused";
        return false;
      }
    }
  }

  if (!isSafeHttpsUrl(downloadUrl)) {
    outError = "No safe HTTPS EPUB link available";
    return false;
  }

  // Decide initial resume state from any existing .part + .part.meta on SD.
  uint64_t offset = 0;
  uint64_t expectedTotal = book.sizeBytes;
  std::string validator;

  if (resumeAllowed && existing.exists) {
    if (!existing.url.empty() && existing.url == downloadUrl) {
      // Crash recovery: if power failed right before atomic replaceFile(), commit the verified .part directly!
      if ((existing.totalBytes == 0 || existing.downloadedBytes == existing.totalBytes) &&
          validateEpubFile(partPath)) {
        if (Storage.replaceFile(partPath.c_str(), destPath.c_str())) {
          Storage.remove(existing.metaPath.c_str());
          outSavedBytes = existing.downloadedBytes;
          LOG_INF("FREEBOOKS", "Recovered completed .part -> %s (%u bytes)", destPath.c_str(),
                  static_cast<unsigned>(outSavedBytes));
          return true;
        }
      }
      offset = existing.downloadedBytes;
      if (existing.totalBytes > 0) expectedTotal = existing.totalBytes;
      validator = existing.validator;
    } else {
      // Different URL (e.g., fresh file or different variant) -> start clean so we never splice mismatched bytes.
      removePartialDownload(destPath);
    }
  }

  // Pre-flight SD free-space check (16 MB reserve).
  const uint64_t preflightNeed = (expectedTotal > offset) ? (expectedTotal - offset) : (512ULL * 1024ULL);
  if (!checkSdSpace(preflightNeed, outError)) {
    return false;
  }

  WifiPowerSaveGuard psGuard;
  const std::string startOrigin = extractOrigin(downloadUrl);
  const bool sendSeAuth = (book.source == Source::STANDARD_EBOOKS && !sePatronEmail.empty());
  int lastStatus = 0;
  int stalled = 0;
  bool resetAfter416 = false;

  for (int attempt = 0; attempt < kMaxDownloadAttempts && stalled < kMaxConsecutiveStalls; ++attempt) {
    if (shouldCancel && shouldCancel()) {
      outError = (offset > 0) ? ("Paused at " + formatByteSize(offset) + " - resume anytime") : "Download cancelled";
      return false;
    }

    if (attempt > 0) {
      const uint32_t waitMs = (lastStatus == 429) ? 3000u : static_cast<uint32_t>(500u * std::min(attempt, 4));
      if (onStage) {
        if (offset > 0) {
          char stageBuf[64];
          std::snprintf(stageBuf, sizeof(stageBuf), "Resuming from %s (retry %d)...", formatByteSize(offset).c_str(),
                        attempt + 1);
          onStage(stageBuf);
        } else {
          onStage("Retrying EPUB download...");
        }
      }
      if (!sleepWithCancel(waitMs, shouldCancel)) {
        outError = (offset > 0) ? ("Paused at " + formatByteSize(offset) + " - resume anytime") : "Download cancelled";
        return false;
      }
    } else if (offset > 0 && onStage) {
      char stageBuf[64];
      std::snprintf(stageBuf, sizeof(stageBuf), "Resuming from %s...", formatByteSize(offset).c_str());
      onStage(stageBuf);
    }

    // Reconnect Wi-Fi transparently if it dropped mid-download.
    if (ensureWifiConnected && !ensureWifiConnected()) {
      if (shouldCancel && shouldCancel()) {
        outError = (offset > 0) ? ("Paused at " + formatByteSize(offset) + " - resume anytime") : "Download cancelled";
        return false;
      }
      outError = (offset > 0) ? ("Wi-Fi dropped at " + formatByteSize(offset) + " - resume when reconnected")
                              : "Wi-Fi connection lost";
      return false;
    }

    if (!hasTlsHeadroom(outError)) return false;

    const uint64_t attemptStartOffset = offset;
    std::string currentUrl = downloadUrl;
    bool transferComplete = false;
    bool hardFatal = false;

    for (int hop = 0; hop <= kMaxRedirects; ++hop) {
      freeink::SecureHttpClient http;
      if (!http.begin(currentUrl)) {
        outError = "Invalid EPUB download URL";
        hardFatal = true;
        break;
      }
      configureClient(http);
      http.addHeader("Accept", "application/epub+zip,application/octet-stream,*/*");
      http.addHeader("Accept-Encoding", "identity");

      const bool requestResuming = (offset > 0);
      if (requestResuming) {
        http.addHeader("Range", "bytes=" + std::to_string(offset) + "-");
        if (isSafeHttpHeaderValue(validator)) {
          http.addHeader("If-Range", validator);
        }
      }
      if (sendSeAuth && extractOrigin(currentUrl) == startOrigin) {
        http.setBasicAuth(sePatronEmail, "");
      }

      HalFile file;
      bool fileOpened = false;
      bool firstChunk = true;
      bool writeFailed = false;
      bool invalidResponse = false;
      bool spaceExhausted = false;
      bool badHeader = false;
      uint8_t magic[4] = {0, 0, 0, 0};
      size_t magicCaptured = 0;
      uint64_t responseEnd = 0;
      size_t bytesSinceFlush = 0;

      const int status = http.GET(
          [&](const uint8_t* data, size_t len) {
            if (shouldCancel && shouldCancel()) return false;
            const int st = http.getStatus();
            if (st < 200 || st >= 300) return true;  // Drain redirect/error body without touching .part

            if (firstChunk) {
              firstChunk = false;
              if (st == 206) {
                uint64_t first = 0, last = 0, total = 0;
                const std::string cr = http.getHeader("content-range");
                if (!requestResuming || !parseContentRangeHeader(cr, first, last, total) || first != offset ||
                    (expectedTotal > 0 && expectedTotal != total) || total > kMaxEpubBytes ||
                    (http.hasContentLength() && http.getContentLength() != (last - first + 1))) {
                  LOG_ERR("FREEBOOKS", "Invalid 206 Content-Range: %s (expected offset %u)", cr.c_str(),
                          static_cast<unsigned>(offset));
                  invalidResponse = true;
                  return false;
                }
                if (!checkSdSpace(total - offset, outError)) {
                  spaceExhausted = true;
                  return false;
                }
                expectedTotal = total;
                responseEnd = last + 1;

                file = Storage.open(partPath.c_str(), O_RDWR | O_CREAT);
                if (!file || file.fileSize64() < offset || !file.seek64(offset)) {
                  if (file.isOpen()) file.close();
                  writeFailed = true;
                  return false;
                }
                if (file.fileSize64() > offset) {
                  file.truncate(offset);
                  file.seek64(offset);
                }
                fileOpened = true;
              } else if (st == 200) {
                const uint64_t cl = http.hasContentLength() ? static_cast<uint64_t>(http.getContentLength()) : 0ULL;
                if (cl > kMaxEpubBytes) {
                  outError = "EPUB exceeds 64 MB safety limit";
                  spaceExhausted = true;
                  return false;
                }
                if (cl > 0 && !checkSdSpace(cl, outError)) {
                  spaceExhausted = true;
                  return false;
                }
                offset = 0;
                magicCaptured = 0;
                expectedTotal = cl;
                responseEnd = cl;
                std::string etag = http.getHeader("etag");
                if (isSafeHttpHeaderValue(etag)) {
                  validator = std::move(etag);
                } else {
                  std::string lm = http.getHeader("last-modified");
                  validator = isSafeHttpHeaderValue(lm) ? std::move(lm) : std::string();
                }
                // Persist resume metadata BEFORE opening partPath so only one HalFile is open at a time.
                savePartialMeta(destPath, PartialMeta{downloadUrl, expectedTotal, validator});
                if (!Storage.openFileForWrite("FREEBOOKS", partPath.c_str(), file)) {
                  writeFailed = true;
                  return false;
                }
                fileOpened = true;
              } else {
                invalidResponse = true;
                return false;
              }
            }

            // Validate ZIP header magic across the first 4 bytes of any fresh download (handles <4B first chunks).
            if (offset < 4 && magicCaptured < 4) {
              const size_t take = std::min<size_t>(4 - magicCaptured, len);
              std::memcpy(magic + magicCaptured, data, take);
              magicCaptured += take;
              if (magicCaptured == 4 && !isValidEpubHeader(magic, 4)) {
                badHeader = true;
                return false;
              }
            }

            if (offset + len > kMaxEpubBytes) {
              outError = "EPUB exceeds 64 MB safety limit";
              spaceExhausted = true;
              return false;
            }
            if (responseEnd > 0 && offset + len > responseEnd) {
              invalidResponse = true;
              return false;
            }
            if (file.write(data, len) != len) {
              writeFailed = true;
              return false;
            }
            offset += len;
            bytesSinceFlush += len;
            if (bytesSinceFlush >= kFlushIntervalBytes) {
              file.flush();
              bytesSinceFlush = 0;
            }
            if (onProgress) {
              onProgress(static_cast<size_t>(offset), static_cast<size_t>(expectedTotal));
            }
            return true;
          },
          [&]() { return shouldCancel && shouldCancel(); });

      if (fileOpened && file.isOpen()) {
        file.flush();
        file.close();
      }

      if (http.aborted() || (shouldCancel && shouldCancel())) {
        http.end();
        if (offset > 0) {
          savePartialMeta(destPath, PartialMeta{downloadUrl, expectedTotal, validator});
          outError = "Paused at " + formatByteSize(offset) + " - resume anytime";
        } else {
          removePartialDownload(destPath);
          outError = "Download cancelled";
        }
        return false;
      }

      if (spaceExhausted) {
        http.end();
        if (offset == 0) removePartialDownload(destPath);
        return false;
      }

      if (badHeader) {
        http.end();
        removePartialDownload(destPath);
        outError = "Server did not return a valid EPUB file";
        return false;
      }

      if (writeFailed) {
        http.end();
        removePartialDownload(destPath);
        outError = "SD card full or write error";
        return false;
      }

      if (status == 301 || status == 302 || status == 303 || status == 307 || status == 308) {
        const std::string loc = http.getHeader("location");
        http.end();
        if (hop == kMaxRedirects) {
          // A redirect loop will not resolve on retry: fail now instead of re-running every attempt.
          outError = "Too many redirects during EPUB download";
          hardFatal = true;
          break;
        }
        std::string nextUrl;
        if (loc.empty() || !freeink::SecureHttpClient::resolveUrl(currentUrl, loc, nextUrl)) {
          outError = "Broken redirect during EPUB download";
          hardFatal = true;
          break;
        }
        nextUrl = upgradeGutenbergHttpToHttps(nextUrl);
        if (!isSafeHttpsUrl(nextUrl)) {
          outError = "Blocked insecure HTTP redirect";
          hardFatal = true;
          break;
        }
        currentUrl = std::move(nextUrl);
        continue;
      }

      const bool complete = http.responseComplete();
      http.end();
      lastStatus = status > 0 ? status : 0;
      // A 2xx whose body was cut short is a dropped connection, not an HTTP error.
      if (status >= 200 && status < 300 && !complete) lastStatus = 0;

      if (status == 416 && offset > 0) {
        // Range past EOF: either already complete or file shrank on server.
        if (validateEpubFile(partPath)) {
          transferComplete = true;
          break;
        }
        removePartialDownload(destPath);
        if (resetAfter416) {
          // A fresh copy also ended where the server says the file ends, still without a valid
          // ZIP directory: the server's file itself is incomplete, so retrying cannot help.
          outError = "EPUB download incomplete (truncated ZIP) - try again";
          hardFatal = true;
          break;
        }
        offset = 0;
        expectedTotal = 0;
        validator.clear();
        resetAfter416 = true;
        break;
      }

      if (invalidResponse) {
        // Server sent inconsistent 206 Range headers -> clear partial and retry cleanly from 0 once.
        removePartialDownload(destPath);
        offset = 0;
        expectedTotal = 0;
        validator.clear();
        stalled++;
        break;
      }

      if ((status == 200 || status == 206) && complete && offset >= kMinValidEpubBytes &&
          (expectedTotal == 0 || offset == expectedTotal)) {
        transferComplete = true;
        break;
      }

      // Persist progress on SD before retrying so even a power cut right here keeps resume state!
      if (offset > 0) {
        savePartialMeta(destPath, PartialMeta{downloadUrl, expectedTotal, validator});
      }

      if (status >= 400 && status < 500 && status != 408 && status != 429) {
        if (offset == 0) removePartialDownload(destPath);
        outError = httpErrorString("EPUB download", lastStatus);
        hardFatal = true;
        break;
      }

      // Mid-body drop or transient 5xx/429: count stall only if zero new bytes arrived.
      if (offset > attemptStartOffset) {
        stalled = 0;
      } else {
        stalled++;
      }
      LOG_INF("FREEBOOKS", "Transfer interrupted at %u/%u bytes (status=%d, complete=%d, stalled=%d)",
              static_cast<unsigned>(offset), static_cast<unsigned>(expectedTotal), status, complete ? 1 : 0, stalled);
      break;
    }

    if (hardFatal) return false;

    if (transferComplete) {
      if (onStage) onStage("Verifying EPUB integrity...");
      if (!validateEpubFile(partPath)) {
        // Truncated chunked transfer or corrupt non-ZIP payload!
        PartialInfo check;
        inspectPartialDownload(destPath, check);  // Deletes non-ZIP HTML pages automatically
        if (!check.exists) {
          outError = "Server did not return a valid EPUB file";
          return false;
        }
        // Valid ZIP start, missing EOCD (chunked transfer cut short): keep trying if stalls remain.
        stalled++;
        if (stalled >= kMaxConsecutiveStalls) {
          outError = "EPUB download incomplete (truncated ZIP) - try again";
          return false;
        }
        continue;
      }

      if (!Storage.replaceFile(partPath.c_str(), destPath.c_str())) {
        outError = "Failed committing EPUB to SD card";
        return false;
      }
      Storage.remove(buildPartMetaPath(destPath).c_str());
      Storage.remove((buildPartMetaPath(destPath) + ".tmp").c_str());
      outSavedBytes = offset;
      return true;
    }
  }

  if (outError.empty()) {
    if (offset > 0) {
      outError = "Interrupted at " + formatByteSize(offset) + " - open book again to resume";
    } else {
      outError = httpErrorString("EPUB download", lastStatus);
    }
  }
  return false;
}

#endif  // FREEBOOKS_HOST_TEST

}  // namespace freebooks
