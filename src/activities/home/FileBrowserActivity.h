#pragma once

#include <memory>
#include <string>
#include <vector>

#include "activities/UiListActivity.h"
#include "components/OptionPopup.h"

class FileBrowserActivity final : public UiListActivity {
 public:
  // Books = standard reader browser; PickFirmware = filter to .bin only and return path via ActivityResult.
  enum class Mode { Books, PickFirmware };

 private:
  // File actions. The hold menu lists only the actions that apply to the
  // selected entry, so its rows map back through this id.
  enum class EntryAction : uint8_t {
    Open,
    Sort,
    SelectMultiple,
    DeleteKeepStats,
    Delete,
    Rename,
    Move,
    Favorite,
    SleepImage
  };
  static constexpr int MAX_ENTRY_ACTIONS = 9;
  bool removeDirFile(const std::string& fullPath);
  void countFolderEntries(const std::string& fullPath, size_t& totalItems, size_t& hiddenItems, bool& capped) const;
  void showFailurePopup(const char* message, bool reloadList = false);
  void showEntryActions();
  void showSortMenu();
  void runEntryAction(EntryAction action);
  void startRename();
  void renameSelectedFile(const std::string& oldPath, const std::string& oldEntry, const std::string& newStem,
                          const std::string& extension);
  void deleteSelected(bool keepStats = false);
  void showBookDeleteChoice(int index);
  // Multi-select mode (files only; directories are skipped).
  bool isIndexSelectable(int index) const;
  bool isIndexSelected(int index) const;
  void enterMultiSelectMode(int initialIndex = -1);
  void exitMultiSelectMode();
  void toggleIndexSelection(int index);
  void selectAllFiles();
  void showMultiSelectActions();
  void confirmBatchDelete(bool keepStats);
  // Picks a folder (FolderPickerActivity) and moves the selected file there,
  // carrying its caches, progress, bookmarks, and clippings like Rename does.
  void startMove();
  void moveSelectedFile(const std::string& oldPath, const std::string& destinationDirectory);
  // Stars or unstars the selected book in FavoriteBooksStore and says which.
  void toggleFavoriteSelected();
  // Converts the selected JPEG/PNG (or copies a BMP) to /sleep.bmp after a confirmation.
  void startSetSleepImage();
  void installSleepImage(const std::string& fullPath);
  // basepath + "/" + entry, for the selected row.
  std::string selectedPath() const;

  Mode mode = Mode::Books;

  // Files state
  std::string basepath = "/";
  std::vector<std::string> files;
  size_t totalMatchingEntries = 0;
  bool listingTruncated = false;
  std::unique_ptr<char[]> fileNameBuffer;
  OptionPopup optionPopup;
  bool multiSelectMode = false;
  std::vector<uint16_t> selectedIndices;

  // Pull-based rows: the SDK list resolves each drawn row on demand through
  // provideRow() (fui::ListProps::rowProvider), so the only per-file
  // residency is `files` itself — no full-length rowNames/rowExtensions/
  // rowItems arrays (a 1000-file folder used to pin ~100KB of vectors plus a
  // heap copy of every display name, which aborted under -fno-exceptions
  // when the contiguous blocks no longer fit). The label/value strings for
  // the row being laid out live in these scratch buffers; the provider
  // contract only needs them valid until the next provideRow() call.
  static constexpr size_t ROW_NAME_BUF_SIZE = 776;  // MAX_FAT_UTF8_NAME_BUF (768) + "[]" + terminator slack
  char rowNameBuf[ROW_NAME_BUF_SIZE]{};
  char rowExtBuf[16]{};
  static void provideRow(void* ctx, uint16_t index, freeink::ui::ListItem& item);

  // CJK fallback glyphs are prewarmed for a bounded window of rows around the
  // viewport (one SD pass per list page, like the reader TOC) instead of the
  // whole folder. -1 = nothing prewarmed; reset by loadFiles().
  static constexpr int PREWARM_WINDOW = 24;
  int prewarmedStart = -1;
  void prewarmRowGlyphs(int start);

  int listCount() const override { return static_cast<int>(files.size()); }
  void buildScreen(UiScreen& screen) override;
  void activateIndex(int index) override;
  void onRowLongPress(int index) override;
#if FREEINK_CAP_TOUCH
  bool canSwipeDelete(int index) const override {
    return mode == Mode::Books && !multiSelectMode && index >= 0 && index < listCount();
  }
  void swipeDelete(int index) override;
#endif
  // Long-press BACK goes to root; short Back goes up a directory (home/cancel at
  // root), and Confirm activates on release while a hold opens file actions.
  bool handleCustomInput() override;
  bool handleButtons() override;
  void navigateButtons() override;
  // Header shows the current folder name (battery indicator via GUI.drawHeader);
  // footer labels depend on path depth and picker mode.
  void drawChrome() override;
  void drawFooter() override;
  void activateSelected();

  // Data loading
  void loadFiles();
  size_t findEntry(const std::string& name) const;

 public:
  explicit FileBrowserActivity(GfxRenderer& renderer, MappedInputManager& mappedInput, std::string initialPath = "/",
                               Mode mode = Mode::Books);
  void onEnter() override;
  void onExit() override;
  void render(RenderLock&& lock) override;
};
