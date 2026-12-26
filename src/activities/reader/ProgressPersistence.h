#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

namespace readerprogress {

// Debounces reader progress writes so turning pages does not hammer the SD card
// on every turn while still persisting immediately on chapter changes, periodic
// page/time checkpoints, reader exit, and sleep.
class ProgressDebouncer {
 public:
  static constexpr uint16_t DEFAULT_PAGE_INTERVAL = 10;
  static constexpr uint32_t DEFAULT_TIME_INTERVAL_MS = 30000;

  explicit constexpr ProgressDebouncer(uint16_t pageInterval = DEFAULT_PAGE_INTERVAL,
                                       uint32_t timeIntervalMs = DEFAULT_TIME_INTERVAL_MS)
      : pageInterval_(pageInterval > 0 ? pageInterval : 1), timeIntervalMs_(timeIntervalMs) {}

  void reset() {
    hasSaved_ = false;
    dirty_ = false;
    savedSpine_ = -1;
    savedPage_ = -1;
    savedPageCount_ = -1;
    lastSeenSpine_ = -1;
    lastSeenPage_ = -1;
    lastSeenPageCount_ = -1;
    turnsSinceSave_ = 0;
    lastSaveMs_ = 0;
  }

  // Record a position already durable on disk (e.g., freshly loaded on book open).
  void seedSaved(int spine, int page, int pageCount, uint32_t nowMs) {
    hasSaved_ = true;
    dirty_ = false;
    savedSpine_ = spine;
    savedPage_ = page;
    savedPageCount_ = pageCount;
    lastSeenSpine_ = spine;
    lastSeenPage_ = page;
    lastSeenPageCount_ = pageCount;
    turnsSinceSave_ = 0;
    lastSaveMs_ = nowMs;
  }

  // Record a rendered position and return true when a durable write should run now.
  bool shouldSave(int spine, int page, int pageCount, uint32_t nowMs) {
    const bool positionChangedFromSaved =
        !hasSaved_ || spine != savedSpine_ || page != savedPage_ || pageCount != savedPageCount_;
    if (!positionChangedFromSaved) {
      dirty_ = false;
      return false;
    }

    const bool pageMoved = !dirty_ || spine != lastSeenSpine_ || page != lastSeenPage_;
    if (pageMoved && turnsSinceSave_ < UINT16_MAX) {
      ++turnsSinceSave_;
    }
    lastSeenSpine_ = spine;
    lastSeenPage_ = page;
    lastSeenPageCount_ = pageCount;
    dirty_ = true;

    // Save immediately on chapter transitions so switching chapters is always durable.
    if (hasSaved_ && spine != savedSpine_) {
      return true;
    }
    if (turnsSinceSave_ >= pageInterval_) {
      return true;
    }
    if (hasSaved_ && timeIntervalMs_ > 0 && static_cast<uint32_t>(nowMs - lastSaveMs_) >= timeIntervalMs_) {
      return true;
    }
    return false;
  }

  void markSaved(int spine, int page, int pageCount, uint32_t nowMs) {
    seedSaved(spine, page, pageCount, nowMs);
  }

  bool isDirty() const { return dirty_; }
  bool hasSaved() const { return hasSaved_; }
  bool hasLastSeen() const { return lastSeenSpine_ >= 0 && lastSeenPage_ >= 0; }
  int lastSeenSpine() const { return lastSeenSpine_; }
  int lastSeenPage() const { return lastSeenPage_; }
  int lastSeenPageCount() const { return lastSeenPageCount_; }

  bool needsFlush(int spine, int page, int pageCount) const {
    return dirty_ || !hasSaved_ || spine != savedSpine_ || page != savedPage_ || pageCount != savedPageCount_;
  }

 private:
  uint16_t pageInterval_;
  uint32_t timeIntervalMs_;
  bool hasSaved_ = false;
  bool dirty_ = false;
  int savedSpine_ = -1;
  int savedPage_ = -1;
  int savedPageCount_ = -1;
  int lastSeenSpine_ = -1;
  int lastSeenPage_ = -1;
  int lastSeenPageCount_ = -1;
  uint16_t turnsSinceSave_ = 0;
  uint32_t lastSaveMs_ = 0;
};

// Crash-safe recovery for `<cachePath>/progress.bin`, paired with Storage.replaceFile():
// 1. Prefer canonical `progress.bin` when valid (and clean up any leftover `.bak`).
// 2. If `progress.bin` is missing or invalid (power cut between `rename(dst, bak)`
//    and `rename(tmp, dst)`), prefer a complete `progress.bin.tmp` first because it
//    holds the newer position, promoting it into place and dropping `.bak`.
// 3. Otherwise fall back to `progress.bin.bak` and restore it to `progress.bin`.
//
// Ops must provide:
//   int readFile(const std::string& path, uint8_t* buf, size_t cap) -> bytes read, or <= 0 on missing/error
//   bool exists(const std::string& path)
//   bool rename(const std::string& from, const std::string& to)
//   bool remove(const std::string& path)
template <typename Ops, typename ValidLenFn>
int readWithRecovery(Ops& ops, const std::string& cachePath, uint8_t* data, size_t capacity, ValidLenFn isValidLen) {
  const std::string finalPath = cachePath + "/progress.bin";
  const std::string tmpPath = cachePath + "/progress.bin.tmp";
  const std::string bakPath = cachePath + "/progress.bin.bak";

  const int finalLen = ops.readFile(finalPath, data, capacity);
  if (finalLen > 0 && isValidLen(static_cast<size_t>(finalLen))) {
    if (ops.exists(bakPath)) {
      ops.remove(bakPath);
    }
    return finalLen;
  }

  const int tmpLen = ops.readFile(tmpPath, data, capacity);
  if (tmpLen > 0 && isValidLen(static_cast<size_t>(tmpLen))) {
    if (ops.exists(finalPath)) {
      ops.remove(finalPath);
    }
    if (ops.rename(tmpPath, finalPath) && ops.exists(bakPath)) {
      ops.remove(bakPath);
    }
    return tmpLen;
  }

  const int bakLen = ops.readFile(bakPath, data, capacity);
  if (bakLen > 0 && isValidLen(static_cast<size_t>(bakLen))) {
    if (ops.exists(finalPath)) {
      ops.remove(finalPath);
    }
    ops.rename(bakPath, finalPath);
    if (ops.exists(tmpPath)) {
      ops.remove(tmpPath);
    }
    return bakLen;
  }

  return 0;
}

}  // namespace readerprogress
