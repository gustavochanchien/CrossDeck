#include "BookCacheUtils.h"

#include <Epub.h>
#include <FsHelpers.h>
#include <HalStorage.h>
#include <Logging.h>
#include <Xtc.h>
#include <strings.h>

#include <cstring>

#include "ClippingStore.h"
#include "util/BookmarkFile.h"

namespace {
std::string getBookCachePath(const std::string& path) {
  if (FsHelpers::hasReflowableBookExtension(path)) {
    return Epub::makeCachePath(path, "/.crosspoint", path);
  }
  if (FsHelpers::hasXtcExtension(path)) {
    return Xtc(path, "/.crosspoint").getCachePath();
  }
  return "";
}
}  // namespace

bool isBookCacheDirectoryName(const char* name) {
  if (!name) {
    return false;
  }

  constexpr char EPUB_PREFIX[] = "epub_";
  constexpr char TXT_PREFIX[] = "txt_";
  constexpr char XTC_PREFIX[] = "xtc_";
  constexpr char FB2_PREFIX[] = "fb2_";

  return strncmp(name, EPUB_PREFIX, std::size(EPUB_PREFIX) - 1) == 0 ||
         strncmp(name, TXT_PREFIX, std::size(TXT_PREFIX) - 1) == 0 ||
         strncmp(name, XTC_PREFIX, std::size(XTC_PREFIX) - 1) == 0 ||
         strncmp(name, FB2_PREFIX, std::size(FB2_PREFIX) - 1) == 0;
}

void clearBookCache(const std::string& path) {
  const std::string cachePath = getBookCachePath(path);
  if (!cachePath.empty() && Storage.exists(cachePath.c_str()) && !Storage.removeDir(cachePath.c_str())) {
    LOG_ERR("BookCache", "Failed to clear cache: %s", cachePath.c_str());
  }
  // EPUB cache directories embed file size + mtime: epub_<hash>_<size>_<mtime>.
  // When a book is replaced in place, clearBookCache() runs after the swap, so
  // also remove any older epub_<hash>_* sibling directories to prevent cache leaks.
  if (FsHelpers::hasReflowableBookExtension(path) && !FsHelpers::hasFb2Extension(path)) {
    const std::string prefix = "epub_" + std::to_string(std::hash<std::string>{}(path)) + "_";
    auto dir = Storage.open("/.crosspoint");
    if (dir && dir.isDirectory()) {
      std::vector<std::string> stale;
      char name[96];
      for (auto entry = dir.openNextFile(); entry; entry = dir.openNextFile()) {
        name[0] = '\0';
        const bool isDir = entry.isDirectory();
        entry.getName(name, sizeof(name));
        entry.close();
        if (isDir && strncmp(name, prefix.c_str(), prefix.size()) == 0) {
          stale.emplace_back(std::string("/.crosspoint/") + name);
        }
      }
      dir.close();
      for (const auto& s : stale) {
        if (!Storage.removeDir(s.c_str())) {
          LOG_ERR("BookCache", "Failed to clear stale EPUB cache: %s", s.c_str());
        }
      }
    }
  }
  LOG_DBG("BookCache", "Done checking metadata cache for: %s", path.c_str());
}

void sleepImageChanged(const char* path) {
  while (path[0] == '/' && path[1] == '/') ++path;
  // FAT names are case-insensitive.
  if (strcasecmp(path, "/sleep.bmp") != 0 && strncasecmp(path, "/sleep/", 7) != 0 &&
      strncasecmp(path, "/.sleep/", 8) != 0) {
    return;
  }
  auto dir = Storage.open("/.crosspoint");
  if (!dir || !dir.isDirectory()) return;
  char cachePath[64] = "/.crosspoint/";
  constexpr size_t DIR_LEN = 13;
  char* const name = cachePath + DIR_LEN;
  for (auto entry = dir.openNextFile(); entry; entry = dir.openNextFile()) {
    name[0] = '\0';
    entry.getName(name, sizeof(cachePath) - DIR_LEN);
    entry.close();
    // Only sleep_<key>.bmp: sleep_frame.bin must stay.
    const size_t len = strlen(name);
    if (len > 4 && strncmp(name, "sleep_", 6) == 0 && strcmp(name + len - 4, ".bmp") == 0) Storage.remove(cachePath);
  }
}

bool removeBookFile(const std::string& path) {
  const std::string cachePath = getBookCachePath(path);
  if (!Storage.remove(path.c_str())) return false;
  Storage.remove((path + ".meta.json").c_str());
  sleepImageChanged(path.c_str());
  if (!cachePath.empty() && Storage.exists(cachePath.c_str()) && !Storage.removeDir(cachePath.c_str())) {
    LOG_ERR("BookCache", "Failed to clear cache after deleting book: %s", cachePath.c_str());
  }
  const bool bookmarksRemoved = BookmarkFile::remove(path);
  return ClippingStore::deleteForFilePath(path, "epub") && bookmarksRemoved;
}
