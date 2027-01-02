#include "LibraryListActivity.h"

#include <BoardConfig.h>
#include <CompactSort.h>
#include <Epub.h>
#include <FreeInkUIIcon.h>
#include <FsHelpers.h>
#include <GfxRenderer.h>
#include <HalStorage.h>
#include <I18n.h>
#include <LibraryBuilder.h>
#include <LibraryText.h>
#include <Logging.h>
#include <Memory.h>
#include <Utf8.h>
#include <Xtc.h>

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstring>
#include <functional>

#include "CrossPointSettings.h"
#include "FavoriteBooksStore.h"
#include "MappedInputManager.h"
#include "RecentBooksStore.h"
#include "activities/reader/ProgressFile.h"
#include "activities/util/ConfirmationActivity.h"
#include "activities/util/KeyboardEntryActivity.h"
#include "components/UIScale.h"
#include "components/UITheme.h"
#include "components/icons/headerIcons.h"
#include "components/icons/listIcons.h"
#include "components/icons/search32.h"
#include "fontIds.h"
#include "util/ArchivedBookStats.h"
#include "util/BookCacheUtils.h"
#include "util/BookProgress.h"
#include "util/HoldGestures.h"
#include "util/LibrarySeriesHelper.h"

namespace fui = freeink::ui;

namespace {
constexpr int SIDE_PADDING = 12;

// Side clearance for the footer text in the panel's bottom corners.
int bottomCornerClearance() {
  const auto& board = BoardConfig::ACTIVE;
  return board.bottomCornerRadius != 0 ? board.bottomCornerRadius : board.cornerRadius;
}

constexpr unsigned long LONG_PRESS_MS = hold_gestures::LONG_MS;

constexpr int RECENT_TAB = 0;
constexpr int TITLE_TAB = 1;
constexpr int AUTHOR_TAB = 2;
// Store-backed like the opened-only Recent view: rows come from
// FavoriteBooksStore, newest first, and use the Recent sort's options menu.
constexpr int FAVORITES_TAB = 3;
constexpr int TAB_SLOTS = FAVORITES_TAB + 1;
// How long a favorites result popup stays up before the list repaints.
constexpr unsigned long FAVORITE_POPUP_MS = 800;

constexpr bool isDescending(const library::SortOrder order) {
  return order == library::SortOrder::RecentDesc || order == library::SortOrder::TitleDesc ||
         order == library::SortOrder::AuthorDesc;
}

constexpr bool isRecentSort(const library::SortOrder order) {
  return order == library::SortOrder::RecentAsc || order == library::SortOrder::RecentDesc;
}

constexpr bool isAuthorSort(const library::SortOrder order) {
  return order == library::SortOrder::AuthorAsc || order == library::SortOrder::AuthorDesc;
}

constexpr library::SortOrder orderForTab(const int tab, const uint8_t descendingTabs) {
  const bool descending = (descendingTabs & (1u << tab)) != 0;
  if (tab == TITLE_TAB) return descending ? library::SortOrder::TitleDesc : library::SortOrder::TitleAsc;
  if (tab == AUTHOR_TAB) return descending ? library::SortOrder::AuthorDesc : library::SortOrder::AuthorAsc;
  return descending ? library::SortOrder::RecentDesc : library::SortOrder::RecentAsc;
}

const char* tabLabelFor(const int tab) {
  if (tab == TITLE_TAB) return tr(STR_LIBRARY_TAB_TITLE);
  if (tab == AUTHOR_TAB) return tr(STR_LIBRARY_TAB_AUTHOR);
  if (tab == FAVORITES_TAB) return tr(STR_LIBRARY_TAB_FAVORITES);
  return tr(STR_LIBRARY_TAB_RECENT);
}

bool startsWithChPrefix(const std::string& name) {
  return name.size() >= 3 && (name[0] == 'C' || name[0] == 'c') && (name[1] == 'h' || name[1] == 'H') && name[2] == '_';
}

std::string basenameOf(const std::string& path) {
  const size_t slash = path.find_last_of('/');
  return slash == std::string::npos ? path : path.substr(slash + 1);
}

uint32_t readLe32(const uint8_t* p) {
  return uint32_t(p[0]) | (uint32_t(p[1]) << 8) | (uint32_t(p[2]) << 16) | (uint32_t(p[3]) << 24);
}

void removeProgressFiles(const std::string& cachePath) {
  Storage.remove((cachePath + "/progress.bin").c_str());
  Storage.remove((cachePath + "/progress.bin.tmp").c_str());
  Storage.remove((cachePath + "/progress.bin.bak").c_str());
}

// Updates on-SD progress.bin for a book so Mark as Read / Unread reflects immediately in Library.
void setBookReadProgress(const std::string& path, const bool markRead) {
  if (FsHelpers::hasXtcExtension(path)) {
    const std::string cachePath = "/.crosspoint/xtc_" + std::to_string(std::hash<std::string>{}(path));
    if (!markRead) {
      removeProgressFiles(cachePath);
      return;
    }
    uint8_t hdr[8]{};
    HalFile xtcFile;
    if (!Storage.openFileForRead("LIB", path.c_str(), xtcFile) || xtcFile.read(hdr, sizeof(hdr)) != sizeof(hdr)) {
      return;
    }
    xtcFile.close();
    const uint32_t magic = readLe32(hdr);
    if (magic != xtc::XTC_MAGIC && magic != xtc::XTCH_MAGIC) return;
    const uint32_t pageCount = static_cast<uint32_t>(hdr[6] | (hdr[7] << 8));
    if (pageCount == 0) return;
    const uint8_t data[4] = {
        static_cast<uint8_t>(pageCount & 0xFF),
        static_cast<uint8_t>((pageCount >> 8) & 0xFF),
        static_cast<uint8_t>((pageCount >> 16) & 0xFF),
        static_cast<uint8_t>((pageCount >> 24) & 0xFF),
    };
    if (Storage.ensureDirectoryExists(cachePath.c_str())) {
      ProgressFile::writeAtomic(cachePath, data, sizeof(data));
    }
    return;
  }

  if (FsHelpers::hasReflowableBookExtension(path)) {
    auto epub = makeUniqueNoThrow<Epub>(path, "/.crosspoint");
    if (!epub) return;
    const std::string cachePath = epub->getCachePath();
    if (!markRead) {
      removeProgressFiles(cachePath);
      return;
    }
    if (!epub->load(true, true)) return;
    const int spineCount = epub->getSpineItemsCount();
    if (spineCount <= 0) return;
    const uint8_t data[4] = {
        static_cast<uint8_t>(spineCount & 0xFF),
        static_cast<uint8_t>((spineCount >> 8) & 0xFF),
        0,
        0,
    };
    if (Storage.ensureDirectoryExists(cachePath.c_str())) {
      ProgressFile::writeAtomic(cachePath, data, sizeof(data));
    }
  }
}

}  // namespace

LibraryListActivity::LibraryListActivity(GfxRenderer& renderer, MappedInputManager& mappedInput)
    : UiTabListActivity("Library", renderer, mappedInput, true) {
  // Four tab labels: cap pill padding at 4px per side so short labels stay
  // snug while wider labels ("Favorites" + sort arrow) never truncate on 528px X3.
  tabPillMaxPad = 4;
  clearProgressCache();
}

void LibraryListActivity::clearProgressCache() {
  for (auto& e : progressCache) {
    e.pathHash = 0;
    e.percent = -2;
  }
  progressCacheNext = 0;
}

int LibraryListActivity::cachedBookProgress(const std::string& path, bool* outMarkedRead) {
  const bool marked = !path.empty() && readStore.isReadPath(path);
  if (outMarkedRead) *outMarkedRead = marked;
  if (path.empty()) return -1;

  const uint64_t hash = library::clixPathHash(path.data(), path.size());
  for (const auto& e : progressCache) {
    if (e.percent != -2 && e.pathHash == hash) {
      if (outMarkedRead) *outMarkedRead = marked || (e.percent >= 100);
      return e.percent;
    }
  }

  int pct = loadBookProgress(path);
  if (pct > 100) pct = 100;
  if (pct < -1) pct = -1;
  if (outMarkedRead) *outMarkedRead = marked || (pct >= 100);
  progressCache[progressCacheNext] = {hash, static_cast<int8_t>(pct)};
  progressCacheNext = (progressCacheNext + 1) % PROGRESS_CACHE_SIZE;
  return pct;
}

void LibraryListActivity::onEnter() {
  // One lock across the base lifecycle AND the data phase: the base onEnter
  // schedules a paint, and the render task must not read the index or the
  // filter before they are in place.
  RenderLock lock(*this);
  UiTabListActivity::onEnter();
  app.on(ACTION_SEARCH, &LibraryListActivity::searchActionTrampoline, this);
  app.on(ACTION_REBUILD, &LibraryListActivity::rebuildActionTrampoline, this);
  app.on(ACTION_BACK, &LibraryListActivity::backActionTrampoline, this);

  inSeriesFolder = false;
  seriesChapters.clear();
  activeSeriesFolderPath.clear();
  activeSeriesName.clear();
  multiSelectMode = false;
  selectedEntries.clear();
  multiSelectHeaderTitle.clear();

  // Recent is backed by the resident store. Prune missing files only; never
  // remove existing books in hidden folders that the user opened from File Browser.
  if (RECENT_BOOKS.pruneMissing()) RECENT_BOOKS.saveToFile();

  // One-time migration rebuild so existing indexes pick up Neko-Lite /Manga chapters
  // and drop excluded CrossDeck app folders (/quotes, /flashcards, /games).
  // v3: .fb2 books became library books; pick up the ones already on the card.
  constexpr const char* kLibRootsSyncMarker = "/.crosspoint/lib_roots_v3";
  if (!Storage.exists(kLibRootsSyncMarker)) {
    library::markLibraryIndexDirty();
    HalFile marker;
    if (Storage.openFileForWrite("LIB", kLibRootsSyncMarker, marker)) {
      const uint8_t one = 1;
      marker.write(&one, 1);
      marker.close();
    }
  }

  const bool readMetadata = SETTINGS.libraryUseMetadata != 0;
  const bool rebuildNeeded = library::isLibraryIndexDirty() || !index.open(library::libraryIndexPath()) ||
                             index.header().metadataEnabled != readMetadata;
  if (rebuildNeeded) {
    index.close();
    GUI.drawPopup(renderer, tr(STR_LIBRARY_REBUILDING));
    rebuildIndex();
    if (!index.open(library::libraryIndexPath())) LOG_ERR("LIB", "cannot open library index");
  }
  degraded = index.isOpen() && index.ranksDegraded();
  if (index.isOpen() && index.dedupDegraded()) {
    LOG_ERR("LIB", "index was built without duplicate detection");
  }
  FAVORITE_BOOKS.ensureLoaded();
  resolvePinned();
  buildSeriesFolders();
  if (degraded && listCount() > 0) {
    activeNav().reset(1);
  }

  // Entered while Confirm was still held (typical when launched from the home
  // menu): ignore its release, or we would open whatever sits at row 0.
  lockNextConfirmRelease = mappedInput.isPressed(MappedInputManager::Button::Confirm);
  requestUpdate(true);
}

void LibraryListActivity::onExit() {
  multiSelectMode = false;
  selectedEntries.clear();
  multiSelectHeaderTitle.clear();
  index.close();
  readStore.clearMemory();
  FAVORITE_BOOKS.releaseMemory();
  Activity::onExit();
}

bool LibraryListActivity::rebuildIndex() {
  library::BuildStats stats;
  const bool ok = library::buildLibraryIndex("/", stats, SETTINGS.libraryUseMetadata != 0);
  if (!ok) {
    LOG_ERR("LIB", "index build failed");
    return false;
  }
  LOG_INF("LIB", "reconciled: %u unchanged, %u added, %u renamed, %u removed, %u enriched (%u dup, %u unreadable)",
          static_cast<unsigned>(stats.unchanged), static_cast<unsigned>(stats.added),
          static_cast<unsigned>(stats.renamed), static_cast<unsigned>(stats.removed),
          static_cast<unsigned>(stats.enriched), static_cast<unsigned>(stats.duplicatesDropped),
          static_cast<unsigned>(stats.unreadableSkipped));
  if (stats.dedupDegraded) LOG_ERR("LIB", "rebuild completed without duplicate detection");
  return true;
}

void LibraryListActivity::buildSeriesFolders() {
  seriesFolders.clear();
  folderIdToSeries.clear();
  topEntries.clear();
  clearProgressCache();
  readStore.load();

  if (!index.isOpen() || index.bookCount() == 0 || index.folderCount() == 0) {
    return;
  }

  std::vector<std::string> folderPaths;
  if (!index.readAllFolderPaths(folderPaths) || folderPaths.empty()) {
    return;
  }

  const size_t fCount = folderPaths.size();
  std::vector<uint8_t> isManga(fCount, 0);
  bool anyMangaFolder = false;
  for (size_t fid = 0; fid < fCount; fid++) {
    if (library::isMangaSeriesFolderPath(folderPaths[fid])) {
      isManga[fid] = 1;
      anyMangaFolder = true;
    }
  }
  if (!anyMangaFolder) {
    return;
  }

  std::vector<uint16_t> counts(fCount, 0);
  std::vector<uint16_t> sampleOrdinal(fCount, 0xFFFF);

  const uint16_t totalBooks = index.bookCount();
  for (uint16_t ordinal = 0; ordinal < totalBooks; ordinal++) {
    library::ClixRecord record{};
    if (!index.readRecord(ordinal, record)) continue;
    if (record.folderId < fCount && isManga[record.folderId]) {
      counts[record.folderId]++;
      if (sampleOrdinal[record.folderId] == 0xFFFF) {
        sampleOrdinal[record.folderId] = ordinal;
      }
    }
  }

  folderIdToSeries.assign(fCount, 0xFFFF);
  for (size_t fid = 0; fid < fCount; fid++) {
    if (!isManga[fid] || counts[fid] < 2) continue;

    SeriesFolderInfo info;
    info.folderId = static_cast<uint16_t>(fid);
    info.chapterCount = counts[fid];
    info.folderPath = folderPaths[fid];

    std::string sampleTitle;
    std::string sampleAuthor;
    if (sampleOrdinal[fid] != 0xFFFF) {
      library::ClixRecord rec{};
      if (index.readRecord(sampleOrdinal[fid], rec)) {
        index.readTitle(rec, sampleTitle);
        index.readAuthor(rec, sampleAuthor);
      }
    }
    info.seriesName = library::extractSeriesDisplayName(info.folderPath, sampleTitle);
    info.author = std::move(sampleAuthor);

    folderIdToSeries[fid] = static_cast<uint16_t>(seriesFolders.size());
    seriesFolders.push_back(std::move(info));
  }

  if (seriesFolders.empty()) {
    folderIdToSeries.clear();
    return;
  }

  // Count completed chapters on disk for each grouped series using the in-memory read store.
  if (readStore.size() > 0) {
    std::string name;
    name.reserve(64);
    for (uint16_t ordinal = 0; ordinal < totalBooks; ordinal++) {
      library::ClixRecord record{};
      if (!index.readRecord(ordinal, record)) continue;
      if (record.folderId >= folderIdToSeries.size()) continue;
      const uint16_t sIdx = folderIdToSeries[record.folderId];
      if (sIdx == 0xFFFF) continue;
      if (index.readName(record, name)) {
        const std::string fullPath = library::joinLibraryPath(seriesFolders[sIdx].folderPath, name);
        if (readStore.isReadPath(fullPath)) {
          seriesFolders[sIdx].readCount++;
        }
      }
    }
  }

  // Attach the most-recently-opened chapter from RECENT_BOOKS to each series.
  for (const auto& book : RECENT_BOOKS.getBooks()) {
    const std::string folder = FsHelpers::extractFolderPath(book.path);
    for (auto& s : seriesFolders) {
      if (s.activeChapterPath.empty() && folder == s.folderPath) {
        s.activeChapterPath = book.path;
        s.activeChapterLabel = library::formatSeriesChapterLabel(basenameOf(book.path), book.title, s.seriesName);
        bool markedRead = false;
        const int pct = cachedBookProgress(book.path, &markedRead);
        s.activeChapterProgress = markedRead ? 100 : static_cast<int8_t>(pct);
        break;
      }
    }
  }

  rebuildTopEntries();
}

void LibraryListActivity::rebuildTopEntries() {
  topEntries.clear();
  if (seriesFolders.empty() || !index.isOpen()) {
    return;
  }

  const bool hasQuery = !query.empty();
  const std::string needle = hasQuery ? library::fold(query) : std::string();
  std::vector<uint8_t> seriesEmitted(seriesFolders.size(), 0);

  auto findSeriesForPath = [this](const std::string& path) -> uint16_t {
    const std::string folder = FsHelpers::extractFolderPath(path);
    for (size_t i = 0; i < seriesFolders.size(); i++) {
      if (seriesFolders[i].folderPath == folder) return static_cast<uint16_t>(i);
    }
    return 0xFFFF;
  };

  // Step 1: Pinned RecentBooksStore entries (collapsed by series folder), or
  // the favorites, which stay individual books.
  const int pinned = pinnedCount();
  if (favoritesOnly()) {
    for (int i = 0; i < pinned; i++) topEntries.push_back({TopEntry::Kind::StoreBook, static_cast<uint16_t>(i)});
    return;
  }
  if (!hasQuery && pinned > 0) {
    for (int i = 0; i < pinned; i++) {
      const RecentBook* book = storeBook(i);
      if (!book) continue;
      const uint16_t sIdx = findSeriesForPath(book->path);
      if (sIdx != 0xFFFF) {
        if (!seriesEmitted[sIdx]) {
          seriesEmitted[sIdx] = 1;
          topEntries.push_back({TopEntry::Kind::SeriesFolder, sIdx});
        }
      } else {
        topEntries.push_back({TopEntry::Kind::StoreBook, static_cast<uint16_t>(i)});
      }
    }
    if (openedOnly()) {
      return;
    }
  }

  // Step 2: Walk indexed books in current sort order, emitting each series once.
  const bool isTitleSort = sortOrder == library::SortOrder::TitleAsc || sortOrder == library::SortOrder::TitleDesc;
  const int total = static_cast<int>(index.bookCount());
  std::vector<std::string> topFoldKeys;
  if (isTitleSort) {
    topFoldKeys.reserve(topEntries.size() + static_cast<size_t>(total));
    for (const auto& te : topEntries) {
      if (te.kind == TopEntry::Kind::SeriesFolder && te.ref < seriesFolders.size()) {
        topFoldKeys.push_back(library::fold(seriesFolders[te.ref].seriesName));
      } else if (te.kind == TopEntry::Kind::StoreBook) {
        const RecentBook* b = storeBook(te.ref);
        topFoldKeys.push_back(b ? library::fold(b->title) : std::string());
      } else {
        topFoldKeys.emplace_back();
      }
    }
  }
  std::string author;
  for (int row = 0; row < total; row++) {
    if (!hasQuery && pinned > 0 &&
        std::binary_search(overlapRows, overlapRows + overlapCount, static_cast<uint16_t>(row))) {
      continue;
    }
    const uint16_t ordinal = index.ordinalForRow(sortOrder, static_cast<uint16_t>(row));
    library::ClixRecord record{};
    if (ordinal == 0xFFFF || !index.readRecord(ordinal, record)) continue;

    if (record.folderId < folderIdToSeries.size() && folderIdToSeries[record.folderId] != 0xFFFF) {
      if (isTitleSort) continue;  // Inserted in exact folded seriesName order below.
      const uint16_t sIdx = folderIdToSeries[record.folderId];
      if (seriesEmitted[sIdx]) continue;
      seriesEmitted[sIdx] = 1;
      if (hasQuery) {
        const auto& s = seriesFolders[sIdx];
        const bool matchTitle = library::matchesQuery(library::fold(s.seriesName), needle);
        const bool matchAuthor = !s.author.empty() && library::matchesQuery(library::fold(s.author), needle);
        if (!matchTitle && !matchAuthor) continue;
      }
      topEntries.push_back({TopEntry::Kind::SeriesFolder, sIdx});
      continue;
    }

    if (hasQuery) {
      bool matched = library::matchesQuery(std::string_view(record.fold, record.foldLen), needle);
      if (!matched) {
        author.clear();
        matched = index.readAuthor(record, author) && library::matchesQuery(library::fold(author), needle);
      }
      if (!matched) continue;
    }
    topEntries.push_back({TopEntry::Kind::IndexBook, ordinal});
    if (isTitleSort) {
      topFoldKeys.emplace_back(record.fold, record.foldLen);
    }
  }

  // On Title tabs, insert series folders by their own folded series name using the
  // fold keys already captured in Step 2 (zero extra SD reads).
  if (isTitleSort) {
    const bool desc = sortOrder == library::SortOrder::TitleDesc;
    for (size_t sIdx = 0; sIdx < seriesFolders.size(); sIdx++) {
      if (seriesEmitted[sIdx]) continue;
      const auto& s = seriesFolders[sIdx];
      const std::string sFold = library::fold(s.seriesName);
      if (hasQuery) {
        const bool matchTitle = library::matchesQuery(sFold, needle);
        const bool matchAuthor = !s.author.empty() && library::matchesQuery(library::fold(s.author), needle);
        if (!matchTitle && !matchAuthor) continue;
      }
      size_t insertIdx = 0;
      while (insertIdx < topFoldKeys.size()) {
        const int cmp = sFold.compare(topFoldKeys[insertIdx]);
        if (desc ? (cmp > 0) : (cmp < 0)) break;
        ++insertIdx;
      }
      topEntries.insert(topEntries.begin() + static_cast<std::ptrdiff_t>(insertIdx),
                        {TopEntry::Kind::SeriesFolder, static_cast<uint16_t>(sIdx)});
      topFoldKeys.insert(topFoldKeys.begin() + static_cast<std::ptrdiff_t>(insertIdx), sFold);
    }
  }
}

bool LibraryListActivity::isSeriesFolderEntry(const int entry, uint16_t* outSeriesIdx) const {
  if (!useGroupedTopView() || groupsCollapsed || entry < 0 || entry >= static_cast<int>(topEntries.size())) {
    return false;
  }
  const auto& te = topEntries[static_cast<size_t>(entry)];
  if (te.kind != TopEntry::Kind::SeriesFolder || te.ref >= seriesFolders.size()) {
    return false;
  }
  if (outSeriesIdx) *outSeriesIdx = te.ref;
  return true;
}

bool LibraryListActivity::reloadActiveSeriesFolder(const bool autoSelectContinue) {
  seriesChapters.clear();
  if (!index.isOpen() || activeSeriesFolderPath.empty()) return false;

  uint16_t targetFolderId = 0xFFFF;
  const SeriesFolderInfo* activeSeriesInfo = nullptr;
  for (const auto& s : seriesFolders) {
    if (s.folderPath == activeSeriesFolderPath) {
      targetFolderId = s.folderId;
      activeSeriesInfo = &s;
      activeSeriesName = s.seriesName;
      break;
    }
  }
  if (targetFolderId == 0xFFFF) {
    std::vector<std::string> folderPaths;
    if (index.readAllFolderPaths(folderPaths)) {
      for (size_t fid = 0; fid < folderPaths.size(); fid++) {
        if (folderPaths[fid] == activeSeriesFolderPath) {
          targetFolderId = static_cast<uint16_t>(fid);
          break;
        }
      }
    }
  }
  if (targetFolderId == 0xFFFF) return false;

  const uint16_t totalBooks = index.bookCount();
  std::string name;
  name.reserve(64);
  for (uint16_t ordinal = 0; ordinal < totalBooks; ordinal++) {
    library::ClixRecord record{};
    if (!index.readRecord(ordinal, record)) continue;
    if (record.folderId != targetFolderId) continue;
    if (!index.readName(record, name)) continue;
    const std::string fullPath = library::joinLibraryPath(activeSeriesFolderPath, name);
    const bool markedRead = readStore.isReadPath(fullPath) || cachedBookProgress(fullPath) >= 100;
    seriesChapters.push_back({ordinal, name, markedRead});
  }

  compact::sort(seriesChapters.begin(), seriesChapters.end(),
            [](const SeriesChapterEntry& a, const SeriesChapterEntry& b) {
              return library::chapterNameNaturalLess(a.fileName, b.fileName);
            });

  if (seriesChapters.empty()) return false;

  auto& nav = activeNav();
  if (autoSelectContinue) {
    std::vector<bool> readFlags(seriesChapters.size(), false);
    int activeIdx = -1;
    int activeProgress = -1;
    const std::string activePath = activeSeriesInfo ? activeSeriesInfo->activeChapterPath : std::string();
    for (size_t i = 0; i < seriesChapters.size(); i++) {
      readFlags[i] = seriesChapters[i].markedRead;
      if (!activePath.empty() &&
          library::joinLibraryPath(activeSeriesFolderPath, seriesChapters[i].fileName) == activePath) {
        activeIdx = static_cast<int>(i);
        activeProgress = activeSeriesInfo->activeChapterProgress;
      }
    }
    const int targetIdx = library::pickContinueChapterIndex(readFlags, activeIdx, activeProgress);
    nav.reset(targetIdx + 1);
  } else {
    const int count = static_cast<int>(seriesChapters.size());
    if (nav.selected < 1) nav.selected = 1;
    if (nav.selected > count) nav.selected = count;
    nav.followOnBuild = true;
  }
  return true;
}

void LibraryListActivity::openSeriesFolder(const uint16_t seriesIdx) {
  {
    RenderLock lock(*this);
    if (seriesIdx >= seriesFolders.size()) return;
    savedTopNav = activeNav();
    activeSeriesFolderPath = seriesFolders[seriesIdx].folderPath;
    activeSeriesName = seriesFolders[seriesIdx].seriesName;
    inSeriesFolder = true;
    groupsCollapsed = false;
    if (!reloadActiveSeriesFolder(true)) {
      inSeriesFolder = false;
      seriesChapters.clear();
      activeSeriesFolderPath.clear();
      activeSeriesName.clear();
      activeNav() = savedTopNav;
      activeNav().followOnBuild = true;
    }
  }
  requestUpdate();
}

void LibraryListActivity::closeSeriesFolder() {
  {
    RenderLock lock(*this);
    if (!inSeriesFolder) return;
    inSeriesFolder = false;
    seriesChapters.clear();
    activeSeriesFolderPath.clear();
    activeSeriesName.clear();
    activeNav() = savedTopNav;
    activeNav().followOnBuild = true;
  }
  requestUpdate();
}

void LibraryListActivity::continueSeries(const uint16_t seriesIdx) {
  std::string targetPath;
  {
    RenderLock lock(*this);
    if (seriesIdx >= seriesFolders.size() || !index.isOpen()) return;
    const auto& s = seriesFolders[seriesIdx];
    std::vector<SeriesChapterEntry> chapters;
    const uint16_t totalBooks = index.bookCount();
    std::string name;
    for (uint16_t ordinal = 0; ordinal < totalBooks; ordinal++) {
      library::ClixRecord record{};
      if (!index.readRecord(ordinal, record) || record.folderId != s.folderId) continue;
      if (!index.readName(record, name)) continue;
      const std::string fullPath = library::joinLibraryPath(s.folderPath, name);
      chapters.push_back({ordinal, name, readStore.isReadPath(fullPath) || cachedBookProgress(fullPath) >= 100});
    }
    if (chapters.empty()) return;
    compact::sort(chapters.begin(), chapters.end(), [](const SeriesChapterEntry& a, const SeriesChapterEntry& b) {
      return library::chapterNameNaturalLess(a.fileName, b.fileName);
    });

    std::vector<bool> readFlags(chapters.size(), false);
    int activeIdx = -1;
    for (size_t i = 0; i < chapters.size(); i++) {
      readFlags[i] = chapters[i].markedRead;
      if (!s.activeChapterPath.empty() && library::joinLibraryPath(s.folderPath, chapters[i].fileName) == s.activeChapterPath) {
        activeIdx = static_cast<int>(i);
      }
    }
    const int targetIdx = library::pickContinueChapterIndex(readFlags, activeIdx, s.activeChapterProgress);
    targetPath = library::joinLibraryPath(s.folderPath, chapters[static_cast<size_t>(targetIdx)].fileName);
  }
  openBookByPath(targetPath);
}

void LibraryListActivity::swallowHeldReleases() {
  lockNextConfirmRelease = mappedInput.isPressed(MappedInputManager::Button::Confirm);
  lockNextBackRelease = mappedInput.isPressed(MappedInputManager::Button::Back);
}

int LibraryListActivity::selectedEntry() const {
  const int entry = ringPos() - 1;
  return entry < 0 ? 0 : entry;
}

int LibraryListActivity::pinnedCount() const {
  if (favoritesOnly()) return static_cast<int>(FAVORITE_BOOKS.count());
  if (openedOnly()) return pinnedTotal;
  if (activeTabIndex != RECENT_TAB || !query.empty() || !isDescending(sortOrder)) return 0;
  return pinnedTotal;
}

bool LibraryListActivity::openedOnly() const {
  return SETTINGS.libraryRecentOpenedOnly != 0 && activeTabIndex == RECENT_TAB && query.empty();
}

bool LibraryListActivity::favoritesOnly() const { return activeTabIndex == FAVORITES_TAB && query.empty(); }

const RecentBook* LibraryListActivity::storeBook(const int entry) const {
  const bool favorites = favoritesOnly();
  const auto& books = favorites ? FAVORITE_BOOKS.getBooks() : RECENT_BOOKS.getBooks();
  const int count = favorites ? static_cast<int>(books.size())
                              : std::min(static_cast<int>(books.size()), static_cast<int>(pinnedTotal));
  if (entry < 0 || entry >= count) return nullptr;
  return &books[static_cast<size_t>(isDescending(sortOrder) ? entry : count - 1 - entry)];
}

void LibraryListActivity::resolvePinned() {
  const auto& books = RECENT_BOOKS.getBooks();
  pinnedTotal = static_cast<uint8_t>(std::min<size_t>(books.size(), RecentBooksStore::MAX_RECENT_BOOKS));
  for (int i = 0; i < pinnedTotal; i++) pinnedAscRows[i] = 0xFFFF;
  if (pinnedTotal > 0 && index.isOpen()) {
    library::BookIdentity identities[RecentBooksStore::MAX_RECENT_BOOKS];
    for (int i = 0; i < pinnedTotal; i++) {
      const std::string& path = books[static_cast<size_t>(i)].path;
      identities[i].pathHash = library::clixPathHash(path.data(), path.size());
      identities[i].fileSize = 0;
      HalFile file;
      if (Storage.openFileForRead("LIB", path.c_str(), file)) {
        identities[i].fileSize = static_cast<uint32_t>(file.fileSize());
      }
    }
    if (!index.recentRowsFor(identities, pinnedTotal, pinnedAscRows)) {
      LOG_ERR("LIB", "recent-book lookup failed; overlay disabled");
      pinnedTotal = 0;
    }
  }
  refreshOverlap();
}

void LibraryListActivity::refreshOverlap() {
  overlapCount = 0;
  const int total = static_cast<int>(index.bookCount());
  for (int i = 0; i < pinnedTotal; i++) {
    if (pinnedAscRows[i] == 0xFFFF || pinnedAscRows[i] >= total) continue;
    const uint16_t row =
        isDescending(sortOrder) ? static_cast<uint16_t>(total - 1 - pinnedAscRows[i]) : pinnedAscRows[i];
    overlapRows[overlapCount++] = row;
  }
  compact::sort(overlapRows, overlapRows + overlapCount);
}

void LibraryListActivity::openSelectedBook() {
  const int entry = selectedEntry();
  if (inSeriesFolder) {
    if (entry < 0 || entry >= static_cast<int>(seriesChapters.size())) return;
    openBookByPath(library::joinLibraryPath(activeSeriesFolderPath, seriesChapters[static_cast<size_t>(entry)].fileName));
    return;
  }

  uint16_t sIdx = 0;
  if (isSeriesFolderEntry(entry, &sIdx)) {
    openSeriesFolder(sIdx);
    return;
  }

  std::string path;
  if (useGroupedTopView()) {
    if (entry < 0 || entry >= static_cast<int>(topEntries.size())) return;
    const auto& te = topEntries[static_cast<size_t>(entry)];
    if (te.kind == TopEntry::Kind::StoreBook) {
      const RecentBook* book = storeBook(te.ref);
      if (!book) return;
      path = book->path;
    } else {
      if (!index.isOpen()) return;
      library::ClixRecord record{};
      if (!index.readRecord(te.ref, record) || !index.readPath(record, path)) {
        LOG_ERR("LIB", "cannot resolve path for grouped row %d", entry);
        return;
      }
    }
  } else if (entry < pinnedCount()) {
    const RecentBook* book = storeBook(entry);
    if (!book) return;
    path = book->path;
  } else {
    if (!index.isOpen()) return;
    const uint16_t ordinal = index.ordinalForRow(sortOrder, static_cast<uint16_t>(rowFor(entry)));
    if (ordinal == 0xFFFF) return;

    library::ClixRecord record{};
    if (!index.readRecord(ordinal, record) || !index.readPath(record, path)) {
      LOG_ERR("LIB", "cannot resolve path for row %d", entry);
      return;
    }
  }
  openBookByPath(path);
}

void LibraryListActivity::openBookByPath(const std::string& path) {
  app.clearTapFlash();
  index.close();
  onSelectBook(path);
}

void LibraryListActivity::activateIndex(const int index) {
  if (multiSelectMode) {
    toggleEntrySelection(index);
    return;
  }
  if (groupsCollapsed) {
    expandGroup(index);
  } else {
    openSelectedBook();
  }
}

bool LibraryListActivity::deleteEligible() const {
  return !inSeriesFolder && !groupsCollapsed && (!query.empty() || !groupable());
}

void LibraryListActivity::onRowLongPress(const int entry) {
  if (multiSelectMode) {
    showMultiSelectActions();
    return;
  }
  if (inSeriesFolder) {
    showSeriesChapterOptions(entry);
    return;
  }
  uint16_t sIdx = 0;
  if (isSeriesFolderEntry(entry, &sIdx)) {
    showSeriesFolderOptions(sIdx);
    return;
  }
  if (isRecentSort(sortOrder)) {
    showRecentBookOptions(entry);
  } else if (deleteEligible()) {
    promptDeleteBook(entry);
  } else if (!groupsCollapsed && groupable()) {
    collapseGroups(entry);
  } else {
    activateIndex(entry);
  }
}

void LibraryListActivity::showSeriesFolderOptions(const uint16_t seriesIdx) {
  {
    RenderLock lock(*this);
    if (seriesIdx >= seriesFolders.size()) return;
    const auto& s = seriesFolders[seriesIdx];
    const char* OPTIONS[] = {"Open Series", "Continue Reading", tr(STR_LIBRARY_REBUILD)};
    app.clearTapFlash();
    optionPopup.show(tr(STR_LIBRARY), s.seriesName.c_str(), OPTIONS, 3, 0, [this, seriesIdx](const int choice) {
      swallowHeldReleases();
      switch (choice) {
        case 0:
          openSeriesFolder(seriesIdx);
          break;
        case 1:
          continueSeries(seriesIdx);
          break;
        case 2:
          promptRebuildIndex();
          break;
        default:
          break;
      }
    });
  }
  requestUpdate();
}

void LibraryListActivity::showSeriesChapterOptions(const int entry) {
  {
    RenderLock lock(*this);
    if (!inSeriesFolder || entry < 0 || entry >= static_cast<int>(seriesChapters.size())) return;
    const auto& ch = seriesChapters[static_cast<size_t>(entry)];
    const std::string fullPath = library::joinLibraryPath(activeSeriesFolderPath, ch.fileName);
    std::string bookTitle;
    if (!startsWithChPrefix(ch.fileName) && index.isOpen()) {
      library::ClixRecord rec{};
      if (index.readRecord(ch.ordinal, rec)) index.readTitle(rec, bookTitle);
    }
    const std::string label = library::formatSeriesChapterLabel(ch.fileName, bookTitle, activeSeriesName);
    const bool isRead = ch.markedRead;
    const char* OPTIONS[] = {tr(STR_OPEN), isRead ? tr(STR_MARK_AS_UNREAD) : tr(STR_MARK_AS_READ),
                             tr(STR_SELECT_MULTIPLE), tr(STR_DELETE_KEEP_STATS), tr(STR_DELETE)};
    app.clearTapFlash();
    optionPopup.show(activeSeriesName.c_str(), label.c_str(), OPTIONS, 5, 0,
                     [this, entry, fullPath, label, isRead](const int choice) {
                       swallowHeldReleases();
                       switch (choice) {
                         case 0:
                           openBookByPath(fullPath);
                           break;
                         case 1: {
                           {
                             RenderLock innerLock(*this);
                             const bool nextRead = !isRead;
                             if (readStore.setReadPath(fullPath, nextRead)) {
                               readStore.save();
                             }
                             setBookReadProgress(fullPath, nextRead);
                             clearProgressCache();
                             if (entry >= 0 && entry < static_cast<int>(seriesChapters.size())) {
                               seriesChapters[static_cast<size_t>(entry)].markedRead = nextRead;
                             }
                             for (auto& s : seriesFolders) {
                               if (s.folderPath == activeSeriesFolderPath) {
                                 if (nextRead && s.readCount < s.chapterCount) s.readCount++;
                                 if (!nextRead && s.readCount > 0) s.readCount--;
                                 if (s.activeChapterPath == fullPath) {
                                   s.activeChapterProgress =
                                       nextRead ? 100 : static_cast<int8_t>(cachedBookProgress(fullPath));
                                 }
                                 break;
                               }
                             }
                           }
                           requestUpdate();
                           break;
                         }
                         case 2:
                           enterMultiSelectMode(entry);
                           break;
                         case 3:
                           promptDeleteBookByPath(fullPath, label, activeSeriesName, true);
                           break;
                         case 4:
                           promptDeleteBookByPath(fullPath, label, activeSeriesName, false);
                           break;
                         default:
                           break;
                       }
                     });
  }
  requestUpdate();
}

void LibraryListActivity::showRecentBookOptions(const int entry) {
  uint16_t sIdx = 0;
  bool openSeriesMenu = false;
  {
    RenderLock lock(*this);
    if (entry < 0 || entry >= listCount()) return;

    if (isSeriesFolderEntry(entry, &sIdx)) {
      openSeriesMenu = true;
    } else {
      std::string path;
      std::string title;
      std::string author;
      bool isStoreRow = false;
      if (useGroupedTopView()) {
        const auto& te = topEntries[static_cast<size_t>(entry)];
        if (te.kind == TopEntry::Kind::StoreBook) {
          isStoreRow = true;
          const RecentBook* book = storeBook(te.ref);
          if (!book) return;
          path = book->path;
          title = book->title;
          author = book->author;
        } else {
          if (!index.isOpen()) return;
          library::ClixRecord record{};
          if (!index.readRecord(te.ref, record) || !index.readPath(record, path) || !rowTextFor(entry, title, author)) {
            LOG_ERR("LIB", "cannot resolve Recent row %d", entry);
            return;
          }
        }
      } else {
        isStoreRow = entry < pinnedCount();
        if (isStoreRow) {
          const RecentBook* book = storeBook(entry);
          if (!book) return;
          path = book->path;
          title = book->title;
          author = book->author;
        } else {
          if (!index.isOpen()) return;
          const uint16_t ordinal = index.ordinalForRow(sortOrder, static_cast<uint16_t>(rowFor(entry)));
          library::ClixRecord record{};
          if (ordinal == 0xFFFF || !index.readRecord(ordinal, record) || !index.readPath(record, path) ||
              !rowTextFor(entry, title, author)) {
            LOG_ERR("LIB", "cannot resolve Recent row %d", entry);
            return;
          }
        }
      }

      enum : uint8_t {
        OPT_OPEN,
        OPT_FAVORITE,
        OPT_REMOVE_RECENT,
        OPT_SELECT_MULTI,
        OPT_DELETE_KEEP_STATS,
        OPT_DELETE,
        OPT_REBUILD,
        OPT_COUNT
      };
      std::array<uint8_t, OPT_COUNT> ids{};
      const char* labels[OPT_COUNT] = {};
      int optionCount = 0;
      const auto add = [&](const uint8_t id, const char* label) {
        ids[optionCount] = id;
        labels[optionCount++] = label;
      };
      add(OPT_OPEN, tr(STR_OPEN));
      add(OPT_FAVORITE, FAVORITE_BOOKS.contains(path) ? tr(STR_REMOVE_FAVORITE) : tr(STR_ADD_FAVORITE));
      if (isStoreRow && !favoritesOnly()) add(OPT_REMOVE_RECENT, tr(STR_REMOVE_FROM_RECENTS));
      add(OPT_SELECT_MULTI, tr(STR_SELECT_MULTIPLE));
      add(OPT_DELETE_KEEP_STATS, tr(STR_DELETE_KEEP_STATS));
      add(OPT_DELETE, tr(STR_DELETE));
      add(OPT_REBUILD, tr(STR_LIBRARY_REBUILD));

      app.clearTapFlash();
      optionPopup.show(tr(STR_LIBRARY), title.c_str(), labels, optionCount, 0,
                       [this, entry, path, title, author, ids, optionCount](const int choice) {
                         swallowHeldReleases();
                         if (choice < 0 || choice >= optionCount) return;
                         switch (ids[choice]) {
                           case OPT_OPEN:
                             openBookByPath(path);
                             break;
                           case OPT_FAVORITE:
                             toggleFavorite(path, title, author);
                             break;
                           case OPT_REMOVE_RECENT:
                             promptRemoveRecentBook(path, title);
                             break;
                           case OPT_SELECT_MULTI:
                             enterMultiSelectMode(entry);
                             break;
                           case OPT_DELETE_KEEP_STATS:
                             promptDeleteBookByPath(path, title, author, true);
                             break;
                           case OPT_DELETE:
                             promptDeleteBookByPath(path, title, author, false);
                             break;
                           case OPT_REBUILD:
                             promptRebuildIndex();
                             break;
                           default:
                             break;
                         }
                       });
    }
  }
  if (openSeriesMenu) {
    showSeriesFolderOptions(sIdx);
    return;
  }
  requestUpdate();
}

void LibraryListActivity::toggleFavorite(const std::string& path, const std::string& title, const std::string& author) {
  // Held across the change and its popup: buildScreen() reads the favorites
  // list on the render task, and the repaint must not cover the popup early.
  RenderLock lock(*this);
  const auto result = FAVORITE_BOOKS.toggle(path, title, author);
  if (result == FavoriteBooksStore::ToggleResult::Removed && favoritesOnly()) {
    applyFilter();
    auto& nav = activeNav();
    const int count = listCount();
    if (count == 0) {
      nav.selected = 0;
    } else if (nav.selected > count) {
      nav.selected = count;
    }
    nav.followOnBuild = true;
  }
  const char* message = tr(STR_FAVORITE_ADDED);
  if (result == FavoriteBooksStore::ToggleResult::Removed) {
    message = tr(STR_FAVORITE_REMOVED);
  } else if (result == FavoriteBooksStore::ToggleResult::Full) {
    message = tr(STR_FAVORITES_FULL);
  } else if (result == FavoriteBooksStore::ToggleResult::Failed) {
    message = tr(STR_FAILED_LOWER);
  }
  GUI.drawPopup(renderer, message);
  delay(FAVORITE_POPUP_MS);
  lock.unlock();
  requestUpdate();
}

#if FREEINK_CAP_TOUCH
bool LibraryListActivity::canSwipeDelete(const int index) const {
  if (multiSelectMode || groupsCollapsed || index < 0 || index >= listCount()) return false;
  if (isSeriesFolderEntry(index)) return false;
  return true;
}

void LibraryListActivity::swipeDelete(const int entry) {
  activeNav().selected = entry + 1;
  promptDeleteBook(entry);
}
#endif

void LibraryListActivity::promptRebuildIndex() {
  RenderLock lock(*this);
  GUI.drawPopup(renderer, tr(STR_LIBRARY_REBUILDING));
  index.close();
  rebuildIndex();
  if (!index.open(library::libraryIndexPath())) LOG_ERR("LIB", "cannot open library index");
  resetAfterRebuild();
  requestUpdate(true);
}

void LibraryListActivity::resetAfterRebuild() {
  resolvePinned();
  buildSeriesFolders();
  applyFilter();
  if (inSeriesFolder) {
    if (!reloadActiveSeriesFolder(false)) {
      closeSeriesFolder();
    }
    return;
  }
  auto& nav = activeNav();
  const int count = listCount();
  if (count == 0) {
    nav.selected = 0;
  } else if (nav.selected > count) {
    nav.selected = count;
  }
  nav.followOnBuild = true;
}

void LibraryListActivity::promptRemoveRecentBook(const std::string& path, const std::string& title) {
  const bool reopenIndex = index.isOpen();
  index.close();
  auto confirmation =
      makeUniqueNoThrow<ConfirmationActivity>(renderer, mappedInput, tr(STR_REMOVE_FROM_RECENTS), title);
  if (!confirmation) {
    LOG_ERR("LIB", "OOM: recent removal confirmation");
    if (reopenIndex && !index.open(library::libraryIndexPath())) LOG_ERR("LIB", "cannot reopen library index");
    return;
  }

  startActivityForResult(std::move(confirmation), [this, path, reopenIndex](const ActivityResult& result) {
    swallowHeldReleases();
    if (reopenIndex && !index.open(library::libraryIndexPath())) LOG_ERR("LIB", "cannot reopen library index");
    if (!result.isCancelled && RECENT_BOOKS.removeByPath(path)) {
      resolvePinned();
      buildSeriesFolders();
      closeRouting();
      auto& nav = activeNav();
      const int count = listCount();
      if (count == 0) {
        nav.selected = 0;
      } else if (nav.selected > count) {
        nav.selected = count;
      }
      nav.followOnBuild = true;
    }
  });
}

bool LibraryListActivity::resolveEntryBookInfo(const int entry, std::string& path, std::string& title,
                                               std::string& author) {
  path.clear();
  title.clear();
  author.clear();
  if (inSeriesFolder) {
    if (entry < 0 || entry >= static_cast<int>(seriesChapters.size())) return false;
    const auto& ch = seriesChapters[static_cast<size_t>(entry)];
    path = library::joinLibraryPath(activeSeriesFolderPath, ch.fileName);
    std::string bookTitle;
    if (!startsWithChPrefix(ch.fileName) && index.isOpen()) {
      library::ClixRecord rec{};
      if (index.readRecord(ch.ordinal, rec)) index.readTitle(rec, bookTitle);
    }
    title = library::formatSeriesChapterLabel(ch.fileName, bookTitle, activeSeriesName);
    author = activeSeriesName;
    return true;
  }
  if (groupsCollapsed || isSeriesFolderEntry(entry) || entry < 0 || entry >= bookRowCount()) return false;

  if (useGroupedTopView()) {
    const auto& te = topEntries[static_cast<size_t>(entry)];
    if (te.kind == TopEntry::Kind::StoreBook) {
      const RecentBook* book = storeBook(te.ref);
      if (!book) return false;
      path = book->path;
      title = book->title;
      author = book->author;
      return true;
    }
    if (!index.isOpen()) return false;
    library::ClixRecord record{};
    if (!index.readRecord(te.ref, record) || !index.readPath(record, path)) return false;
    rowTextFor(entry, title, author);
    return true;
  }

  if (entry < pinnedCount()) {
    const RecentBook* book = storeBook(entry);
    if (!book) return false;
    path = book->path;
    title = book->title;
    author = book->author;
    return true;
  }
  if (!index.isOpen()) return false;
  const uint16_t ordinal = index.ordinalForRow(sortOrder, static_cast<uint16_t>(rowFor(entry)));
  library::ClixRecord record{};
  if (ordinal == 0xFFFF || !index.readRecord(ordinal, record) || !index.readPath(record, path)) return false;
  rowTextFor(entry, title, author);
  return true;
}

void LibraryListActivity::showDeleteChoicePopup(const int entry, const std::string& path, const std::string& title,
                                                const std::string& author) {
  {
    RenderLock lock(*this);
    const char* OPTIONS[] = {tr(STR_DELETE_KEEP_STATS), tr(STR_DELETE), tr(STR_SELECT_MULTIPLE), tr(STR_CANCEL)};
    app.clearTapFlash();
    optionPopup.show(tr(STR_DELETE_ITEM_CONFIRM), title.c_str(), OPTIONS, 4, 0,
                     [this, entry, path, title, author](const int choice) {
                       swallowHeldReleases();
                       switch (choice) {
                         case 0:
                           promptDeleteBookByPath(path, title, author, true);
                           break;
                         case 1:
                           promptDeleteBookByPath(path, title, author, false);
                           break;
                         case 2:
                           enterMultiSelectMode(entry);
                           break;
                         default:
                           break;
                       }
                     });
  }
  requestUpdate();
}

void LibraryListActivity::promptDeleteBook(const int entry) {
  std::string path;
  std::string title;
  std::string author;
  if (!resolveEntryBookInfo(entry, path, title, author)) {
    LOG_ERR("LIB", "cannot resolve path for row %d", entry);
    return;
  }
  showDeleteChoicePopup(entry, path, title, author);
}

void LibraryListActivity::promptDeleteBookByPath(const std::string& path, const std::string& title,
                                                 const std::string& author, const bool keepStats) {
  bool markedRead = false;
  const int pct = cachedBookProgress(path, &markedRead);
  const uint8_t archivePct = markedRead ? 100 : (pct > 0 ? static_cast<uint8_t>(std::min(pct, 100)) : 0);

  index.close();
  auto confirmation =
      keepStats
          ? makeUniqueNoThrow<ConfirmationActivity>(renderer, mappedInput, tr(STR_DELETE_KEEP_STATS_CONFIRM), title)
          : makeUniqueNoThrow<ConfirmationActivity>(renderer, mappedInput, tr(STR_DELETE_ITEM_CONFIRM), title);
  if (!confirmation) {
    LOG_ERR("LIB", "OOM: delete confirmation");
    if (!index.open(library::libraryIndexPath())) LOG_ERR("LIB", "cannot reopen library index");
    return;
  }

  startActivityForResult(std::move(confirmation), [this, path, title, author, archivePct, keepStats](
                                                      const ActivityResult& result) {
    swallowHeldReleases();
    {
      RenderLock lock(*this);
      if (!result.isCancelled) {
        if (keepStats) {
          archivedstats::archiveBook(path, title, author, archivePct);
        }
        LOG_DBG("LIB", "deleting %s", path.c_str());
        if (!removeBookFile(path)) LOG_ERR("LIB", "cannot delete %s", path.c_str());
        RECENT_BOOKS.removeByPath(path);
        FAVORITE_BOOKS.remove(path);
        GUI.drawPopup(renderer, tr(STR_LIBRARY_REBUILDING));
        rebuildIndex();
      }
      if (!index.open(library::libraryIndexPath())) LOG_ERR("LIB", "cannot reopen library index");
      if (!result.isCancelled) {
        resetAfterRebuild();
      }
    }
    if (!result.isCancelled) {
      closeRouting();
      requestUpdate(true);
    }
  });
}

bool LibraryListActivity::isEntrySelectable(const int entry) const {
  if (groupsCollapsed || entry < 0 || entry >= listCount()) return false;
  if (!inSeriesFolder && isSeriesFolderEntry(entry)) return false;
  return true;
}

bool LibraryListActivity::isEntrySelected(const int entry) const {
  if (entry < 0 || entry > UINT16_MAX) return false;
  return std::binary_search(selectedEntries.begin(), selectedEntries.end(), static_cast<uint16_t>(entry));
}

void LibraryListActivity::updateMultiSelectHeader() {
  char buf[32];
  snprintf(buf, sizeof(buf), tr(STR_SELECT_COUNT_FORMAT), static_cast<unsigned>(selectedEntries.size()));
  multiSelectHeaderTitle = buf;
}

void LibraryListActivity::enterMultiSelectMode(const int initialEntry) {
  {
    RenderLock lock(*this);
    if (groupsCollapsed || listCount() <= 0) return;
#if FREEINK_CAP_TOUCH
    closeSwipeDelete();
#endif
    multiSelectMode = true;
    selectedEntries.clear();
    if (isEntrySelectable(initialEntry)) {
      selectedEntries.push_back(static_cast<uint16_t>(initialEntry));
    }
    if (activeNav().selected < 1 && listCount() > 0) {
      activeNav().selected = 1;
      activeNav().followOnBuild = true;
    }
    updateMultiSelectHeader();
  }
  requestUpdate();
}

void LibraryListActivity::exitMultiSelectMode() {
  {
    RenderLock lock(*this);
    if (!multiSelectMode) return;
    multiSelectMode = false;
    selectedEntries.clear();
    multiSelectHeaderTitle.clear();
  }
  requestUpdate();
}

void LibraryListActivity::toggleEntrySelection(const int entry) {
  {
    RenderLock lock(*this);
    if (!multiSelectMode || !isEntrySelectable(entry) || entry > UINT16_MAX) return;
    const uint16_t key = static_cast<uint16_t>(entry);
    auto it = std::lower_bound(selectedEntries.begin(), selectedEntries.end(), key);
    if (it != selectedEntries.end() && *it == key) {
      selectedEntries.erase(it);
    } else {
      selectedEntries.insert(it, key);
    }
    updateMultiSelectHeader();
  }
  requestUpdate();
}

void LibraryListActivity::selectAllEntries() {
  {
    RenderLock lock(*this);
    if (!multiSelectMode) return;
    const int count = listCount();
    size_t selectableCount = 0;
    for (int i = 0; i < count; ++i) {
      if (isEntrySelectable(i)) ++selectableCount;
    }
    if (selectedEntries.size() == selectableCount) {
      selectedEntries.clear();
    } else {
      selectedEntries.clear();
      selectedEntries.reserve(selectableCount);
      for (int i = 0; i < count && i <= UINT16_MAX; ++i) {
        if (isEntrySelectable(i)) selectedEntries.push_back(static_cast<uint16_t>(i));
      }
    }
    updateMultiSelectHeader();
  }
  requestUpdate();
}

void LibraryListActivity::showMultiSelectActions() {
  if (!multiSelectMode || optionPopup.isActive()) return;
  {
    RenderLock lock(*this);
    enum : uint8_t {
      ACT_DEL_KEEP,
      ACT_DEL,
      ACT_MARK_READ,
      ACT_MARK_UNREAD,
      ACT_SELECT_ALL,
      ACT_EXIT,
      ACT_COUNT
    };
    std::array<uint8_t, ACT_COUNT> ids{};
    const char* labels[ACT_COUNT] = {};
    int optCount = 0;
    const auto add = [&](const uint8_t id, const char* label) {
      ids[optCount] = id;
      labels[optCount++] = label;
    };
    if (!selectedEntries.empty()) {
      add(ACT_DEL_KEEP, tr(STR_DELETE_KEEP_STATS));
      add(ACT_DEL, tr(STR_DELETE));
      add(ACT_MARK_READ, tr(STR_MARK_AS_READ));
      add(ACT_MARK_UNREAD, tr(STR_MARK_AS_UNREAD));
    }
    add(ACT_SELECT_ALL, tr(STR_SELECT_ALL));
    add(ACT_EXIT, tr(STR_EXIT_SELECT_MODE));

    app.clearTapFlash();
    optionPopup.show(multiSelectHeaderTitle.c_str(), labels, optCount, 0, [this, ids, optCount](const int choice) {
      swallowHeldReleases();
      if (choice < 0 || choice >= optCount) return;
      switch (ids[choice]) {
        case ACT_DEL_KEEP:
          confirmBatchDelete(true);
          break;
        case ACT_DEL:
          confirmBatchDelete(false);
          break;
        case ACT_MARK_READ:
          batchSetReadStatus(true);
          break;
        case ACT_MARK_UNREAD:
          batchSetReadStatus(false);
          break;
        case ACT_SELECT_ALL:
          selectAllEntries();
          break;
        case ACT_EXIT:
          exitMultiSelectMode();
          break;
        default:
          break;
      }
    });
  }
  requestUpdate();
}

void LibraryListActivity::confirmBatchDelete(const bool keepStats) {
  if (selectedEntries.empty()) return;

  std::vector<archivedstats::BookToArchive> targets;
  targets.reserve(selectedEntries.size());
  std::string path;
  std::string title;
  std::string author;
  for (const uint16_t entry : selectedEntries) {
    if (!resolveEntryBookInfo(static_cast<int>(entry), path, title, author)) continue;
    bool markedRead = false;
    const int pct = cachedBookProgress(path, &markedRead);
    const uint8_t archivePct = markedRead ? 100 : (pct > 0 ? static_cast<uint8_t>(std::min(pct, 100)) : 0);
    targets.push_back({path, title, author, archivePct});
  }
  if (targets.empty()) return;

  char sub[48];
  snprintf(sub, sizeof(sub), tr(STR_SELECTED_BOOKS_FORMAT), static_cast<unsigned>(targets.size()));
  index.close();
  auto confirmation =
      keepStats
          ? makeUniqueNoThrow<ConfirmationActivity>(renderer, mappedInput, tr(STR_DELETE_KEEP_STATS_CONFIRM), sub)
          : makeUniqueNoThrow<ConfirmationActivity>(renderer, mappedInput, tr(STR_DELETE_ITEM_CONFIRM), sub);
  if (!confirmation) {
    LOG_ERR("LIB", "OOM: batch delete confirmation");
    if (!index.open(library::libraryIndexPath())) LOG_ERR("LIB", "cannot reopen library index");
    return;
  }

  startActivityForResult(std::move(confirmation),
                         [this, targets = std::move(targets), keepStats](const ActivityResult& result) {
                           swallowHeldReleases();
                           {
                             RenderLock lock(*this);
                             if (!result.isCancelled) {
                               if (keepStats) {
                                 archivedstats::archiveBooks(targets);
                               }
                               for (const auto& t : targets) {
                                 LOG_DBG("LIB", "batch deleting %s", t.path.c_str());
                                 if (!removeBookFile(t.path)) LOG_ERR("LIB", "cannot delete %s", t.path.c_str());
                                 RECENT_BOOKS.removeByPath(t.path);
                                 FAVORITE_BOOKS.remove(t.path);
                               }
                               multiSelectMode = false;
                               selectedEntries.clear();
                               multiSelectHeaderTitle.clear();
                               GUI.drawPopup(renderer, tr(STR_LIBRARY_REBUILDING));
                               rebuildIndex();
                             }
                             if (!index.open(library::libraryIndexPath())) {
                               LOG_ERR("LIB", "cannot reopen library index");
                             }
                             if (!result.isCancelled) {
                               resetAfterRebuild();
                             }
                           }
                           if (!result.isCancelled) {
                             closeRouting();
                             requestUpdate(true);
                           }
                         });
}

void LibraryListActivity::batchSetReadStatus(const bool markRead) {
  if (selectedEntries.empty()) return;
  {
    RenderLock lock(*this);
    bool readStoreChanged = false;
    std::string path;
    std::string title;
    std::string author;
    for (const uint16_t entry : selectedEntries) {
      if (!resolveEntryBookInfo(static_cast<int>(entry), path, title, author)) continue;
      if (readStore.setReadPath(path, markRead)) readStoreChanged = true;
      setBookReadProgress(path, markRead);
      if (inSeriesFolder && entry < seriesChapters.size()) {
        seriesChapters[entry].markedRead = markRead;
      }
    }
    if (readStoreChanged) readStore.save();
    clearProgressCache();
    if (inSeriesFolder) {
      for (auto& s : seriesFolders) {
        if (s.folderPath == activeSeriesFolderPath) {
          uint16_t rc = 0;
          for (const auto& ch : seriesChapters) {
            if (ch.markedRead) ++rc;
          }
          s.readCount = rc;
          if (!s.activeChapterPath.empty()) {
            bool mr = false;
            const int pct = cachedBookProgress(s.activeChapterPath, &mr);
            s.activeChapterProgress = mr ? 100 : static_cast<int8_t>(pct);
          }
          break;
        }
      }
    }
    multiSelectMode = false;
    selectedEntries.clear();
    multiSelectHeaderTitle.clear();
  }
  requestUpdate(true);
}

void LibraryListActivity::openSearch() {
  if (inSeriesFolder) return;
  app.clearTapFlash();
  auto keyboard = makeUniqueNoThrow<KeyboardEntryActivity>(renderer, mappedInput, tr(STR_LIBRARY_SEARCH), query, 48,
                                                           InputType::Text);
  if (!keyboard) {
    LOG_ERR("LIB", "OOM: search keyboard");
    return;
  }
  startActivityForResult(std::move(keyboard), [this](const ActivityResult& result) {
    swallowHeldReleases();
    if (result.isCancelled) return;
    {
      RenderLock lock(*this);
      query = std::get<KeyboardResult>(result.data).text;
      applyFilter();
      auto& nav = activeNav();
      if (!query.empty() && filteredCount == 0 && !degraded) {
        nav.selected = 0;
      } else {
        nav.selected = 1;
      }
      nav.top = 0;
    }
    requestUpdate();
  });
}

void LibraryListActivity::stepTab(const int direction) {
  if (inSeriesFolder || degraded) return;
  const int next = (activeTab() + (direction > 0 ? 1 : TAB_SLOTS - 1)) % TAB_SLOTS;
  selectTab(next, false);
}

void LibraryListActivity::onTabAction(const int index) {
  if (inSeriesFolder || degraded) return;
  app.clearTapFlash();
  selectTab(index, true);
}

void LibraryListActivity::selectTab(const int index, const bool toggleIfActive) {
  {
    RenderLock lock(*this);
#if FREEINK_CAP_TOUCH
    closeSwipeDelete();
#endif
    if (inSeriesFolder || degraded || index < 0 || index >= TAB_SLOTS) return;
    if (toggleIfActive && index == activeTab()) descendingTabs ^= static_cast<uint8_t>(1u << index);
    sortOrder = orderForTab(index, descendingTabs);
    activeTabIndex = index;
    refreshOverlap();
    applyFilter();
    auto& nav = activeNav();
    nav.selected = 0;
    nav.top = 0;
  }
  requestUpdate();
}

void LibraryListActivity::toggleSortDirection() { selectTab(activeTab(), true); }

int LibraryListActivity::tabCount() const { return TAB_SLOTS; }

int LibraryListActivity::activeTab() const { return activeTabIndex; }

const char* LibraryListActivity::tabLabel(const int index) const { return tabLabelFor(index); }

fui::TabIndicator LibraryListActivity::tabIndicator(const int index) const {
  if (index != activeTab()) return fui::TabIndicator::None;
  return isDescending(sortOrder) ? fui::TabIndicator::Down : fui::TabIndicator::Up;
}

int LibraryListActivity::bookRowCount() const {
  if (inSeriesFolder) return static_cast<int>(seriesChapters.size());
  if (useGroupedTopView()) return static_cast<int>(topEntries.size());
  if (!query.empty()) return static_cast<int>(filteredCount);
  if (favoritesOnly()) return pinnedCount();
  if (openedOnly()) return pinnedTotal;
  const int pinned = pinnedCount();
  return static_cast<int>(index.bookCount()) + (pinned > 0 ? pinned - overlapCount : 0);
}

int LibraryListActivity::listCount() const { return groupsCollapsed ? static_cast<int>(groupCount) : bookRowCount(); }

int LibraryListActivity::rowFor(const int entry) const {
  if (!query.empty()) {
    if (entry < 0 || entry >= static_cast<int>(filteredCount) || !filtered) return 0;
    return filtered[entry];
  }
  const int pinned = pinnedCount();
  if (pinned == 0) return entry;
  int row = entry - pinned;
  for (int i = 0; i < overlapCount; i++) {
    if (overlapRows[i] <= row) row++;
  }
  return row;
}

bool LibraryListActivity::groupable() const {
  return !inSeriesFolder && !degraded && !isRecentSort(sortOrder) && bookRowCount() > 0;
}

uint32_t LibraryListActivity::titleInitialFor(const int entry) {
  if (useGroupedTopView()) {
    if (entry < 0 || entry >= static_cast<int>(topEntries.size())) return 0;
    const auto& te = topEntries[static_cast<size_t>(entry)];
    if (te.kind == TopEntry::Kind::SeriesFolder && te.ref < seriesFolders.size()) {
      return library::foldedGroupInitial(library::fold(seriesFolders[te.ref].seriesName));
    }
    if (te.kind == TopEntry::Kind::StoreBook) {
      const RecentBook* book = storeBook(te.ref);
      return book ? library::foldedGroupInitial(library::fold(book->title)) : 0;
    }
    library::ClixRecord record{};
    if (!index.readRecord(te.ref, record)) return 0;
    return library::foldedGroupInitial(std::string_view(record.fold, record.foldLen));
  }
  const uint16_t ordinal = index.ordinalForRow(sortOrder, static_cast<uint16_t>(rowFor(entry)));
  library::ClixRecord record{};
  if (ordinal == 0xFFFF || !index.readRecord(ordinal, record)) return 0;
  return library::foldedGroupInitial(std::string_view(record.fold, record.foldLen));
}

bool LibraryListActivity::buildGroupStarts() {
  const int count = bookRowCount();
  if (count <= 0) return false;
  if (groupCapacity < count) {
    auto starts = makeUniqueNoThrow<uint16_t[]>(static_cast<size_t>(count));
    if (!starts) {
      LOG_ERR("LIB", "cannot allocate %u-byte group map", static_cast<unsigned>(count * sizeof(uint16_t)));
      return false;
    }
    groupStarts = std::move(starts);
    groupCapacity = static_cast<uint16_t>(count);
  }

  groupCount = 0;
  uint32_t previousInitial = 0;
  std::string previousAuthor;
  std::string title;
  std::string author;
  previousAuthor.reserve(128);
  title.reserve(128);
  author.reserve(128);
  for (int entry = 0; entry < count; entry++) {
    bool startsGroup = entry == 0;
    if (isAuthorSort(sortOrder)) {
      rowTextFor(entry, title, author);
      startsGroup = startsGroup || author != previousAuthor;
      previousAuthor = author;
    } else {
      const uint32_t initial = titleInitialFor(entry);
      startsGroup = startsGroup || initial != previousInitial;
      previousInitial = initial;
    }
    if (startsGroup) groupStarts[groupCount++] = static_cast<uint16_t>(entry);
  }
  LOG_DBG("LIB", "group map: %u groups, %u bytes", static_cast<unsigned>(groupCount),
          static_cast<unsigned>(groupCapacity * sizeof(uint16_t)));
  return groupCount > 0;
}

int LibraryListActivity::groupForBook(const int bookEntry) const {
  int group = 0;
  while (group + 1 < groupCount && groupStarts[group + 1] <= bookEntry) group++;
  return group;
}

bool LibraryListActivity::collapseGroups(const int bookEntry) {
  {
    RenderLock lock(*this);
    if (!groupable() || !buildGroupStarts()) return false;
    expandedNav = activeNav();
    groupsCollapsed = true;
    auto& nav = activeNav();
    nav.reset(groupForBook(bookEntry) + 1);
  }
  requestUpdate();
  return true;
}

void LibraryListActivity::expandGroup(const int groupEntry) {
  {
    RenderLock lock(*this);
    if (!groupsCollapsed || groupEntry < 0 || groupEntry >= groupCount) return;
    const int bookEntry = groupStarts[groupEntry];
    groupsCollapsed = false;
    activeNav() = expandedNav;
    auto& nav = activeNav();
    nav.selected = bookEntry + 1;
    nav.top = bookEntry;
    nav.followOnBuild = true;
  }
  requestUpdate();
}

void LibraryListActivity::restoreExpandedList() {
  {
    RenderLock lock(*this);
    if (!groupsCollapsed) return;
    groupsCollapsed = false;
    activeNav() = expandedNav;
  }
  requestUpdate();
}

void LibraryListActivity::applyFilter() {
  groupsCollapsed = false;
  groupCount = 0;
  filtered.reset();
  filteredCount = 0;
  filterFailed = false;
  headerSearchTitle = query.empty() ? std::string() : "“" + query + "”";

  if (!seriesFolders.empty()) {
    rebuildTopEntries();
    filteredCount = static_cast<uint16_t>(std::min<size_t>(topEntries.size(), UINT16_MAX));
    return;
  }

  if (query.empty()) return;

  const std::string needle = library::fold(query);
  const int total = static_cast<int>(index.bookCount());
  if (total <= 0) return;

  auto matches = makeUniqueNoThrow<uint16_t[]>(static_cast<size_t>(total));
  if (!matches) {
    LOG_ERR("LIB", "cannot allocate %u-byte search result buffer", static_cast<unsigned>(total * sizeof(uint16_t)));
    filterFailed = true;
    return;
  }

  uint16_t matchCount = 0;
  std::string author;
  for (int row = 0; row < total; row++) {
    const uint16_t ordinal = index.ordinalForRow(sortOrder, static_cast<uint16_t>(row));
    library::ClixRecord record{};
    if (ordinal == 0xFFFF || !index.readRecord(ordinal, record)) continue;
    if (library::matchesQuery(std::string_view(record.fold, record.foldLen), needle)) {
      matches[matchCount++] = static_cast<uint16_t>(row);
      continue;
    }
    author.clear();
    if (index.readAuthor(record, author) && library::matchesQuery(library::fold(author), needle)) {
      matches[matchCount++] = static_cast<uint16_t>(row);
    }
  }
  filtered = std::move(matches);
  filteredCount = matchCount;
}

void LibraryListActivity::handleBackAction() {
  if (multiSelectMode) {
    exitMultiSelectMode();
    return;
  }
  if (inSeriesFolder) {
    closeSeriesFolder();
    return;
  }
  auto& nav = activeNav();
  if (!query.empty()) {
    {
      RenderLock lock(*this);
      query.clear();
      applyFilter();
      auto& nav = activeNav();
      nav.selected = degraded && listCount() > 0 ? 1 : 0;
      nav.top = 0;
    }
    requestUpdate();
  } else if (groupsCollapsed) {
    restoreExpandedList();
  } else if (!tabsFocused() && !degraded) {
    nav.selected = 0;
    requestUpdate();
  } else {
    onGoHome();
  }
}

void LibraryListActivity::searchActionTrampoline(const fui::ActionEvent&, void* user) {
  static_cast<LibraryListActivity*>(user)->openSearch();
}

void LibraryListActivity::backActionTrampoline(const fui::ActionEvent&, void* user) {
  static_cast<LibraryListActivity*>(user)->handleBackAction();
}

void LibraryListActivity::rebuildActionTrampoline(const fui::ActionEvent&, void* user) {
  static_cast<LibraryListActivity*>(user)->promptRebuildIndex();
}

bool LibraryListActivity::rowTextFor(const int entry, std::string& title, std::string& author, std::string* fileName,
                                     std::string* fullPath) {
  title.clear();
  author.clear();
  if (fileName) fileName->clear();
  if (fullPath) fullPath->clear();

  if (useGroupedTopView()) {
    if (entry < 0 || entry >= static_cast<int>(topEntries.size())) return false;
    const auto& te = topEntries[static_cast<size_t>(entry)];
    if (te.kind == TopEntry::Kind::SeriesFolder) {
      if (te.ref >= seriesFolders.size()) return false;
      const auto& s = seriesFolders[te.ref];
      title = s.seriesName;
      author = s.author;
      return true;
    }
    if (te.kind == TopEntry::Kind::StoreBook) {
      const RecentBook* book = storeBook(te.ref);
      if (!book) return false;
      title = book->title;
      author = book->author;
      if (fileName) *fileName = book->path;
      if (fullPath) *fullPath = book->path;
      return true;
    }
    library::ClixRecord record{};
    if (index.readRecord(te.ref, record)) {
      if (!index.readAuthor(record, author)) author.clear();
      if (!index.readTitle(record, title) || title.empty()) index.readName(record, title);
      if (fileName) index.readName(record, *fileName);
      if (fullPath) index.readPath(record, *fullPath);
    }
    if (title.empty()) title = tr(STR_LIBRARY_UNKNOWN_TITLE);
    return true;
  }

  if (entry < pinnedCount()) {
    const RecentBook* book = storeBook(entry);
    if (!book) return false;
    title = book->title;
    author = book->author;
    if (fileName) *fileName = book->path;
    if (fullPath) *fullPath = book->path;
    return true;
  }
  const uint16_t ordinal = index.ordinalForRow(sortOrder, static_cast<uint16_t>(rowFor(entry)));
  library::ClixRecord record{};
  if (ordinal != 0xFFFF && index.readRecord(ordinal, record)) {
    if (!index.readAuthor(record, author)) author.clear();
    if (!index.readTitle(record, title) || title.empty()) index.readName(record, title);
    if (fileName) index.readName(record, *fileName);
    if (fullPath) index.readPath(record, *fullPath);
  }
  if (title.empty()) title = tr(STR_LIBRARY_UNKNOWN_TITLE);
  return true;
}

bool LibraryListActivity::handleCustomInput() {
  if (optionPopup.handleInput(mappedInput, [this] { requestUpdate(); })) return true;

  if (lockNextConfirmRelease && mappedInput.wasReleased(MappedInputManager::Button::Confirm)) {
    lockNextConfirmRelease = false;
    return true;
  }
  if (lockNextBackRelease && mappedInput.wasReleased(MappedInputManager::Button::Back)) {
    lockNextBackRelease = false;
    return true;
  }

  return false;
}

bool LibraryListActivity::handleButtons() {
  const int count = listCount();

  if (multiSelectMode) {
    if (mappedInput.wasLongPressed(MappedInputManager::Button::Confirm, LONG_PRESS_MS)) {
      showMultiSelectActions();
      return true;
    }
    if (mappedInput.wasReleased(MappedInputManager::Button::Back)) {
      exitMultiSelectMode();
      return true;
    }
    if (mappedInput.wasReleased(MappedInputManager::Button::Confirm)) {
      if (count > 0) toggleEntrySelection(selectedEntry());
      return true;
    }
    return false;
  }

  if (mappedInput.wasLongPressed(MappedInputManager::Button::Confirm, LONG_PRESS_MS)) {
    if (inSeriesFolder) {
      if (count > 0) showSeriesChapterOptions(selectedEntry());
      return true;
    }
    if (tabsFocused()) {
      if (!degraded) toggleSortDirection();
    } else if (isSeriesFolderEntry(selectedEntry())) {
      uint16_t sIdx = 0;
      if (isSeriesFolderEntry(selectedEntry(), &sIdx)) showSeriesFolderOptions(sIdx);
    } else if (isRecentSort(sortOrder)) {
      showRecentBookOptions(selectedEntry());
    } else if (deleteEligible()) {
      if (count > 0) promptDeleteBook(selectedEntry());
    } else if (!groupsCollapsed && groupable()) {
      collapseGroups(selectedEntry());
    } else {
      activateIndex(selectedEntry());
    }
    return true;
  }

  if (mappedInput.wasReleased(MappedInputManager::Button::Back)) {
    handleBackAction();
    return true;
  }

  if (mappedInput.wasReleased(MappedInputManager::Button::Confirm)) {
    if (tabsFocused()) {
      stepTab(1);
      return true;
    }
    if (count > 0) activateIndex(selectedEntry());
    return true;
  }

  return false;
}

void LibraryListActivity::navigateButtons() {
  const int count = listCount();

  if (multiSelectMode) {
    if (count <= 0) return;
    if (!BoardConfig::hasHorizontalKeys()) {
      buttonNavigator.onNextPress([this, count] { moveRingTo(ringPos() >= count ? 1 : ringPos() + 1); });
      buttonNavigator.onPreviousPress([this, count] { moveRingTo(ringPos() <= 1 ? count : ringPos() - 1); });
      buttonNavigator.onNextContinuous([this, count] {
        moveRingTo(ButtonNavigator::nextPageIndex(selectedEntry(), count, activeNav().pageRows()) + 1);
      });
      buttonNavigator.onPreviousContinuous([this, count] {
        moveRingTo(ButtonNavigator::previousPageIndex(selectedEntry(), count, activeNav().pageRows()) + 1);
      });
      return;
    }
    const auto navUp = mappedInput.menuButton(MappedInputManager::Button::Up);
    const auto navDown = mappedInput.menuButton(MappedInputManager::Button::Down);
    const auto navLeft = mappedInput.menuButton(MappedInputManager::Button::Left);
    const auto navRight = mappedInput.menuButton(MappedInputManager::Button::Right);

    if (mappedInput.wasPressed(navRight)) {
      showMultiSelectActions();
      return;
    }
    if (mappedInput.wasPressed(navLeft)) {
      selectAllEntries();
      return;
    }
    buttonNavigator.onPress({navDown}, [this, count] { moveRingTo(ringPos() >= count ? 1 : ringPos() + 1); });
    buttonNavigator.onPress({navUp}, [this, count] { moveRingTo(ringPos() <= 1 ? count : ringPos() - 1); });
    buttonNavigator.onContinuous({navDown}, [this, count] {
      moveRingTo(ButtonNavigator::nextPageIndex(selectedEntry(), count, activeNav().pageRows()) + 1);
    });
    buttonNavigator.onContinuous({navUp}, [this, count] {
      moveRingTo(ButtonNavigator::previousPageIndex(selectedEntry(), count, activeNav().pageRows()) + 1);
    });
    return;
  }

  if (inSeriesFolder) {
    if (count <= 0) return;
    if (!BoardConfig::hasHorizontalKeys()) {
      buttonNavigator.onNextPress([this, count] { moveRingTo(ringPos() >= count ? 1 : ringPos() + 1); });
      buttonNavigator.onPreviousPress([this, count] { moveRingTo(ringPos() <= 1 ? count : ringPos() - 1); });
      buttonNavigator.onNextContinuous([this, count] {
        moveRingTo(ButtonNavigator::nextPageIndex(selectedEntry(), count, activeNav().pageRows()) + 1);
      });
      buttonNavigator.onPreviousContinuous([this, count] {
        moveRingTo(ButtonNavigator::previousPageIndex(selectedEntry(), count, activeNav().pageRows()) + 1);
      });
      return;
    }
    const auto navUp = mappedInput.menuButton(MappedInputManager::Button::Up);
    const auto navDown = mappedInput.menuButton(MappedInputManager::Button::Down);
    const auto navLeft = mappedInput.menuButton(MappedInputManager::Button::Left);
    const auto navRight = mappedInput.menuButton(MappedInputManager::Button::Right);

    if (mappedInput.wasPressed(navRight)) {
      moveRingTo(ButtonNavigator::nextPageIndex(selectedEntry(), count, activeNav().pageRows()) + 1);
      return;
    }
    if (mappedInput.wasPressed(navLeft)) {
      moveRingTo(ButtonNavigator::previousPageIndex(selectedEntry(), count, activeNav().pageRows()) + 1);
      return;
    }
    buttonNavigator.onPress({navDown}, [this, count] { moveRingTo(ringPos() >= count ? 1 : ringPos() + 1); });
    buttonNavigator.onPress({navUp}, [this, count] { moveRingTo(ringPos() <= 1 ? count : ringPos() - 1); });
    buttonNavigator.onContinuous({navDown}, [this, count] {
      moveRingTo(ButtonNavigator::nextPageIndex(selectedEntry(), count, activeNav().pageRows()) + 1);
    });
    buttonNavigator.onContinuous({navUp}, [this, count] {
      moveRingTo(ButtonNavigator::previousPageIndex(selectedEntry(), count, activeNav().pageRows()) + 1);
    });
    return;
  }

  if (degraded || !BoardConfig::hasHorizontalKeys()) {
    if (mappedInput.wasPressed(MappedInputManager::Button::NavNext) ||
        mappedInput.wasPressed(MappedInputManager::Button::NavPrevious)) {
      navigationStartedOnTabs = tabsFocused();
    }
    buttonNavigator.onNextPress([this, count] {
      if (count > 0) moveRingTo(ringPos() == count ? 1 : ringPos() + 1);
    });
    buttonNavigator.onPreviousPress([this, count] {
      if ((!navigationStartedOnTabs || degraded) && count > 0) {
        moveRingTo(ringPos() <= 1 ? count : ringPos() - 1);
      }
    });
    buttonNavigator.onPreviousRelease([this] {
      if (navigationStartedOnTabs && tabsFocused() && !degraded) openSearch();
    });
    buttonNavigator.onNextContinuous([this, count] {
      if (navigationStartedOnTabs) {
        activeNav().selected = 0;
        stepTab(1);
      } else if (count > 0) {
        moveRingTo(ButtonNavigator::nextPageIndex(selectedEntry(), count, activeNav().pageRows()) + 1);
      }
    });
    buttonNavigator.onPreviousContinuous([this, count] {
      if (navigationStartedOnTabs) {
        activeNav().selected = 0;
        stepTab(-1);
      } else if (count > 0) {
        moveRingTo(ButtonNavigator::previousPageIndex(selectedEntry(), count, activeNav().pageRows()) + 1);
      }
    });
    return;
  }

  const auto navUp = mappedInput.menuButton(MappedInputManager::Button::Up);
  const auto navDown = mappedInput.menuButton(MappedInputManager::Button::Down);
  const auto navLeft = mappedInput.menuButton(MappedInputManager::Button::Left);
  const auto navRight = mappedInput.menuButton(MappedInputManager::Button::Right);

  if (mappedInput.wasPressed(navRight)) {
    stepTab(1);
    return;
  }
  if (mappedInput.wasPressed(navLeft)) {
    stepTab(-1);
    return;
  }

  if (mappedInput.wasPressed(navDown) || mappedInput.wasPressed(navUp)) {
    navigationStartedOnTabs = tabsFocused();
  }
  buttonNavigator.onPress({navDown}, [this, count] {
    if (count > 0) moveRingTo(ringPos() == count ? 1 : ringPos() + 1);
  });
  buttonNavigator.onPress({navUp}, [this, count] {
    if (!navigationStartedOnTabs && count > 0) {
      moveRingTo(ringPos() <= 1 ? count : ringPos() - 1);
    }
  });
  buttonNavigator.onRelease({navUp}, [this] {
    if (navigationStartedOnTabs && tabsFocused()) openSearch();
  });
  buttonNavigator.onContinuous({navDown}, [this, count] {
    if (navigationStartedOnTabs) {
      activeNav().selected = 0;
      stepTab(1);
    } else if (count > 0) {
      moveRingTo(ButtonNavigator::nextPageIndex(selectedEntry(), count, activeNav().pageRows()) + 1);
    }
  });
  buttonNavigator.onContinuous({navUp}, [this, count] {
    if (navigationStartedOnTabs) {
      activeNav().selected = 0;
      stepTab(-1);
    } else if (count > 0) {
      moveRingTo(ButtonNavigator::previousPageIndex(selectedEntry(), count, activeNav().pageRows()) + 1);
    }
  });
}

void LibraryListActivity::buildRows(UiScreen& screen) {
  auto& nav = activeNav();
  const int count = listCount();
  const bool authorGrouped = !inSeriesFolder && isAuthorSort(sortOrder);
  const bool grouped = !inSeriesFolder && !isRecentSort(sortOrder);

  fui::ListProps props;
  props.count = static_cast<uint16_t>(count);
  props.action = ACTION_ROW;
  props.inputMask = fui::InputTouch | fui::InputLongPress;
  props.labelText = screen.theme().bodyText;
  props.labelText.maxLines = inSeriesFolder ? 1 : 2;
  props.rowGap = std::max<int16_t>(screen.theme().listRowGap, 6);
  props.headerUnderline = false;
  // Compact progress badges ("47%", "2/9") should not squeeze wrapped book titles.
  // Edge side-button clearance on X3 is handled by uiThemeTokens().
  props.balanceWrappedLabelWithValue = false;
  props.valueInset = 6;
  syncTabListViewport(screen, props);
  // Never draw a clipped trailing row touching the bottom position/hold-help bar (X3 L-28).
  props.partialTrailingRow = false;

  const size_t cap = static_cast<size_t>(nav.visibleRows > 0 ? nav.visibleRows : 1) + 1;
  if (winTitles.size() < cap) winTitles.resize(cap);
  if (winAuthors.size() < cap) winAuthors.resize(cap);
  if (winSubtitles.size() < cap) winSubtitles.resize(cap);
  if (winValues.size() < cap) winValues.resize(cap);
  if (!groupsCollapsed && !inSeriesFolder && winHeaders.size() < cap) winHeaders.resize(cap);
  winItems.clear();
  if (winItems.capacity() < cap) winItems.reserve(cap);

  int rows = 0;
  int headers = 0;
  uint32_t previousInitial = 0;
  std::string rowFile;
  std::string rowFullPath;
  rowFile.reserve(128);
  rowFullPath.reserve(160);
  const int windowStart = static_cast<int>(props.topIndex);

  for (int entry = windowStart; entry < count && rows < static_cast<int>(cap); entry++) {
    std::string& title = winTitles[static_cast<size_t>(rows)];
    std::string& author = winAuthors[static_cast<size_t>(rows)];
    std::string& subtitle = winSubtitles[static_cast<size_t>(rows)];
    std::string& value = winValues[static_cast<size_t>(rows)];
    subtitle.clear();
    value.clear();
    fui::ListItem item;

    if (inSeriesFolder) {
      const auto& ch = seriesChapters[static_cast<size_t>(entry)];
      rowFullPath = library::joinLibraryPath(activeSeriesFolderPath, ch.fileName);
      std::string bookTitle;
      if (!startsWithChPrefix(ch.fileName) && index.isOpen()) {
        library::ClixRecord rec{};
        if (index.readRecord(ch.ordinal, rec)) index.readTitle(rec, bookTitle);
      }
      title = library::formatSeriesChapterLabel(ch.fileName, bookTitle, activeSeriesName);
      if (multiSelectMode) {
        title.insert(0, isEntrySelected(entry) ? "[x] " : "[ ] ");
      }
      bool markedRead = ch.markedRead;
      const int pct = cachedBookProgress(rowFullPath, &markedRead);
      value = library::formatBookProgressValue(pct, markedRead || ch.markedRead);
      item.label = title.c_str();
      item.value = value.c_str();
      item.icon = listIconFor(UITheme::getFileIcon(ch.fileName), 32);
      item.actionValue = static_cast<int16_t>(entry);
      winItems.push_back(item);
      rows++;
      continue;
    }

    if (groupsCollapsed) {
      const int bookEntry = groupStarts[entry];
      if (authorGrouped) {
        rowTextFor(bookEntry, title, author);
        formatAuthorHeading(author, title);
      } else {
        formatInitialHeading(titleInitialFor(bookEntry), title);
      }
    } else {
      uint16_t sIdx = 0;
      const bool isSeries = isSeriesFolderEntry(entry, &sIdx);
      if (!rowTextFor(entry, title, author, &rowFile, &rowFullPath)) continue;

      uint32_t initial = 0;
      bool startsGroup = false;
      if (authorGrouped) {
        startsGroup = rows == 0 || author != winAuthors[static_cast<size_t>(rows - 1)];
      } else if (grouped) {
        initial = titleInitialFor(entry);
        startsGroup = rows == 0 || initial != previousInitial;
        previousInitial = initial;
      }
      if (startsGroup) {
        std::string& heading = winHeaders[static_cast<size_t>(headers++)];
        if (authorGrouped)
          formatAuthorHeading(author, heading);
        else
          formatInitialHeading(initial, heading);
        item.sectionHeading = heading.c_str();
      }

      if (isSeries) {
        const auto& s = seriesFolders[sIdx];
        subtitle =
            library::formatSeriesSubtitle(s.chapterCount, s.readCount, s.activeChapterLabel, s.activeChapterProgress);
        value = library::formatSeriesProgressValue(s.readCount, s.chapterCount);
        item.subtitle = subtitle.c_str();
        if (!value.empty()) item.value = value.c_str();
        item.icon = listIconFor(UIIcon::Folder, 32);
      } else {
        if (!authorGrouped && !author.empty()) item.subtitle = author.c_str();
        bool markedRead = false;
        const int pct = rowFullPath.empty() ? -1 : cachedBookProgress(rowFullPath, &markedRead);
        value = library::formatBookProgressValue(pct, markedRead);
        item.value = value.c_str();
        if (!rowFile.empty()) item.icon = listIconFor(UITheme::getFileIcon(rowFile), 32);
        if (multiSelectMode) {
          title.insert(0, isEntrySelected(entry) ? "[x] " : "[ ] ");
        }
      }
    }

    item.label = title.c_str();
    item.actionValue = static_cast<int16_t>(entry);
    winItems.push_back(item);
    rows++;
  }

  props.items = winItems.data();
  props.itemsWindowFirst = static_cast<uint16_t>(windowStart);
  props.itemsWindowCount = static_cast<uint16_t>(winItems.size());
#if FREEINK_CAP_TOUCH
  configureSwipeDelete(screen, props);
#endif
  screen.list(props);
}

void LibraryListActivity::formatInitialHeading(uint32_t initial, std::string& out) {
  out.clear();
  if (initial == 0) {
    out.push_back('#');
    return;
  }
  if (initial >= 'a' && initial <= 'z') initial -= 'a' - 'A';
  utf8AppendCodepoint(initial, out);
}

void LibraryListActivity::formatAuthorHeading(const std::string& author, std::string& out) const {
  out = author.empty() ? std::string(tr(STR_LIBRARY_UNKNOWN_AUTHOR)) : author;
  if (author.empty()) return;
  const size_t lastSpace = out.find_last_of(' ');
  if (lastSpace != std::string::npos && lastSpace + 1 < out.size()) {
    out = out.substr(lastSpace + 1) + ", " + out.substr(0, lastSpace);
  }
}

void LibraryListActivity::buildHeader(UiScreen& screen) {
  const auto& metrics = UITheme::getInstance().getMetrics();
  const auto& theme = screen.theme();
  fui::HeaderProps header;
  header.title = headerTitle();
  header.titleText = theme.titleText;
  header.titleText.align = theme.headerTitleAlign;
  header.sidePadding = theme.headerSidePadding;
  header.minTouchSize = theme.minTouchSize;
  header.styles = theme.popup;
  if (header.styles.normal.border.kind == fui::PaintKind::None && theme.headerUnderline > 0) {
    header.styles.normal.border = fui::Paint::solid(fui::Color::Black);
    header.styles.normal.borderWidth = theme.headerUnderline;
  }
  header.trailingStyles = fui::plainStyles(fui::Paint::solid(fui::Color::Black));
  header.borderEdges = fui::EdgeBottom;
  GUI.applyHeaderStatus(renderer, header);
  if (mappedInput.hasTouch()) {
    header.leadingIcon = fui::bitmapFromIcon(icon_header_back_32);
    header.leadingAction = ACTION_BACK;
  }
  if (!degraded && !inSeriesFolder && !multiSelectMode) {
    header.trailingIcon = fui::bitmapFromIcon(icon_search_32);
    header.trailingAction = ACTION_SEARCH;
    if (mappedInput.hasTouch()) {
      header.trailingAdjacentIcon = fui::bitmapFromIcon(icon_refresh_cw_32);
      header.trailingAdjacentAction = ACTION_REBUILD;
    }
  }
  const auto frameRect = screen.frame().screen();
  const fui::Rect band = BaseTheme::headerBand(renderer,
                                               fui::Rect{frameRect.x, static_cast<int16_t>(metrics.topPadding),
                                                         frameRect.width, static_cast<int16_t>(metrics.headerHeight)},
                                               header);
  fui::header(screen.frame(), band, header);
}

void LibraryListActivity::buildScreen(UiScreen& screen) {
  const auto& metrics = UITheme::getInstance().getMetrics();
  constexpr int READOUT_GAP = 4;
  const int16_t readoutReserved = static_cast<int16_t>(renderer.getLineHeight(SMALL_FONT_ID) + READOUT_GAP);
  const Rect area = UITheme::getContentArea(renderer);
  const auto bottomInset = static_cast<int16_t>(renderer.getScreenHeight() - area.y - area.height);
  buildHeader(screen);
  screen.setContentMarginFromScreen(
      fui::Insets{static_cast<int16_t>(metrics.topPadding + metrics.headerHeight), 0,
                  static_cast<int16_t>(bottomInset + metrics.buttonHintsHeight + readoutReserved), 0});

  if (!degraded && !inSeriesFolder && !multiSelectMode) buildTabBar(screen);
  if (bookRowCount() == 0) {
    const char* message = tr(STR_LIBRARY_NO_RESULTS);
    if (filterFailed) {
      message = tr(STR_LIBRARY_SEARCH_UNAVAILABLE);
    } else if (favoritesOnly()) {
      message = tr(STR_LIBRARY_NO_FAVORITES);
    } else if (openedOnly() && index.bookCount() > 0) {
      message = tr(STR_LIBRARY_NO_OPENED);
    } else if (query.empty()) {
      message = tr(STR_LIBRARY_EMPTY);
    }
    screen.centeredText(message);
    return;
  }
  buildRows(screen);
}

void LibraryListActivity::drawPositionReadout() const {
  const int count = listCount();
  if (count <= 0) return;

  char buf[32];
  if (inSeriesFolder) {
    snprintf(buf, sizeof(buf), "%d/%d ch", selectedEntry() + 1, count);
  } else {
    const char* positionFormat = groupsCollapsed ? tr(STR_LIBRARY_GROUP_POSITION) : tr(STR_LIBRARY_POSITION);
    snprintf(buf, sizeof(buf), positionFormat, selectedEntry() + 1, count);
  }
  const auto& metrics = UITheme::getInstance().getMetrics();
  const int width = renderer.getTextWidth(SMALL_FONT_ID, buf);
  const Rect area = UITheme::getContentArea(renderer);
  const int right = std::max(renderer.getScreenWidth() - area.x - area.width, bottomCornerClearance());
  const int x = renderer.getScreenWidth() - right - width - SIDE_PADDING;
  const int y = area.y + area.height - metrics.buttonHintsHeight - renderer.getLineHeight(SMALL_FONT_ID);
  renderer.drawText(SMALL_FONT_ID, x, y, buf, true);
}

const char* LibraryListActivity::headerTitle() const {
  if (multiSelectMode && !multiSelectHeaderTitle.empty()) return multiSelectHeaderTitle.c_str();
  if (inSeriesFolder && !activeSeriesName.empty()) return activeSeriesName.c_str();
  if (!headerSearchTitle.empty()) return headerSearchTitle.c_str();
  return degraded ? tr(STR_LIBRARY_TITLE_UNSORTED) : tr(STR_LIBRARY);
}

void LibraryListActivity::drawHoldHelp() const {
  if (mappedInput.hasTouch() || groupsCollapsed) return;
  const char* help = nullptr;
  if (multiSelectMode)
    help = tr(STR_LIBRARY_HOLD_OPTIONS);
  else if (inSeriesFolder && listCount() > 0)
    help = tr(STR_LIBRARY_HOLD_OPTIONS);
  else if (tabsFocused() && !degraded)
    help = tr(STR_LIBRARY_HOLD_SORT);
  else if (!tabsFocused() && listCount() > 0 && (isRecentSort(sortOrder) || isSeriesFolderEntry(selectedEntry())))
    help = tr(STR_LIBRARY_HOLD_OPTIONS);
  else if (!tabsFocused() && deleteEligible() && listCount() > 0)
    help = tr(STR_HOLD_OPEN_TO_DELETE);
  else if (!tabsFocused() && groupable())
    help = tr(STR_LIBRARY_HOLD_GROUPS);
  if (!help) return;

  const auto& metrics = UITheme::getInstance().getMetrics();
  const int lineHeight = renderer.getLineHeight(SMALL_FONT_ID);
  const Rect area = UITheme::getContentArea(renderer);
  const int left = std::max(area.x, bottomCornerClearance());
  const int y = area.y + area.height - metrics.buttonHintsHeight - lineHeight;
  GUI.drawHelpText(renderer,
                   Rect{left + SIDE_PADDING, y, renderer.getScreenWidth() / 2 - left - SIDE_PADDING, lineHeight}, help);
}

void LibraryListActivity::render(RenderLock&& lock) {
  if (optionPopup.processRender(renderer, mappedInput)) return;
  UiTabListActivity::render(std::move(lock));
}

void LibraryListActivity::drawFooter() {
  drawPositionReadout();
  drawHoldHelp();

  if (multiSelectMode) {
    if (degraded || !BoardConfig::hasHorizontalKeys()) {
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

  const bool backGoesHome = !inSeriesFolder && tabsFocused() && !groupsCollapsed && query.empty();
  const char* backLabel = backGoesHome ? tr(STR_HOME) : tr(STR_BACK);
  const char* confirmLabel = groupsCollapsed ? tr(STR_SELECT) : tr(STR_OPEN);
  const bool canSearch = !inSeriesFolder && tabsFocused() && !degraded;
  if (degraded || !BoardConfig::hasHorizontalKeys()) {
    const auto labels = mappedInput.mapLabels(backLabel, tabsFocused() ? tr(STR_TOGGLE) : confirmLabel,
                                              canSearch ? tr(STR_SEARCH) : tr(STR_DIR_UP), tr(STR_DIR_DOWN));
    GUI.drawButtonHints(renderer, labels.btn1, labels.btn2, labels.btn3, labels.btn4);
    return;
  }

  const bool sideHoriz = mappedInput.usesHorizontalSideButtonsInMenus();
  const auto hints = mappedInput.mapMenuHints(backLabel, tabsFocused() ? tr(STR_TOGGLE) : confirmLabel,
                                              canSearch ? tr(STR_SEARCH) : (sideHoriz ? tr(STR_DIR_UP) : "^"),
                                              sideHoriz ? tr(STR_DIR_DOWN) : "v",
                                              sideHoriz ? "<" : tr(STR_DIR_LEFT), sideHoriz ? ">" : tr(STR_DIR_RIGHT));
  GUI.drawButtonHints(renderer, hints.front.btn1, hints.front.btn2, hints.front.btn3, hints.front.btn4);
  GUI.drawSideButtonHints(renderer, hints.sideTop, hints.sideBottom);
}
