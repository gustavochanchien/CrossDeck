#include "NekoReadStore.h"

#include "CompactSort.h"

#include <HalStorage.h>
#include <Logging.h>

#include <algorithm>
#include <cstdio>
#include <cstring>

namespace neko {

namespace {

constexpr const char* kMangaPrefix = "/Manga/";
constexpr size_t kMaxReadStateFileBytes = 48 * 1024;

bool isValidKeyString(const std::string& key) {
  if (key.empty() || key.size() > 160) return false;
  const size_t slash = key.find('/');
  if (slash == std::string::npos || slash == 0 || slash + 1 >= key.size()) return false;
  if (key.find('/', slash + 1) != std::string::npos) return false;
  if (key.find("..") != std::string::npos) return false;
  for (unsigned char c : key) {
    if (c < 0x20 || c >= 0x7F) return false;
  }
  return true;
}

bool readFileContents(const char* path, std::string& out) {
  out.clear();
  HalFile f;
  if (!Storage.openFileForRead("NEKO", path, f)) return false;
  const size_t sz = f.size();
  if (sz == 0 || sz > kMaxReadStateFileBytes) {
    f.close();
    return sz == 0;
  }
  out.resize(sz);
  const int n = f.read(&out[0], sz);
  f.close();
  if (n != static_cast<int>(sz)) {
    out.clear();
    return false;
  }
  return true;
}

}  // namespace

std::string extractMangaKey(const std::string& xtcPath) {
  const size_t prefixLen = strlen(kMangaPrefix);
  if (xtcPath.size() <= prefixLen) return {};
  if (xtcPath.compare(0, prefixLen, kMangaPrefix) != 0) return {};
  const std::string key = xtcPath.substr(prefixLen);
  if (!isValidKeyString(key)) return {};
  return key;
}

std::string makeMangaKey(const std::string& seriesDir, const std::string& filename) {
  if (seriesDir.empty() || filename.empty()) return {};
  const std::string key = seriesDir + "/" + filename;
  if (!isValidKeyString(key)) return {};
  return key;
}

std::string formatOfflineChapterTitle(const std::string& filename) {
  std::string base = filename;
  if (base.size() > 4) {
    const std::string ext = base.substr(base.size() - 4);
    if ((ext[0] == '.') && (ext[1] == 'x' || ext[1] == 'X') && (ext[2] == 't' || ext[2] == 'T') &&
        (ext[3] == 'c' || ext[3] == 'C')) {
      base.resize(base.size() - 4);
    }
  }
  if (base.compare(0, 11, "Ch_Oneshot_") == 0 || base == "Ch_Oneshot") {
    return "Oneshot";
  }
  if (base.compare(0, 3, "Ch_") == 0 && base.size() > 3) {
    std::string num = base.substr(3);
    // Strip leading zeros on the integer portion ("0001" -> "1", "0012.5" -> "12.5", "0000" -> "0")
    size_t nonZero = 0;
    while (nonZero + 1 < num.size() && num[nonZero] == '0' && num[nonZero + 1] != '.') {
      nonZero++;
    }
    num.erase(0, nonZero);
    return "Ch. " + num;
  }
  return base.empty() ? filename : base;
}

std::string formatByteSize(const uint64_t bytes) {
  char buf[32];
  constexpr uint64_t kKB = 1024ULL;
  constexpr uint64_t kMB = 1024ULL * 1024ULL;
  constexpr uint64_t kGB = 1024ULL * 1024ULL * 1024ULL;
  if (bytes >= kGB) {
    const uint64_t tenths = (bytes * 10ULL + kGB / 2) / kGB;
    snprintf(buf, sizeof(buf), "%llu.%llu GB", static_cast<unsigned long long>(tenths / 10),
             static_cast<unsigned long long>(tenths % 10));
  } else if (bytes >= 10ULL * kMB) {
    const uint64_t mb = (bytes + kMB / 2) / kMB;
    snprintf(buf, sizeof(buf), "%llu MB", static_cast<unsigned long long>(mb));
  } else if (bytes >= kMB) {
    const uint64_t tenths = (bytes * 10ULL + kMB / 2) / kMB;
    snprintf(buf, sizeof(buf), "%llu.%llu MB", static_cast<unsigned long long>(tenths / 10),
             static_cast<unsigned long long>(tenths % 10));
  } else if (bytes >= kKB) {
    const uint64_t kb = (bytes + kKB / 2) / kKB;
    snprintf(buf, sizeof(buf), "%llu KB", static_cast<unsigned long long>(kb));
  } else {
    snprintf(buf, sizeof(buf), "%llu B", static_cast<unsigned long long>(bytes));
  }
  return buf;
}

std::string formatTransferSpeed(const uint64_t bytesPerSec) {
  if (bytesPerSec == 0) return "--";
  char buf[32];
  constexpr uint64_t kKB = 1024ULL;
  constexpr uint64_t kMB = 1024ULL * 1024ULL;
  if (bytesPerSec >= kMB) {
    const uint64_t tenths = (bytesPerSec * 10ULL + kMB / 2) / kMB;
    snprintf(buf, sizeof(buf), "%llu.%llu MB/s", static_cast<unsigned long long>(tenths / 10),
             static_cast<unsigned long long>(tenths % 10));
    return buf;
  }
  if (bytesPerSec >= kKB) {
    const uint64_t kb = (bytesPerSec + kKB / 2) / kKB;
    snprintf(buf, sizeof(buf), "%llu KB/s", static_cast<unsigned long long>(kb));
    return buf;
  }
  return "< 1 KB/s";
}

std::string formatEtaDuration(const uint64_t seconds) {
  char buf[32];
  if (seconds < 5) {
    return "< 5s";
  }
  if (seconds < 60) {
    snprintf(buf, sizeof(buf), "%llus", static_cast<unsigned long long>(seconds));
    return buf;
  }
  const uint64_t mins = seconds / 60;
  const uint64_t secs = seconds % 60;
  if (mins < 10) {
    snprintf(buf, sizeof(buf), "%llum %02llus", static_cast<unsigned long long>(mins),
             static_cast<unsigned long long>(secs));
    return buf;
  }
  if (mins < 60) {
    snprintf(buf, sizeof(buf), "%llum", static_cast<unsigned long long>(mins));
    return buf;
  }
  const uint64_t hours = mins / 60;
  const uint64_t remMins = mins % 60;
  snprintf(buf, sizeof(buf), "%lluh %02llum", static_cast<unsigned long long>(hours),
           static_cast<unsigned long long>(remMins));
  return buf;
}

uint64_t estimateRemainingSeconds(const uint64_t elapsedMs, const size_t completedUnits, const size_t remainingUnits) {
  if (elapsedMs == 0 || completedUnits == 0 || remainingUnits == 0) return 0;
  const uint64_t msPerUnit = elapsedMs / completedUnits;
  const uint64_t remMs = msPerUnit * remainingUnits + ((elapsedMs % completedUnits) * remainingUnits) / completedUnits;
  const uint64_t secs = (remMs + 500ULL) / 1000ULL;
  return secs == 0 ? 1ULL : secs;
}

SeriesStoragePlan estimateSeriesStorage(const uint16_t pageW, const uint16_t pageH, const uint32_t avgPagesPerChapter,
                                        const int remainingChapters, const bool spaceKnown, const uint64_t freeBytes,
                                        const uint64_t reserveBytes) {
  SeriesStoragePlan plan{};
  const uint64_t rowBytes = (static_cast<uint64_t>(pageW) + 7ULL) / 8ULL;
  // Each 1-bit XTG page = bitmap payload + 22 B page header + 16 B page table entry
  plan.bytesPerPage = rowBytes * static_cast<uint64_t>(pageH) + 38ULL;
  plan.avgPagesPerChapter = avgPagesPerChapter > 0 ? avgPagesPerChapter : 20u;
  plan.bytesPerChapter = plan.bytesPerPage * static_cast<uint64_t>(plan.avgPagesPerChapter) + 512ULL;
  plan.remainingChapters = std::max(0, remainingChapters);
  plan.estimatedNeedBytes = static_cast<uint64_t>(plan.remainingChapters) * plan.bytesPerChapter;
  plan.freeBytes = freeBytes;
  plan.reserveBytes = reserveBytes;
  plan.spaceKnown = spaceKnown;

  if (!spaceKnown) {
    plan.usableBytes = 0;
    plan.maxChaptersThatFit = plan.remainingChapters;
    plan.fitsEntireSeries = true;
    return plan;
  }

  plan.usableBytes = (freeBytes > reserveBytes) ? (freeBytes - reserveBytes) : 0ULL;
  if (plan.bytesPerChapter == 0) {
    plan.maxChaptersThatFit = plan.remainingChapters;
    plan.fitsEntireSeries = true;
    return plan;
  }

  const uint64_t fitCount = plan.usableBytes / plan.bytesPerChapter;
  plan.maxChaptersThatFit = static_cast<int>(std::min<uint64_t>(fitCount, static_cast<uint64_t>(plan.remainingChapters)));
  plan.fitsEntireSeries = (plan.remainingChapters == 0) || (plan.usableBytes >= plan.estimatedNeedBytes);
  return plan;
}

bool NekoReadStore::load() {
  readKeys_.clear();
  std::string raw;
  if (!readFileContents(kFilePath, raw)) {
    if (!readFileContents(kBakPath, raw)) {
      return false;
    }
    LOG_INF("NEKO", "Recovered read_state.txt from .bak");
  }

  size_t pos = 0;
  while (pos < raw.size() && readKeys_.size() < kMaxReadEntries) {
    size_t nl = raw.find('\n', pos);
    if (nl == std::string::npos) nl = raw.size();
    std::string line = raw.substr(pos, nl - pos);
    if (!line.empty() && line.back() == '\r') line.pop_back();
    pos = (nl < raw.size()) ? (nl + 1) : raw.size();
    if (line.empty() || line[0] == '#') continue;
    if (!isValidKeyString(line)) continue;
    readKeys_.push_back(std::move(line));
  }

  compact::sort(readKeys_.begin(), readKeys_.end());
  readKeys_.erase(std::unique(readKeys_.begin(), readKeys_.end()), readKeys_.end());
  return true;
}

bool NekoReadStore::save() const {
  if (!Storage.ensureDirectoryExists(kDirPath)) return false;

  std::string out;
  out.reserve(32 + readKeys_.size() * 32);
  out += "# neko-read v1\n";
  for (const auto& k : readKeys_) {
    out += k;
    out.push_back('\n');
  }

  HalFile f;
  if (!Storage.openFileForWrite("NEKO", kTmpPath, f)) {
    LOG_ERR("NEKO", "Failed opening read_state temp file");
    return false;
  }
  const size_t written = f.write(reinterpret_cast<const uint8_t*>(out.data()), out.size());
  f.flush();
  const bool closed = f.close();
  if (written != out.size() || !closed) {
    Storage.remove(kTmpPath);
    return false;
  }
  if (!Storage.replaceFile(kTmpPath, kFilePath)) {
    LOG_ERR("NEKO", "Failed atomic replace for read_state.txt");
    Storage.remove(kTmpPath);
    return false;
  }
  return true;
}

bool NekoReadStore::isReadKey(const std::string& key) const {
  if (key.empty()) return false;
  return std::binary_search(readKeys_.begin(), readKeys_.end(), key);
}

bool NekoReadStore::isReadPath(const std::string& xtcPath) const {
  return isReadKey(extractMangaKey(xtcPath));
}

bool NekoReadStore::setReadKey(const std::string& key, const bool read) {
  if (!isValidKeyString(key)) return false;
  auto it = std::lower_bound(readKeys_.begin(), readKeys_.end(), key);
  const bool exists = (it != readKeys_.end() && *it == key);
  if (read) {
    if (exists) return false;
    if (readKeys_.size() >= kMaxReadEntries) {
      readKeys_.erase(readKeys_.begin());
      it = std::lower_bound(readKeys_.begin(), readKeys_.end(), key);
    }
    readKeys_.insert(it, key);
    return true;
  }
  if (!exists) return false;
  readKeys_.erase(it);
  return true;
}

bool NekoReadStore::setReadPath(const std::string& xtcPath, const bool read) {
  return setReadKey(extractMangaKey(xtcPath), read);
}

bool NekoReadStore::toggleReadKey(const std::string& key) {
  if (!isValidKeyString(key)) return false;
  const bool next = !isReadKey(key);
  setReadKey(key, next);
  return next;
}

size_t NekoReadStore::countReadInSeries(const std::string& seriesDir) const {
  if (seriesDir.empty()) return 0;
  const std::string prefix = seriesDir + "/";
  size_t count = 0;
  for (const auto& k : readKeys_) {
    if (k.size() > prefix.size() && k.compare(0, prefix.size(), prefix) == 0) {
      count++;
    }
  }
  return count;
}

size_t NekoReadStore::clearSeries(const std::string& seriesDir) {
  if (seriesDir.empty()) return 0;
  const std::string prefix = seriesDir + "/";
  const size_t before = readKeys_.size();
  readKeys_.erase(std::remove_if(readKeys_.begin(), readKeys_.end(),
                                 [&prefix](const std::string& k) {
                                   return k.size() > prefix.size() && k.compare(0, prefix.size(), prefix) == 0;
                                 }),
                  readKeys_.end());
  return before - readKeys_.size();
}

void NekoReadStore::clearMemory() {
  readKeys_.clear();
  readKeys_.shrink_to_fit();
}

bool NekoReadStore::markReadAndSave(const std::string& xtcPath) {
  const std::string key = extractMangaKey(xtcPath);
  if (key.empty()) return false;
  NekoReadStore store;
  const bool filePresent = Storage.exists(kFilePath) || Storage.exists(kBakPath);
  if (!store.load() && filePresent) {
    LOG_ERR("NEKO", "Refusing to overwrite read_state.txt after failed load");
    return false;
  }
  if (!store.setReadKey(key, true)) {
    return true;  // Already marked read
  }
  return store.save();
}

}  // namespace neko
