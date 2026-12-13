// Adapted from yokki-vans/InkPointX src/FavoriteBooksStore.cpp (dev branch),
// used under the MIT License (see licenses/borrowed-code.txt).
// CrossDeck changes: PersistableStore persistence, lazy load/release, .bak
// recovery on read, newest-first order, and an explicit full-list result.

#include "FavoriteBooksStore.h"

#include <HalStorage.h>
#include <Logging.h>

#include <algorithm>
#include <string>
#include <utility>

namespace {
// Storage.writeFile() swaps through <path>.bak; a power cut between its two
// renames leaves only the backup.
void recoverInterruptedSave(const char* path) {
  const std::string backup = std::string(path) + ".bak";
  if (!Storage.exists(path) && Storage.exists(backup.c_str()) && !Storage.rename(backup.c_str(), path)) {
    LOG_ERR("FAV", "Could not restore %s from backup", path);
  }
}
}  // namespace

void FavoriteBooksStore::toJson(JsonDocument& doc) const {
  JsonArray arr = doc["books"].to<JsonArray>();
  for (const auto& book : books) {
    JsonObject obj = arr.add<JsonObject>();
    obj["path"] = book.path;
    obj["title"] = book.title;
    obj["author"] = book.author;
  }
}

bool FavoriteBooksStore::fromJson(JsonVariantConst doc) {
  books.clear();
  JsonArrayConst arr = doc["books"].as<JsonArrayConst>();
  books.reserve(std::min(arr.size(), MAX_FAVORITES));
  for (JsonObjectConst obj : arr) {
    if (books.size() >= MAX_FAVORITES) break;
    const char* path = obj["path"] | "";
    if (path[0] == '\0') continue;
    RecentBook book;
    book.path = path;
    book.title = obj["title"] | "";
    book.author = obj["author"] | "";
    books.push_back(std::move(book));
  }
  return true;
}

void FavoriteBooksStore::load(const bool prune) {
  loaded = true;
  recoverInterruptedSave(getFilePath());
  // A missing file is the normal first-run state: start empty.
  if (!loadFromFile()) books.clear();
  if (prune && pruneMissing() && !saveToFile()) LOG_ERR("FAV", "Failed to save pruned favorites");
}

void FavoriteBooksStore::ensureLoaded() {
  if (!loaded) load(true);
}

void FavoriteBooksStore::releaseMemory() {
  std::vector<RecentBook>().swap(books);
  loaded = false;
}

bool FavoriteBooksStore::contains(const std::string& path) {
  ensureLoaded();
  return std::any_of(books.begin(), books.end(), [&path](const RecentBook& book) { return book.path == path; });
}

FavoriteBooksStore::ToggleResult FavoriteBooksStore::toggle(const std::string& path, const std::string& title,
                                                            const std::string& author) {
  ensureLoaded();
  const auto it =
      std::find_if(books.begin(), books.end(), [&path](const RecentBook& book) { return book.path == path; });
  if (it != books.end()) {
    const auto index = static_cast<size_t>(it - books.begin());
    RecentBook removed = std::move(*it);
    books.erase(it);
    if (saveToFile()) return ToggleResult::Removed;
    books.insert(books.begin() + static_cast<std::ptrdiff_t>(index), std::move(removed));
    LOG_ERR("FAV", "Failed to save favorite removal: %s", path.c_str());
    return ToggleResult::Failed;
  }

  if (books.size() >= MAX_FAVORITES) {
    LOG_ERR("FAV", "Favorites full (%u)", static_cast<unsigned>(MAX_FAVORITES));
    return ToggleResult::Full;
  }
  RecentBook book;
  book.path = path;
  book.title = title;
  book.author = author;
  books.insert(books.begin(), std::move(book));
  if (saveToFile()) return ToggleResult::Added;
  books.erase(books.begin());
  LOG_ERR("FAV", "Failed to save favorite: %s", path.c_str());
  return ToggleResult::Failed;
}

bool FavoriteBooksStore::remove(const std::string& path) {
  ensureLoaded();
  const auto it =
      std::find_if(books.begin(), books.end(), [&path](const RecentBook& book) { return book.path == path; });
  if (it == books.end()) return false;
  return toggle(path, "", "") == ToggleResult::Removed;
}

void FavoriteBooksStore::updatePath(const std::string& oldPath, const std::string& newPath) {
  if (oldPath == newPath) return;
  const bool wasLoaded = loaded;
  // No pruning here: the book has already left oldPath, so a prune would drop
  // the very entry being repointed.
  if (!loaded) load(false);
  const auto it =
      std::find_if(books.begin(), books.end(), [&oldPath](const RecentBook& book) { return book.path == oldPath; });
  if (it != books.end()) {
    it->path = newPath;
    if (!saveToFile()) LOG_ERR("FAV", "Failed to save moved favorite: %s", newPath.c_str());
  }
  if (!wasLoaded) releaseMemory();
}

bool FavoriteBooksStore::pruneMissing() {
  const size_t before = books.size();
  books.erase(std::remove_if(books.begin(), books.end(),
                             [](const RecentBook& book) { return !Storage.exists(book.path.c_str()); }),
              books.end());
  return books.size() != before;
}
