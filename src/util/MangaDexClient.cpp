#include "MangaDexClient.h"

#include <StreamingJsonParser.h>

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>

#ifndef NEKO_HOST_TEST
#include <Arduino.h>
#include <Esp.h>
#include <HalStorage.h>
#include <Logging.h>
#include <Memory.h>
#include <SecureHttpClient.h>
#include <TlsTrust.h>

#include "network/HttpDownloader.h"
#include "network/WifiPowerSaveGuard.h"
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
                          onArrEnd, onStringPrefix})) {}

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
    REL_ARRAY,
    REL_OBJ,
    REL_ATTRS_OBJ,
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
  bool curRelIsCover_ = false;
  std::string curRelFileName_;

  Scope topScope() const { return stack_.empty() ? Scope::ROOT : stack_.back(); }

  void resetCur() {
    cur_ = MangaSummary{};
    curTitleEn_.clear();
    curTitleJaRo_.clear();
    curTitleFallback_.clear();
    curAltTitleEn_.clear();
    curIsManga_ = false;
    curRelIsCover_ = false;
    curRelFileName_.clear();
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
    } else if (sc == Scope::REL_OBJ) {
      if (s->pendingKey_ == "type") {
        s->curRelIsCover_ = (len == 9 && memcmp(val, "cover_art", 9) == 0);
      }
    } else if (sc == Scope::REL_ATTRS_OBJ) {
      if (s->pendingKey_ == "fileName" && len > 0) {
        s->curRelFileName_.assign(val, std::min<size_t>(len, 128));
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
  static void onStringPrefix(void* ctx, const char*, size_t) { static_cast<MangaSearchSax*>(ctx)->pendingKey_.clear(); }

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
      } else if (parent == Scope::REL_ARRAY) {
        s->curRelIsCover_ = false;
        s->curRelFileName_.clear();
        s->stack_.push_back(Scope::REL_OBJ);
      } else if (parent == Scope::REL_OBJ && s->pendingKey_ == "attributes") {
        s->stack_.push_back(Scope::REL_ATTRS_OBJ);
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
      if (ended == Scope::REL_OBJ) {
        if (s->curRelIsCover_ && s->cur_.coverFile.empty() && isSafePageFilename(s->curRelFileName_)) {
          s->cur_.coverFile = std::move(s->curRelFileName_);
        }
        s->curRelIsCover_ = false;
        s->curRelFileName_.clear();
      } else if (ended == Scope::MANGA_OBJ) {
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
    } else if (parent == Scope::MANGA_OBJ && s->pendingKey_ == "relationships") {
      s->stack_.push_back(Scope::REL_ARRAY);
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
// SAX parser: /manga/<id>?includes[]=cover_art (single manga cover filename)
// ---------------------------------------------------------------------------
class MangaDetailCoverSax {
 public:
  explicit MangaDetailCoverSax(std::string& outCover)
      : outCover_(outCover),
        parser_(new (std::nothrow) StreamingJsonParser(
            JsonCallbacks{this, onKey, onString, onNumber, onBool, onNull, onObjStart, onObjEnd, onArrStart,
                          onArrEnd, onStringPrefix})) {}

  bool valid() const { return parser_ != nullptr; }
  bool hasError() const { return !parser_ || parser_->hasError(); }
  void feed(const char* data, size_t len) {
    if (parser_) parser_->feed(data, len);
  }
  bool ok() const { return resultOk_ && !hasError(); }

 private:
  enum class Scope : uint8_t {
    ROOT,
    DATA_OBJ,
    REL_ARRAY,
    REL_OBJ,
    REL_ATTRS_OBJ,
    SKIP,
  };

  std::string& outCover_;
  std::unique_ptr<StreamingJsonParser> parser_;
  std::vector<Scope> stack_;
  std::string pendingKey_;
  bool resultOk_ = false;
  bool curRelIsCover_ = false;
  std::string curRelFileName_;

  Scope topScope() const { return stack_.empty() ? Scope::ROOT : stack_.back(); }

  static void onKey(void* ctx, const char* key, size_t len) {
    static_cast<MangaDetailCoverSax*>(ctx)->pendingKey_.assign(key, len);
  }

  static void onString(void* ctx, const char* val, size_t len) {
    auto* s = static_cast<MangaDetailCoverSax*>(ctx);
    const Scope sc = s->topScope();
    if (sc == Scope::ROOT) {
      if (s->pendingKey_ == "result" && len == 2 && memcmp(val, "ok", 2) == 0) {
        s->resultOk_ = true;
      }
    } else if (sc == Scope::REL_OBJ) {
      if (s->pendingKey_ == "type") {
        s->curRelIsCover_ = (len == 9 && memcmp(val, "cover_art", 9) == 0);
      }
    } else if (sc == Scope::REL_ATTRS_OBJ) {
      if (s->pendingKey_ == "fileName" && len > 0) {
        s->curRelFileName_.assign(val, std::min<size_t>(len, 128));
      }
    }
    s->pendingKey_.clear();
  }

  static void onNumber(void* ctx, const char*, size_t) { static_cast<MangaDetailCoverSax*>(ctx)->pendingKey_.clear(); }
  static void onBool(void* ctx, bool) { static_cast<MangaDetailCoverSax*>(ctx)->pendingKey_.clear(); }
  static void onNull(void* ctx) { static_cast<MangaDetailCoverSax*>(ctx)->pendingKey_.clear(); }
  static void onStringPrefix(void* ctx, const char*, size_t) {
    static_cast<MangaDetailCoverSax*>(ctx)->pendingKey_.clear();
  }

  static void onObjStart(void* ctx) {
    auto* s = static_cast<MangaDetailCoverSax*>(ctx);
    if (s->stack_.empty()) {
      s->stack_.push_back(Scope::ROOT);
    } else {
      const Scope parent = s->topScope();
      if (parent == Scope::ROOT && s->pendingKey_ == "data") {
        s->stack_.push_back(Scope::DATA_OBJ);
      } else if (parent == Scope::REL_ARRAY) {
        s->curRelIsCover_ = false;
        s->curRelFileName_.clear();
        s->stack_.push_back(Scope::REL_OBJ);
      } else if (parent == Scope::REL_OBJ && s->pendingKey_ == "attributes") {
        s->stack_.push_back(Scope::REL_ATTRS_OBJ);
      } else {
        s->stack_.push_back(Scope::SKIP);
      }
    }
    s->pendingKey_.clear();
  }

  static void onObjEnd(void* ctx) {
    auto* s = static_cast<MangaDetailCoverSax*>(ctx);
    if (!s->stack_.empty()) {
      const Scope ended = s->stack_.back();
      s->stack_.pop_back();
      if (ended == Scope::REL_OBJ) {
        if (s->curRelIsCover_ && s->outCover_.empty() && isSafePageFilename(s->curRelFileName_)) {
          s->outCover_ = std::move(s->curRelFileName_);
        }
        s->curRelIsCover_ = false;
        s->curRelFileName_.clear();
      }
    }
    s->pendingKey_.clear();
  }

  static void onArrStart(void* ctx) {
    auto* s = static_cast<MangaDetailCoverSax*>(ctx);
    const Scope parent = s->topScope();
    if (parent == Scope::DATA_OBJ && s->pendingKey_ == "relationships") {
      s->stack_.push_back(Scope::REL_ARRAY);
    } else {
      s->stack_.push_back(Scope::SKIP);
    }
    s->pendingKey_.clear();
  }

  static void onArrEnd(void* ctx) {
    auto* s = static_cast<MangaDetailCoverSax*>(ctx);
    if (!s->stack_.empty()) s->stack_.pop_back();
    s->pendingKey_.clear();
  }
};

// ---------------------------------------------------------------------------
// SAX parser: /chapter?...&includes[]=manga (latest directly hosted EN manga)
// ---------------------------------------------------------------------------
class LatestReadableSax {
 public:
  LatestReadableSax(std::vector<MangaSummary>& out, int& total)
      : out_(out),
        total_(total),
        parser_(new (std::nothrow) StreamingJsonParser(
            JsonCallbacks{this, onKey, onString, onNumber, onBool, onNull, onObjStart, onObjEnd, onArrStart,
                          onArrEnd, onStringPrefix})) {}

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
    CHAPTER_OBJ,
    REL_ARRAY,
    REL_OBJ,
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
    for (const auto& existing : out_) {
      if (existing.id == cur_.id) return;
    }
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
    static_cast<LatestReadableSax*>(ctx)->pendingKey_.assign(key, len);
  }

  static void onString(void* ctx, const char* val, size_t len) {
    auto* s = static_cast<LatestReadableSax*>(ctx);
    const Scope sc = s->topScope();
    if (sc == Scope::ROOT) {
      if (s->pendingKey_ == "result" && len == 2 && memcmp(val, "ok", 2) == 0) {
        s->resultOk_ = true;
      }
    } else if (sc == Scope::REL_OBJ) {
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
    auto* s = static_cast<LatestReadableSax*>(ctx);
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

  static void onBool(void* ctx, bool) { static_cast<LatestReadableSax*>(ctx)->pendingKey_.clear(); }
  static void onNull(void* ctx) { static_cast<LatestReadableSax*>(ctx)->pendingKey_.clear(); }
  static void onStringPrefix(void* ctx, const char*, size_t) {
    static_cast<LatestReadableSax*>(ctx)->pendingKey_.clear();
  }

  static void onObjStart(void* ctx) {
    auto* s = static_cast<LatestReadableSax*>(ctx);
    if (s->stack_.empty()) {
      s->stack_.push_back(Scope::ROOT);
    } else {
      const Scope parent = s->topScope();
      if (parent == Scope::DATA_ARRAY) {
        s->stack_.push_back(Scope::CHAPTER_OBJ);
      } else if (parent == Scope::REL_ARRAY) {
        s->resetCur();
        s->stack_.push_back(Scope::REL_OBJ);
      } else if (parent == Scope::REL_OBJ && s->pendingKey_ == "attributes") {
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
    auto* s = static_cast<LatestReadableSax*>(ctx);
    if (!s->stack_.empty()) {
      const Scope ended = s->stack_.back();
      s->stack_.pop_back();
      if (ended == Scope::REL_OBJ) {
        s->commitCur();
      }
    }
    s->pendingKey_.clear();
  }

  static void onArrStart(void* ctx) {
    auto* s = static_cast<LatestReadableSax*>(ctx);
    const Scope parent = s->topScope();
    if (parent == Scope::ROOT && s->pendingKey_ == "data") {
      s->stack_.push_back(Scope::DATA_ARRAY);
    } else if (parent == Scope::CHAPTER_OBJ && s->pendingKey_ == "relationships") {
      s->stack_.push_back(Scope::REL_ARRAY);
    } else if (parent == Scope::ATTRS_OBJ && s->pendingKey_ == "altTitles") {
      s->stack_.push_back(Scope::ALT_TITLES_ARR);
    } else {
      s->stack_.push_back(Scope::SKIP);
    }
    s->pendingKey_.clear();
  }

  static void onArrEnd(void* ctx) {
    auto* s = static_cast<LatestReadableSax*>(ctx);
    if (!s->stack_.empty()) s->stack_.pop_back();
    s->pendingKey_.clear();
  }
};

// ---------------------------------------------------------------------------
// SAX parser: tiny root total probe (distinguishes external-only vs missing)
// ---------------------------------------------------------------------------
class TotalOnlySax {
 public:
  explicit TotalOnlySax(int& total)
      : total_(total),
        parser_(new (std::nothrow) StreamingJsonParser(
            JsonCallbacks{this, onKey, onString, onNumber, onBool, onNull, onObjStart, onObjEnd, onArrStart,
                          onArrEnd, onStringPrefix})) {}

  bool valid() const { return parser_ != nullptr; }
  bool hasError() const { return !parser_ || parser_->hasError(); }
  void feed(const char* data, size_t len) {
    if (parser_) parser_->feed(data, len);
  }
  bool ok() const { return resultOk_ && !hasError(); }

 private:
  int& total_;
  std::unique_ptr<StreamingJsonParser> parser_;
  int depth_ = 0;
  std::string pendingKey_;
  bool resultOk_ = false;

  static void onKey(void* ctx, const char* key, size_t len) {
    auto* s = static_cast<TotalOnlySax*>(ctx);
    if (s->depth_ == 1) s->pendingKey_.assign(key, len);
  }
  static void onString(void* ctx, const char* val, size_t len) {
    auto* s = static_cast<TotalOnlySax*>(ctx);
    if (s->depth_ == 1 && s->pendingKey_ == "result" && len == 2 && memcmp(val, "ok", 2) == 0) s->resultOk_ = true;
    s->pendingKey_.clear();
  }
  static void onNumber(void* ctx, const char* val, size_t len) {
    auto* s = static_cast<TotalOnlySax*>(ctx);
    if (s->depth_ == 1 && s->pendingKey_ == "total") {
      char buf[24];
      const size_t n = std::min<size_t>(len, sizeof(buf) - 1);
      memcpy(buf, val, n);
      buf[n] = '\0';
      s->total_ = std::max(0, atoi(buf));
    }
    s->pendingKey_.clear();
  }
  static void onBool(void* ctx, bool) { static_cast<TotalOnlySax*>(ctx)->pendingKey_.clear(); }
  static void onNull(void* ctx) { static_cast<TotalOnlySax*>(ctx)->pendingKey_.clear(); }
  static void onStringPrefix(void* ctx, const char*, size_t) { static_cast<TotalOnlySax*>(ctx)->pendingKey_.clear(); }
  static void onObjStart(void* ctx) {
    auto* s = static_cast<TotalOnlySax*>(ctx);
    s->depth_++;
    s->pendingKey_.clear();
  }
  static void onObjEnd(void* ctx) {
    auto* s = static_cast<TotalOnlySax*>(ctx);
    if (s->depth_ > 0) s->depth_--;
    s->pendingKey_.clear();
  }
  static void onArrStart(void* ctx) {
    auto* s = static_cast<TotalOnlySax*>(ctx);
    s->depth_++;
    s->pendingKey_.clear();
  }
  static void onArrEnd(void* ctx) {
    auto* s = static_cast<TotalOnlySax*>(ctx);
    if (s->depth_ > 0) s->depth_--;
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
                          onArrEnd, onStringPrefix})) {}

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
  static void onStringPrefix(void* ctx, const char*, size_t) {
    static_cast<ChapterFeedSax*>(ctx)->pendingKey_.clear();
  }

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
                          onArrEnd, onStringPrefix})) {}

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
  static void onStringPrefix(void* ctx, const char*, size_t) { static_cast<AtHomeSax*>(ctx)->pendingKey_.clear(); }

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

std::string AtHomeInfo::fullPageUrl(size_t index) const {
  if (index >= dataPages.size() || !isSafeHttpsBaseUrl(baseUrl) || !isSafeHash(hash)) return {};
  if (!isSafePageFilename(dataPages[index])) return {};
  return baseUrl + "/data/" + hash + "/" + dataPages[index];
}

std::string AtHomeInfo::dataSaverPageUrl(size_t index) const {
  if (index >= dataSaverPages.size() || !isSafeHttpsBaseUrl(baseUrl) || !isSafeHash(hash)) return {};
  if (!isSafePageFilename(dataSaverPages[index])) return {};
  return baseUrl + "/data-saver/" + hash + "/" + dataSaverPages[index];
}

std::string AtHomeInfo::pageUrl(size_t index) const {
  if (!dataPages.empty()) return fullPageUrl(index);
  return dataSaverPageUrl(index);
}

std::string AtHomeInfo::fallbackPageUrl(size_t index) const {
  if (!dataPages.empty()) return dataSaverPageUrl(index);
  return {};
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

std::string buildSeriesCoverPath(const std::string& mangaTitle) {
  return "/Manga/" + sanitizePathComponent(mangaTitle, 44) + "/.cover.jpg";
}

std::string extractUrlOrigin(const std::string& url) {
  const size_t schemeEnd = url.find("://");
  if (schemeEnd == std::string::npos) return {};
  const size_t hostStart = schemeEnd + 3;
  if (hostStart >= url.size()) return {};
  const size_t pathStart = url.find('/', hostStart);
  return pathStart == std::string::npos ? url : url.substr(0, pathStart);
}

bool chapterDownloadMeetsCompleteness(size_t downloadedPages, size_t expectedPages) {
  if (expectedPages == 0 || downloadedPages == 0) return false;
  if (expectedPages <= 2) return downloadedPages == expectedPages;
  // Require at least 80% of chapter pages (ceil(expected * 0.8)) so a dropped TLS
  // session never silently saves a broken 1-page XTC chapter.
  const size_t minRequired = std::max<size_t>(2, (expectedPages * 8 + 9) / 10);
  return downloadedPages >= minRequired;
}

std::string buildSearchUrl(const std::string& query, int limit, int offset) {
  const int safeLimit = std::max(1, std::min(limit, static_cast<int>(kMaxMangaResults)));
  const int safeOffset = std::max(0, offset);
  std::string url = "https://api.mangadex.org/manga?limit=" + std::to_string(safeLimit) +
                    "&offset=" + std::to_string(safeOffset) +
                    "&availableTranslatedLanguage%5B%5D=en&hasAvailableChapters=true"
                    "&contentRating%5B%5D=safe&contentRating%5B%5D=suggestive&includes%5B%5D=cover_art";
  if (!query.empty()) {
    url += "&order%5Brelevance%5D=desc&title=" + urlEncode(query);
  } else {
    url += "&order%5BlatestUploadedChapter%5D=desc";
  }
  return url;
}

std::string buildLatestReadableUrl(int limit, int offset) {
  const int safeLimit = std::max(1, std::min(limit, static_cast<int>(kMaxMangaResults)));
  const int safeOffset = std::max(0, offset);
  return "https://api.mangadex.org/chapter?limit=" + std::to_string(safeLimit) +
         "&offset=" + std::to_string(safeOffset) +
         "&translatedLanguage%5B%5D=en&includeEmptyPages=0&includeExternalUrl=0"
         "&contentRating%5B%5D=safe&contentRating%5B%5D=suggestive"
         "&order%5BreadableAt%5D=desc&includes%5B%5D=manga";
}

std::string buildMangaDetailUrl(const std::string& mangaId) {
  if (!isValidUuid(mangaId)) return {};
  return "https://api.mangadex.org/manga/" + mangaId + "?includes%5B%5D=cover_art";
}

std::string buildCoverImageUrl(const std::string& mangaId, const std::string& coverFilename, int sizePx) {
  if (!isValidUuid(mangaId) || !isSafePageFilename(coverFilename)) return {};
  std::string url = "https://uploads.mangadex.org/covers/" + mangaId + "/" + coverFilename;
  if (sizePx == 256) {
    url += ".256.jpg";
  } else if (sizePx == 512) {
    url += ".512.jpg";
  }
  return url;
}

std::string buildChapterFeedUrl(const std::string& mangaId, int limit, int offset) {
  if (!isValidUuid(mangaId)) return {};
  const int safeLimit = std::max(1, std::min(limit, static_cast<int>(kMaxChapterResults)));
  const int safeOffset = std::max(0, offset);
  return "https://api.mangadex.org/manga/" + mangaId +
         "/feed?translatedLanguage%5B%5D=en&order%5Bchapter%5D=asc&limit=" + std::to_string(safeLimit) +
         "&offset=" + std::to_string(safeOffset) +
         "&contentRating%5B%5D=safe&contentRating%5B%5D=suggestive&includeEmptyPages=0&includeExternalUrl=0";
}

std::string buildChapterProbeUrl(const std::string& mangaId, bool englishOnly) {
  if (!isValidUuid(mangaId)) return {};
  if (englishOnly) {
    return "https://api.mangadex.org/manga/" + mangaId + "/feed?translatedLanguage%5B%5D=en&limit=1";
  }
  return "https://api.mangadex.org/manga/" + mangaId +
         "/feed?limit=1&includeEmptyPages=0&includeExternalUrl=0";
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

bool parseLatestReadableJson(const std::string& json, std::vector<MangaSummary>& outManga, int& outTotal) {
  outManga.clear();
  outTotal = 0;
  LatestReadableSax sax(outManga, outTotal);
  if (!sax.valid()) return false;
  sax.feed(json.data(), json.size());
  return sax.ok();
}

bool parseMangaDetailCoverJson(const std::string& json, std::string& outCoverFile) {
  outCoverFile.clear();
  MangaDetailCoverSax sax(outCoverFile);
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

bool parseTotalOnlyJson(const std::string& json, int& outTotal) {
  outTotal = 0;
  TotalOnlySax sax(outTotal);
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
constexpr uint32_t kNekoHttpTimeoutMs = 30000;

bool hasTlsHeadroom(std::string& outError) {
  const uint32_t freeHeap = ESP.getFreeHeap();
  const uint32_t maxAlloc = ESP.getMaxAllocHeap();
  if (freeHeap < HttpDownloader::MIN_TLS_FREE_HEAP || maxAlloc < HttpDownloader::MIN_TLS_MAX_ALLOC) {
    char buf[96];
    snprintf(buf, sizeof(buf), "Low memory for HTTPS (%u KB free, max %u KB)", static_cast<unsigned>(freeHeap / 1024),
             static_cast<unsigned>(maxAlloc / 1024));
    outError = buf;
    LOG_ERR("NEKO", "%s", buf);
    return false;
  }
  return true;
}

std::string httpErrorString(const char* op, int status) {
  char buf[96];
  if (status == 429) {
    snprintf(buf, sizeof(buf), "MangaDex rate-limited (429). Wait a moment and retry.");
  } else if (status > 0) {
    snprintf(buf, sizeof(buf), "%s failed (HTTP %d)", op, status);
  } else {
    snprintf(buf, sizeof(buf), "%s failed (TLS/network, %u KB free)", op,
             static_cast<unsigned>(ESP.getFreeHeap() / 1024));
  }
  return buf;
}

void configureClient(freeink::SecureHttpClient& http) {
  http.setTimeout(kNekoHttpTimeoutMs);
  tlstrust::configureClient(http);
  http.setUserAgent("CrossDeck-ESP32-" CROSSPOINT_VERSION);
  http.setReuse(true);
  http.setReserveFullRecord(true);
  http.setFollowRedirects(4);
}

// Streams a JSON GET over SecureHttpClient with proactive full-record TLS buffer
// reservation and 1 automatic retry on transient TLS/network interruption.
template <typename ResetAndCreateSaxFn>
bool fetchJsonWithRetry(freeink::SecureHttpClient& http, const std::string& url, const char* opName,
                        ResetAndCreateSaxFn&& makeSax, std::string& outError,
                        const std::function<bool()>& shouldCancel = {}) {
  int lastStatus = 0;
  for (int attempt = 0; attempt < 3; ++attempt) {
    if (shouldCancel && shouldCancel()) {
      outError = "Download cancelled";
      return false;
    }
    if (attempt > 0) {
      http.end();
      const uint32_t waitMs = (lastStatus == 429) ? 3000u : static_cast<uint32_t>(400 * attempt);
      for (uint32_t waited = 0; waited < waitMs; waited += 25) {
        if (shouldCancel && shouldCancel()) {
          outError = "Download cancelled";
          return false;
        }
        delay(25);
      }
      LOG_INF("NEKO", "Retrying %s (heap=%u, maxAlloc=%u)", opName, static_cast<unsigned>(ESP.getFreeHeap()),
              static_cast<unsigned>(ESP.getMaxAllocHeap()));
    }
    if (!hasTlsHeadroom(outError)) return false;

    auto sax = makeSax();
    if (!sax || !sax->valid()) {
      outError = "Out of memory initializing JSON parser";
      return false;
    }

    if (!http.begin(url)) {
      outError = "Invalid request URL";
      return false;
    }
    configureClient(http);
    http.addHeader("Accept", "application/json");
    http.addHeader("Accept-Encoding", "identity");

    LOG_DBG("NEKO", "GET %s (heap=%u, maxAlloc=%u)", url.c_str(), static_cast<unsigned>(ESP.getFreeHeap()),
            static_cast<unsigned>(ESP.getMaxAllocHeap()));

    bool sinkError = false;
    const int status = http.GET(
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
    lastStatus = status > 0 ? status : 0;
    // A 2xx whose body was cut short is a dropped connection, not an HTTP error.
    if (status >= 200 && status < 300 && !http.responseComplete()) lastStatus = 0;

    if (http.aborted() || (shouldCancel && shouldCancel())) {
      http.end();
      outError = "Download cancelled";
      return false;
    }

    if (status >= 200 && status < 300 && http.responseComplete() && !sinkError && sax->ok()) {
      return true;
    }

    LOG_INF("NEKO", "%s attempt %d failed: status=%d complete=%d sinkErr=%d heap=%u maxAlloc=%u", opName, attempt + 1,
            status, http.responseComplete() ? 1 : 0, sinkError ? 1 : 0, static_cast<unsigned>(ESP.getFreeHeap()),
            static_cast<unsigned>(ESP.getMaxAllocHeap()));

    // Do not retry non-transient 4xx client errors (retry 408 timeout / 429 rate-limit once)
    if (status >= 400 && status < 500 && status != 408 && status != 429) break;
    if (sinkError) break;
  }

  outError = httpErrorString(opName, lastStatus);
  return false;
}
}  // namespace

struct PageSession::Impl {
  freeink::SecureHttpClient http;
  std::string connectedOrigin;
  uint64_t totalBytes = 0;
  uint8_t headerPrefix[256] = {};
};

PageSession::PageSession() : impl_(new (std::nothrow) Impl()) {}

PageSession::~PageSession() {
  close();
  delete impl_;
  impl_ = nullptr;
}

void PageSession::close() {
  if (impl_) {
    impl_->http.end();
    impl_->connectedOrigin.clear();
  }
}

uint64_t PageSession::totalBytesDownloaded() const { return impl_ ? impl_->totalBytes : 0; }

bool PageSession::downloadToFile(const std::string& url, const std::string& destPath, const bool* cancelFlag,
                                 std::string& outError, const std::function<bool()>& shouldCancel,
                                 EarlyRejectFn earlyReject, void* earlyRejectCtx, bool* outEarlyRejected) {
  outError.clear();
  if (outEarlyRejected) *outEarlyRejected = false;
  if (!impl_) {
    outError = "Out of memory initializing downloader";
    return false;
  }
  if (url.compare(0, 8, "https://") != 0) {
    outError = "Refused non-HTTPS page URL";
    return false;
  }

  auto isCancelled = [&]() -> bool { return (cancelFlag && *cancelFlag) || (shouldCancel && shouldCancel()); };

  const std::string origin = extractUrlOrigin(url);
  WifiPowerSaveGuard psGuard;
  const std::string partPath = destPath + ".part";
  int lastStatus = 0;

  for (int attempt = 0; attempt < 3; ++attempt) {
    if (isCancelled()) {
      outError = "Download cancelled";
      return false;
    }
    if (attempt > 0) {
      // Tear down any half-dead keep-alive TLS socket BEFORE checking heap headroom.
      impl_->http.end();
      impl_->connectedOrigin.clear();
      const uint32_t waitMs = (lastStatus == 429) ? 2500u : static_cast<uint32_t>(400 * attempt);
      for (uint32_t waited = 0; waited < waitMs; waited += 25) {
        if (isCancelled()) {
          outError = "Download cancelled";
          return false;
        }
        delay(25);
      }
      LOG_INF("NEKO", "Retrying page download (attempt %d, heap=%u, maxAlloc=%u)", attempt + 1,
              static_cast<unsigned>(ESP.getFreeHeap()), static_cast<unsigned>(ESP.getMaxAllocHeap()));
    } else if (!impl_->connectedOrigin.empty() && impl_->connectedOrigin != origin) {
      // Origin changed (e.g. different MangaDex@Home CDN node): release the old wolfSSL
      // session first so the new handshake has full ESP32-C3 heap headroom.
      impl_->http.end();
      impl_->connectedOrigin.clear();
    }

    // Only gate on fresh-TLS headroom when opening a NEW TLS session. When reusing an
    // active keep-alive TLS connection to the same origin, wolfSSL's ~50 KB session is
    // ALREADY allocated in heap — checking MIN_TLS_FREE_HEAP would falsely abort page 2+!
    const bool reusingOpenSession = !impl_->connectedOrigin.empty() && impl_->connectedOrigin == origin;
    if (!reusingOpenSession && !hasTlsHeadroom(outError)) {
      return false;
    }

    Storage.remove(partPath.c_str());
    HalFile file;
    if (!Storage.openFileForWrite("NEKO", partPath.c_str(), file)) {
      outError = "SD card write error";
      return false;
    }

    if (!impl_->http.begin(url)) {
      file.close();
      Storage.remove(partPath.c_str());
      outError = "Invalid page URL";
      return false;
    }
    configureClient(impl_->http);
    impl_->http.addHeader("Accept", "image/jpeg,image/png,image/webp,*/*");
    impl_->http.addHeader("Accept-Encoding", "identity");

    size_t downloaded = 0;
    bool writeFailed = false;
    bool earlyRejected = false;
    size_t headerLen = 0;
    bool headerChecked = false;
    const int status = impl_->http.GET(
        [&](const uint8_t* data, size_t len) {
          if (isCancelled()) return false;
          const int st = impl_->http.getStatus();
          if (st < 200 || st >= 300) return true;
          if (earlyReject && !headerChecked) {
            const size_t take = std::min(sizeof(impl_->headerPrefix) - headerLen, len);
            if (take > 0) {
              memcpy(impl_->headerPrefix + headerLen, data, take);
              headerLen += take;
            }
            if (headerLen >= 32 || len > 0) {
              if (earlyReject(impl_->headerPrefix, headerLen, earlyRejectCtx)) {
                earlyRejected = true;
                return false;
              }
              if (headerLen >= sizeof(impl_->headerPrefix)) {
                headerChecked = true;
              }
            }
          }
          if (file.write(data, len) != len) {
            writeFailed = true;
            return false;
          }
          downloaded += len;
          return true;
        },
        [&]() { return isCancelled(); });
    file.flush();
    file.close();

    if (earlyRejected) {
      impl_->http.end();
      impl_->connectedOrigin.clear();
      Storage.remove(partPath.c_str());
      if (outEarlyRejected) *outEarlyRejected = true;
      outError = "Skipped oversized or unsupported primary image";
      return false;
    }
    if (impl_->http.aborted() || isCancelled()) {
      impl_->http.end();
      impl_->connectedOrigin.clear();
      Storage.remove(partPath.c_str());
      outError = "Download cancelled";
      return false;
    }
    if (writeFailed) {
      impl_->http.end();
      impl_->connectedOrigin.clear();
      Storage.remove(partPath.c_str());
      outError = "SD card write error";
      return false;
    }

    lastStatus = status > 0 ? status : 0;
    // A 2xx whose body was cut short is a dropped connection, not an HTTP error.
    if (status >= 200 && status < 300 && !impl_->http.responseComplete()) lastStatus = 0;
    if (status >= 200 && status < 300 && impl_->http.responseComplete() && downloaded > 0) {
      impl_->connectedOrigin = origin;
      impl_->totalBytes += downloaded;
      if (!Storage.replaceFile(partPath.c_str(), destPath.c_str())) {
        Storage.remove(partPath.c_str());
        outError = "SD card save error";
        return false;
      }
      return true;
    }

    impl_->http.end();
    impl_->connectedOrigin.clear();
    Storage.remove(partPath.c_str());
    LOG_INF("NEKO", "Page attempt %d failed: status=%d complete=%d bytes=%u heap=%u", attempt + 1, status,
            impl_->http.responseComplete() ? 1 : 0, static_cast<unsigned>(downloaded),
            static_cast<unsigned>(ESP.getFreeHeap()));
    if (status >= 400 && status < 500 && status != 408 && status != 429) break;
  }

  outError = httpErrorString("Page download", lastStatus);
  return false;
}

bool fetchMangaList(const std::string& query, int limit, int offset, std::vector<MangaSummary>& outManga, int& outTotal,
                    std::string& outError, const std::function<bool()>& shouldCancel) {
  outManga.clear();
  outTotal = 0;
  outError.clear();

  WifiPowerSaveGuard psGuard;
  freeink::SecureHttpClient http;
  const std::string url = buildSearchUrl(query, limit, offset);
  return fetchJsonWithRetry(
      http, url, "Search",
      [&]() {
        outManga.clear();
        outTotal = 0;
        return std::unique_ptr<MangaSearchSax>(new (std::nothrow) MangaSearchSax(outManga, outTotal));
      },
      outError, shouldCancel);
}

bool fetchLatestReadable(int limit, int offset, std::vector<MangaSummary>& outManga, int& outTotal,
                         std::string& outError, const std::function<bool()>& shouldCancel) {
  outManga.clear();
  outTotal = 0;
  outError.clear();

  WifiPowerSaveGuard psGuard;
  freeink::SecureHttpClient http;
  const std::string url = buildLatestReadableUrl(limit, offset);
  return fetchJsonWithRetry(
      http, url, "Browse",
      [&]() {
        outManga.clear();
        outTotal = 0;
        return std::unique_ptr<LatestReadableSax>(new (std::nothrow) LatestReadableSax(outManga, outTotal));
      },
      outError, shouldCancel);
}

ChapterFeedStatus fetchChapterList(const std::string& mangaId, int limit, int offset,
                                   std::vector<MangaChapter>& outChapters, int& outTotal, std::string& outError,
                                   const std::function<bool()>& shouldCancel) {
  outChapters.clear();
  outTotal = 0;
  outError.clear();
  if (!isValidUuid(mangaId)) {
    outError = "Invalid manga ID";
    return ChapterFeedStatus::NETWORK_ERROR;
  }

  WifiPowerSaveGuard psGuard;
  freeink::SecureHttpClient http;
  const std::string url = buildChapterFeedUrl(mangaId, limit, offset);
  if (!fetchJsonWithRetry(
          http, url, "Chapter list",
          [&]() {
            outChapters.clear();
            outTotal = 0;
            return std::unique_ptr<ChapterFeedSax>(new (std::nothrow) ChapterFeedSax(outChapters, outTotal));
          },
          outError, shouldCancel)) {
    return ChapterFeedStatus::NETWORK_ERROR;
  }

  if (!outChapters.empty()) {
    return ChapterFeedStatus::OK;
  }

  // Reuses the live keep-alive TLS connection to api.mangadex.org (zero extra handshake!)
  // to tell the user WHY a series like Solo Leveling has no direct English pages.
  if (offset == 0 && !(shouldCancel && shouldCancel())) {
    int probeTotal = 0;
    std::string probeErr;
    if (fetchJsonWithRetry(
            http, buildChapterProbeUrl(mangaId, true), "Chapter probe",
            [&]() {
              probeTotal = 0;
              return std::unique_ptr<TotalOnlySax>(new (std::nothrow) TotalOnlySax(probeTotal));
            },
            probeErr, shouldCancel) &&
        probeTotal > 0) {
      return ChapterFeedStatus::EXTERNAL_ONLY_EN;
    }

    probeTotal = 0;
    probeErr.clear();
    if (fetchJsonWithRetry(
            http, buildChapterProbeUrl(mangaId, false), "Language probe",
            [&]() {
              probeTotal = 0;
              return std::unique_ptr<TotalOnlySax>(new (std::nothrow) TotalOnlySax(probeTotal));
            },
            probeErr, shouldCancel) &&
        probeTotal > 0) {
      return ChapterFeedStatus::OTHER_LANGUAGES_ONLY;
    }
  }

  return ChapterFeedStatus::NONE_FOUND;
}

bool fetchMangaCoverFilename(const std::string& mangaId, std::string& outCoverFile, std::string& outError,
                             const std::function<bool()>& shouldCancel) {
  outCoverFile.clear();
  outError.clear();
  if (!isValidUuid(mangaId)) {
    outError = "Invalid manga ID";
    return false;
  }

  WifiPowerSaveGuard psGuard;
  freeink::SecureHttpClient http;
  const std::string url = buildMangaDetailUrl(mangaId);
  return fetchJsonWithRetry(
             http, url, "Cover metadata",
             [&]() {
               outCoverFile.clear();
               return std::unique_ptr<MangaDetailCoverSax>(new (std::nothrow) MangaDetailCoverSax(outCoverFile));
             },
             outError, shouldCancel) &&
         !outCoverFile.empty();
}

bool fetchAtHomeServer(const std::string& chapterId, AtHomeInfo& outInfo, std::string& outError,
                       const std::function<bool()>& shouldCancel) {
  outInfo = AtHomeInfo{};
  outError.clear();
  if (!isValidUuid(chapterId)) {
    outError = "Invalid chapter ID";
    return false;
  }

  WifiPowerSaveGuard psGuard;
  freeink::SecureHttpClient http;
  const std::string url = buildAtHomeUrl(chapterId);
  return fetchJsonWithRetry(
      http, url, "Chapter server",
      [&]() {
        outInfo = AtHomeInfo{};
        return std::unique_ptr<AtHomeSax>(new (std::nothrow) AtHomeSax(outInfo));
      },
      outError, shouldCancel);
}

bool downloadPageToFile(const std::string& url, const std::string& destPath, const bool* cancelFlag,
                        std::string& outError, const std::function<bool()>& shouldCancel) {
  PageSession session;
  return session.downloadToFile(url, destPath, cancelFlag, outError, shouldCancel);
}

#endif  // NEKO_HOST_TEST

}  // namespace neko
