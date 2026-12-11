#include "MangaDexClient.h"

#include <StreamingJsonParser.h>

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>

#ifndef NEKO_HOST_TEST
#include <Esp.h>
#include <Logging.h>
#include <Memory.h>

#include "network/HttpDownloader.h"
#endif

namespace neko {

namespace {

constexpr size_t kMaxMangaResults = 24;
constexpr size_t kMaxChapterResults = 40;
constexpr size_t kMaxPagesPerChapter = 250;

bool isHexChar(char c) {
  return (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
}

// ---------------------------------------------------------------------------
// SAX parser: /manga search & popular feed
// ---------------------------------------------------------------------------
class MangaSearchSax {
 public:
  MangaSearchSax(std::vector<MangaSummary>& out, int& total)
      : out_(out),
        total_(total),
        parser_(new (std::nothrow) StreamingJsonParser(
            JsonCallbacks{this, onKey, onString, onNumber, onBool, onNull, onObjStart, onObjEnd, onArrStart,
                          onArrEnd})) {}

  bool valid() const { return parser_ != nullptr; }
  bool hasError() const { return !parser_ || parser_->hasError(); }
  void feed(const char* data, size_t len) {
    if (parser_) parser_->feed(data, len);
  }
  bool ok() const { return resultOk_ && !hasError(); }

 private:
  enum class Scope : uint8_t {
    ROOT,
    DATA_ARRAY,
    MANGA_OBJ,
    ATTRS_OBJ,
    TITLE_OBJ,
    ALT_TITLES_ARR,
    ALT_TITLE_OBJ,
    SKIP,
  };

  std::vector<MangaSummary>& out_;
  int& total_;
  std::unique_ptr<StreamingJsonParser> parser_;

  std::vector<Scope> stack_;
  std::string pendingKey_;
  bool resultOk_ = false;

  MangaSummary cur_;
  std::string curTitleEn_;
  std::string curTitleJaRo_;
  std::string curTitleFallback_;
  std::string curAltTitleEn_;
  bool curIsManga_ = false;

  Scope topScope() const { return stack_.empty() ? Scope::ROOT : stack_.back(); }

  void resetCur() {
    cur_ = MangaSummary{};
    curTitleEn_.clear();
    curTitleJaRo_.clear();
    curTitleFallback_.clear();
    curAltTitleEn_.clear();
    curIsManga_ = false;
  }

  void commitCur() {
    if (out_.size() >= kMaxMangaResults) return;
    if (!curIsManga_ || !isValidUuid(cur_.id)) return;
    if (!curTitleEn_.empty()) {
      cur_.title = curTitleEn_;
    } else if (!curTitleJaRo_.empty()) {
      cur_.title = curTitleJaRo_;
    } else if (!curAltTitleEn_.empty()) {
      cur_.title = curAltTitleEn_;
    } else if (!curTitleFallback_.empty()) {
      cur_.title = curTitleFallback_;
    } else {
      return;
    }
    out_.push_back(std::move(cur_));
  }

  static void onKey(void* ctx, const char* key, size_t len) {
    auto* s = static_cast<MangaSearchSax*>(ctx);
    s->pendingKey_.assign(key, len);
  }

  static void onString(void* ctx, const char* val, size_t len) {
    auto* s = static_cast<MangaSearchSax*>(ctx);
    const Scope sc = s->topScope();
    if (sc == Scope::ROOT) {
      if (s->pendingKey_ == "result" && len == 2 && memcmp(val, "ok", 2) == 0) {
        s->resultOk_ = true;
      }
    } else if (sc == Scope::MANGA_OBJ) {
      if (s->pendingKey_ == "id") {
        s->cur_.id.assign(val, len);
      } else if (s->pendingKey_ == "type") {
        s->curIsManga_ = (len == 5 && memcmp(val, "manga", 5) == 0);
      }
    } else if (sc == Scope::ATTRS_OBJ) {
      if (s->pendingKey_ == "status") {
        s->cur_.status.assign(val, std::min<size_t>(len, 24));
      }
    } else if (sc == Scope::TITLE_OBJ) {
      const size_t capped = std::min<size_t>(len, 120);
      if (s->pendingKey_ == "en" && s->curTitleEn_.empty()) {
        s->curTitleEn_.assign(val, capped);
      } else if ((s->pendingKey_ == "ja-ro" || s->pendingKey_ == "en-us") && s->curTitleJaRo_.empty()) {
        s->curTitleJaRo_.assign(val, capped);
      } else if (s->curTitleFallback_.empty() && capped > 0) {
        s->curTitleFallback_.assign(val, capped);
      }
    } else if (sc == Scope::ALT_TITLE_OBJ) {
      if (s->pendingKey_ == "en" && s->curAltTitleEn_.empty() && len > 0) {
        s->curAltTitleEn_.assign(val, std::min<size_t>(len, 120));
      }
    }
    s->pendingKey_.clear();
  }

  static void onNumber(void* ctx, const char* val, size_t len) {
    auto* s = static_cast<MangaSearchSax*>(ctx);
    const Scope sc = s->topScope();
    char buf[24];
    const size_t n = std::min<size_t>(len, sizeof(buf) - 1);
    memcpy(buf, val, n);
    buf[n] = '\0';
    if (sc == Scope::ROOT && s->pendingKey_ == "total") {
      s->total_ = std::max(0, atoi(buf));
    } else if (sc == Scope::ATTRS_OBJ && s->pendingKey_ == "year") {
      const int y = atoi(buf);
      if (y > 1900 && y < 3000) s->cur_.year = static_cast<uint16_t>(y);
    }
    s->pendingKey_.clear();
  }

  static void onBool(void* ctx, bool) { static_cast<MangaSearchSax*>(ctx)->pendingKey_.clear(); }
  static void onNull(void* ctx) { static_cast<MangaSearchSax*>(ctx)->pendingKey_.clear(); }

  static void onObjStart(void* ctx) {
    auto* s = static_cast<MangaSearchSax*>(ctx);
    if (s->stack_.empty()) {
      s->stack_.push_back(Scope::ROOT);
    } else {
      const Scope parent = s->topScope();
      if (parent == Scope::DATA_ARRAY) {
        s->resetCur();
        s->stack_.push_back(Scope::MANGA_OBJ);
      } else if (parent == Scope::MANGA_OBJ && s->pendingKey_ == "attributes") {
        s->stack_.push_back(Scope::ATTRS_OBJ);
      } else if (parent == Scope::ATTRS_OBJ && s->pendingKey_ == "title") {
        s->stack_.push_back(Scope::TITLE_OBJ);
      } else if (parent == Scope::ALT_TITLES_ARR) {
        s->stack_.push_back(Scope::ALT_TITLE_OBJ);
      } else {
        s->stack_.push_back(Scope::SKIP);
      }
    }
    s->pendingKey_.clear();
  }

  static void onObjEnd(void* ctx) {
    auto* s = static_cast<MangaSearchSax*>(ctx);
    if (!s->stack_.empty()) {
      const Scope ended = s->stack_.back();
      s->stack_.pop_back();
      if (ended == Scope::MANGA_OBJ) {
        s->commitCur();
      }
    }
    s->pendingKey_.clear();
  }

  static void onArrStart(void* ctx) {
    auto* s = static_cast<MangaSearchSax*>(ctx);
    const Scope parent = s->topScope();
    if (parent == Scope::ROOT && s->pendingKey_ == "data") {
      s->stack_.push_back(Scope::DATA_ARRAY);
    } else if (parent == Scope::ATTRS_OBJ && s->pendingKey_ == "altTitles") {
      s->stack_.push_back(Scope::ALT_TITLES_ARR);
    } else {
      s->stack_.push_back(Scope::SKIP);
    }
    s->pendingKey_.clear();
  }

  static void onArrEnd(void* ctx) {
    auto* s = static_cast<MangaSearchSax*>(ctx);
    if (!s->stack_.empty()) s->stack_.pop_back();
    s->pendingKey_.clear();
  }
};

// ---------------------------------------------------------------------------
// SAX parser: /manga/{id}/feed chapter list
// ---------------------------------------------------------------------------
class ChapterFeedSax {
 public:
  ChapterFeedSax(std::vector<MangaChapter>& out, int& total)
      : out_(out),
        total_(total),
        parser_(new (std::nothrow) StreamingJsonParser(
            JsonCallbacks{this, onKey, onString, onNumber, onBool, onNull, onObjStart, onObjEnd, onArrStart,
                          onArrEnd})) {}

  bool valid() const { return parser_ != nullptr; }
  bool hasError() const { return !parser_ || parser_->hasError(); }
  void feed(const char* data, size_t len) {
    if (parser_) parser_->feed(data, len);
  }
  bool ok() const { return resultOk_ && !hasError(); }

 private:
  enum class Scope : uint8_t { ROOT, DATA_ARRAY, CHAPTER_OBJ, ATTRS_OBJ, SKIP };

  std::vector<MangaChapter>& out_;
  int& total_;
  std::unique_ptr<StreamingJsonParser> parser_;

  std::vector<Scope> stack_;
  std::string pendingKey_;
  bool resultOk_ = false;

  MangaChapter cur_;
  bool curIsChapter_ = false;
  bool curHasExternalUrl_ = false;

  Scope topScope() const { return stack_.empty() ? Scope::ROOT : stack_.back(); }

  void resetCur() {
    cur_ = MangaChapter{};
    curIsChapter_ = false;
    curHasExternalUrl_ = false;
  }

  void commitCur() {
    if (out_.size() >= kMaxChapterResults) return;
    if (!curIsChapter_ || !isValidUuid(cur_.id)) return;
    if (curHasExternalUrl_ || cur_.pages == 0) return;
    out_.push_back(std::move(cur_));
  }

  static void onKey(void* ctx, const char* key, size_t len) {
    static_cast<ChapterFeedSax*>(ctx)->pendingKey_.assign(key, len);
  }

  static void onString(void* ctx, const char* val, size_t len) {
    auto* s = static_cast<ChapterFeedSax*>(ctx);
    const Scope sc = s->topScope();
    if (sc == Scope::ROOT) {
      if (s->pendingKey_ == "result" && len == 2 && memcmp(val, "ok", 2) == 0) s->resultOk_ = true;
    } else if (sc == Scope::CHAPTER_OBJ) {
      if (s->pendingKey_ == "id") {
        s->cur_.id.assign(val, len);
      } else if (s->pendingKey_ == "type") {
        s->curIsChapter_ = (len == 7 && memcmp(val, "chapter", 7) == 0);
      }
    } else if (sc == Scope::ATTRS_OBJ) {
      if (s->pendingKey_ == "volume") {
        s->cur_.volume.assign(val, std::min<size_t>(len, 16));
      } else if (s->pendingKey_ == "chapter") {
        s->cur_.chapter.assign(val, std::min<size_t>(len, 16));
      } else if (s->pendingKey_ == "title") {
        s->cur_.title.assign(val, std::min<size_t>(len, 96));
      } else if (s->pendingKey_ == "externalUrl" && len > 0) {
        s->curHasExternalUrl_ = true;
      }
    }
    s->pendingKey_.clear();
  }

  static void onNumber(void* ctx, const char* val, size_t len) {
    auto* s = static_cast<ChapterFeedSax*>(ctx);
    const Scope sc = s->topScope();
    char buf[24];
    const size_t n = std::min<size_t>(len, sizeof(buf) - 1);
    memcpy(buf, val, n);
    buf[n] = '\0';
    if (sc == Scope::ROOT && s->pendingKey_ == "total") {
      s->total_ = std::max(0, atoi(buf));
    } else if (sc == Scope::ATTRS_OBJ && s->pendingKey_ == "pages") {
      const int p = atoi(buf);
      if (p > 0 && p <= 9999) s->cur_.pages = static_cast<uint16_t>(p);
    }
    s->pendingKey_.clear();
  }

  static void onBool(void* ctx, bool) { static_cast<ChapterFeedSax*>(ctx)->pendingKey_.clear(); }
  static void onNull(void* ctx) { static_cast<ChapterFeedSax*>(ctx)->pendingKey_.clear(); }

  static void onObjStart(void* ctx) {
    auto* s = static_cast<ChapterFeedSax*>(ctx);
    if (s->stack_.empty()) {
      s->stack_.push_back(Scope::ROOT);
    } else {
      const Scope parent = s->topScope();
      if (parent == Scope::DATA_ARRAY) {
        s->resetCur();
        s->stack_.push_back(Scope::CHAPTER_OBJ);
      } else if (parent == Scope::CHAPTER_OBJ && s->pendingKey_ == "attributes") {
        s->stack_.push_back(Scope::ATTRS_OBJ);
      } else {
        s->stack_.push_back(Scope::SKIP);
      }
    }
    s->pendingKey_.clear();
  }

  static void onObjEnd(void* ctx) {
    auto* s = static_cast<ChapterFeedSax*>(ctx);
    if (!s->stack_.empty()) {
      const Scope ended = s->stack_.back();
      s->stack_.pop_back();
      if (ended == Scope::CHAPTER_OBJ) s->commitCur();
    }
    s->pendingKey_.clear();
  }

  static void onArrStart(void* ctx) {
    auto* s = static_cast<ChapterFeedSax*>(ctx);
    if (s->topScope() == Scope::ROOT && s->pendingKey_ == "data") {
      s->stack_.push_back(Scope::DATA_ARRAY);
    } else {
      s->stack_.push_back(Scope::SKIP);
    }
    s->pendingKey_.clear();
  }

  static void onArrEnd(void* ctx) {
    auto* s = static_cast<ChapterFeedSax*>(ctx);
    if (!s->stack_.empty()) s->stack_.pop_back();
    s->pendingKey_.clear();
  }
};

// ---------------------------------------------------------------------------
// SAX parser: /at-home/server/{chapterId}
// ---------------------------------------------------------------------------
class AtHomeSax {
 public:
  explicit AtHomeSax(AtHomeInfo& out)
      : out_(out),
        parser_(new (std::nothrow) StreamingJsonParser(
            JsonCallbacks{this, onKey, onString, onNumber, onBool, onNull, onObjStart, onObjEnd, onArrStart,
                          onArrEnd})) {}

  bool valid() const { return parser_ != nullptr; }
  bool hasError() const { return !parser_ || parser_->hasError(); }
  void feed(const char* data, size_t len) {
    if (parser_) parser_->feed(data, len);
  }
  bool ok() const {
    return resultOk_ && !hasError() && isSafeHttpsBaseUrl(out_.baseUrl) && isSafeHash(out_.hash) &&
           (!out_.dataSaverPages.empty() || !out_.dataPages.empty());
  }

 private:
  enum class Scope : uint8_t { ROOT, CHAPTER_OBJ, DATA_ARR, DATA_SAVER_ARR, SKIP };

  AtHomeInfo& out_;
  std::unique_ptr<StreamingJsonParser> parser_;
  std::vector<Scope> stack_;
  std::string pendingKey_;
  bool resultOk_ = false;

  Scope topScope() const { return stack_.empty() ? Scope::ROOT : stack_.back(); }

  static void onKey(void* ctx, const char* key, size_t len) {
    static_cast<AtHomeSax*>(ctx)->pendingKey_.assign(key, len);
  }

  static void onString(void* ctx, const char* val, size_t len) {
    auto* s = static_cast<AtHomeSax*>(ctx);
    const Scope sc = s->topScope();
    if (sc == Scope::ROOT) {
      if (s->pendingKey_ == "result" && len == 2 && memcmp(val, "ok", 2) == 0) {
        s->resultOk_ = true;
      } else if (s->pendingKey_ == "baseUrl") {
        std::string u(val, len);
        while (!u.empty() && u.back() == '/') u.pop_back();
        if (isSafeHttpsBaseUrl(u)) s->out_.baseUrl = std::move(u);
      }
    } else if (sc == Scope::CHAPTER_OBJ) {
      if (s->pendingKey_ == "hash") {
        std::string h(val, len);
        if (isSafeHash(h)) s->out_.hash = std::move(h);
      }
    } else if (sc == Scope::DATA_SAVER_ARR) {
      if (s->out_.dataSaverPages.size() < kMaxPagesPerChapter) {
        std::string fn(val, len);
        if (isSafePageFilename(fn)) s->out_.dataSaverPages.push_back(std::move(fn));
      }
    } else if (sc == Scope::DATA_ARR) {
      if (s->out_.dataPages.size() < kMaxPagesPerChapter) {
        std::string fn(val, len);
        if (isSafePageFilename(fn)) s->out_.dataPages.push_back(std::move(fn));
      }
    }
    s->pendingKey_.clear();
  }

  static void onNumber(void* ctx, const char*, size_t) { static_cast<AtHomeSax*>(ctx)->pendingKey_.clear(); }
  static void onBool(void* ctx, bool) { static_cast<AtHomeSax*>(ctx)->pendingKey_.clear(); }
  static void onNull(void* ctx) { static_cast<AtHomeSax*>(ctx)->pendingKey_.clear(); }

  static void onObjStart(void* ctx) {
    auto* s = static_cast<AtHomeSax*>(ctx);
    if (s->stack_.empty()) {
      s->stack_.push_back(Scope::ROOT);
    } else if (s->topScope() == Scope::ROOT && s->pendingKey_ == "chapter") {
      s->stack_.push_back(Scope::CHAPTER_OBJ);
    } else {
      s->stack_.push_back(Scope::SKIP);
    }
    s->pendingKey_.clear();
  }

  static void onObjEnd(void* ctx) {
    auto* s = static_cast<AtHomeSax*>(ctx);
    if (!s->stack_.empty()) s->stack_.pop_back();
    s->pendingKey_.clear();
  }

  static void onArrStart(void* ctx) {
    auto* s = static_cast<AtHomeSax*>(ctx);
    if (s->topScope() == Scope::CHAPTER_OBJ && s->pendingKey_ == "dataSaver") {
      s->stack_.push_back(Scope::DATA_SAVER_ARR);
    } else if (s->topScope() == Scope::CHAPTER_OBJ && s->pendingKey_ == "data") {
      s->stack_.push_back(Scope::DATA_ARR);
    } else {
      s->stack_.push_back(Scope::SKIP);
    }
    s->pendingKey_.clear();
  }

  static void onArrEnd(void* ctx) {
    auto* s = static_cast<AtHomeSax*>(ctx);
    if (!s->stack_.empty()) s->stack_.pop_back();
    s->pendingKey_.clear();
  }
};

}  // namespace

std::string AtHomeInfo::pageUrl(size_t index) const {
  const auto& pages = preferredPages();
  if (index >= pages.size() || !isSafeHttpsBaseUrl(baseUrl) || !isSafeHash(hash)) return {};
  if (!isSafePageFilename(pages[index])) return {};
  return baseUrl + (useDataSaver() ? "/data-saver/" : "/data/") + hash + "/" + pages[index];
}

bool isValidUuid(const std::string& id) {
  if (id.size() != 36) return false;
  for (size_t i = 0; i < 36; ++i) {
    if (i == 8 || i == 13 || i == 18 || i == 23) {
      if (id[i] != '-') return false;
    } else if (!isHexChar(id[i])) {
      return false;
    }
  }
  return true;
}

bool isSafeHttpsBaseUrl(const std::string& url) {
  if (url.size() < 12 || url.size() > 160) return false;
  if (url.compare(0, 8, "https://") != 0) return false;
  // Require non-empty host without userinfo, query, fragment, whitespace, or control chars
  for (size_t i = 8; i < url.size(); ++i) {
    const unsigned char c = static_cast<unsigned char>(url[i]);
    if (c <= 0x20 || c >= 0x7F || c == '@' || c == '?' || c == '#' || c == '\\') return false;
  }
  // Host portion must contain at least one dot (no bare localhost/single-label SSRF)
  const size_t slashPos = url.find('/', 8);
  const std::string host = url.substr(8, slashPos == std::string::npos ? std::string::npos : slashPos - 8);
  if (host.empty() || host.find('.') == std::string::npos) return false;
  if (host.front() == '.' || host.back() == '.') return false;
  return true;
}

bool isSafeHash(const std::string& hash) {
  if (hash.empty() || hash.size() > 96) return false;
  for (char c : hash) {
    if (!isHexChar(c) && c != '-' && c != '_') return false;
  }
  return true;
}

bool isSafePageFilename(const std::string& name) {
  if (name.empty() || name.size() > 128 || name[0] == '.') return false;
  if (name.find("..") != std::string::npos) return false;
  for (unsigned char c : name) {
    if (c <= 0x20 || c >= 0x7F || c == '/' || c == '\\' || c == '?' || c == '#' || c == '%') return false;
  }
  return true;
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

std::string sanitizePathComponent(const std::string& raw, size_t maxLen) {
  std::string out;
  out.reserve(std::min(raw.size(), maxLen));
  bool prevSpace = false;
  for (unsigned char c : raw) {
    if (out.size() >= maxLen) break;
    // Strip FAT32-illegal characters, path separators, control chars, and non-ASCII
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
  // Trim leading/trailing spaces and dots (avoid ".", "..", hidden dotfiles, FAT trailing dot issues)
  while (!out.empty() && (out.front() == ' ' || out.front() == '.')) out.erase(out.begin());
  while (!out.empty() && (out.back() == ' ' || out.back() == '.')) out.pop_back();
  // Collapse any remaining ".." sequence
  size_t pos = 0;
  while ((pos = out.find("..", pos)) != std::string::npos) {
    out.replace(pos, 2, "_");
  }
  if (out.empty()) return "Untitled";
  return out;
}

std::string formatChapterFilename(const std::string& chapterNum, const std::string& chapterId) {
  std::string cleanNum;
  for (char c : chapterNum) {
    if ((c >= '0' && c <= '9') || c == '.') cleanNum.push_back(c);
  }
  while (!cleanNum.empty() && cleanNum.front() == '.') cleanNum.erase(cleanNum.begin());
  while (!cleanNum.empty() && cleanNum.back() == '.') cleanNum.pop_back();

  if (cleanNum.empty()) {
    const std::string suffix = chapterId.size() >= 8 ? chapterId.substr(0, 8) : sanitizePathComponent(chapterId, 8);
    return "Ch_Oneshot_" + suffix + ".xtc";
  }

  // Zero-pad the integer part to 4 digits so alphabetical SD listings sort in exact chapter order
  const size_t dot = cleanNum.find('.');
  std::string intPart = (dot == std::string::npos) ? cleanNum : cleanNum.substr(0, dot);
  std::string fracPart = (dot == std::string::npos) ? "" : cleanNum.substr(dot);
  while (intPart.size() < 4) intPart.insert(intPart.begin(), '0');
  return "Ch_" + intPart + fracPart + ".xtc";
}

std::string buildChapterXtcPath(const std::string& mangaTitle, const std::string& chapterNum,
                                const std::string& chapterId) {
  return "/Manga/" + sanitizePathComponent(mangaTitle, 44) + "/" + formatChapterFilename(chapterNum, chapterId);
}

std::string buildSearchUrl(const std::string& query, int limit, int offset) {
  const int safeLimit = std::max(1, std::min(limit, static_cast<int>(kMaxMangaResults)));
  const int safeOffset = std::max(0, offset);
  std::string url = "https://api.mangadex.org/manga?limit=" + std::to_string(safeLimit) +
                    "&offset=" + std::to_string(safeOffset) +
                    "&availableTranslatedLanguage[]=en&contentRating[]=safe&contentRating[]=suggestive"
                    "&order[followedCount]=desc";
  if (!query.empty()) {
    url += "&title=" + urlEncode(query);
  }
  return url;
}

std::string buildChapterFeedUrl(const std::string& mangaId, int limit, int offset) {
  if (!isValidUuid(mangaId)) return {};
  const int safeLimit = std::max(1, std::min(limit, static_cast<int>(kMaxChapterResults)));
  const int safeOffset = std::max(0, offset);
  return "https://api.mangadex.org/manga/" + mangaId + "/feed?translatedLanguage[]=en&order[chapter]=asc&limit=" +
         std::to_string(safeLimit) + "&offset=" + std::to_string(safeOffset) +
         "&contentRating[]=safe&contentRating[]=suggestive&includeEmptyPages=0&includeExternalUrl=0";
}

std::string buildAtHomeUrl(const std::string& chapterId) {
  if (!isValidUuid(chapterId)) return {};
  return "https://api.mangadex.org/at-home/server/" + chapterId;
}

bool parseMangaSearchJson(const std::string& json, std::vector<MangaSummary>& outManga, int& outTotal) {
  outManga.clear();
  outTotal = 0;
  MangaSearchSax sax(outManga, outTotal);
  if (!sax.valid()) return false;
  sax.feed(json.data(), json.size());
  return sax.ok();
}

bool parseChapterFeedJson(const std::string& json, std::vector<MangaChapter>& outChapters, int& outTotal) {
  outChapters.clear();
  outTotal = 0;
  ChapterFeedSax sax(outChapters, outTotal);
  if (!sax.valid()) return false;
  sax.feed(json.data(), json.size());
  return sax.ok();
}

bool parseAtHomeServerJson(const std::string& json, AtHomeInfo& outInfo) {
  outInfo = AtHomeInfo{};
  AtHomeSax sax(outInfo);
  if (!sax.valid()) return false;
  sax.feed(json.data(), json.size());
  return sax.ok();
}

#ifndef NEKO_HOST_TEST

namespace {
bool hasTlsHeadroom(std::string& outError) {
  const uint32_t freeHeap = ESP.getFreeHeap();
  const uint32_t maxAlloc = ESP.getMaxAllocHeap();
  if (freeHeap < HttpDownloader::MIN_TLS_FREE_HEAP || maxAlloc < HttpDownloader::MIN_TLS_MAX_ALLOC) {
    char buf[96];
    snprintf(buf, sizeof(buf), "Low memory for HTTPS (%u KB free)", static_cast<unsigned>(freeHeap / 1024));
    outError = buf;
    LOG_ERR("NEKO", "%s (maxAlloc=%u)", buf, static_cast<unsigned>(maxAlloc));
    return false;
  }
  return true;
}

std::string httpErrorString(const char* op, int status) {
  char buf[80];
  if (status == 429) {
    snprintf(buf, sizeof(buf), "MangaDex rate-limited (429). Wait a moment.");
  } else if (status > 0) {
    snprintf(buf, sizeof(buf), "%s failed (HTTP %d)", op, status);
  } else {
    snprintf(buf, sizeof(buf), "%s failed (network/TLS error)", op);
  }
  return buf;
}
}  // namespace

bool fetchMangaList(const std::string& query, int limit, int offset, std::vector<MangaSummary>& outManga, int& outTotal,
                    std::string& outError) {
  outManga.clear();
  outTotal = 0;
  outError.clear();
  if (!hasTlsHeadroom(outError)) return false;

  const std::string url = buildSearchUrl(query, limit, offset);
  MangaSearchSax sax(outManga, outTotal);
  if (!sax.valid()) {
    outError = "Out of memory initializing JSON parser";
    return false;
  }

  int status = 0;
  HttpDownloader::FetchOptions opts;
  opts.accept = "application/json";
  opts.statusOut = &status;

  const bool fetched = HttpDownloader::fetchUrl(
      url,
      [&sax](const uint8_t* data, size_t len) {
        sax.feed(reinterpret_cast<const char*>(data), len);
        return !sax.hasError();
      },
      opts);
  if (!fetched) {
    outError = httpErrorString("Search", status);
    return false;
  }
  if (!sax.ok()) {
    outError = "Invalid MangaDex search response";
    return false;
  }
  return true;
}

bool fetchChapterList(const std::string& mangaId, int limit, int offset, std::vector<MangaChapter>& outChapters,
                      int& outTotal, std::string& outError) {
  outChapters.clear();
  outTotal = 0;
  outError.clear();
  if (!isValidUuid(mangaId)) {
    outError = "Invalid manga ID";
    return false;
  }
  if (!hasTlsHeadroom(outError)) return false;

  const std::string url = buildChapterFeedUrl(mangaId, limit, offset);
  ChapterFeedSax sax(outChapters, outTotal);
  if (!sax.valid()) {
    outError = "Out of memory initializing JSON parser";
    return false;
  }

  int status = 0;
  HttpDownloader::FetchOptions opts;
  opts.accept = "application/json";
  opts.statusOut = &status;

  const bool fetched = HttpDownloader::fetchUrl(
      url,
      [&sax](const uint8_t* data, size_t len) {
        sax.feed(reinterpret_cast<const char*>(data), len);
        return !sax.hasError();
      },
      opts);
  if (!fetched) {
    outError = httpErrorString("Chapter list", status);
    return false;
  }
  if (!sax.ok()) {
    outError = "Invalid MangaDex chapter response";
    return false;
  }
  return true;
}

bool fetchAtHomeServer(const std::string& chapterId, AtHomeInfo& outInfo, std::string& outError) {
  outInfo = AtHomeInfo{};
  outError.clear();
  if (!isValidUuid(chapterId)) {
    outError = "Invalid chapter ID";
    return false;
  }
  if (!hasTlsHeadroom(outError)) return false;

  const std::string url = buildAtHomeUrl(chapterId);
  AtHomeSax sax(outInfo);
  if (!sax.valid()) {
    outError = "Out of memory initializing JSON parser";
    return false;
  }

  int status = 0;
  HttpDownloader::FetchOptions opts;
  opts.accept = "application/json";
  opts.statusOut = &status;

  const bool fetched = HttpDownloader::fetchUrl(
      url,
      [&sax](const uint8_t* data, size_t len) {
        sax.feed(reinterpret_cast<const char*>(data), len);
        return !sax.hasError();
      },
      opts);
  if (!fetched) {
    outError = httpErrorString("Chapter server", status);
    return false;
  }
  if (!sax.ok()) {
    outError = "No downloadable pages in chapter";
    return false;
  }
  return true;
}

bool downloadPageToFile(const std::string& url, const std::string& destPath, const bool* cancelFlag,
                        std::string& outError) {
  outError.clear();
  if (url.compare(0, 8, "https://") != 0) {
    outError = "Refused non-HTTPS page URL";
    return false;
  }
  if (!hasTlsHeadroom(outError)) return false;

  const auto err = HttpDownloader::downloadToFile(url, destPath, nullptr, cancelFlag);
  if (err == HttpDownloader::OK) return true;
  if (err == HttpDownloader::ABORTED) {
    outError = "Download cancelled";
  } else if (err == HttpDownloader::FILE_ERROR) {
    outError = "SD card write error";
  } else {
    outError = httpErrorString("Page download", HttpDownloader::lastStatus());
  }
  return false;
}

#endif  // NEKO_HOST_TEST

}  // namespace neko
