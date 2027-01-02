#pragma once

#include <atomic>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "activities/Activity.h"
#include "util/ButtonNavigator.h"

namespace apps {

// Built-in CrossDeck Tool (Apps -> Tools -> FileReader): fast all-format
// document, comic/manga, and image hub over the SD card with 5 filter tabs
// (All | Books | Manga | Docs | Images) and root quick-jump shortcuts.
class FileReaderActivity final : public Activity {
 public:
  FileReaderActivity(GfxRenderer& renderer, MappedInputManager& mappedInput)
      : Activity("FileReader", renderer, mappedInput) {}
  ~FileReaderActivity() override = default;

  void onEnter() override;
  void onExit() override;
  void loop() override;
  void render(RenderLock&& lock) override;

 private:
  static constexpr int kTabCount = 5;  // All, Books, Manga, Docs, Images
  static constexpr size_t kMaxEntriesPerFolder = 256;
  static constexpr size_t kMaxEntryStringBytes = 20 * 1024;

  enum class FilterTab : uint8_t {
    All = 0,
    Books = 1,
    Manga = 2,
    Docs = 3,
    Images = 4,
  };

  struct Entry {
    std::string name;
    std::string fullPath;
    uint32_t sizeBytes = 0;
    bool isDir = false;
    bool isShortcut = false;
  };

  struct HistoryFrame {
    std::string path;
    int selectedIdx = 0;
  };

  std::string currentPath = "/";
  FilterTab activeTab = FilterTab::All;
  std::vector<Entry> allEntries;
  std::vector<uint16_t> filteredIndices;
  std::vector<HistoryFrame> navHistory;
  bool listingTruncated = false;

  int selectedIdx = 0;
  int topIdx = 0;
  ButtonNavigator buttonNavigator;
  bool lockNextConfirmRelease = false;
  bool lockNextBackRelease = false;

  // Layout geometry published by render() and read by touch/paging input on loop().
  mutable std::atomic<int> tabBandTop{0};
  mutable std::atomic<int> tabBandBottom{0};
  mutable std::atomic<int> listTopY{0};
  mutable std::atomic<int> listRowH{38};
  mutable std::atomic<int> visibleRows{1};

  static const char* tabLabel(FilterTab tab);
  static bool matchesTab(const Entry& entry, FilterTab tab);
  static const char* formatBadge(std::string_view fileName);

  void scanDirectory(const std::string& dirPath, int restoreSelection = 0);
  void rebuildFilteredLocked(int desiredSelection = 0);
  void switchTab(int delta);
  void setTab(FilterTab next);
  void moveSelection(int nextIdx);
  void activateSelected();
  void navigateUpOrExit();
};

}  // namespace apps
