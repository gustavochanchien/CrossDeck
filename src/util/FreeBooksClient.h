#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace freebooks {

// Safety limits for ESP32-C3 / SD card reliability.
constexpr uint64_t kMinValidEpubBytes = 256ULL;
constexpr uint64_t kMaxEpubBytes = 64ULL * 1024ULL * 1024ULL;    // 64 MB hard cap per EPUB
constexpr uint64_t kSdReserveBytes = 16ULL * 1024ULL * 1024ULL;  // Keep >= 16 MB free on SD

enum class Source : uint8_t {
  ALL = 0,          // Merged search across Project Gutenberg, Internet Archive, and Wikisource (+ Standard Ebooks if configured)
  GUTENBERG,        // Project Gutenberg (Gutendex JSON API)
  ARCHIVE,          // Internet Archive public-domain EPUBs (non-lending)
  WIKISOURCE,       // English Wikisource (MediaWiki API + WS Export)
  STANDARD_EBOOKS,  // Standard Ebooks OPDS (optional Patrons Circle email)
  COUNT,
};

struct BookSummary {
  Source source = Source::GUTENBERG;
  std::string id;               // Source-local identifier
  std::string title;            // Book title
  std::string author;           // Normalized author name
  std::string subject;          // Topic/subject or short snippet
  std::string language;         // ISO 639-1 code (e.g. "en")
  std::string epubUrl;          // Direct HTTPS EPUB URL
  std::string epubNoImagesUrl;  // Optional lightweight text-only EPUB URL (Project Gutenberg)
  uint16_t year = 0;            // Publication year if known
  uint32_t downloads = 0;       // Popularity metric
  uint64_t sizeBytes = 0;       // Known EPUB file size (0 if unknown)
};

enum class PopularChart : uint8_t {
  MOST_POPULAR = 0,  // All-time most downloaded classics
  RECENTLY_ADDED,    // Newest public-domain additions
  ESSENTIAL_CANON,   // Harvard Classics & Best Books
  SHORT_READS,       // Short stories & novellas
  COUNT,
};

enum class CategoryGroup : uint8_t {
  ALL = 0,
  FICTION,
  NON_FICTION,
  CURATED,
  COUNT,
};

struct TopicSpec {
  const char* label;
  const char* subtitle;
  CategoryGroup group;
  const char* gutendexTopic;
  const char* archiveSubject;
};

struct SearchResponse {
  std::vector<BookSummary> books;
  int totalEstimate = 0;
  bool hasNextPage = false;
  std::string nextPageUrl;
  std::string partialWarning;
};

struct PartialMeta {
  std::string url;
  uint64_t totalBytes = 0;  // 0 when server did not provide Content-Length
  std::string validator;    // ETag or Last-Modified for safe HTTP If-Range resume
};

struct PartialInfo {
  bool exists = false;
  uint64_t downloadedBytes = 0;
  uint64_t totalBytes = 0;
  std::string partPath;
  std::string metaPath;
  std::string url;
  std::string validator;
};

// Pure helpers (host-testable without Wi-Fi/ESP32)
const char* sourceName(Source src);
const char* sourceShortTag(Source src);
const char* sourceKey(Source src);
Source parseSourceKey(const std::string& key);
Source cycleSource(Source current, int delta);

const TopicSpec* curatedTopics(size_t& outCount);
const char* categoryGroupName(CategoryGroup group);
const char* popularChartTitle(PopularChart chart);
const char* popularChartSubtitle(PopularChart chart);

std::string urlEncode(const std::string& raw);
std::string urlEncodePathPreserveSlashes(const std::string& raw);
std::string sanitizePathComponent(const std::string& raw, size_t maxLen = 48);
std::string normalizeAuthorName(const std::string& raw);
std::string stripHtmlTags(const std::string& raw, size_t maxLen = 180);
std::string escapeLuceneQuery(const std::string& raw);
std::string formatDownloadCount(uint32_t downloads);
std::string formatByteSize(uint64_t bytes);

bool isSafeHttpsUrl(const std::string& url);
bool isSafeGutenbergId(const std::string& id);
bool isSafeArchiveIdentifier(const std::string& id);
bool isSafeArchiveFilename(const std::string& name);
bool isSafeHttpHeaderValue(const std::string& val);
bool isValidEpubHeader(const uint8_t* bytes, size_t len);
std::string upgradeGutenbergHttpToHttps(const std::string& url);

// Strict HTTP Content-Range parser ("bytes <first>-<last>/<total>") for safe 206 resume.
bool parseContentRangeHeader(const std::string& value, uint64_t& outFirst, uint64_t& outLast, uint64_t& outTotal);

// Pure ZIP End-of-Central-Directory parser for EPUB truncation/corruption detection.
bool findZipEndOfCentralDirectory(const uint8_t* tail, size_t tailLen, uint64_t tailFileOffset, uint64_t fileSize,
                                  uint64_t& outCdOffset, uint32_t& outCdSize, uint16_t& outEntryCount);

// Pure serializer/parser for resumable .part.meta sidecar files.
std::string serializePartialMeta(const PartialMeta& meta);
bool parsePartialMeta(const std::string& text, PartialMeta& out);

std::string buildBookEpubPath(const std::string& author, const std::string& title, bool noImages = false);
std::string buildPartPath(const std::string& destPath);
std::string buildPartMetaPath(const std::string& destPath);

// URL builders
std::string buildGutendexSearchUrl(const std::string& query, int page = 1, const std::string& language = "en");
std::string buildGutendexPopularUrl(int page = 1, const std::string& language = "en");
std::string buildGutendexRecentUrl(int page = 1, const std::string& language = "en");
std::string buildGutendexTopicUrl(const std::string& topic, int page = 1, const std::string& language = "en");
std::string buildGutenbergNoImagesUrl(const std::string& gutenbergId);

std::string buildArchiveSearchUrl(const std::string& query, int rows = 10, int page = 1);
std::string buildArchivePopularUrl(int rows = 10, int page = 1);
std::string buildArchiveRecentUrl(int rows = 10, int page = 1);
std::string buildArchiveTopicUrl(const std::string& subject, int rows = 10, int page = 1);
std::string buildArchiveFilesMetadataUrl(const std::string& identifier);
std::string buildArchiveDownloadUrl(const std::string& identifier, const std::string& filename);

std::string buildWikisourceSearchUrl(const std::string& query, int limit = 8, int offset = 0);
std::string buildWikisourceFeaturedUrl(int limit = 10, bool newestFirst = false);
std::string buildWikisourceEpubUrl(const std::string& pageTitle, const std::string& lang = "en");

std::string buildStandardEbooksBrowseUrl();
std::string buildStandardEbooksSearchUrl(const std::string& query);

// Streaming SAX JSON parsers (bounded heap, safe for ESP32-C3)
bool parseGutendexJson(const std::string& json, SearchResponse& out, size_t maxResults = 12);
bool parseArchiveSearchJson(const std::string& json, SearchResponse& out, size_t maxResults = 10);
bool parseArchiveFilesJson(const std::string& json, const std::string& identifier, std::string& outEpubUrl,
                           uint64_t& outSizeBytes);
bool parseWikisourceJson(const std::string& json, SearchResponse& out, size_t maxResults = 8);

// Round-robin multi-source merger for Source::ALL searches
void mergeMultiSourceResults(const std::vector<BookSummary>& standardEbooks, const std::vector<BookSummary>& gutenberg,
                             const std::vector<BookSummary>& archive, const std::vector<BookSummary>& wikisource,
                             std::vector<BookSummary>& outMerged, size_t maxTotal = 20);

// SD-backed EPUB integrity & partial-download helpers (available on ESP32 AND in host tests with HalStorage stub)
bool validateEpubFile(const std::string& path);
bool inspectPartialDownload(const std::string& destPath, PartialInfo& out);
bool savePartialMeta(const std::string& destPath, const PartialMeta& meta);
void removePartialDownload(const std::string& destPath);

#ifndef FREEBOOKS_HOST_TEST
// Live HTTPS APIs (streamed directly into SAX / OPDS parsers or resumable SD card files)
bool searchBooks(Source source, const std::string& query, int page, const std::string& sePatronEmail,
                 SearchResponse& out, std::string& outError, const std::function<bool()>& shouldCancel = {},
                 const std::function<void(const char*)>& onStage = {});

bool fetchPopularBooks(Source source, int page, const std::string& sePatronEmail, SearchResponse& out,
                       std::string& outError, const std::function<bool()>& shouldCancel = {},
                       PopularChart chart = PopularChart::MOST_POPULAR);

bool fetchTopicBooks(Source source, const TopicSpec& topic, int page, const std::string& sePatronEmail,
                     SearchResponse& out, std::string& outError, const std::function<bool()>& shouldCancel = {});

bool resolveArchiveEpubUrl(const std::string& identifier, std::string& outUrl, uint64_t& outSizeBytes,
                           std::string& outError, const std::function<bool()>& shouldCancel = {});

// Hardened resumable EPUB downloader:
// - Stages in <dest>.part + <dest>.part.meta so an existing complete EPUB is never touched until verified
// - Resumes across Wi-Fi drops, TLS resets, and explicit user pauses using HTTP Range + If-Range
// - Validates full ZIP/EPUB structure (local header + EOCD + central directory) before atomic Storage.replaceFile()
// - Enforces 16 MB SD free-space safety reserve and 64 MB per-book cap
bool downloadEpubToFile(const BookSummary& book, bool noImages, bool resumeAllowed, const std::string& sePatronEmail,
                        const std::string& destPath, uint64_t& outSavedBytes, std::string& outError,
                        const std::function<void(size_t downloaded, size_t total)>& onProgress = {},
                        const std::function<bool()>& shouldCancel = {},
                        const std::function<void(const char*)>& onStage = {},
                        const std::function<bool()>& ensureWifiConnected = {});
#endif

}  // namespace freebooks
