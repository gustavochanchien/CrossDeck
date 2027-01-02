#pragma once

#include <LibraryIndexFile.h>

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "RecentBooksStore.h"
#include "activities/UiTabListActivity.h"
#include "components/OptionPopup.h"
#include "util/NekoReadStore.h"

// One Library screen: every indexed book on the card shown by recency, title,
// or author, plus a Favorites tab of starred books (FavoriteBooksStore). The
// Recent shelf orders by file modification time (when a book landed on the
// card) and pins the recently OPENED books from RecentBooksStore on top, so
// active reads and fresh arrivals share one list.
//
// Multi-chapter manga series stored under /Manga/<Series>/ collapse into a
// single Series Folder row at the top level (so downloading 50 chapters does
// not flood the shelf), and opening a series folder lists its chapters in
// natural chapter order with automatic selection of the active/next chapter.
// Every book row displays its saved reading progress in the trailing slot.
class LibraryListActivity final : public UiTabListActivity {
 public:
  LibraryListActivity(GfxRenderer& renderer, MappedInputManager& mappedInput);

  void onEnter() override;
  void onExit() override;

 protected:
  // --- UiListActivity / UiTabListActivity contract ---------------------------
  int listCount() const override;
  void buildScreen(UiScreen& screen) override;
  void activateIndex(int index) override;
  void onRowLongPress(int index) override;
#if FREEINK_CAP_TOUCH
  bool canSwipeDelete(int index) const override;
  void swipeDelete(int index) override;
#endif
  int tabCount() const override;
  int activeTab() const override;
  const char* tabLabel(int index) const override;
  freeink::ui::TabIndicator tabIndicator(int index) const override;
  void onTabAction(int index) override;
  void stepTab(int direction) override;
  bool handleCustomInput() override;
  bool handleButtons() override;
  void navigateButtons() override;
  // The FreeInkUI header owns both the title and search touch target.
  void drawChrome() override {}
  void drawFooter() override;
  // OptionPopup is a self-contained modal: it owns rendering (and the button
  // hints) whenever it is up.
  void render(RenderLock&& lock) override;

 private:
  struct SeriesFolderInfo {
    uint16_t folderId = 0;
    uint16_t chapterCount = 0;
    uint16_t readCount = 0;
    std::string folderPath;
    std::string seriesName;
    std::string author;
    std::string activeChapterPath;
    std::string activeChapterLabel;
    int8_t activeChapterProgress = -1;
  };

  struct TopEntry {
    enum class Kind : uint8_t { StoreBook, IndexBook, SeriesFolder };
    Kind kind = Kind::IndexBook;
    uint16_t ref = 0;
  };

  struct SeriesChapterEntry {
    uint16_t ordinal = 0;
    std::string fileName;
    bool markedRead = false;
  };

  struct ProgressCacheEntry {
    uint64_t pathHash = 0;
    int8_t percent = -2;  // -2 = unused, -1 = no saved progress, 0..100 = percent
  };
  static constexpr size_t PROGRESS_CACHE_SIZE = 48;

  // The screen's own actions, after the base's ACTION_ROW / ACTION_TAB.
  static constexpr freeink::ui::ActionId ACTION_SEARCH = ACTION_TAB_USER;
  static constexpr freeink::ui::ActionId ACTION_REBUILD = ACTION_SEARCH + 1;
  static constexpr freeink::ui::ActionId ACTION_BACK = ACTION_REBUILD + 1;

  // Walk the card and write a fresh index.
  bool rebuildIndex();

  // Input
  void openSelectedBook();
  void openSearch();
  // Shared tail of row activation and the options menu's Open entry.
  void openBookByPath(const std::string& path);
  void openSeriesFolder(uint16_t seriesIdx);
  void closeSeriesFolder();
  void continueSeries(uint16_t seriesIdx);
  void promptRebuildIndex();
  void resetAfterRebuild();
  // Long-press menus for standalone Recent rows, series folders, and chapters.
  void showRecentBookOptions(int entry);
  void showSeriesFolderOptions(uint16_t seriesIdx);
  void showSeriesChapterOptions(int entry);
  void promptRemoveRecentBook(const std::string& path, const std::string& title);
  void toggleFavorite(const std::string& path, const std::string& title, const std::string& author);
  // Long-press delete owns the gesture where grouping does not apply: the
  // Recent sort, degraded lists, and any active search result.
  bool deleteEligible() const;
  // Resolves the row's path, title, and author; false for non-book rows.
  bool resolveEntryBookInfo(int entry, std::string& path, std::string& title, std::string& author);
  // Resolves the row's path and title, then offers Delete & Keep Stats vs Delete.
  void promptDeleteBook(int entry);
  void showDeleteChoicePopup(int entry, const std::string& path, const std::string& title, const std::string& author);
  void promptDeleteBookByPath(const std::string& path, const std::string& title, const std::string& author = {},
                              bool keepStats = false);
  // Multi-select mode
  bool isEntrySelectable(int entry) const;
  bool isEntrySelected(int entry) const;
  void enterMultiSelectMode(int initialEntry = -1);
  void exitMultiSelectMode();
  void toggleEntrySelection(int entry);
  void selectAllEntries();
  void updateMultiSelectHeader();
  void showMultiSelectActions();
  void confirmBatchDelete(bool keepStats);
  void batchSetReadStatus(bool markRead);
  bool collapseGroups(int bookEntry);
  void expandGroup(int groupEntry);
  void restoreExpandedList();
  void selectTab(int index, bool toggleIfActive);
  void toggleSortDirection();
  // Sub-screens act on button press, so a button still held when we resume must
  // not also act here. Records what to swallow on the next release.
  void swallowHeldReleases();
  // Staged back-out shared by Button::Back and the header back arrow.
  void handleBackAction();
  static void searchActionTrampoline(const freeink::ui::ActionEvent& event, void* user);
  static void rebuildActionTrampoline(const freeink::ui::ActionEvent& event, void* user);
  static void backActionTrampoline(const freeink::ui::ActionEvent& event, void* user);

  // Data
  bool useGroupedTopView() const { return !inSeriesFolder && !seriesFolders.empty(); }
  bool isSeriesFolderEntry(int entry, uint16_t* outSeriesIdx = nullptr) const;
  void buildSeriesFolders();
  void rebuildTopEntries();
  bool reloadActiveSeriesFolder(bool autoSelectContinue);
  void clearProgressCache();
  int cachedBookProgress(const std::string& path, bool* outMarkedRead = nullptr);
  void applyFilter();
  int bookRowCount() const;
  int rowFor(int entry) const;
  // fileName, when asked for, is the on-card name the row's icon derives from
  // (the display title may come from metadata and carry no extension).
  bool rowTextFor(int entry, std::string& title, std::string& author, std::string* fileName = nullptr,
                  std::string* fullPath = nullptr);
  uint32_t titleInitialFor(int entry);
  bool buildGroupStarts();
  int groupForBook(int bookEntry) const;
  bool groupable() const;

  // Screen building
  void buildHeader(UiScreen& screen);
  // Materializes ListItems and their strings for the visible window only.
  void buildRows(UiScreen& screen);
  static void formatInitialHeading(uint32_t initial, std::string& out);
  void formatAuthorHeading(const std::string& author, std::string& out) const;
  void drawPositionReadout() const;
  void drawHoldHelp() const;
  const char* headerTitle() const override;

  // Ring 0 is the strip; the selected BOOK is ring - 1, with the strip keeping
  // row 0 as the working selection exactly as the pre-ring code did.
  int selectedEntry() const;
  bool tabsFocused() const { return !degraded && !inSeriesFolder && !multiSelectMode && ringPos() == 0; }

  // --- pinned recently-opened overlay ---------------------------------------
  int pinnedCount() const;
  bool openedOnly() const;
  // Favorites tab without a search: rows are FavoriteBooksStore entries only.
  bool favoritesOnly() const;
  const RecentBook* storeBook(int entry) const;
  void resolvePinned();
  void refreshOverlap();

  library::LibraryIndexFile index;
  neko::NekoReadStore readStore;
  int activeTabIndex = 0;
  library::SortOrder sortOrder = library::SortOrder::RecentDesc;
  // One bit per tab; Recent and Favorites (tab 3) start descending (newest first).
  uint8_t descendingTabs = (1u << 0) | (1u << 3);
  bool degraded = false;

  // Multi-chapter manga series grouping state.
  std::vector<SeriesFolderInfo> seriesFolders;
  std::vector<uint16_t> folderIdToSeries;
  std::vector<TopEntry> topEntries;
  bool inSeriesFolder = false;
  std::string activeSeriesFolderPath;
  std::string activeSeriesName;
  std::vector<SeriesChapterEntry> seriesChapters;
  freeink::ui::ListNav savedTopNav;

  // Small fixed-size progress cache so scrolling doesn't re-read progress.bin.
  ProgressCacheEntry progressCache[PROGRESS_CACHE_SIZE] = {};
  size_t progressCacheNext = 0;

  // Search state
  std::string query;
  std::string headerSearchTitle;
  std::unique_ptr<uint16_t[]> filtered;
  uint16_t filteredCount = 0;
  bool filterFailed = false;

  // Group collapse state
  std::unique_ptr<uint16_t[]> groupStarts;
  uint16_t groupCapacity = 0;
  uint16_t groupCount = 0;
  bool groupsCollapsed = false;
  freeink::ui::ListNav expandedNav;

  // Visible-window row storage, reused across renders (buildRows). Bounded by
  // the densest page, never by the library.
  std::vector<freeink::ui::ListItem> winItems;
  std::vector<std::string> winTitles;
  std::vector<std::string> winAuthors;
  std::vector<std::string> winSubtitles;
  std::vector<std::string> winValues;
  std::vector<std::string> winHeaders;

  // Pinned overlay state
  uint16_t pinnedAscRows[RecentBooksStore::MAX_RECENT_BOOKS] = {};
  uint16_t overlapRows[RecentBooksStore::MAX_RECENT_BOOKS] = {};
  uint8_t pinnedTotal = 0;
  uint8_t overlapCount = 0;

  bool lockNextConfirmRelease = false;
  bool lockNextBackRelease = false;

  // Multi-select state (sorted unique entry indices into the current list).
  bool multiSelectMode = false;
  std::vector<uint16_t> selectedEntries;
  std::string multiSelectHeaderTitle;

  OptionPopup optionPopup;
};
