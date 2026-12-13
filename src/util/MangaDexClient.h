#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace neko {

struct MangaSummary {
  std::string id;         // MangaDex UUID
  std::string title;      // Preferred English / romaji / primary title
  std::string status;     // ongoing, completed, hiatus, cancelled
  std::string coverFile;  // Optional MangaDex cover_art attributes.fileName
  uint16_t year = 0;
};

struct MangaChapter {
  std::string id;       // Chapter UUID
  std::string volume;   // Optional volume string
  std::string chapter;  // Chapter number string (e.g. "1", "12.5", or "" for oneshot)
  std::string title;    // Optional chapter title
  uint16_t pages = 0;
};

struct AtHomeInfo {
  std::string baseUrl;
  std::string hash;
  std::vector<std::string> dataSaverPages;
  std::vector<std::string> dataPages;

  // Prefer full-quality /data/ (crisp original PNGs / baseline JPEGs) for sharp
  // manga linework & genuine 2x zoom, with automatic fallback to /data-saver/.
  bool hasFullQuality() const { return !dataPages.empty(); }
  bool useDataSaver() const { return dataPages.empty() && !dataSaverPages.empty(); }
  const std::vector<std::string>& preferredPages() const {
    return !dataPages.empty() ? dataPages : dataSaverPages;
  }
  size_t pageCount() const { return preferredPages().size(); }
  std::string pageUrl(size_t index) const;
  std::string fullPageUrl(size_t index) const;
  std::string dataSaverPageUrl(size_t index) const;
  std::string fallbackPageUrl(size_t index) const;
};

// Pure helpers (host-testable without Wi-Fi/ESP32)
bool isValidUuid(const std::string& id);
bool isSafeHttpsBaseUrl(const std::string& url);
bool isSafeHash(const std::string& hash);
bool isSafePageFilename(const std::string& name);
std::string extractUrlOrigin(const std::string& url);
bool chapterDownloadMeetsCompleteness(size_t downloadedPages, size_t expectedPages);
std::string urlEncode(const std::string& raw);
std::string sanitizePathComponent(const std::string& raw, size_t maxLen = 48);
std::string formatChapterFilename(const std::string& chapterNum, const std::string& chapterId);
std::string buildChapterXtcPath(const std::string& mangaTitle, const std::string& chapterNum,
                                const std::string& chapterId);
std::string buildSeriesCoverPath(const std::string& mangaTitle);

std::string buildSearchUrl(const std::string& query, int limit = 8, int offset = 0);
std::string buildLatestReadableUrl(int limit = 16, int offset = 0);
std::string buildMangaDetailUrl(const std::string& mangaId);
std::string buildCoverImageUrl(const std::string& mangaId, const std::string& coverFilename, int sizePx = 512);
std::string buildChapterFeedUrl(const std::string& mangaId, int limit = 20, int offset = 0);
std::string buildChapterProbeUrl(const std::string& mangaId, bool englishOnly = true);
std::string buildAtHomeUrl(const std::string& chapterId);

// Streaming SAX parsers for MangaDex API v5 responses (can be fed chunk-by-chunk or whole string)
bool parseMangaSearchJson(const std::string& json, std::vector<MangaSummary>& outManga, int& outTotal);
bool parseLatestReadableJson(const std::string& json, std::vector<MangaSummary>& outManga, int& outTotal);
bool parseMangaDetailCoverJson(const std::string& json, std::string& outCoverFile);
bool parseChapterFeedJson(const std::string& json, std::vector<MangaChapter>& outChapters, int& outTotal);
bool parseTotalOnlyJson(const std::string& json, int& outTotal);
bool parseAtHomeServerJson(const std::string& json, AtHomeInfo& outInfo);

#ifndef NEKO_HOST_TEST
enum class ChapterFeedStatus : uint8_t {
  OK = 0,
  NETWORK_ERROR,
  EXTERNAL_ONLY_EN,    // MangaDex has EN chapters, but all are external publisher links (DMCA/licensed)
  OTHER_LANGUAGES_ONLY, // No hosted EN chapters, only non-English hosted chapters exist
  NONE_FOUND,
};

// Reusable keep-alive HTTPS page downloader: downloads all pages of a chapter
// over a single wolfSSL TLS session instead of a fresh handshake per page.
class PageSession {
 public:
  PageSession();
  ~PageSession();
  PageSession(const PageSession&) = delete;
  PageSession& operator=(const PageSession&) = delete;

  using EarlyRejectFn = bool (*)(const uint8_t* prefix, size_t len, void* ctx);

  bool downloadToFile(const std::string& url, const std::string& destPath, const bool* cancelFlag,
                      std::string& outError, const std::function<bool()>& shouldCancel = {},
                      EarlyRejectFn earlyReject = nullptr, void* earlyRejectCtx = nullptr,
                      bool* outEarlyRejected = nullptr);
  uint64_t totalBytesDownloaded() const;
  void close();

 private:
  struct Impl;
  Impl* impl_ = nullptr;
};

// Live network operations over HTTPS (streamed directly into SAX parsers or SD files)
bool fetchMangaList(const std::string& query, int limit, int offset, std::vector<MangaSummary>& outManga, int& outTotal,
                    std::string& outError, const std::function<bool()>& shouldCancel = {});
bool fetchLatestReadable(int limit, int offset, std::vector<MangaSummary>& outManga, int& outTotal,
                         std::string& outError, const std::function<bool()>& shouldCancel = {});
ChapterFeedStatus fetchChapterList(const std::string& mangaId, int limit, int offset,
                                   std::vector<MangaChapter>& outChapters, int& outTotal, std::string& outError,
                                   const std::function<bool()>& shouldCancel = {});
bool fetchMangaCoverFilename(const std::string& mangaId, std::string& outCoverFile, std::string& outError,
                             const std::function<bool()>& shouldCancel = {});
bool fetchAtHomeServer(const std::string& chapterId, AtHomeInfo& outInfo, std::string& outError,
                       const std::function<bool()>& shouldCancel = {});
bool downloadPageToFile(const std::string& url, const std::string& destPath, const bool* cancelFlag,
                        std::string& outError, const std::function<bool()>& shouldCancel = {});
#endif

}  // namespace neko
