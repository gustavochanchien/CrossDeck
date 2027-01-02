#include "FileReaderActivity.h"

#include <BoardConfig.h>
#include <FsHelpers.h>
#include <GfxRenderer.h>
#include <HalStorage.h>
#include <I18n.h>
#include <Logging.h>
#include <Memory.h>

#include <algorithm>
#include <cstdio>
#include <cstring>

#include "CrossPointSettings.h"
#include "activities/RenderLock.h"
#include "apps/ListScrollHelper.h"
#include "components/UITheme.h"
#include "fontIds.h"
#include "util/CompactSort.h"
#include "util/FileBrowserSafety.h"

namespace apps {
namespace {

constexpr int kRowPadX = 10;
constexpr int kBadgePadX = 6;
constexpr int kBadgeH = 18;
constexpr int kScrollBarW = 4;

struct ShortcutSpec {
  const char* folderName;
  const char* fullPath;
};

constexpr ShortcutSpec kRootShortcuts[] = {
    {"Books", "/Books"},
    {"Manga", "/Manga"},
    {"photos", "/photos"},
};

bool isDirectoryOnSd(const char* path) {
  if (!Storage.exists(path)) return false;
  HalFile f = Storage.open(path);
  const bool isDir = f && f.isDirectory();
  if (f) f.close();
  return isDir;
}

void formatCompactSize(const uint32_t bytes, char* out, const size_t cap) {
  constexpr uint32_t kKiB = 1024u;
  constexpr uint32_t kMiB = 1024u * 1024u;
  if (bytes < kKiB) {
    snprintf(out, cap, "%u B", static_cast<unsigned>(bytes));
  } else if (bytes < kMiB) {
    const uint32_t kb = std::max<uint32_t>(1u, (bytes + (kKiB / 2u)) / kKiB);
    snprintf(out, cap, "%u KB", static_cast<unsigned>(kb));
  } else {
    const uint64_t tenths = (static_cast<uint64_t>(bytes) * 10u + (kMiB / 2u)) / kMiB;
    snprintf(out, cap, "%u.%u MB", static_cast<unsigned>(tenths / 10u), static_cast<unsigned>(tenths % 10u));
  }
}

bool isVisualImageFile(std::string_view name) {
  return FsHelpers::hasImageExtension(name) || FsHelpers::hasWebpExtension(name);
}

}  // namespace

const char* FileReaderActivity::tabLabel(const FilterTab tab) {
  switch (tab) {
    case FilterTab::All:
      return "All";
    case FilterTab::Books:
      return "Books";
    case FilterTab::Manga:
      return "Manga";
    case FilterTab::Docs:
      return "Docs";
    case FilterTab::Images:
      return "Images";
  }
  return "All";
}

bool FileReaderActivity::matchesTab(const Entry& entry, const FilterTab tab) {
  if (entry.isDir) return true;
  const std::string_view sv(entry.name);
  switch (tab) {
    case FilterTab::All:
      return FsHelpers::hasAnyFileReaderExtension(sv);
    case FilterTab::Books:
      return FsHelpers::hasEpubExtension(sv) || FsHelpers::hasFb2Extension(sv) || FsHelpers::hasPdfExtension(sv) ||
             FsHelpers::hasTxtExtension(sv) || FsHelpers::hasMarkdownExtension(sv);
    case FilterTab::Manga:
      return FsHelpers::hasXtcExtension(sv) || FsHelpers::hasCbzExtension(sv);
    case FilterTab::Docs:
      return FsHelpers::hasPdfExtension(sv) || FsHelpers::hasTxtExtension(sv) || FsHelpers::hasMarkdownExtension(sv) ||
             FsHelpers::hasPlainTextCodeExtension(sv);
    case FilterTab::Images:
      return isVisualImageFile(sv);
  }
  return false;
}

const char* FileReaderActivity::formatBadge(const std::string_view fileName) {
  if (FsHelpers::hasEpubExtension(fileName)) return "EPUB";
  if (FsHelpers::hasXtcExtension(fileName)) return "XTC";
  if (FsHelpers::hasCbzExtension(fileName)) return "CBZ";
  if (FsHelpers::hasPdfExtension(fileName)) return "PDF";
  if (FsHelpers::hasFb2Extension(fileName)) return "FB2";
  if (isVisualImageFile(fileName)) return "IMG";
  if (FsHelpers::hasTxtExtension(fileName) || FsHelpers::hasMarkdownExtension(fileName)) return "TXT";
  if (FsHelpers::hasPlainTextCodeExtension(fileName)) return "CODE";
  return "FILE";
}

void FileReaderActivity::onEnter() {
  Activity::onEnter();
  currentPath = "/";
  activeTab = FilterTab::All;
  navHistory.clear();
  lockNextConfirmRelease = mappedInput.isPressed(MappedInputManager::Button::Confirm);
  lockNextBackRelease = mappedInput.isPressed(MappedInputManager::Button::Back);
  scanDirectory(currentPath, 0);
  requestUpdate(true);
}

void FileReaderActivity::onExit() {
  // ActivityManager::exitActivity() already holds the non-recursive RenderLock
  // while calling onExit(); do not re-acquire RenderLock here.
  allEntries.clear();
  allEntries.shrink_to_fit();
  filteredIndices.clear();
  filteredIndices.shrink_to_fit();
  navHistory.clear();
  navHistory.shrink_to_fit();
  Activity::onExit();
}

void FileReaderActivity::scanDirectory(const std::string& dirPath, const int restoreSelection) {
  const std::string normDir = file_browser_safety::normalizePath(dirPath);

  std::vector<Entry> scanned;
  scanned.reserve(32);
  bool truncated = false;
  size_t bytesUsed = 0;

  // Quick jump shortcuts pinned at the top of root "/" when those folders exist.
  std::vector<const char*> pinnedRootNames;
  if (normDir == "/") {
    pinnedRootNames.reserve(sizeof(kRootShortcuts) / sizeof(kRootShortcuts[0]));
    for (const auto& sc : kRootShortcuts) {
      if (isDirectoryOnSd(sc.fullPath)) {
        Entry e;
        e.name = sc.fullPath;
        e.fullPath = sc.fullPath;
        e.isDir = true;
        e.isShortcut = true;
        bytesUsed += e.name.size() + e.fullPath.size() + 2;
        scanned.push_back(std::move(e));
        pinnedRootNames.push_back(sc.folderName);
      }
    }
  }

  HalFile dir = Storage.open(normDir.c_str());
  if (dir && dir.isDirectory()) {
    auto nameBuf = makeUniqueNoThrow<char[]>(file_browser_safety::MAX_FAT_UTF8_NAME_BUF);
    if (!nameBuf) {
      LOG_ERR("FR", "OOM allocating directory entry name buffer");
    } else {
      for (HalFile item = dir.openNextFile(); item; item = dir.openNextFile()) {
        nameBuf[0] = '\0';
        item.getName(nameBuf.get(), file_browser_safety::MAX_FAT_UTF8_NAME_BUF);
        const bool isDir = item.isDirectory();
        const uint32_t fileSize = isDir ? 0u : static_cast<uint32_t>(item.fileSize());
        item.close();

        if (!file_browser_safety::isValidDirEntryName(nameBuf.get())) continue;
        if (nameBuf[0] == '.') continue;
        if (std::strcmp(nameBuf.get(), "System Volume Information") == 0) continue;

        const std::string_view sv(nameBuf.get());
        if (isDir) {
          // Avoid duplicating root folders already surfaced in the quick-jump strip.
          bool duplicatedShortcut = false;
          for (const char* pinned : pinnedRootNames) {
            if (file_browser_safety::equalsIgnoreCase(sv, pinned)) {
              duplicatedShortcut = true;
              break;
            }
          }
          if (duplicatedShortcut) continue;
        } else if (!FsHelpers::hasAnyFileReaderExtension(sv)) {
          continue;
        }

        const std::string full = (normDir == "/") ? ("/" + std::string(sv)) : (normDir + "/" + std::string(sv));
        const size_t entryCost = sv.size() + full.size() + 2;
        if (scanned.size() >= kMaxEntriesPerFolder || bytesUsed + entryCost > kMaxEntryStringBytes) {
          truncated = true;
          break;
        }

        Entry e;
        e.name = std::string(sv);
        e.fullPath = std::move(full);
        e.sizeBytes = fileSize;
        e.isDir = isDir;
        e.isShortcut = false;
        bytesUsed += entryCost;
        scanned.push_back(std::move(e));
      }
    }
    dir.close();
  } else {
    if (dir) dir.close();
    LOG_ERR("FR", "Failed to open directory: %s", normDir.c_str());
  }

  // Sort non-shortcut entries: directories first, then natural name order.
  auto sortBegin = scanned.begin();
  while (sortBegin != scanned.end() && sortBegin->isShortcut) ++sortBegin;
  compact::sort(sortBegin, scanned.end(), [](const Entry& a, const Entry& b) {
    if (a.isDir != b.isDir) return a.isDir;
    return FsHelpers::naturalLess(a.name, b.name);
  });

  {
    RenderLock lock(*this);
    currentPath = normDir;
    allEntries = std::move(scanned);
    listingTruncated = truncated;
    rebuildFilteredLocked(restoreSelection);
  }
}

void FileReaderActivity::rebuildFilteredLocked(const int desiredSelection) {
  filteredIndices.clear();
  filteredIndices.reserve(allEntries.size());
  for (size_t i = 0; i < allEntries.size(); ++i) {
    if (matchesTab(allEntries[i], activeTab)) {
      filteredIndices.push_back(static_cast<uint16_t>(i));
    }
  }

  const int count = static_cast<int>(filteredIndices.size());
  if (count <= 0) {
    selectedIdx = 0;
    topIdx = 0;
    return;
  }
  selectedIdx = std::clamp(desiredSelection, 0, count - 1);
  const int rows = std::max(1, visibleRows.load(std::memory_order_relaxed));
  if (selectedIdx < topIdx) {
    topIdx = selectedIdx;
  } else if (selectedIdx >= topIdx + rows) {
    topIdx = selectedIdx - rows + 1;
  }
  topIdx = std::clamp(topIdx, 0, std::max(0, count - rows));
}

void FileReaderActivity::setTab(const FilterTab next) {
  if (next == activeTab) return;
  {
    RenderLock lock(*this);
    activeTab = next;
    topIdx = 0;
    rebuildFilteredLocked(0);
  }
  requestUpdate();
}

void FileReaderActivity::switchTab(const int delta) {
  const int cur = static_cast<int>(activeTab);
  const int next = ((cur + delta) % kTabCount + kTabCount) % kTabCount;
  setTab(static_cast<FilterTab>(next));
}

void FileReaderActivity::moveSelection(const int nextIdx) {
  const int count = static_cast<int>(filteredIndices.size());
  if (count <= 0) return;

  const int clamped = std::clamp(nextIdx, 0, count - 1);
  if (clamped == selectedIdx) return;

  {
    RenderLock lock(*this);
    selectedIdx = clamped;
    const int rows = std::max(1, visibleRows.load(std::memory_order_relaxed));
    if (selectedIdx < topIdx) {
      topIdx = selectedIdx;
    } else if (selectedIdx >= topIdx + rows) {
      topIdx = selectedIdx - rows + 1;
    }
    topIdx = std::clamp(topIdx, 0, std::max(0, count - rows));
  }
  requestUpdate();
}

void FileReaderActivity::activateSelected() {
  Entry chosen;
  {
    RenderLock lock(*this);
    if (selectedIdx < 0 || selectedIdx >= static_cast<int>(filteredIndices.size())) return;
    chosen = allEntries[filteredIndices[static_cast<size_t>(selectedIdx)]];
  }

  if (chosen.isDir) {
    if (navHistory.size() < 16) {
      navHistory.push_back(HistoryFrame{currentPath, selectedIdx});
    }
    scanDirectory(chosen.fullPath, 0);
    requestUpdate();
    return;
  }

  activityManager.goToReader(chosen.fullPath);
}

void FileReaderActivity::navigateUpOrExit() {
  if (currentPath == "/") {
    finish();
    return;
  }
  std::string parent = FsHelpers::extractFolderPath(currentPath);
  int restoreSel = 0;
  if (!navHistory.empty()) {
    parent = navHistory.back().path;
    restoreSel = navHistory.back().selectedIdx;
    navHistory.pop_back();
  }
  scanDirectory(parent, restoreSel);
  requestUpdate();
}

void FileReaderActivity::loop() {
  if (lockNextConfirmRelease) {
    if (!mappedInput.isPressed(MappedInputManager::Button::Confirm)) {
      lockNextConfirmRelease = false;
    }
  }
  if (lockNextBackRelease) {
    if (!mappedInput.isPressed(MappedInputManager::Button::Back)) {
      lockNextBackRelease = false;
    }
  }

  if (!lockNextBackRelease &&
      (mappedInput.wasReleased(MappedInputManager::Button::Back) || mappedInput.wasBackGesture())) {
    navigateUpOrExit();
    return;
  }

  if (!lockNextConfirmRelease && mappedInput.wasReleased(MappedInputManager::Button::Confirm)) {
    activateSelected();
    return;
  }

  // Filter tab switching: Left/Right on boards with horizontal keys.
  const bool hasHoriz = BoardConfig::hasHorizontalKeys();
  if (hasHoriz) {
    const auto leftBtn = mappedInput.menuButton(MappedInputManager::Button::Left);
    const auto rightBtn = mappedInput.menuButton(MappedInputManager::Button::Right);
    if (mappedInput.wasPressed(leftBtn)) {
      switchTab(-1);
      return;
    }
    if (mappedInput.wasPressed(rightBtn)) {
      switchTab(1);
      return;
    }
  }

  // Vertical list navigation via ButtonNavigator (press + continuous page hold).
  const auto upBtn = hasHoriz ? mappedInput.menuButton(MappedInputManager::Button::Up)
                              : MappedInputManager::Button::NavPrevious;
  const auto downBtn =
      hasHoriz ? mappedInput.menuButton(MappedInputManager::Button::Down) : MappedInputManager::Button::NavNext;
  const int count = static_cast<int>(filteredIndices.size());
  const int pageStep = std::max(1, visibleRows.load(std::memory_order_relaxed));

  buttonNavigator.onPress({downBtn}, [this, count] {
    if (count > 0) moveSelection(ButtonNavigator::nextIndex(selectedIdx, count));
  });
  buttonNavigator.onPress({upBtn}, [this, count] {
    if (count > 0) moveSelection(ButtonNavigator::previousIndex(selectedIdx, count));
  });
  buttonNavigator.onContinuous({downBtn}, [this, count, pageStep] {
    if (count > 0) moveSelection(ButtonNavigator::nextPageIndex(selectedIdx, count, pageStep));
  });
  buttonNavigator.onContinuous({upBtn}, [this, count, pageStep] {
    if (count > 0) moveSelection(ButtonNavigator::previousPageIndex(selectedIdx, count, pageStep));
  });

  // Touch support: tap a filter tab, tap a row, or swipe to switch tabs / scroll pages.
  int tx = 0;
  int ty = 0;
  if (mappedInput.wasScreenTapped(tx, ty)) {
    const int tabTop = tabBandTop.load(std::memory_order_relaxed);
    const int tabBot = tabBandBottom.load(std::memory_order_relaxed);
    if (ty >= tabTop && ty <= tabBot) {
      const int tabW = std::max(1, renderer.getScreenWidth() / kTabCount);
      setTab(static_cast<FilterTab>(std::clamp(tx / tabW, 0, kTabCount - 1)));
      return;
    }
    const int lTop = listTopY.load(std::memory_order_relaxed);
    const int rH = listRowH.load(std::memory_order_relaxed);
    const int vRows = visibleRows.load(std::memory_order_relaxed);
    if (count > 0 && rH > 0 && ty >= lTop && ty < lTop + vRows * rH) {
      const int relRow = (ty - lTop) / rH;
      int tappedIdx = -1;
      {
        RenderLock lock(*this);
        tappedIdx = topIdx + relRow;
        if (tappedIdx >= 0 && tappedIdx < count) {
          selectedIdx = tappedIdx;
        } else {
          tappedIdx = -1;
        }
      }
      if (tappedIdx >= 0) {
        activateSelected();
        return;
      }
    }
  }

  const auto swipe = mappedInput.wasSwipe();
  if (swipe == MappedInputManager::SwipeDir::Left) {
    switchTab(1);
  } else if (swipe == MappedInputManager::SwipeDir::Right) {
    switchTab(-1);
  } else if (swipe == MappedInputManager::SwipeDir::Up && count > 0) {
    moveSelection(ButtonNavigator::nextPageIndex(selectedIdx, count, pageStep));
  } else if (swipe == MappedInputManager::SwipeDir::Down && count > 0) {
    moveSelection(ButtonNavigator::previousPageIndex(selectedIdx, count, pageStep));
  }
}

void FileReaderActivity::render(RenderLock&&) {
  renderer.clearScreen();

  auto& theme = UITheme::getInstance();
  const auto& metrics = theme.getMetrics();
  const Rect safe = theme.getScreenSafeArea(renderer, true, false);
  const char* subtitle = (currentPath == "/") ? "SD Card · All Formats" : currentPath.c_str();
  GUI.drawHeader(renderer, theme.getHeaderRect(renderer, true, false), "FileReader", subtitle);

  const int x = safe.x + metrics.contentSidePadding;
  const int width = safe.width - 2 * metrics.contentSidePadding;
  const int bottom = safe.y + safe.height - metrics.verticalSpacing;
  const int smallH = renderer.getLineHeight(SMALL_FONT_ID);
  const int ui10H = renderer.getLineHeight(UI_10_FONT_ID);
  int y = safe.y + metrics.topPadding + metrics.headerHeight + 4;

  // 5-tab filter bar: All | Books | Manga | Docs | Images
  const int tabH = smallH + 12;
  tabBandTop.store(y, std::memory_order_relaxed);
  tabBandBottom.store(y + tabH, std::memory_order_relaxed);
  const int tabW = width / kTabCount;
  for (int t = 0; t < kTabCount; ++t) {
    const auto tab = static_cast<FilterTab>(t);
    const bool active = (tab == activeTab);
    const EpdFontFamily::Style style = active ? EpdFontFamily::BOLD : EpdFontFamily::REGULAR;
    const char* label = tabLabel(tab);
    const int tx = x + t * tabW;
    const int tw = renderer.getTextWidth(SMALL_FONT_ID, label, style);
    renderer.drawText(SMALL_FONT_ID, tx + (tabW - tw) / 2, y + 4, label, true, style);
    if (active) {
      renderer.fillRect(tx + 4, y + tabH - 3, tabW - 8, 3, true);
    }
  }
  renderer.drawLine(x, y + tabH, x + width, y + tabH, true);
  y += tabH + 6;

  // Reserve a compact footer info strip above button hints.
  const int footerInfoH = smallH + 6;
  const int listBottom = bottom - footerInfoH - 4;
  const int rowH = std::max(34, ui10H + 16);
  const int rowsFit = std::max(1, (listBottom - y) / rowH);
  listTopY.store(y, std::memory_order_relaxed);
  listRowH.store(rowH, std::memory_order_relaxed);
  visibleRows.store(rowsFit, std::memory_order_relaxed);

  const int count = static_cast<int>(filteredIndices.size());
  if (count > 0) {
    selectedIdx = std::clamp(selectedIdx, 0, count - 1);
    if (selectedIdx < topIdx) topIdx = selectedIdx;
    if (selectedIdx >= topIdx + rowsFit) topIdx = selectedIdx - rowsFit + 1;
    topIdx = std::clamp(topIdx, 0, std::max(0, count - rowsFit));
  } else {
    selectedIdx = 0;
    topIdx = 0;
  }

  const bool hasOverflow = count > rowsFit;
  const int contentW = hasOverflow ? (width - kScrollBarW - 6) : width;

  if (count == 0) {
    const int msgY = y + std::max(24, (listBottom - y) / 3);
    renderer.drawCenteredText(UI_10_FONT_ID, msgY, "No matching files in this folder", true, EpdFontFamily::BOLD);
    renderer.drawCenteredText(SMALL_FONT_ID, msgY + ui10H + 6, "Switch filter tab or open another folder", true);
  } else {
    const int endIdx = std::min(count, topIdx + rowsFit);
    const bool efficient = SETTINGS.efficientMode != 0;

    for (int i = topIdx; i < endIdx; ++i) {
      const Entry& entry = allEntries[filteredIndices[static_cast<size_t>(i)]];
      const int rowY = y + (i - topIdx) * rowH;
      const bool selected = (i == selectedIdx);
      constexpr bool invertedText = false;

      if (selected) {
        if (efficient) {
          renderer.drawRect(x, rowY + 1, contentW, rowH - 2, 2, true);
        } else {
          // Match CrossPoint's signature soft gray rounded selection pill with crisp black text.
          renderer.fillRoundedRect(x, rowY + 1, contentW, rowH - 2, 6, Color::LightGray);
        }
      } else if (i + 1 < endIdx) {
        renderer.drawLine(x + 4, rowY + rowH - 1, x + contentW - 4, rowY + rowH - 1, true);
      }

      // Right-aligned format badge + compact file size (or JUMP / DIR tag).
      int rightCursor = x + contentW - kRowPadX;
      const char* badgeText = entry.isShortcut ? "JUMP" : (entry.isDir ? "DIR" : formatBadge(entry.name));
      const int badgeTextW = renderer.getTextWidth(SMALL_FONT_ID, badgeText, EpdFontFamily::BOLD);
      const int badgeW = badgeTextW + kBadgePadX * 2;
      const int badgeX = rightCursor - badgeW;
      const int badgeY = rowY + (rowH - kBadgeH) / 2;

      if (invertedText) {
        renderer.drawRoundedRect(badgeX, badgeY, badgeW, kBadgeH, 1, 3, false);
        renderer.drawText(SMALL_FONT_ID, badgeX + kBadgePadX, badgeY + (kBadgeH - smallH) / 2, badgeText, false,
                          EpdFontFamily::BOLD);
      } else {
        renderer.drawRoundedRect(badgeX, badgeY, badgeW, kBadgeH, 1, 3, true);
        renderer.drawText(SMALL_FONT_ID, badgeX + kBadgePadX, badgeY + (kBadgeH - smallH) / 2, badgeText, true,
                          EpdFontFamily::BOLD);
      }
      rightCursor = badgeX - 8;

      if (!entry.isDir) {
        char sizeBuf[20];
        formatCompactSize(entry.sizeBytes, sizeBuf, sizeof(sizeBuf));
        const int sizeW = renderer.getTextWidth(SMALL_FONT_ID, sizeBuf);
        rightCursor -= sizeW;
        renderer.drawText(SMALL_FONT_ID, rightCursor, rowY + (rowH - smallH) / 2, sizeBuf, !invertedText);
        rightCursor -= 10;
      }

      // Left-aligned entry label (folder trailing '/' for visual clarity).
      const int labelX = x + kRowPadX;
      const int maxLabelW = std::max(24, rightCursor - labelX);
      const EpdFontFamily::Style labelStyle =
          (selected || entry.isDir) ? EpdFontFamily::BOLD : EpdFontFamily::REGULAR;
      const std::string displayName =
          (entry.isDir && !entry.isShortcut) ? (entry.name + "/") : entry.name;
      const std::string clipped = renderer.truncatedText(UI_10_FONT_ID, displayName.c_str(), maxLabelW, labelStyle);
      renderer.drawText(UI_10_FONT_ID, labelX, rowY + (rowH - ui10H) / 2, clipped.c_str(), !invertedText, labelStyle);
    }

    // Slim right-edge scrollbar when list overflows.
    if (hasOverflow) {
      const int trackX = x + width - kScrollBarW;
      const int trackH = rowsFit * rowH;
      ListScrollMetrics scroll{};
      scroll.totalItems = count;
      scroll.perPage = rowsFit;
      scroll.startIdx = topIdx;
      scroll.visibleCount = endIdx - topIdx;
      scroll.hiddenAbove = topIdx;
      scroll.hiddenBelow = count - endIdx;
      scroll.overflows = true;
      computeScrollbarThumb(scroll, y, trackH);

      renderer.drawRect(trackX, y, kScrollBarW, trackH, true);
      if (scroll.thumbH > 0) {
        renderer.fillRect(trackX, scroll.thumbY, kScrollBarW, scroll.thumbH, true);
      }
    }
  }

  // Compact bottom summary line (count + position / truncation note).
  const int infoY = listBottom + 4;
  renderer.drawLine(x, infoY - 2, x + width, infoY - 2, true);
  char leftInfo[48];
  snprintf(leftInfo, sizeof(leftInfo), "%d%s %s", count, listingTruncated ? "+" : "",
           (count == 1 && !listingTruncated) ? "item" : "items");
  renderer.drawText(SMALL_FONT_ID, x, infoY + 1, leftInfo, true);

  if (count > 0) {
    char rightInfo[24];
    snprintf(rightInfo, sizeof(rightInfo), "%d / %d", selectedIdx + 1, count);
    const int rw = renderer.getTextWidth(SMALL_FONT_ID, rightInfo);
    renderer.drawText(SMALL_FONT_ID, x + width - rw, infoY + 1, rightInfo, true);
  }

  // Footer button hints.
  const char* backLabel = (currentPath == "/") ? tr(STR_BACK) : "Up";
  const char* okLabel = (count > 0) ? tr(STR_OPEN) : "";
  if (BoardConfig::hasHorizontalKeys()) {
    const auto hints =
        mappedInput.mapMenuHints(backLabel, okLabel, tr(STR_DIR_UP), tr(STR_DIR_DOWN), "Tab", "Tab");
    GUI.drawButtonHints(renderer, hints.front.btn1, hints.front.btn2, hints.front.btn3, hints.front.btn4);
    GUI.drawSideButtonHints(renderer, hints.sideTop, hints.sideBottom);
  } else {
    const auto labels = mappedInput.mapLabels(backLabel, okLabel, tr(STR_DIR_UP), tr(STR_DIR_DOWN));
    GUI.drawButtonHints(renderer, labels.btn1, labels.btn2, labels.btn3, labels.btn4);
  }

  renderer.displayBuffer();
}

}  // namespace apps
