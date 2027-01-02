#include "FileBrowserActivity.h"

#include <BoardConfig.h>
#include <Epub.h>
#include <FsHelpers.h>
#include <GfxRenderer.h>
#include <HalStorage.h>
#include <I18n.h>
#include <LibraryBuilder.h>
#include <Memory.h>
#include <Utf8.h>

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstring>
#include <functional>

#include "ClippingStore.h"
#include "CrossPointSettings.h"
#include "CrossPointState.h"
#include "FavoriteBooksStore.h"
#include "FolderPickerActivity.h"
#include "MappedInputManager.h"
#include "RecentBooksStore.h"
#include "activities/util/ConfirmationActivity.h"
#include "activities/util/KeyboardEntryActivity.h"
#include "components/UITheme.h"
#include "components/UiAppHelpers.h"
#include "fontIds.h"
#include "util/ArchivedBookStats.h"
#include "util/BookCacheUtils.h"
#include "util/BookPathUtils.h"
#include "util/BookProgress.h"
#include "util/BookmarkFile.h"
#include "util/BookmarkUtil.h"
#include "util/BoundedFileList.h"
#include "util/FileBrowserSafety.h"
#include "util/FileBrowserSort.h"
#include "util/SleepImageInstaller.h"

namespace fui = freeink::ui;

namespace {
constexpr unsigned long GO_HOME_MS = 1000;
constexpr size_t NAME_BUFFER_SIZE = file_browser_safety::MAX_FAT_UTF8_NAME_BUF;
constexpr size_t FOLDER_COUNT_CAP = 500;
// How long a favorites result popup stays up before the list repaints.
constexpr unsigned long FAVORITE_POPUP_MS = 800;
constexpr unsigned long MOVE_FAILED_POPUP_MS = 1500;

bool isBookFile(const std::string& name) {
  return FsHelpers::hasReflowableBookExtension(name) || FsHelpers::hasXtcExtension(name);
}

archivedstats::BookToArchive buildBookArchiveEntry(const std::string& fullPath, const std::string& entry) {
  std::string title = utf8ComposeNfc(FsHelpers::getFileNameWithoutExtension(entry));
  std::string author;
  for (const auto& book : RECENT_BOOKS.getBooks()) {
    if (book.path != fullPath) continue;
    if (!book.title.empty()) title = book.title;
    author = book.author;
    break;
  }
  const int pct = loadBookProgress(fullPath);
  const uint8_t archivePct = pct > 0 ? static_cast<uint8_t>(std::min(pct, 100)) : 0;
  return {fullPath, std::move(title), std::move(author), archivePct};
}

std::string getBookCachePath(const std::string& path, const std::string& identitySourcePath) {
  const char* prefix = nullptr;
  if (FsHelpers::hasReflowableBookExtension(path)) {
    return Epub::makeCachePath(path, "/.crosspoint", identitySourcePath);
  } else if (FsHelpers::hasXtcExtension(path)) {
    prefix = "xtc_";
  } else {
    return "";
  }
  return std::string("/.crosspoint/") + prefix + std::to_string(std::hash<std::string>{}(path));
}

bool moveStatePath(const std::string& oldPath, const std::string& newPath, bool& moved) {
  moved = false;
  if (oldPath.empty() || !Storage.exists(oldPath.c_str())) return true;
  if (Storage.exists(newPath.c_str())) {
    LOG_ERR("FileBrowser", "Rename state target already exists: %s", newPath.c_str());
    return false;
  }
  moved = Storage.rename(oldPath.c_str(), newPath.c_str());
  if (!moved) LOG_ERR("FileBrowser", "Failed to move rename state: %s -> %s", oldPath.c_str(), newPath.c_str());
  return moved;
}

void rollBackStatePath(const std::string& oldPath, const std::string& newPath, const bool moved) {
  if (moved && !Storage.rename(newPath.c_str(), oldPath.c_str())) {
    LOG_ERR("FileBrowser", "Failed to roll back rename state: %s -> %s", newPath.c_str(), oldPath.c_str());
  }
}

// Files kept beside a book under its full name (DRM key and rights, plugin
// sync metadata). The reader's move to /Read carries the same set.
constexpr const char* BOOK_SIDECARS[] = {".key", ".rights", ".meta.json"};

// Moves the sidecars that exist; on failure puts back the ones already moved.
bool moveSidecars(const std::string& from, const std::string& to) {
  uint8_t moved = 0;  // bit i set: BOOK_SIDECARS[i] now lives beside `to`
  for (size_t i = 0; i < std::size(BOOK_SIDECARS); i++) {
    const std::string src = from + BOOK_SIDECARS[i];
    if (!Storage.exists(src.c_str())) continue;
    const std::string dst = to + BOOK_SIDECARS[i];
    if (!Storage.exists(dst.c_str()) && Storage.rename(src.c_str(), dst.c_str())) {
      moved = static_cast<uint8_t>(moved | (1u << i));
      continue;
    }
    LOG_ERR("FileBrowser", "Failed to move sidecar %s -> %s", src.c_str(), dst.c_str());
    for (size_t j = 0; j < i; j++) {
      if ((moved & (1u << j)) == 0) continue;
      if (!Storage.rename((to + BOOK_SIDECARS[j]).c_str(), (from + BOOK_SIDECARS[j]).c_str())) {
        LOG_ERR("FileBrowser", "Failed to roll back sidecar %s", BOOK_SIDECARS[j]);
      }
    }
    return false;
  }
  return true;
}

// Moves a book or image file and everything keyed by its path: the reading
// cache (which holds progress), bookmarks, clippings, sidecars, the recent and
// favorite lists, the open-book pointer, and the Library index. Rename and
// Move to Folder share it. On failure the card is put back as it was.
bool relocateBookFile(const std::string& oldPath, const std::string& newPath) {
  const std::string oldCachePath = getBookCachePath(oldPath, oldPath);
  const std::string newCachePath = getBookCachePath(newPath, oldPath);
  const bool hasBookmarks = FsHelpers::hasReflowableBookExtension(oldPath);
  const std::string oldBookmarkPath = hasBookmarks ? BookmarkFile::existingPath(oldPath) : "";
  const std::string newBookmarkPath = hasBookmarks ? BookmarkUtil::getBookmarkPath(newPath) : "";
  bool cacheMoved = false;
  bool bookmarksMoved = false;
  if (!moveStatePath(oldCachePath, newCachePath, cacheMoved)) return false;
  if (!moveStatePath(oldBookmarkPath, newBookmarkPath, bookmarksMoved)) {
    rollBackStatePath(oldCachePath, newCachePath, cacheMoved);
    return false;
  }
  // Moves the file itself together with its clippings.
  if (!ClippingStore::moveBook(oldPath, newPath)) {
    LOG_ERR("FileBrowser", "Failed to move file: %s -> %s", oldPath.c_str(), newPath.c_str());
    rollBackStatePath(oldBookmarkPath, newBookmarkPath, bookmarksMoved);
    rollBackStatePath(oldCachePath, newCachePath, cacheMoved);
    return false;
  }
  if (!moveSidecars(oldPath, newPath)) {
    if (!ClippingStore::moveBook(newPath, oldPath)) {
      LOG_ERR("FileBrowser", "Failed to restore file after sidecar failure: %s", newPath.c_str());
    }
    rollBackStatePath(oldBookmarkPath, newBookmarkPath, bookmarksMoved);
    rollBackStatePath(oldCachePath, newCachePath, cacheMoved);
    return false;
  }

  sleepImageChanged(newPath.c_str());
  if (book_path::parentPath(oldPath) != book_path::parentPath(newPath)) sleepImageChanged(oldPath.c_str());
  RECENT_BOOKS.updatePath(oldPath, newPath, oldCachePath, newCachePath);
  FAVORITE_BOOKS.updatePath(oldPath, newPath);
  if (APP_STATE.openEpubPath == oldPath) {
    APP_STATE.openEpubPath = newPath;
    if (!APP_STATE.saveToFile()) LOG_ERR("FileBrowser", "Failed to save moved open-book path");
  }
  // The index stores paths: rebuild it on the next Library visit.
  if (library::isLibraryBookFile(oldPath) || library::isLibraryBookFile(newPath)) library::markLibraryIndexDirty();
  return true;
}
}  // namespace

std::string getFileExtension(const std::string& filename);

void formatFileName(const std::string& filename, char* buffer, const size_t bufferSize) {
  if (filename.empty()) {
    buffer[0] = '\0';
    return;
  }
  const bool isDirectory = filename.back() == '/';
  const size_t dot = isDirectory ? filename.size() - 1 : filename.rfind('.');
  const int length = static_cast<int>(dot == std::string::npos ? filename.size() : dot);
  const char* format = isDirectory && !UITheme::getInstance().getTheme().showsFileIcons() ? "[%.*s]" : "%.*s";
  snprintf(buffer, bufferSize, format, length, filename.c_str());
  // Compose only the display copy; filesystem lookup needs the raw entry bytes.
  utf8ComposeNfcInPlace(buffer);
}

void formatFileExtension(const std::string& filename, char* buffer, const size_t bufferSize) {
  buffer[0] = '\0';
  if (filename.empty() || filename.back() == '/') return;
  if (const char* extension = strrchr(filename.c_str(), '.')) snprintf(buffer, bufferSize, "%s", extension);
}

FileBrowserActivity::FileBrowserActivity(GfxRenderer& renderer, MappedInputManager& mappedInput,
                                         std::string initialPath, const Mode mode)
    : UiListActivity("FileBrowser", renderer, mappedInput, /*wantsTouchLongPress=*/true),
      mode(mode),
      basepath(initialPath.empty() ? "/" : std::move(initialPath)) {}

void FileBrowserActivity::loadFiles() {
  files.clear();
  multiSelectMode = false;
  selectedIndices.clear();
  totalMatchingEntries = 0;
  listingTruncated = false;
  prewarmedStart = -1;  // new folder contents: re-prewarm the visible window

  auto root = Storage.open(basepath.c_str());
  if (!root || !root.isDirectory()) {
    return;
  }

  root.rewindDirectory();

  if (!fileNameBuffer) {
    LOG_ERR("FileBrowser", "fileNameBuffer not allocated");
    root.close();
    return;
  }

  // Cap in-memory folder listing so huge folders never trigger an OOM abort on ESP32-C3 (ACT-05).
  bounded_list::BoundedListCollector collector{bounded_list::MAX_BROWSER_ENTRIES, bounded_list::MAX_BROWSER_BYTES};
  std::vector<file_sort::FileMeta> metas;
  auto pushWithMeta = [&](std::string&& entryName, const uint32_t size, const uint32_t mtime) {
    if (collector.tryPush(files, std::move(entryName))) {
      metas.push_back(file_sort::FileMeta{size, mtime});
    }
  };
  for (auto file = root.openNextFile(); file; file = root.openNextFile()) {
    fileNameBuffer[0] = '\0';
    file.getName(fileNameBuffer.get(), NAME_BUFFER_SIZE);
    if (!file_browser_safety::isValidDirEntryName(fileNameBuffer.get())) {
      LOG_ERR("FileBrowser", "Skipping directory entry with empty or invalid name in %s", basepath.c_str());
      continue;
    }
    const bool isDirectory = file.isDirectory();
    if (fileNameBuffer[0] == '\0' || (!SETTINGS.showHiddenFiles && fileNameBuffer[0] == '.') ||
        strcmp(fileNameBuffer.get(), "System Volume Information") == 0) {
      continue;
    }

    if (isDirectory) {
      const uint32_t mtime = file.modificationTime();
      pushWithMeta(std::string(fileNameBuffer.get()) + "/", 0, mtime);
    } else {
      std::string_view filename{fileNameBuffer.get()};
      if (mode == Mode::PickFirmware) {
        // Firmware picker: only show .bin files.
        if (FsHelpers::checkFileExtension(filename, ".bin")) {
          pushWithMeta(std::string(filename), static_cast<uint32_t>(file.fileSize()), file.modificationTime());
        }
      } else if (FsHelpers::hasReflowableBookExtension(filename) || FsHelpers::hasXtcExtension(filename) ||
                 FsHelpers::hasImageExtension(filename)) {
        pushWithMeta(std::string(filename), static_cast<uint32_t>(file.fileSize()), file.modificationTime());
      }
    }
  }
  root.close();
  totalMatchingEntries = collector.totalSeen;
  listingTruncated = collector.truncated;
  if (listingTruncated) {
    LOG_INF("FileBrowser", "Folder %s truncated to %zu of %zu entries", basepath.c_str(), files.size(),
            totalMatchingEntries);
  }
  const file_sort::SortSpec sortSpec{file_sort::clampSortField(APP_STATE.fileBrowserSortField),
                                     APP_STATE.fileBrowserSortDesc};
  file_sort::sortInPlace(files, metas, sortSpec);
}

// fui::ListProps::rowProvider — formats row `index` from files[index] into the
// activity's scratch buffers on demand. Runs on the render task only for the
// rows the list actually lays out, so nothing per-file is materialized beyond
// `files` itself. The label/value pointers stay valid until the next call,
// which is all the provider contract requires. The "[folder]" format is
// theme-dependent, but it's re-derived here on every
// repaint, so a theme change picked up while this activity was paused
// underneath another screen needs no cache invalidation.
void FileBrowserActivity::provideRow(void* ctx, const uint16_t index, fui::ListItem& item) {
  auto* self = static_cast<FileBrowserActivity*>(ctx);
  if (index >= self->files.size()) return;
  const std::string& entry = self->files[index];
  formatFileName(entry, self->rowNameBuf, sizeof(self->rowNameBuf));
  if (self->multiSelectMode && self->isIndexSelectable(index)) {
    const char* prefix = self->isIndexSelected(index) ? "[x] " : "[ ] ";
    const size_t nameLen = std::min(strlen(self->rowNameBuf), sizeof(self->rowNameBuf) - 5);
    memmove(self->rowNameBuf + 4, self->rowNameBuf, nameLen);
    memcpy(self->rowNameBuf, prefix, 4);
    self->rowNameBuf[nameLen + 4] = '\0';
  }
  item.label = self->rowNameBuf;
  // With extensions hidden the row has no value column, so the name gets the full width. A name that is only an
  // extension (".epub", " .epub") keeps it, or the row would have no visible text.
  if (SETTINGS.showFileExtensions || self->rowNameBuf[strspn(self->rowNameBuf, " ")] == '\0') {
    formatFileExtension(entry, self->rowExtBuf, sizeof(self->rowExtBuf));
    if (self->rowExtBuf[0] != '\0') {
      item.value = self->rowExtBuf;
    }
  }
  item.icon = listIconFor(UITheme::getFileIcon(entry));
  item.actionValue = static_cast<int16_t>(index);
}

// Batch-prewarm the CJK fallback glyphs for a bounded window of display names
// starting at the viewport top — one SD pass per list page (the reader TOC's
// refreshTocWindow pattern) instead of one unbounded pass over the whole
// folder. Getter form: no concatenated copy (a bare-new string append aborts
// under heap pressure). The last index covers the bottom path band: basepath
// (possibly a CJK folder name) draws in the same small font, so it must live
// in the same batch or it would evict the rows' glyphs when the heap gate
// disables union merging. (prewarmFallbackText appends the truncation
// ellipsis.)
void FileBrowserActivity::prewarmRowGlyphs(const int start) {
  const int total = static_cast<int>(files.size());
  int clamped = start;
  if (clamped > total - PREWARM_WINDOW) clamped = total - PREWARM_WINDOW;
  if (clamped < 0) clamped = 0;
  if (clamped == prewarmedStart) return;
  prewarmedStart = clamped;
  const int count = total - clamped < PREWARM_WINDOW ? total - clamped : PREWARM_WINDOW;

  struct PrewarmCtx {
    FileBrowserActivity* self;
    int first;
    int count;
  } prewarmCtx{this, clamped, count};
  renderer.prewarmFallbackText(
      uiScaleSpec().smallFontId,
      [](const void* ctx, uint32_t i) -> const char* {
        auto* c = const_cast<PrewarmCtx*>(static_cast<const PrewarmCtx*>(ctx));
        if (i < static_cast<uint32_t>(c->count)) {
          formatFileName(c->self->files[c->first + i], c->self->rowNameBuf, sizeof(c->self->rowNameBuf));
          return c->self->rowNameBuf;
        }
        return c->self->basepath.c_str();
      },
      &prewarmCtx, static_cast<uint32_t>(count) + 1);
}

void FileBrowserActivity::onEnter() {
  UiListActivity::onEnter();

  fileNameBuffer = makeUniqueNoThrow<char[]>(NAME_BUFFER_SIZE);
  if (!fileNameBuffer) {
    LOG_ERR("FileBrowser", "malloc failed for name buffer");
    return;
  }

  auto root = Storage.open(basepath.c_str());
  if (!root) {
    basepath = "/";
    loadFiles();
  } else if (!root.isDirectory()) {
    const std::string oldPath = basepath;
    basepath = FsHelpers::extractFolderPath(basepath);
    loadFiles();

    const auto pos = oldPath.find_last_of('/');
    const std::string fileName = oldPath.substr(pos + 1);
    // The first screen build pulls the viewport to it (ListNav follow-on-build).
    nav.selected = static_cast<int>(findEntry(fileName));
  } else {
    loadFiles();
  }
}

void FileBrowserActivity::onExit() {
  Activity::onExit();
  multiSelectMode = false;
  selectedIndices.clear();
  files.clear();
  fileNameBuffer.reset();
  // Loaded on demand by the hold menu; not kept while a book is open.
  FAVORITE_BOOKS.releaseMemory();
}

void FileBrowserActivity::showFailurePopup(const char* message, const bool reloadList) {
  {
    RenderLock lock(*this);
    GUI.drawPopup(renderer, message);
    delay(MOVE_FAILED_POPUP_MS);
    if (reloadList) {
      loadFiles();
      if (files.empty()) {
        nav.selected = 0;
      } else if (nav.selected >= listCount()) {
        nav.selected = listCount() - 1;
      }
      nav.follow(listCount());
    }
  }
  requestUpdate(true);
}

void FileBrowserActivity::countFolderEntries(const std::string& fullPath, size_t& totalItems, size_t& hiddenItems,
                                             bool& capped) const {
  totalItems = 0;
  hiddenItems = 0;
  capped = false;
  if (!fileNameBuffer) return;

  std::vector<std::string> stack;
  stack.reserve(16);
  stack.push_back(fullPath);

  while (!stack.empty() && !capped) {
    std::string dirPath = std::move(stack.back());
    stack.pop_back();
    auto dir = Storage.open(dirPath.c_str());
    if (!dir || !dir.isDirectory()) continue;
    dir.rewindDirectory();
    for (auto entry = dir.openNextFile(); entry; entry = dir.openNextFile()) {
      fileNameBuffer[0] = '\0';
      entry.getName(fileNameBuffer.get(), NAME_BUFFER_SIZE);
      if (strcmp(fileNameBuffer.get(), ".") == 0 || strcmp(fileNameBuffer.get(), "..") == 0) continue;
      if (fileNameBuffer[0] == '\0') {
        ++totalItems;
        ++hiddenItems;
      } else {
        ++totalItems;
        if (fileNameBuffer[0] == '.') ++hiddenItems;
        if (entry.isDirectory() && stack.size() < 64) {
          std::string child = dirPath;
          if (child.back() != '/') child += '/';
          child += fileNameBuffer.get();
          stack.push_back(std::move(child));
        }
      }
      entry.close();
      if (totalItems >= FOLDER_COUNT_CAP) {
        capped = true;
        break;
      }
    }
    dir.close();
  }
}

// To avoid traversing directories twice (once for cache clearing, once for deletion),
// we do both in one pass here, instead of using Storage.removeDir
bool FileBrowserActivity::removeDirFile(const std::string& fullPath) {
  const std::string normTarget = file_browser_safety::normalizePath(fullPath);
  if (file_browser_safety::isProtectedFirmwarePath(normTarget)) {
    LOG_ERR("FileBrowser", "Refusing to delete protected path: %s", normTarget.c_str());
    return false;
  }

  auto file = Storage.open(normTarget.c_str());
  if (!file) {
    LOG_ERR("FileBrowser", "Failed to open for metadata clearing: %s", normTarget.c_str());
    return false;
  }

  if (!file.isDirectory()) {
    file.close();
    return removeBookFile(normTarget);
  }
  file.close();

  if (!fileNameBuffer) {
    LOG_ERR("FileBrowser", "fileNameBuffer not allocated");
    return false;
  }

  // Stack of (dirPath, postOrder): postOrder=true means rmdir this path after children are processed.
  std::vector<std::pair<std::string, bool>> stack;
  stack.reserve(16);
  stack.push_back({normTarget, false});

  while (!stack.empty()) {
    auto [currentPath, postOrder] = std::move(stack.back());
    stack.pop_back();

    if (postOrder) {
      if (!Storage.rmdir(currentPath.c_str())) {
        LOG_ERR("FileBrowser", "Failed to rmdir: %s", currentPath.c_str());
        return false;
      }
      continue;
    }

    auto dir = Storage.open(currentPath.c_str());
    if (!dir) {
      LOG_ERR("FileBrowser", "Failed to open dir: %s", currentPath.c_str());
      return false;
    }
    if (!dir.isDirectory()) {
      LOG_ERR("FileBrowser", "Not a directory: %s", currentPath.c_str());
      return false;
    }

    // Push this dir for post-order rmdir (after all children are processed).
    stack.push_back({currentPath, true});

    dir.rewindDirectory();
    for (auto entry = dir.openNextFile(); entry; entry = dir.openNextFile()) {
      fileNameBuffer[0] = '\0';
      entry.getName(fileNameBuffer.get(), NAME_BUFFER_SIZE);
      if (strcmp(fileNameBuffer.get(), ".") == 0 || strcmp(fileNameBuffer.get(), "..") == 0) {
        continue;
      }
      if (!file_browser_safety::isValidDirEntryName(fileNameBuffer.get())) {
        LOG_ERR("FileBrowser", "Aborting folder delete: unreadable/empty child name in %s", currentPath.c_str());
        entry.close();
        dir.close();
        return false;
      }
      std::string entryPath = currentPath;
      if (entryPath.back() != '/') {
        entryPath += "/";
      }
      entryPath += fileNameBuffer.get();
      if (file_browser_safety::isProtectedFirmwarePath(entryPath)) {
        LOG_ERR("FileBrowser", "Aborting folder delete: protected child path %s", entryPath.c_str());
        entry.close();
        dir.close();
        return false;
      }

      const bool isDir = entry.isDirectory();
      entry.close();

      if (isDir) {
        stack.push_back({std::move(entryPath), false});
      } else {
        if (!removeBookFile(entryPath)) {
          LOG_ERR("FileBrowser", "Failed to remove file: %s", entryPath.c_str());
          return false;
        }
      }
    }
  }

  return true;
}

void FileBrowserActivity::activateIndex(const int index) {
  (void)index;  // base already synced nav.selected to the tapped row
  // Activation navigates or opens; a lingering flash would gray an unrelated
  // row on the next list.
  app.clearTapFlash();
  if (multiSelectMode) {
    toggleIndexSelection(nav.selected);
    return;
  }
  activateSelected();
}

void FileBrowserActivity::onRowLongPress(const int index) {
  (void)index;  // base already synced nav.selected to the pressed row
  app.clearTapFlash();
  if (multiSelectMode) {
    showMultiSelectActions();
    return;
  }
  if (mode == Mode::Books) {
    showEntryActions();
  } else {
    activateSelected();
  }
}

#if FREEINK_CAP_TOUCH
void FileBrowserActivity::swipeDelete(const int index) {
  nav.selected = index;
  if (index >= 0 && index < listCount() && !files[index].empty() && files[index].back() != '/' &&
      isBookFile(files[index])) {
    showBookDeleteChoice(index);
  } else {
    deleteSelected(false);
  }
}
#endif

void FileBrowserActivity::activateSelected() {
  if (files.empty()) return;
  // A touch activation can carry a row index captured before a delete/reload
  // shrank the list; the next render re-registers the rows.
  if (nav.selected < 0 || nav.selected >= listCount()) return;

  const std::string& entry = files[nav.selected];
  bool isDirectory = (entry.back() == '/');

  // Firmware picker: select file -> return path; navigate into directories normally.
  if (mode == Mode::PickFirmware && !isDirectory) {
    std::string cleanBasePath = basepath;
    if (cleanBasePath.back() != '/') cleanBasePath += "/";
    ActivityResult res{FilePathResult{cleanBasePath + entry}};
    res.isCancelled = false;
    setResult(std::move(res));
    finish();
    return;
  }

  // buildScreen() runs on the render task and reads basepath plus `files`
  // through the row provider; mutate only under the render lock.
  RenderLock lock(*this);
  // A file open can fail and leave this screen up, so only a directory change edits basepath.
  std::string dir = basepath;
  if (dir.back() != '/') dir += "/";

  if (isDirectory) {
    basepath = dir + entry.substr(0, entry.length() - 1);
    loadFiles();
    nav.selected = 0;
    nav.top = 0;
    lock.unlock();
    requestUpdate();
  } else {
    const std::string fullPath = dir + entry;
    lock.unlock();  // onSelectBook launches an activity; don't hold the lock across it
    onSelectBook(fullPath);
  }
}

void FileBrowserActivity::showEntryActions() {
  if (mode != Mode::Books || files.empty() || optionPopup.isActive() || nav.selected < 0 ||
      nav.selected >= listCount()) {
    return;
  }

  const std::string& entry = files[nav.selected];
  const bool isDirectory = entry.back() == '/';
  const int nameLength = static_cast<int>(isDirectory ? entry.size() - 1 : entry.size());
  snprintf(fileNameBuffer.get(), NAME_BUFFER_SIZE, "%.*s", nameLength, entry.c_str());
  utf8ComposeNfcInPlace(fileNameBuffer.get());

  std::array<EntryAction, MAX_ENTRY_ACTIONS> actions{};
  const char* labels[MAX_ENTRY_ACTIONS] = {};
  int actionCount = 0;
  const auto add = [&](const EntryAction action, const char* label) {
    actions[actionCount] = action;
    labels[actionCount++] = label;
  };
  add(EntryAction::Open, tr(STR_OPEN));
  add(EntryAction::Sort, tr(STR_SORT_BY));
  bool hasSelectableFiles = false;
  for (int i = 0; i < listCount(); ++i) {
    if (isIndexSelectable(i)) {
      hasSelectableFiles = true;
      break;
    }
  }
  if (hasSelectableFiles) add(EntryAction::SelectMultiple, tr(STR_SELECT_MULTIPLE));
  std::string deleteTarget;
  if (file_browser_safety::resolveDeleteTarget(basepath, entry, deleteTarget)) {
    if (!isDirectory && isBookFile(entry)) {
      add(EntryAction::DeleteKeepStats, tr(STR_DELETE_KEEP_STATS));
    }
    add(EntryAction::Delete, tr(STR_DELETE));
  }
  if (!isDirectory) {
    add(EntryAction::Rename, tr(STR_RENAME));
    add(EntryAction::Move, tr(STR_MOVE_TO_FOLDER));
    if (isBookFile(entry)) {
      add(EntryAction::Favorite,
          FAVORITE_BOOKS.contains(selectedPath()) ? tr(STR_REMOVE_FAVORITE) : tr(STR_ADD_FAVORITE));
    }
    if (SleepImageInstaller::canInstall(entry)) add(EntryAction::SleepImage, tr(STR_SET_AS_SLEEP_IMAGE));
  }

  RenderLock lock(*this);
  optionPopup.show("", fileNameBuffer.get(), labels, actionCount, /*currentIndex=*/0,
                   [this, actions, actionCount](const int index) {
                     if (index >= 0 && index < actionCount) runEntryAction(actions[index]);
                   });
  lock.unlock();
  requestUpdate();
}

void FileBrowserActivity::showSortMenu() {
  if (mode != Mode::Books || optionPopup.isActive()) return;

  const file_sort::SortSpec current{file_sort::clampSortField(APP_STATE.fileBrowserSortField),
                                    APP_STATE.fileBrowserSortDesc};
  const char* dirSuffix = current.descending ? " (v)" : " (^)";
  std::vector<std::string> labels;
  labels.reserve(4);
  const StrId fieldStrs[4] = {StrId::STR_SORT_NAME, StrId::STR_SORT_DATE, StrId::STR_SORT_SIZE, StrId::STR_SORT_TYPE};
  for (int i = 0; i < 4; ++i) {
    std::string label = I18N.get(fieldStrs[i]);
    if (i == static_cast<int>(current.field)) label += dirSuffix;
    labels.push_back(std::move(label));
  }

  RenderLock lock(*this);
  optionPopup.show(StrId::STR_SORT_BY, labels, static_cast<int>(current.field), [this](const int index) {
    if (index < 0 || index >= static_cast<int>(file_sort::SortField::Count)) return;
    const file_sort::SortSpec cur{file_sort::clampSortField(APP_STATE.fileBrowserSortField),
                                  APP_STATE.fileBrowserSortDesc};
    const file_sort::SortSpec next = file_sort::applySelection(cur, static_cast<file_sort::SortField>(index));
    APP_STATE.fileBrowserSortField = static_cast<uint8_t>(next.field);
    APP_STATE.fileBrowserSortDesc = next.descending;
    APP_STATE.saveToFile();
    {
      RenderLock reloadLock(*this);
      loadFiles();
      nav.selected = 0;
      nav.top = 0;
    }
    requestUpdate();
  });
  lock.unlock();
  requestUpdate();
}

void FileBrowserActivity::runEntryAction(const EntryAction action) {
  switch (action) {
    case EntryAction::Open:
      activateSelected();
      break;
    case EntryAction::Sort:
      showSortMenu();
      break;
    case EntryAction::SelectMultiple:
      enterMultiSelectMode(nav.selected);
      break;
    case EntryAction::DeleteKeepStats:
      deleteSelected(true);
      break;
    case EntryAction::Delete:
      deleteSelected(false);
      break;
    case EntryAction::Rename:
      startRename();
      break;
    case EntryAction::Move:
      startMove();
      break;
    case EntryAction::Favorite:
      toggleFavoriteSelected();
      break;
    case EntryAction::SleepImage:
      startSetSleepImage();
      break;
  }
}

std::string FileBrowserActivity::selectedPath() const {
  std::string path = basepath;
  if (path.back() != '/') path += '/';
  return path + files[nav.selected];
}

void FileBrowserActivity::startMove() {
  if (files.empty() || nav.selected < 0 || nav.selected >= listCount()) return;
  if (files[nav.selected].back() == '/') return;

  const std::string oldPath = selectedPath();
  auto picker = makeUniqueNoThrow<FolderPickerActivity>(renderer, mappedInput, basepath, tr(STR_MOVE_TO_FOLDER));
  if (!picker) {
    LOG_ERR("FileBrowser", "OOM: folder picker");
    return;
  }
  startActivityForResult(std::move(picker), [this, oldPath](const ActivityResult& result) {
    if (result.isCancelled) return;
    const auto* picked = std::get_if<FilePathResult>(&result.data);
    if (picked) moveSelectedFile(oldPath, picked->path);
  });
}

void FileBrowserActivity::moveSelectedFile(const std::string& oldPath, const std::string& destinationDirectory) {
  if (book_path::isSameFolder(oldPath, destinationDirectory)) return;

  const std::string newPath = book_path::moveDestination(oldPath, destinationDirectory);
  const char* failure = nullptr;
  if (Storage.exists(newPath.c_str())) {
    LOG_ERR("FileBrowser", "Move target already exists: %s", newPath.c_str());
    failure = tr(STR_MOVE_TARGET_EXISTS);
  } else if (!relocateBookFile(oldPath, newPath)) {
    failure = tr(STR_MOVE_FAILED);
  }

  {
    RenderLock lock(*this);
    if (failure) {
      // Held so the list repaint after the picker cannot cover the message.
      GUI.drawPopup(renderer, failure);
      delay(MOVE_FAILED_POPUP_MS);
    } else {
      // The file left this folder; keep the selection on its neighbour.
      loadFiles();
      if (files.empty()) {
        nav.selected = 0;
      } else if (nav.selected >= listCount()) {
        nav.selected = listCount() - 1;
      }
      nav.follow(listCount());
    }
  }
  requestUpdate(true);
}

void FileBrowserActivity::toggleFavoriteSelected() {
  if (files.empty() || nav.selected < 0 || nav.selected >= listCount()) return;
  const std::string entry = files[nav.selected];
  if (entry.back() == '/' || !isBookFile(entry)) return;

  const std::string fullPath = selectedPath();
  // The File Browser has no metadata: use the recents entry when the book was
  // opened before, else the file name. The Library shows whichever is stored.
  std::string title = utf8ComposeNfc(FsHelpers::getFileNameWithoutExtension(entry));
  std::string author;
  for (const auto& book : RECENT_BOOKS.getBooks()) {
    if (book.path != fullPath) continue;
    if (!book.title.empty()) title = book.title;
    author = book.author;
    break;
  }

  const auto result = FAVORITE_BOOKS.toggle(fullPath, title, author);
  const char* message = tr(STR_FAVORITE_ADDED);
  if (result == FavoriteBooksStore::ToggleResult::Removed) {
    message = tr(STR_FAVORITE_REMOVED);
  } else if (result == FavoriteBooksStore::ToggleResult::Full) {
    message = tr(STR_FAVORITES_FULL);
  } else if (result == FavoriteBooksStore::ToggleResult::Failed) {
    message = tr(STR_FAILED_LOWER);
  }
  {
    // Nothing on the list changes, so say what happened before it repaints.
    RenderLock lock(*this);
    GUI.drawPopup(renderer, message);
    delay(FAVORITE_POPUP_MS);
  }
  requestUpdate();
}

void FileBrowserActivity::startSetSleepImage() {
  if (files.empty() || nav.selected < 0 || nav.selected >= listCount()) return;
  const std::string entry = files[nav.selected];
  if (entry.back() == '/' || !SleepImageInstaller::canInstall(entry)) return;

  const std::string fullPath = selectedPath();
  auto confirmation = makeUniqueNoThrow<ConfirmationActivity>(renderer, mappedInput, tr(STR_SET_SLEEP_COVER_CONFIRM),
                                                              utf8ComposeNfc(entry));
  if (!confirmation) {
    LOG_ERR("FileBrowser", "OOM: sleep image confirmation");
    return;
  }
  startActivityForResult(std::move(confirmation), [this, fullPath](const ActivityResult& result) {
    if (result.isCancelled) return;
    installSleepImage(fullPath);
  });
}

void FileBrowserActivity::installSleepImage(const std::string& fullPath) {
  // Held across the conversion and the result popup: the list repaint that
  // follows the confirmation must not cover either.
  RenderLock lock(*this);
  GUI.drawPopup(renderer, tr(STR_LOADING_POPUP));
  const bool crop = SETTINGS.sleepScreenCoverMode == CrossPointSettings::SLEEP_SCREEN_COVER_MODE::CROP;
  const bool installed = SleepImageInstaller::install(fullPath, crop);
  if (installed) {
    // Custom and Cover + Custom read /sleep.bmp first; any other mode would
    // never show the new image, so switch to Custom as the image viewer does.
    const uint8_t mode = SETTINGS.sleepScreen;
    if (mode != CrossPointSettings::SLEEP_SCREEN_MODE::CUSTOM &&
        mode != CrossPointSettings::SLEEP_SCREEN_MODE::COVER_CUSTOM) {
      SETTINGS.sleepScreen = CrossPointSettings::SLEEP_SCREEN_MODE::CUSTOM;
      if (!SETTINGS.saveToFile()) LOG_ERR("FileBrowser", "Failed to save sleep screen mode");
    }
  }
  GUI.drawPopup(renderer, installed ? tr(STR_SLEEP_IMAGE_SET) : tr(STR_SLEEP_IMAGE_FAILED));
  delay(1000);
}

void FileBrowserActivity::showBookDeleteChoice(const int index) {
  if (index < 0 || index >= listCount() || optionPopup.isActive() || !fileNameBuffer) return;
  const std::string& entry = files[index];
  snprintf(fileNameBuffer.get(), NAME_BUFFER_SIZE, "%s", entry.c_str());
  utf8ComposeNfcInPlace(fileNameBuffer.get());
  const char* OPTIONS[] = {tr(STR_DELETE_KEEP_STATS), tr(STR_DELETE), tr(STR_CANCEL)};
  {
    RenderLock lock(*this);
    optionPopup.show(tr(STR_DELETE_ITEM_CONFIRM), fileNameBuffer.get(), OPTIONS, 3, 0, [this](const int choice) {
      if (choice == 0) {
        deleteSelected(true);
      } else if (choice == 1) {
        deleteSelected(false);
      }
    });
  }
  requestUpdate();
}

void FileBrowserActivity::deleteSelected(const bool keepStats) {
  if (files.empty() || nav.selected < 0 || nav.selected >= listCount()) return;

  const std::string entry = files[nav.selected];
  const bool archiveBookStats = keepStats && !entry.empty() && entry.back() != '/' && isBookFile(entry);
  std::string fullPath;
  if (!file_browser_safety::resolveDeleteTarget(basepath, entry, fullPath)) {
    LOG_ERR("FileBrowser", "Refusing unsafe or protected delete target: base='%s' entry='%s'", basepath.c_str(),
            entry.c_str());
    showFailurePopup("Protected or invalid item");
    return;
  }

  archivedstats::BookToArchive archiveInfo;
  if (archiveBookStats) {
    archiveInfo = buildBookArchiveEntry(fullPath, entry);
  }

  auto handler = [this, fullPath, archiveBookStats, archiveInfo = std::move(archiveInfo)](const ActivityResult& res) {
    if (res.isCancelled) {
      LOG_DBG("FileBrowser", "Delete cancelled by user");
      return;
    }

    if (archiveBookStats) {
      archivedstats::archiveBook(archiveInfo.path, archiveInfo.title, archiveInfo.author, archiveInfo.percent);
    }

    LOG_DBG("FileBrowser", "Attempting to delete: %s", fullPath.c_str());
    if (!removeDirFile(fullPath)) {
      LOG_ERR("FileBrowser", "Failed to delete: %s", fullPath.c_str());
      showFailurePopup(tr(STR_FAILED_LOWER), /*reloadList=*/true);
      return;
    }

    LOG_DBG("FileBrowser", "Deleted successfully");
    RECENT_BOOKS.removeByPath(fullPath);
    if (FAVORITE_BOOKS.isLoaded()) FAVORITE_BOOKS.remove(fullPath);
    if (library::isLibraryBookFile(fullPath)) library::markLibraryIndexDirty();
    {
      RenderLock lock(*this);
      loadFiles();
      if (files.empty()) {
        nav.selected = 0;
      } else if (nav.selected >= listCount()) {
        nav.selected = listCount() - 1;
      }
      nav.follow(listCount());
    }
    requestUpdate(true);
  };

  std::string subtitle = utf8ComposeNfc(entry);
  if (!entry.empty() && entry.back() == '/') {
    size_t totalItems = 0;
    size_t hiddenItems = 0;
    bool capped = false;
    countFolderEntries(fullPath, totalItems, hiddenItems, capped);
    subtitle = file_browser_safety::formatFolderDeleteSubtitle(subtitle, totalItems, hiddenItems, capped);
  }

  auto confirmation =
      archiveBookStats
          ? makeUniqueNoThrow<ConfirmationActivity>(renderer, mappedInput, tr(STR_DELETE_KEEP_STATS_CONFIRM), subtitle)
          : makeUniqueNoThrow<ConfirmationActivity>(renderer, mappedInput, tr(STR_DELETE_ITEM_CONFIRM), subtitle);
  if (!confirmation) {
    LOG_ERR("FileBrowser", "OOM: delete confirmation");
    return;
  }
  startActivityForResult(std::move(confirmation), std::move(handler));
}

bool FileBrowserActivity::isIndexSelectable(const int index) const {
  if (mode != Mode::Books || index < 0 || index >= listCount()) return false;
  const std::string& entry = files[static_cast<size_t>(index)];
  if (entry.empty() || entry.back() == '/' || entry == "..") return false;
  std::string target;
  return file_browser_safety::resolveDeleteTarget(basepath, entry, target);
}

bool FileBrowserActivity::isIndexSelected(const int index) const {
  if (index < 0 || index > UINT16_MAX) return false;
  return std::binary_search(selectedIndices.begin(), selectedIndices.end(), static_cast<uint16_t>(index));
}

void FileBrowserActivity::enterMultiSelectMode(const int initialIndex) {
  {
    RenderLock lock(*this);
    if (mode != Mode::Books || files.empty()) return;
#if FREEINK_CAP_TOUCH
    closeSwipeDelete();
#endif
    multiSelectMode = true;
    selectedIndices.clear();
    if (isIndexSelectable(initialIndex)) {
      selectedIndices.push_back(static_cast<uint16_t>(initialIndex));
    }
  }
  requestUpdate();
}

void FileBrowserActivity::exitMultiSelectMode() {
  {
    RenderLock lock(*this);
    if (!multiSelectMode) return;
    multiSelectMode = false;
    selectedIndices.clear();
  }
  requestUpdate();
}

void FileBrowserActivity::toggleIndexSelection(const int index) {
  {
    RenderLock lock(*this);
    if (!multiSelectMode || !isIndexSelectable(index) || index > UINT16_MAX) return;
    const uint16_t key = static_cast<uint16_t>(index);
    auto it = std::lower_bound(selectedIndices.begin(), selectedIndices.end(), key);
    if (it != selectedIndices.end() && *it == key) {
      selectedIndices.erase(it);
    } else {
      selectedIndices.insert(it, key);
    }
  }
  requestUpdate();
}

void FileBrowserActivity::selectAllFiles() {
  {
    RenderLock lock(*this);
    if (!multiSelectMode) return;
    size_t selectableCount = 0;
    const int count = listCount();
    for (int i = 0; i < count; ++i) {
      if (isIndexSelectable(i)) ++selectableCount;
    }
    if (selectedIndices.size() == selectableCount) {
      selectedIndices.clear();
    } else {
      selectedIndices.clear();
      selectedIndices.reserve(selectableCount);
      for (int i = 0; i < count && i <= UINT16_MAX; ++i) {
        if (isIndexSelectable(i)) selectedIndices.push_back(static_cast<uint16_t>(i));
      }
    }
  }
  requestUpdate();
}

void FileBrowserActivity::showMultiSelectActions() {
  if (!multiSelectMode || optionPopup.isActive()) return;

  bool hasSelectedBooks = false;
  for (const uint16_t idx : selectedIndices) {
    if (idx < files.size() && isBookFile(files[idx])) {
      hasSelectedBooks = true;
      break;
    }
  }

  enum : uint8_t { ACT_DEL_KEEP, ACT_DEL, ACT_SELECT_ALL, ACT_EXIT, ACT_COUNT };
  std::array<uint8_t, ACT_COUNT> ids{};
  const char* labels[ACT_COUNT] = {};
  int optCount = 0;
  const auto add = [&](const uint8_t id, const char* label) {
    ids[optCount] = id;
    labels[optCount++] = label;
  };
  if (hasSelectedBooks) add(ACT_DEL_KEEP, tr(STR_DELETE_KEEP_STATS));
  if (!selectedIndices.empty()) add(ACT_DEL, tr(STR_DELETE));
  add(ACT_SELECT_ALL, tr(STR_SELECT_ALL));
  add(ACT_EXIT, tr(STR_EXIT_SELECT_MODE));

  char titleBuf[32];
  snprintf(titleBuf, sizeof(titleBuf), tr(STR_SELECT_COUNT_FORMAT), static_cast<unsigned>(selectedIndices.size()));
  RenderLock lock(*this);
  optionPopup.show(titleBuf, labels, optCount, 0, [this, ids, optCount](const int choice) {
    if (choice < 0 || choice >= optCount) return;
    switch (ids[choice]) {
      case ACT_DEL_KEEP:
        confirmBatchDelete(true);
        break;
      case ACT_DEL:
        confirmBatchDelete(false);
        break;
      case ACT_SELECT_ALL:
        selectAllFiles();
        break;
      case ACT_EXIT:
        exitMultiSelectMode();
        break;
      default:
        break;
    }
  });
  lock.unlock();
  requestUpdate();
}

void FileBrowserActivity::confirmBatchDelete(const bool keepStats) {
  if (selectedIndices.empty()) return;

  std::vector<std::string> targetPaths;
  std::vector<archivedstats::BookToArchive> toArchive;
  targetPaths.reserve(selectedIndices.size());
  for (const uint16_t idx : selectedIndices) {
    if (idx >= files.size()) continue;
    const std::string& entry = files[idx];
    std::string fullPath;
    if (!file_browser_safety::resolveDeleteTarget(basepath, entry, fullPath)) continue;
    if (keepStats && entry.back() != '/' && isBookFile(entry)) {
      toArchive.push_back(buildBookArchiveEntry(fullPath, entry));
    }
    targetPaths.push_back(std::move(fullPath));
  }
  if (targetPaths.empty()) return;

  char sub[48];
  snprintf(sub, sizeof(sub), tr(STR_SELECTED_FILES_FORMAT), static_cast<unsigned>(targetPaths.size()));
  auto confirmation =
      keepStats
          ? makeUniqueNoThrow<ConfirmationActivity>(renderer, mappedInput, tr(STR_DELETE_KEEP_STATS_CONFIRM), sub)
          : makeUniqueNoThrow<ConfirmationActivity>(renderer, mappedInput, tr(STR_DELETE_ITEM_CONFIRM), sub);
  if (!confirmation) {
    LOG_ERR("FileBrowser", "OOM: batch delete confirmation");
    return;
  }

  startActivityForResult(std::move(confirmation),
                         [this, targetPaths = std::move(targetPaths), toArchive = std::move(toArchive), keepStats](
                             const ActivityResult& res) {
                           if (res.isCancelled) return;
                           if (keepStats && !toArchive.empty()) {
                             archivedstats::archiveBooks(toArchive);
                           }
                           bool anyBookRemoved = false;
                           bool anyFailed = false;
                           for (const auto& fullPath : targetPaths) {
                             if (!removeDirFile(fullPath)) {
                               LOG_ERR("FileBrowser", "Batch delete failed for: %s", fullPath.c_str());
                               anyFailed = true;
                               continue;
                             }
                             RECENT_BOOKS.removeByPath(fullPath);
                             if (FAVORITE_BOOKS.isLoaded()) FAVORITE_BOOKS.remove(fullPath);
                             if (library::isLibraryBookFile(fullPath)) anyBookRemoved = true;
                           }
                           if (anyBookRemoved) library::markLibraryIndexDirty();
                           if (anyFailed) {
                             showFailurePopup(tr(STR_FAILED_LOWER), /*reloadList=*/true);
                             return;
                           }
                           {
                             RenderLock lock(*this);
                             loadFiles();
                             if (files.empty()) {
                               nav.selected = 0;
                             } else if (nav.selected >= listCount()) {
                               nav.selected = listCount() - 1;
                             }
                             nav.follow(listCount());
                           }
                           requestUpdate(true);
                         });
}

void FileBrowserActivity::startRename() {
  if (files.empty() || nav.selected < 0 || nav.selected >= listCount()) return;

  const std::string oldEntry = files[nav.selected];
  if (oldEntry.back() == '/') return;

  std::string cleanBasePath = basepath;
  if (cleanBasePath.back() != '/') cleanBasePath += "/";
  const std::string oldPath = cleanBasePath + oldEntry;
  const std::string extension = getFileExtension(oldEntry);
  const std::string initialStem = utf8ComposeNfc(oldEntry.substr(0, oldEntry.size() - extension.size()));
  const size_t maxStemLength = NAME_BUFFER_SIZE - extension.size() - 1;
  auto keyboard = makeUniqueNoThrow<KeyboardEntryActivity>(renderer, mappedInput, tr(STR_RENAME), initialStem,
                                                           maxStemLength, InputType::Text);
  if (!keyboard) {
    LOG_ERR("FileBrowser", "OOM: rename keyboard");
    return;
  }
  startActivityForResult(std::move(keyboard), [this, oldPath, oldEntry, extension](const ActivityResult& result) {
    if (result.isCancelled) return;
    renameSelectedFile(oldPath, oldEntry, std::get<KeyboardResult>(result.data).text, extension);
  });
}

void FileBrowserActivity::renameSelectedFile(const std::string& oldPath, const std::string& oldEntry,
                                             const std::string& newStem, const std::string& extension) {
  const std::string newEntry = newStem + extension;
  if (newStem.empty() || newEntry.size() >= NAME_BUFFER_SIZE || !FsHelpers::isSafePathComponent(newEntry)) {
    LOG_ERR("FileBrowser", "Invalid rename target: %s", newEntry.c_str());
    showFailurePopup("Invalid file name");
    return;
  }
  if (newEntry == utf8ComposeNfc(oldEntry)) return;

  const std::string parentPath = FsHelpers::extractFolderPath(oldPath);
  const std::string newPath = (parentPath == "/" ? parentPath : parentPath + "/") + newEntry;
  if (Storage.exists(newPath.c_str())) {
    LOG_ERR("FileBrowser", "Rename target already exists: %s", newPath.c_str());
    showFailurePopup(tr(STR_MOVE_TARGET_EXISTS));
    return;
  }

  if (!relocateBookFile(oldPath, newPath)) {
    showFailurePopup(tr(STR_FAILED_LOWER), /*reloadList=*/true);
    return;
  }

  {
    RenderLock lock(*this);
    loadFiles();
    nav.selected = static_cast<int>(findEntry(newEntry));
    nav.follow(listCount());
  }
  requestUpdate(true);
}

bool FileBrowserActivity::handleCustomInput() {
  if (optionPopup.handleInput(mappedInput, [this] { requestUpdate(); })) return true;

  // Long press BACK (1s+) goes to root folder (Books mode only, outside multi-select).
  // In firmware-pick mode we keep navigation simple: short Back = up dir / cancel.
  if (mode == Mode::Books && !multiSelectMode && mappedInput.wasReleased(MappedInputManager::Button::Back) &&
      mappedInput.getHeldTime() >= GO_HOME_MS && basepath != "/") {
    {
      // buildScreen() runs on the render task and reads basepath plus `files`
      // through the row provider; mutate only under the render lock.
      RenderLock lock(*this);
      basepath = "/";
      loadFiles();
      nav.selected = 0;
      nav.top = 0;
    }
    requestUpdate();
    return true;
  }

  return false;
}

bool FileBrowserActivity::handleButtons() {
  if (multiSelectMode) {
    if (mappedInput.wasLongPressed(MappedInputManager::Button::Confirm, GO_HOME_MS)) {
      app.clearTapFlash();
      showMultiSelectActions();
      return true;
    }
    if (mappedInput.wasReleased(MappedInputManager::Button::Confirm)) {
      toggleIndexSelection(nav.selected);
      return true;
    }
    if (mappedInput.wasReleased(MappedInputManager::Button::Back)) {
      exitMultiSelectMode();
      return true;
    }
    return false;
  }

  if (mode == Mode::Books && mappedInput.wasLongPressed(MappedInputManager::Button::Confirm, GO_HOME_MS)) {
    app.clearTapFlash();
    showEntryActions();
    return true;
  }

  if (mappedInput.wasReleased(MappedInputManager::Button::Confirm)) {
    activateSelected();
    return true;
  }

  if (mappedInput.wasReleased(MappedInputManager::Button::Back)) {
    // handleCustomInput() already consumed long-press Back when basepath != "/" in Books mode.
    // Handle all remaining Back releases (including long Back at root and in PickFirmware mode)
    // so Back is never silently swallowed.
    if (basepath != "/") {
      const std::string oldPath = basepath;

      {
        // buildScreen() runs on the render task and reads basepath plus `files`
        // through the row provider; mutate only under the render lock.
        RenderLock lock(*this);
        basepath.replace(basepath.find_last_of('/'), std::string::npos, "");
        if (basepath.empty()) basepath = "/";
        loadFiles();

        const auto pos = oldPath.find_last_of('/');
        const std::string dirName = oldPath.substr(pos + 1) + "/";
        nav.selected = static_cast<int>(findEntry(dirName));
        nav.top = 0;
        nav.follow(listCount());
      }

      requestUpdate();
    } else if (mode == Mode::PickFirmware) {
      // Firmware picker at root: cancel back to caller instead of going home.
      ActivityResult res;
      res.isCancelled = true;
      setResult(std::move(res));
      finish();
    } else {
      onGoHome();
    }
    return true;
  }

  return false;
}

void FileBrowserActivity::navigateButtons() {
  if (!multiSelectMode || !BoardConfig::hasHorizontalKeys()) {
    UiListActivity::navigateButtons();
    return;
  }
  const int count = listCount();
  if (count <= 0) return;

  const auto navUp = mappedInput.menuButton(MappedInputManager::Button::Up);
  const auto navDown = mappedInput.menuButton(MappedInputManager::Button::Down);
  const auto navLeft = mappedInput.menuButton(MappedInputManager::Button::Left);
  const auto navRight = mappedInput.menuButton(MappedInputManager::Button::Right);

  if (mappedInput.wasPressed(navRight)) {
    showMultiSelectActions();
    return;
  }
  if (mappedInput.wasPressed(navLeft)) {
    selectAllFiles();
    return;
  }
  buttonNavigator.onPress({navDown}, [this, count] { moveSelectionTo(ButtonNavigator::nextIndex(nav.selected, count)); });
  buttonNavigator.onPress({navUp}, [this, count] { moveSelectionTo(ButtonNavigator::previousIndex(nav.selected, count)); });
  buttonNavigator.onContinuous({navDown}, [this, count] {
    moveSelectionTo(ButtonNavigator::nextPageIndex(nav.selected, count, nav.inputPageRows()));
  });
  buttonNavigator.onContinuous({navUp}, [this, count] {
    moveSelectionTo(ButtonNavigator::previousPageIndex(nav.selected, count, nav.inputPageRows()));
  });
}

void FileBrowserActivity::render(RenderLock&& lock) {
  if (optionPopup.processRender(renderer, mappedInput)) return;
  UiListActivity::render(std::move(lock));
}

std::string getFileExtension(const std::string& filename) {
  if (filename.back() == '/') {
    return "";
  }
  const auto pos = filename.rfind('.');
  return filename.substr(pos);
}

void FileBrowserActivity::buildScreen(UiScreen& screen) {
  const auto& metrics = UITheme::getInstance().getMetrics();
  // Content below the GUI.drawHeader band, above the button hints.
  screen.setContentMarginFromScreen(fui::Insets{static_cast<int16_t>(metrics.topPadding + metrics.headerHeight), 0,
                                                static_cast<int16_t>(metrics.buttonHintsHeight), 0});
  screen.spacer(static_cast<int16_t>(metrics.verticalSpacing));

  // Full path band at the bottom: separator on top, left-truncated so the
  // deepest directory stays visible.
  {
    const int pathLineHeight = renderer.getLineHeight(SMALL_FONT_ID);
    const fui::Rect band = screen.takeBottom(static_cast<int16_t>(pathLineHeight + metrics.verticalSpacing));
    screen.target().fill(fui::Rect{band.x, band.y, band.width, 3}, fui::Paint::solid(fui::Color::Black));
    const int pathY =
        band.y + metrics.verticalSpacing / 2 + (band.height - metrics.verticalSpacing / 2 - pathLineHeight) / 2;
    const int pathMaxWidth = band.width - metrics.contentSidePadding * 2;
    const char* pathStr = basepath.c_str();
    const char* pathDisplay = pathStr;
    char leftTruncBuf[256];
    if (renderer.getTextWidth(SMALL_FONT_ID, pathStr) > pathMaxWidth) {
      const char ellipsis[] = "\xe2\x80\xa6";  // UTF-8 ellipsis (…)
      const int ellipsisWidth = renderer.getTextWidth(SMALL_FONT_ID, ellipsis);
      const int available = pathMaxWidth - ellipsisWidth;
      // Walk forward from the start until the suffix fits, skipping UTF-8 continuation bytes
      const char* p = pathStr;
      while (*p) {
        if (renderer.getTextWidth(SMALL_FONT_ID, p) <= available) break;
        ++p;
        while (*p && (static_cast<unsigned char>(*p) & 0xC0) == 0x80) ++p;
      }
      snprintf(leftTruncBuf, sizeof(leftTruncBuf), "%s%s", ellipsis, p);
      pathDisplay = leftTruncBuf;
    }
    renderer.drawText(SMALL_FONT_ID, band.x + metrics.contentSidePadding, pathY, pathDisplay);
    // Keep clean air between the last list row and the path bar separator line.
    screen.takeBottom(static_cast<int16_t>(metrics.verticalSpacing / 2 + 4));
  }

  if (files.empty()) {
    screen.centeredText(mode == Mode::PickFirmware ? tr(STR_NO_BIN_FILES) : tr(STR_NO_FILES_FOUND),
                        screen.theme().bodyText);
    return;
  }

  fui::ListProps props;
  props.rowProvider = &FileBrowserActivity::provideRow;
  props.rowProviderCtx = this;
  props.count = static_cast<uint16_t>(files.size());
  props.action = ACTION_ROW;
  // Tap opens/navigates; long-press shows entry actions (physical buttons stay in loop()).
  props.inputMask = fui::InputTouch | fui::InputLongPress;
  props.valueInset = 8;  // air between the extension and the row edge
  // Names use up to two small-font lines; shared list layout sizes each row.
  fui::TextStyle label = screen.theme().smallText;
  label.maxLines = 2;
  props.labelText = label;

  // The trailing value here is just the short extension: skip the balanced
  // 60%-band wrap cap and let both name lines run the full width before it.
  props.balanceWrappedLabelWithValue = false;
  syncListViewport(screen, props);
  // Never draw a clipped trailing row touching the bottom path bar (X3 L-25).
  props.partialTrailingRow = false;
  // Prewarm the window at the final viewport (syncListViewport just applied
  // follow/clamping to nav.top) before the list resolves rows through the
  // provider.
  prewarmRowGlyphs(nav.top);
#if FREEINK_CAP_TOUCH
  if (mode == Mode::Books) configureSwipeDelete(screen, props);
#endif
  screen.list(props);
}

void FileBrowserActivity::drawChrome() {
  const auto pageWidth = renderer.getScreenWidth();
  const auto& metrics = UITheme::getInstance().getMetrics();

  std::string folderName =
      (mode == Mode::PickFirmware)
          ? std::string(tr(STR_SELECT_FIRMWARE_FILE))
          : ((basepath == "/") ? std::string(tr(STR_SD_CARD)) : basepath.substr(basepath.rfind('/') + 1));
  if (listingTruncated) {
    folderName += " (" + std::to_string(files.size()) + "/" + std::to_string(totalMatchingEntries) + ")";
  }
  char sortBadge[32] = {};
  const char* subtitle = nullptr;
  if (mode == Mode::Books && (APP_STATE.fileBrowserSortField != 0 || APP_STATE.fileBrowserSortDesc)) {
    static constexpr StrId kSortNames[4] = {StrId::STR_SORT_NAME, StrId::STR_SORT_DATE, StrId::STR_SORT_SIZE,
                                            StrId::STR_SORT_TYPE};
    const uint8_t idx = APP_STATE.fileBrowserSortField < 4 ? APP_STATE.fileBrowserSortField : 0;
    snprintf(sortBadge, sizeof(sortBadge), "%s %s", I18N.get(kSortNames[idx]),
             APP_STATE.fileBrowserSortDesc ? "v" : "^");
    subtitle = sortBadge;
  }
  if (multiSelectMode) {
    char selectTitle[32];
    snprintf(selectTitle, sizeof(selectTitle), tr(STR_SELECT_COUNT_FORMAT),
             static_cast<unsigned>(selectedIndices.size()));
    GUI.drawHeader(renderer, Rect{0, metrics.topPadding, pageWidth, metrics.headerHeight}, selectTitle,
                   folderName.c_str());
    return;
  }
  // Header via GUI.drawHeader (already FreeInkUI-themed) for the battery
  // indicator; the rest of the screen renders through the app.
  GUI.drawHeader(renderer, Rect{0, metrics.topPadding, pageWidth, metrics.headerHeight}, folderName.c_str(), subtitle);
}

void FileBrowserActivity::drawFooter() {
  if (multiSelectMode) {
    if (!BoardConfig::hasHorizontalKeys()) {
      const auto labels = mappedInput.mapLabels(tr(STR_BACK), tr(STR_TOGGLE), tr(STR_DIR_UP), tr(STR_DIR_DOWN));
      GUI.drawButtonHints(renderer, labels.btn1, labels.btn2, labels.btn3, labels.btn4);
      return;
    }
    const bool sideHoriz = mappedInput.usesHorizontalSideButtonsInMenus();
    const auto hints = mappedInput.mapMenuHints(
        tr(STR_BACK), tr(STR_TOGGLE), sideHoriz ? tr(STR_DIR_UP) : "^", sideHoriz ? tr(STR_DIR_DOWN) : "v",
        sideHoriz ? "All" : tr(STR_SELECT_ALL), sideHoriz ? "Act" : tr(STR_ACTIONS));
    GUI.drawButtonHints(renderer, hints.front.btn1, hints.front.btn2, hints.front.btn3, hints.front.btn4);
    GUI.drawSideButtonHints(renderer, hints.sideTop, hints.sideBottom);
    return;
  }

  const char* backLabel = (basepath == "/") ? (mode == Mode::PickFirmware ? tr(STR_BACK) : tr(STR_HOME)) : tr(STR_BACK);
  // In PickFirmware mode, Confirm on a .bin returns the path to the caller (not "open"); show
  // STR_SELECT instead. Directories in the same picker still descend, so keep STR_OPEN there.
  const bool selectingFirmwareFile = mode == Mode::PickFirmware && !files.empty() && nav.selected >= 0 &&
                                     nav.selected < listCount() && files[nav.selected].back() != '/';
  const char* confirmLabel = files.empty() ? "" : (selectingFirmwareFile ? tr(STR_SELECT) : tr(STR_OPEN));
  const auto labels = mappedInput.mapLabels(backLabel, confirmLabel, files.empty() ? "" : tr(STR_DIR_UP),
                                            files.empty() ? "" : tr(STR_DIR_DOWN));
  GUI.drawButtonHints(renderer, labels.btn1, labels.btn2, labels.btn3, labels.btn4);
}

size_t FileBrowserActivity::findEntry(const std::string& name) const {
  const auto entry = std::find(files.begin(), files.end(), name);
  return entry != files.end() ? static_cast<size_t>(entry - files.begin()) : 0;
}
