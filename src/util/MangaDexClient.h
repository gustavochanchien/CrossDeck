#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace neko {

struct MangaSummary {
  std::string id;      // MangaDex UUID
  std::string title;   // Preferred English / romaji / primary title
  std::string status;  // ongoing, completed, hiatus, cancelled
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

  // Prefer dataSaver (smaller JPEGs/WebPs suited for ESP32-C3), fall back to full data.
  bool useDataSaver() const { return !dataSaverPages.empty(); }
  const std::vector<std::string>& preferredPages() const {
    return !dataSaverPages.empty() ? dataSaverPages : dataPages;
  }
  std::string pageUrl(size_t index) const;
};

// Pure helpers (host-testable without Wi-Fi/ESP32)
bool isValidUuid(const std::string& id);
bool isSafeHttpsBaseUrl(const std::string& url);
bool isSafeHash(const std::string& hash);
bool isSafePageFilename(const std::string& name);
std::string urlEncode(const std::string& raw);
std::string sanitizePathComponent(const std::string& raw, size_t maxLen = 48);
std::string formatChapterFilename(const std::string& chapterNum, const std::string& chapterId);
std::string buildChapterXtcPath(const std::string& mangaTitle, const std::string& chapterNum,
                                const std::string& chapterId);

std::string buildSearchUrl(const std::string& query, int limit = 12, int offset = 0);
std::string buildChapterFeedUrl(const std::string& mangaId, int limit = 20, int offset = 0);
std::string buildAtHomeUrl(const std::string& chapterId);

// Streaming SAX parsers for MangaDex API v5 responses (can be fed chunk-by-chunk or whole string)
bool parseMangaSearchJson(const std::string& json, std::vector<MangaSummary>& outManga, int& outTotal);
bool parseChapterFeedJson(const std::string& json, std::vector<MangaChapter>& outChapters, int& outTotal);
bool parseAtHomeServerJson(const std::string& json, AtHomeInfo& outInfo);

#ifndef NEKO_HOST_TEST
// Live network operations over HTTPS (streamed directly into SAX parsers or SD files)
bool fetchMangaList(const std::string& query, int limit, int offset, std::vector<MangaSummary>& outManga, int& outTotal,
                    std::string& outError);
bool fetchChapterList(const std::string& mangaId, int limit, int offset, std::vector<MangaChapter>& outChapters,
                      int& outTotal, std::string& outError);
bool fetchAtHomeServer(const std::string& chapterId, AtHomeInfo& outInfo, std::string& outError);
bool downloadPageToFile(const std::string& url, const std::string& destPath, const bool* cancelFlag,
                        std::string& outError);
#endif

}  // namespace neko
