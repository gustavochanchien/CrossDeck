#pragma once
#include <cstdint>
#include <string>
#include <vector>

#include "../BookmarkEntry.h"

// Per-book bookmark persistence. Takes the book's path; bookmark-file path
// derivation (BookmarkUtil) and directory creation are hidden inside.
namespace BookmarkFile {

// Per-book cap so resident bookmark vectors and the 50 KB SD JSON file stay bounded on ESP32-C3.
inline constexpr size_t MAX_BOOKMARKS = 128;

// Loads the bookmarks for bookPath. The vector is cleared first; a missing or
// empty bookmark file yields an empty list and returns false.
// Sync bookkeeping stored beside the bookmarks.
struct SyncState {
  std::vector<uint64_t> deleted;  // sync ids of removed bookmarks the server has not been told about
  std::string account;            // account the synced flags and deletions belong to
};

bool load(const std::string& bookPath, std::vector<BookmarkEntry>& bookmarks, SyncState* state = nullptr);

// Saves the bookmarks for bookPath, creating the bookmarks directory as needed.
// Once the book has been synced, a bookmark missing from the list is recorded as a pending deletion.
bool save(const std::string& bookPath, const std::vector<BookmarkEntry>& bookmarks);

// Saves the list a sync with account produced and clears the pending deletions.
bool saveSynced(const std::string& bookPath, const std::vector<BookmarkEntry>& bookmarks, const std::string& account);

// Returns the existing bookmark file path (hashed, falling back to legacy if not yet migrated),
// or the canonical hashed path when neither exists.
std::string existingPath(const std::string& bookPath);

// Deletes bookmark files (and .bak/.tmp sidecars) for bookPath, including an un-migrated legacy file.
bool remove(const std::string& bookPath);

}  // namespace BookmarkFile
