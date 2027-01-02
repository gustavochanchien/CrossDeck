#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace readingstats {
struct Summary;
}

namespace archivedstats {

inline constexpr char ARCHIVE_PATH[] = "/.crosspoint/archived_book_stats.json";
inline constexpr size_t MAX_RECORDS = 100;
inline constexpr size_t MAX_FILE_BYTES = 32 * 1024;
inline constexpr size_t MAX_TITLE_BYTES = 80;
inline constexpr size_t MAX_AUTHOR_BYTES = 64;
inline constexpr size_t MAX_FORMAT_BYTES = 8;

struct ArchivedBookRecord {
  std::string title;
  std::string author;
  std::string format;  // lowercase extension without dot, e.g. "epub", "xtc", "txt", "fb2"
  uint8_t percent = 0;  // 0..100
  uint32_t totalSeconds = 0;
  uint32_t pagesRead = 0;
  uint32_t wordsRead = 0;
  uint16_t avgWpm = 0;
  uint32_t sessions = 0;
  int64_t archivedEpoch = 0;
};

struct BookToArchive {
  std::string path;
  std::string title;
  std::string author;
  uint8_t percent = 0;
};

// Pure helpers (host-testable without HAL).
std::string extractFormat(const std::string& path);
std::string fallbackTitleFromPath(const std::string& path);

ArchivedBookRecord buildRecord(const std::string& path, const std::string& title, const std::string& author,
                               uint8_t percent, const readingstats::Summary* summary, int64_t archivedEpoch = 0);

// Inserts or updates (deduplicating case-insensitively by title + author),
// places the updated entry first (most recently archived), and caps at maxRecords.
void upsertRecord(std::vector<ArchivedBookRecord>& records, const ArchivedBookRecord& record,
                  size_t maxRecords = MAX_RECORDS);

bool parseJson(const char* data, size_t length, std::vector<ArchivedBookRecord>& out,
               size_t maxRecords = MAX_RECORDS);
bool serializeJson(const std::vector<ArchivedBookRecord>& records, std::string& out);

// Device SD-card persistence (/.crosspoint/archived_book_stats.json via atomic Storage.writeFile).
bool load(std::vector<ArchivedBookRecord>& out);
bool save(const std::vector<ArchivedBookRecord>& records);
bool archiveBook(const std::string& path, const std::string& title, const std::string& author, uint8_t percent,
                 const readingstats::Summary* summary = nullptr);
bool archiveBooks(const std::vector<BookToArchive>& books, const readingstats::Summary* summary = nullptr);

}  // namespace archivedstats
