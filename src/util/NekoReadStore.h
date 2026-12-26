#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace neko {

// Safety reserve kept free on SD card during batch manga downloads (64 MB) so
// temp conversion scratch, OS settings, and caches never run out of disk space.
constexpr uint64_t kSdSafetyReserveBytes = 64ULL * 1024ULL * 1024ULL;

struct SeriesStoragePlan {
  uint64_t bytesPerPage = 0;
  uint32_t avgPagesPerChapter = 20;
  uint64_t bytesPerChapter = 0;
  uint64_t estimatedNeedBytes = 0;
  uint64_t freeBytes = 0;
  uint64_t usableBytes = 0;
  uint64_t reserveBytes = kSdSafetyReserveBytes;
  int remainingChapters = 0;
  int maxChaptersThatFit = 0;
  bool spaceKnown = false;
  bool fitsEntireSeries = true;
};

// Pure helpers (host-testable without ESP32/SD)
std::string extractMangaKey(const std::string& xtcPath);
std::string makeMangaKey(const std::string& seriesDir, const std::string& filename);
std::string formatOfflineChapterTitle(const std::string& filename);
std::string formatByteSize(uint64_t bytes);
std::string formatTransferSpeed(uint64_t bytesPerSec);
std::string formatEtaDuration(uint64_t seconds);
uint64_t estimateRemainingSeconds(uint64_t elapsedMs, size_t completedUnits, size_t remainingUnits);

SeriesStoragePlan estimateSeriesStorage(uint16_t pageW, uint16_t pageH, uint32_t avgPagesPerChapter,
                                        int remainingChapters, bool spaceKnown, uint64_t freeBytes,
                                        uint64_t reserveBytes = kSdSafetyReserveBytes);

// SD-card-only persistent tracker for read manga chapters (/.crossink/neko/read_state.txt).
// Uses atomic Storage.replaceFile() swaps and .bak fallback recovery.
class NekoReadStore {
 public:
  static constexpr const char* kDirPath = "/.crossink/neko";
  static constexpr const char* kFilePath = "/.crossink/neko/read_state.txt";
  static constexpr const char* kTmpPath = "/.crossink/neko/read_state.txt.tmp";
  static constexpr const char* kBakPath = "/.crossink/neko/read_state.txt.bak";
  static constexpr size_t kMaxReadEntries = 1024;

  bool load();
  bool save() const;

  bool isReadKey(const std::string& key) const;
  bool isReadPath(const std::string& xtcPath) const;

  // Returns true if the read state changed.
  bool setReadKey(const std::string& key, bool read);
  bool setReadPath(const std::string& xtcPath, bool read);
  // Toggles read state and returns the new value (true = now read).
  bool toggleReadKey(const std::string& key);
  // Count or clear all read entries belonging to a series folder (e.g. "Dorohedoro").
  size_t countReadInSeries(const std::string& seriesDir) const;
  size_t clearSeries(const std::string& seriesDir);

  size_t size() const { return readKeys_.size(); }
  void clearMemory();

  // Convenience one-shot helper for XtcReaderActivity when finishing a /Manga/*.xtc chapter.
  // No-op (zero SD I/O) for non-manga paths.
  static bool markReadAndSave(const std::string& xtcPath);

 private:
  std::vector<std::string> readKeys_;
};

}  // namespace neko
