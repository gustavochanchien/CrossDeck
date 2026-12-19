#pragma once

// Adapted from yokki-vans/InkPointX src/FavoriteBooksStore.h (dev branch),
// used under the MIT License (see licenses/borrowed-code.txt).

#include <ArduinoJson.h>
#include <PersistableStore.h>

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "RecentBooksStore.h"

// Books the user starred from the File Browser or Library, newest first.
// Persisted in /.crosspoint/favorites.json (Storage.writeFile: .tmp + .bak
// swap). Entries reuse RecentBook so the Library draws them with the same row
// code as recents; coverBmpPath stays empty and is not stored.
//
// Memory: the list is loaded on first use and released by the screens that
// show it (Library, File Browser) when they exit, so up to MAX_FAVORITES
// entries (~200 B each) never sit in the heap while a book is open.
class FavoriteBooksStore : public PersistableStore<FavoriteBooksStore> {
 public:
  static constexpr size_t MAX_FAVORITES = 50;

  enum class ToggleResult : uint8_t { Added, Removed, Full, Failed };

  static constexpr bool preserveUnknownKeys = true;
  static const char* getFilePath() { return "/.crosspoint/favorites.json"; }
  void toJson(JsonDocument& doc) const;
  bool fromJson(JsonVariantConst doc);

  // Reads the file once (restoring the .bak an interrupted save leaves) and
  // drops entries whose book is gone. Later calls are no-ops until
  // releaseMemory().
  void ensureLoaded();
  // Frees the list; the next ensureLoaded() reads the file again.
  void releaseMemory();
  bool isLoaded() const { return loaded; }

  bool contains(const std::string& path);
  // Adds the book at the front, or removes it when already a favorite.
  // Persists; a failed save leaves the list as it was.
  ToggleResult toggle(const std::string& path, const std::string& title, const std::string& author);
  // Removes the entry for `path`; false when there was none or the save failed.
  bool remove(const std::string& path);
  // Repoints an entry after its book was renamed or moved, keeping its place.
  // Loads the list if needed and releases it again if it was not resident.
  void updatePath(const std::string& oldPath, const std::string& newPath);

  // Newest first. Valid after ensureLoaded().
  const std::vector<RecentBook>& getBooks() const { return books; }
  size_t count() const { return books.size(); }

 private:
  FavoriteBooksStore() = default;
  ~FavoriteBooksStore() = default;
  friend class PersistableStore<FavoriteBooksStore>;

  void load(bool prune);
  bool pruneMissing();

  std::vector<RecentBook> books;
  bool loaded = false;
};

#define FAVORITE_BOOKS FavoriteBooksStore::getInstance()
