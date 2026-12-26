#include "BookmarkFile.h"

#include <ArduinoJson.h>
#include <HalStorage.h>
#include <Logging.h>
#include <PersistableStore.h>

#include <algorithm>

#include "BookmarkUtil.h"

namespace {
constexpr size_t MAX_FILE_BYTES = 50000;  // SDCardManager::readFile limit

void readSyncState(const JsonDocument& doc, BookmarkFile::SyncState& state) {
  state.account = doc["acct"] | "";
  for (JsonVariantConst item : doc["del"].as<JsonArrayConst>()) {
    uint64_t id;
    if (BookmarkUtil::parseSyncId(item | "", id)) state.deleted.push_back(id);
  }
}

bool write(const std::string& bookPath, const std::vector<BookmarkEntry>& bookmarks,
           const BookmarkFile::SyncState& state);
}  // namespace

bool BookmarkFile::load(const std::string& bookPath, std::vector<BookmarkEntry>& bookmarks, SyncState* state) {
  bookmarks.clear();
  if (state) *state = {};

  // Read/write go through PersistableStoreBase so the JSON parser and
  // serializer stay instantiated once, in PersistableStore.cpp.
  const std::string path = BookmarkUtil::getBookmarkPath(bookPath);
  JsonDocument doc;
  if (!PersistableStoreBase::readDocFromFile(path.c_str(), doc)) {
    if (Storage.exists(path.c_str())) {
      return false;
    }
    const std::string legacyPath = BookmarkUtil::getLegacyBookmarkPath(bookPath);
    if (legacyPath == path || !PersistableStoreBase::readDocFromFile(legacyPath.c_str(), doc)) {
      return false;
    }
    if (Storage.rename(legacyPath.c_str(), path.c_str())) {
      LOG_DBG("BKM", "Migrated legacy bookmark file %s -> %s", legacyPath.c_str(), path.c_str());
    }
  }

  JsonArray arr = doc["bookmarks"].as<JsonArray>();
  const size_t limit = std::min<size_t>(arr.size(), MAX_BOOKMARKS);
  if (arr.size() > MAX_BOOKMARKS) {
    LOG_ERR("BKM", "Bookmark count %zu exceeds cap %zu; truncating", arr.size(), MAX_BOOKMARKS);
  }
  bookmarks.reserve(limit);
  for (JsonObject obj : arr) {
    if (bookmarks.size() >= MAX_BOOKMARKS) break;
    bookmarks.emplace_back();
    auto& bookmark = bookmarks.back();
    bookmark.xpath = obj["xpath"] | "";
    bookmark.percentage = obj["percentage"] | static_cast<float>(0);
    bookmark.summary = obj["summary"] | "";
    bookmark.name = obj["name"] | "";
    if (bookmark.name.size() > BookmarkEntry::MAX_NAME_LENGTH) {
      bookmark.name.resize(BookmarkEntry::MAX_NAME_LENGTH);
    }
    bookmark.computedSpineIndex = obj["si"] | static_cast<uint16_t>(0);
    bookmark.computedChapterPageCount = obj["pc"] | static_cast<uint16_t>(0);
    bookmark.computedChapterProgress = obj["pp"] | static_cast<uint16_t>(0);
    if (!obj["vo"].isNull()) {
      bookmark.visibleTextOffset = obj["vo"] | static_cast<uint32_t>(0);
      bookmark.hasVisibleTextOffset = true;
    }
    bookmark.synced = obj["sy"] | false;
  }
  if (state) readSyncState(doc, *state);

  LOG_DBG("BKM", "Loaded %zu bookmarks from file", bookmarks.size());
  return true;
}

bool BookmarkFile::save(const std::string& bookPath, const std::vector<BookmarkEntry>& bookmarks) {
  // The lists callers hold do not carry deletions, so recover them from the file being replaced.
  SyncState state;
  {
    JsonDocument previous;
    const std::string previousPath = existingPath(bookPath);
    if (PersistableStoreBase::readDocFromFile(previousPath.c_str(), previous)) {
      readSyncState(previous, state);
      for (JsonObjectConst obj : previous["bookmarks"].as<JsonArrayConst>()) {
        // After a first sync every removal is recorded: a renamed bookmark loses its synced
        // flag while the server still holds it, and deleting an unknown id is harmless there.
        const char* xpath = obj["xpath"] | "";
        if (state.account.empty() || !xpath[0]) continue;
        const bool kept = std::any_of(bookmarks.begin(), bookmarks.end(),
                                      [xpath](const BookmarkEntry& bookmark) { return bookmark.xpath == xpath; });
        if (!kept) state.deleted.push_back(BookmarkUtil::syncId(xpath));
      }
    }
  }
  return write(bookPath, bookmarks, state);
}

bool BookmarkFile::saveSynced(const std::string& bookPath, const std::vector<BookmarkEntry>& bookmarks,
                              const std::string& account) {
  return write(bookPath, bookmarks, {{}, account});
}

std::string BookmarkFile::existingPath(const std::string& bookPath) {
  const std::string path = BookmarkUtil::getBookmarkPath(bookPath);
  if (Storage.exists(path.c_str())) return path;
  const std::string legacyPath = BookmarkUtil::getLegacyBookmarkPath(bookPath);
  if (legacyPath != path && Storage.exists(legacyPath.c_str())) return legacyPath;
  return path;
}

bool BookmarkFile::remove(const std::string& bookPath) {
  const auto removeWithSidecars = [](const std::string& base) {
    bool ok = true;
    for (const char* suffix : {"", ".bak", ".tmp"}) {
      const std::string target = base + suffix;
      if (Storage.exists(target.c_str()) && !Storage.remove(target.c_str())) {
        LOG_ERR("BKM", "Failed to remove bookmark file: %s", target.c_str());
        ok = false;
      }
    }
    return ok;
  };
  const std::string path = BookmarkUtil::getBookmarkPath(bookPath);
  const bool hadHashed = Storage.exists(path.c_str()) || Storage.exists((path + ".bak").c_str());
  bool ok = removeWithSidecars(path);
  if (!hadHashed) {
    const std::string legacyPath = BookmarkUtil::getLegacyBookmarkPath(bookPath);
    if (legacyPath != path) ok = removeWithSidecars(legacyPath) && ok;
  }
  return ok;
}

namespace {
bool write(const std::string& bookPath, const std::vector<BookmarkEntry>& bookmarks,
           const BookmarkFile::SyncState& state) {
  if (bookmarks.size() > BookmarkFile::MAX_BOOKMARKS) {
    LOG_ERR("BKM", "Bookmark count %zu exceeds limit %zu", bookmarks.size(), BookmarkFile::MAX_BOOKMARKS);
    return false;
  }
  for (const auto& bookmark : bookmarks) {
    if (bookmark.name.size() > BookmarkEntry::MAX_NAME_LENGTH) {
      LOG_ERR("BKM", "Bookmark name exceeds %zu bytes", BookmarkEntry::MAX_NAME_LENGTH);
      return false;
    }
  }

  JsonDocument doc;
  JsonArray arr = doc["bookmarks"].to<JsonArray>();
  LOG_DBG("BKM", "Saving %zu bookmarks to file", bookmarks.size());
  for (const auto& bookmark : bookmarks) {
    JsonObject obj = arr.add<JsonObject>();
    obj["xpath"] = bookmark.xpath;
    obj["percentage"] = bookmark.percentage;
    obj["summary"] = bookmark.summary;
    if (!bookmark.name.empty()) {
      obj["name"] = bookmark.name;
    }
    obj["si"] = bookmark.computedSpineIndex;
    obj["pc"] = bookmark.computedChapterPageCount;
    obj["pp"] = bookmark.computedChapterProgress;
    if (bookmark.hasVisibleTextOffset) {
      obj["vo"] = bookmark.visibleTextOffset;
    }
    if (bookmark.synced) {
      obj["sy"] = true;
    }
  }
  if (!state.account.empty()) {
    doc["acct"] = state.account;
  }
  if (!state.deleted.empty()) {
    JsonArray del = doc["del"].to<JsonArray>();
    for (const uint64_t id : state.deleted) {
      char hex[BookmarkUtil::SYNC_ID_HEX_SIZE];
      BookmarkUtil::formatSyncId(id, hex);
      del.add(static_cast<const char*>(hex));  // const char* makes ArduinoJson copy the text
    }
  }

  // An incomplete or oversized document must not replace the file: the storage
  // layer cannot read back more than 50,000 bytes.
#if defined(ESP_PLATFORM)
  if (doc.overflowed() || PersistableStoreBase::measureJsonDoc(doc) > MAX_FILE_BYTES) {
#else
  if (doc.overflowed() || measureJson(doc) > MAX_FILE_BYTES) {
#endif
    LOG_ERR("BKM", "Bookmark file too large or out of memory; not saved");
    return false;
  }

  // writeDocToFile ensures /.crosspoint; the bookmarks subdirectory is ours.
  Storage.mkdir(BookmarkUtil::getBookmarksDir().c_str());
  const std::string path = BookmarkUtil::getBookmarkPath(bookPath);
  if (!PersistableStoreBase::writeDocToFile(path.c_str(), doc)) return false;
  const std::string legacyPath = BookmarkUtil::getLegacyBookmarkPath(bookPath);
  if (legacyPath != path && Storage.exists(legacyPath.c_str())) {
    Storage.remove(legacyPath.c_str());
  }
  return true;
}
}  // namespace
