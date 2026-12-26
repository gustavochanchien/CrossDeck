#include "HomeActivity.h"

#include <Bitmap.h>
#include <Epub.h>
#include <FsHelpers.h>
#include <GfxRenderer.h>
#include <HalDisplay.h>
#include <HalStorage.h>
#include <I18n.h>
#include <LibraryBuilder.h>
#include <LibraryIndexFile.h>
#include <Memory.h>
#include <Txt.h>
#include <Utf8.h>
#include <Xtc.h>

#include <algorithm>
#include <cstring>
#include <vector>

#include "CrossPointSettings.h"
#include "CrossPointState.h"
#include "HapticFeedback.h"
#include "MappedInputManager.h"
#include "OpdsServerStore.h"
#include "RecentBooksStore.h"
#include "apps/AppRegistry.h"
#include "components/UITheme.h"
#include "fontIds.h"
#include "network/WeatherSync.h"
#include "util/BookProgress.h"
#include "util/EfficientUi.h"
#include "util/TodoStore.h"

int HomeActivity::getMenuItemCount() const {
  int count = 5;  // File Browser, Library, Apps, File transfer, Settings
  if (!recentBooks.empty()) {
    count += recentBooks.size();
  }
  if (slotItem() != HomeMenuItem::NONE) {
    count++;
  }
  return count;
}

void HomeActivity::loadRecentBooks(int maxBooks) {
  recentBooks.clear();
  const auto& books = RECENT_BOOKS.getBooks();
  recentBooks.reserve(coverGridUi ? maxBooks : std::min(static_cast<int>(books.size()), maxBooks));

  for (const RecentBook& book : books) {
    // Limit to maximum number of recent books
    if (recentBooks.size() >= maxBooks) {
      break;
    }

    // Skip if file no longer exists
    if (RecentBooksStore::isMissing(book)) {
      continue;
    }

    recentBooks.push_back(book);
  }
}

void HomeActivity::fillCoverGridFromLibrary() {
  if (recentBooks.size() >= CoverGridHomeUi::MAX_BOOKS) return;
  // Keep the index and record together off the task stack; reuse for every row.
  struct LibraryReader {
    library::LibraryIndexFile index;
    library::ClixRecord record;
  };
  auto reader = makeUniqueNoThrow<LibraryReader>();
  if (!reader) {
    LOG_ERR("HOME", "OOM: library index");
    return;
  }
  auto& index = reader->index;
  auto& record = reader->record;
  if (library::isLibraryIndexDirty() || !index.open(library::libraryIndexPath())) {
    index.close();
    GUI.drawPopup(renderer, tr(STR_LIBRARY_REBUILDING));
    library::BuildStats stats;
    if (!library::buildLibraryIndex("/", stats, SETTINGS.libraryUseMetadata != 0) ||
        !index.open(library::libraryIndexPath())) {
      LOG_ERR("HOME", "Cannot populate cover grid from library");
      return;
    }
  }
  for (uint16_t row = 0; row < index.bookCount() && recentBooks.size() < CoverGridHomeUi::MAX_BOOKS; ++row) {
    RecentBook book;
    if (!index.readRecord(index.ordinalForRow(library::SortOrder::RecentDesc, row), record) ||
        !index.readPath(record, book.path))
      continue;
    if (std::any_of(recentBooks.begin(), recentBooks.end(),
                    [&](const RecentBook& existing) { return existing.path == book.path; }) ||
        RecentBooksStore::isMissing(book))
      continue;
    if (!index.readTitle(record, book.title) && !index.readName(record, book.title)) continue;
    index.readAuthor(record, book.author);
    if (index.ioFailed()) break;
    recentBooks.push_back(std::move(book));
  }
}

// Books whose cover could not be made this boot; not tried again on every
// return to Home.
static std::vector<std::string> gridCoverFailures;

static bool gridCoverFailed(const std::string& path) {
  return std::find(gridCoverFailures.begin(), gridCoverFailures.end(), path) != gridCoverFailures.end();
}

void HomeActivity::clearCoverFailureCache() { gridCoverFailures.clear(); }

void HomeActivity::resolveGridCoverPaths() {
  for (auto& book : recentBooks) {
    if (gridCoverFailed(book.path)) {
      book.coverBmpPath.clear();
      continue;
    }
    if (!book.coverBmpPath.empty()) continue;
    // Constructors only derive cache paths; no metadata parsing or image generation.
    // Keep these large objects off the task stack and release each before the next book.
    if (FsHelpers::hasReflowableBookExtension(book.path)) {
      auto epub = makeUniqueNoThrow<Epub>(book.path, "/.crosspoint");
      if (!epub) {
        LOG_ERR("HOME", "OOM: EPUB thumbnail path");
        continue;
      }
      book.coverBmpPath = epub->getThumbBmpPath();
    } else if (FsHelpers::hasXtcExtension(book.path)) {
      auto xtc = makeUniqueNoThrow<Xtc>(book.path, "/.crosspoint");
      if (!xtc) {
        LOG_ERR("HOME", "OOM: XTC thumbnail path");
        continue;
      }
      book.coverBmpPath = xtc->getThumbBmpPath();
    }
  }
}

void HomeActivity::loadGridCover(RecentBook& book, int height, bool& showingLoading, Rect& popupRect) {
  if (gridCoverFailed(book.path)) {
    book.coverBmpPath.clear();
    return;
  }
  if (!book.coverBmpPath.empty() && Storage.exists(UITheme::getCoverThumbPath(book.coverBmpPath, height).c_str()))
    return;

  const auto showLoadingOnce = [&] {
    if (showingLoading) return;
    showingLoading = true;
    popupRect = GUI.drawPopup(renderer, tr(STR_LOADING_POPUP));
    GUI.fillPopupProgress(renderer, popupRect, 0);
  };

  // Only one parser lives at a time; EPUB/XTC objects exceed the stack budget.
  if (FsHelpers::hasReflowableBookExtension(book.path)) {
    auto epub = makeUniqueNoThrow<Epub>(book.path, "/.crosspoint");
    if (!epub) {
      LOG_ERR("HOME", "OOM: cover EPUB");
      return;
    }
    book.coverBmpPath = epub->getThumbBmpPath();
    const auto thumbPath = epub->getThumbBmpPath(height);
    if (Storage.exists(thumbPath.c_str())) return;

    const bool isTextBook = Txt::isTxtOrMd(book.path);
    const auto companionCover = isTextBook ? Txt::findCompanionCoverImage(book.path) : std::string();
    if (isTextBook && companionCover.empty()) {
      gridCoverFailures.push_back(book.path);
      book.coverBmpPath.clear();
      return;
    }

    showLoadingOnce();
    if (isTextBook) {
      epub->setupCacheDir();
      if (Txt::convertCoverImageToBmp(companionCover, thumbPath, height)) return;
    } else if (epub->generateThumbBmpFromSource(height)) {
      return;
    }
  } else if (FsHelpers::hasXtcExtension(book.path)) {
    auto xtc = makeUniqueNoThrow<Xtc>(book.path, "/.crosspoint");
    if (!xtc) {
      LOG_ERR("HOME", "OOM: cover XTC");
      return;
    }
    book.coverBmpPath = xtc->getThumbBmpPath();
    if (Storage.exists(xtc->getThumbBmpPath(height).c_str())) return;
    if (xtc->load()) {
      showLoadingOnce();
      if (xtc->generateThumbBmp(height)) return;
    }
  }
  gridCoverFailures.push_back(book.path);
  book.coverBmpPath.clear();
}

bool HomeActivity::loadRecentCovers(int coverHeight) {
  recentsLoading = true;
  bool gridChanged = false;
  bool showingLoading = false;
  Rect popupRect;

  int progress = 0;
  for (RecentBook& book : recentBooks) {
    // The cover grid shares one slot size; generating at any other height
    // would rescale the dithered thumb at draw time and alias badly.
    const int thumbHeight = coverGridUi ? coverGridUi->thumbHeightFor() : coverHeight;
    if (coverGridUi) {
      const bool hadPath = !book.coverBmpPath.empty();
      loadGridCover(book, thumbHeight, showingLoading, popupRect);
      gridChanged = gridChanged || showingLoading || hadPath != !book.coverBmpPath.empty();
      ++progress;
      if (showingLoading) GUI.fillPopupProgress(renderer, popupRect, progress * 100 / recentBooks.size());
      continue;
    }
    if (gridCoverFailed(book.path)) {
      book.coverBmpPath.clear();
      progress++;
      continue;
    }

    const bool wasEmptyCoverPath = book.coverBmpPath.empty();
    if (wasEmptyCoverPath) {
      if (FsHelpers::hasReflowableBookExtension(book.path)) {
        auto epub = makeUniqueNoThrow<Epub>(book.path, "/.crosspoint");
        if (epub) book.coverBmpPath = epub->getThumbBmpPath();
      } else if (FsHelpers::hasXtcExtension(book.path)) {
        auto xtc = makeUniqueNoThrow<Xtc>(book.path, "/.crosspoint");
        if (xtc) book.coverBmpPath = xtc->getThumbBmpPath();
      }
    }

    if (!book.coverBmpPath.empty()) {
      std::string coverPath = UITheme::getCoverThumbPath(book.coverBmpPath, thumbHeight);
      if (Storage.exists(coverPath.c_str())) {
        if (wasEmptyCoverPath) {
          RECENT_BOOKS.updateBook(book.path, book.title, book.author, book.coverBmpPath);
        }
      } else {
        // If epub/txt/md, try to load the metadata for title/author and cover
        if (FsHelpers::hasReflowableBookExtension(book.path)) {
          auto epub = makeUniqueNoThrow<Epub>(book.path, "/.crosspoint");
          if (epub) {
            const bool isTextBook = Txt::isTxtOrMd(book.path);
            const auto companionCover = isTextBook ? Txt::findCompanionCoverImage(book.path) : std::string();
            if (isTextBook && companionCover.empty()) {
              gridCoverFailures.push_back(book.path);
              book.coverBmpPath.clear();
            } else {
              // Skip loading css since we only need metadata here
              const bool cacheLoaded = !isTextBook && epub->load(false, true);

              // Try to generate thumbnail image for Continue Reading card
              if (!showingLoading) {
                showingLoading = true;
                popupRect = GUI.drawPopup(renderer, tr(STR_LOADING_POPUP));
              }
              GUI.fillPopupProgress(renderer, popupRect, 10 + progress * (90 / recentBooks.size()));
              bool success = false;
              if (isTextBook) {
                epub->setupCacheDir();
                success = Txt::convertCoverImageToBmp(companionCover, coverPath, thumbHeight);
              } else {
                // Without a book cache (e.g. after "Delete Book Cache") there is no cached metadata,
                // so read the cover location straight from the EPUB.
                success = cacheLoaded ? epub->generateThumbBmp(thumbHeight)
                                      : epub->generateThumbBmpFromSource(thumbHeight);
              }
              if (success) {
                if (wasEmptyCoverPath) {
                  RECENT_BOOKS.updateBook(book.path, book.title, book.author, book.coverBmpPath);
                }
              } else {
                gridCoverFailures.push_back(book.path);
                book.coverBmpPath.clear();
              }
              coverRendered = false;
              if (!hubHomeUi) requestUpdate();
            }
          }
        } else if (FsHelpers::hasXtcExtension(book.path)) {
          // Handle XTC file
          auto xtc = makeUniqueNoThrow<Xtc>(book.path, "/.crosspoint");
          if (xtc && xtc->load()) {
            // Try to generate thumbnail image for Continue Reading card
            if (!showingLoading) {
              showingLoading = true;
              popupRect = GUI.drawPopup(renderer, tr(STR_LOADING_POPUP));
            }
            GUI.fillPopupProgress(renderer, popupRect, 10 + progress * (90 / recentBooks.size()));
            const bool success = xtc->generateThumbBmp(thumbHeight);
            if (success) {
              if (wasEmptyCoverPath) {
                RECENT_BOOKS.updateBook(book.path, book.title, book.author, book.coverBmpPath);
              }
            } else {
              gridCoverFailures.push_back(book.path);
              book.coverBmpPath.clear();
            }
            coverRendered = false;
            if (!hubHomeUi) requestUpdate();
          } else {
            gridCoverFailures.push_back(book.path);
            book.coverBmpPath.clear();
          }
        }
      }
    }
    progress++;
  }

  recentsLoaded = true;
  recentsLoading = false;
  return gridChanged;
}

void HomeActivity::onEnter() {
  Activity::onEnter();

  hasOpdsServers = OPDS_STORE.hasServers();
  // Plugin System is the global opt-in. Once enabled, expose the Plugins entry
  // even when no SD plugins are installed yet so Plugin Hub can be installed
  // from inside the Plugins screen (or users can sideload plugins manually).
  hasPlugins = SETTINGS.pluginsEnabled != 0;

  const auto& metrics = UITheme::getInstance().getMetrics();
  if (UITheme::hasHubHome()) {
    hubHomeUi = makeUniqueNoThrow<HubHomeUi>(renderer);
    if (!hubHomeUi) LOG_ERR("HOME", "OOM: hub home UI; using standard home");
  } else if (UITheme::getInstance().hasCoverGridHome()) {
    // Screen-lifetime interaction tables and component properties exceed the stack budget.
    coverGridUi = makeUniqueNoThrow<CoverGridHomeUi>(renderer);
    if (!coverGridUi) LOG_ERR("HOME", "OOM: cover grid UI; using standard home");
  }
  loadRecentBooks(hubHomeUi ? 3 : (coverGridUi ? CoverGridHomeUi::MAX_BOOKS : metrics.homeRecentBooksCount));
  hasContinueReading = !recentBooks.empty();
  if (hubHomeUi) {
    hubBookIndex = 0;
    hubLastCol = 0;
    apps::AppRegistry::instance().ensureInitialized();
    hubEnabledAppCount = static_cast<uint16_t>(apps::AppRegistry::instance().enabledCount());
    hubAnkiSummary = anki::loadSummary();
    hubOpenTodoCount = todo::loadSummary().openCount;
    hubWeather = {};
    if (SETTINGS.weatherEnabled) {
      weather::WeatherData wd;
      if (weather::load(wd)) {
        hubWeather = weather::resolveForData(wd);
      }
    }
    hubSdTotalBytes = Storage.sdTotalBytes();
    hubSdUsedBytes = 0;  // Avoid 4.7s FAT32 full-card scan blocking Home boot; HubHomeUi shows "<N> GB SD" instantaneously.
    if (hasContinueReading) {
      continueReadingProgress = loadBookProgress(recentBooks.front().path);
    }
    selectorIndex = 0;
    if (initialMenuItem == HomeMenuItem::LIBRARY) selectorIndex = 1;
    else if (initialMenuItem == HomeMenuItem::APPS) selectorIndex = 2;
    else if (initialMenuItem == HomeMenuItem::FILE_TRANSFER) selectorIndex = 3;
    else if (initialMenuItem == HomeMenuItem::FILE_BROWSER) selectorIndex = 4;
    else if (initialMenuItem == HomeMenuItem::ANKI) selectorIndex = 5;
    else if (initialMenuItem == HomeMenuItem::SETTINGS_MENU) selectorIndex = 6;
    requestUpdate();
    return;
  }
  if (coverGridUi) {
    fillCoverGridFromLibrary();
    resolveGridCoverPaths();
    const HomeMenuItem slot = slotItem();
    coverGridUi->begin(recentBooks,
                       slot == HomeMenuItem::PLUGINS        ? CoverGridHomeUi::SlotTab::PLUGINS
                       : slot == HomeMenuItem::OPDS_BROWSER ? CoverGridHomeUi::SlotTab::OPDS
                                                            : CoverGridHomeUi::SlotTab::NONE,
                       hasContinueReading);
  } else if (hasContinueReading &&
             (SETTINGS.uiTheme == CrossPointSettings::LYRA || SETTINGS.uiTheme == CrossPointSettings::COVER_GRID)) {
    continueReadingProgress = loadBookProgress(recentBooks.front().path);
  }

  const auto base = static_cast<int>(recentBooks.size());
  selectorIndex = initialMenuItem == HomeMenuItem::NONE ? 0 : base + menuItemToIndex(initialMenuItem, slotItem());

  // Trigger first update
  requestUpdate();
}

void HomeActivity::onExit() {
  Activity::onExit();

  coverGridUi.reset();
  hubHomeUi.reset();

  // Free the stored cover buffer if any
  freeCoverBuffer();
}

bool HomeActivity::storeCoverBuffer() {
  // render() must have already set the cover rect; without it we'd be back to
  // cloning the whole framebuffer.
  if (coverRectW <= 0 || coverRectH <= 0) return false;
  freeCoverBuffer();
  const size_t needed = renderer.getRegionByteSize(coverRectX, coverRectY, coverRectW, coverRectH);
  if (needed == 0) return false;
  coverBuffer = static_cast<uint8_t*>(malloc(needed));
  if (!coverBuffer) {
    LOG_ERR("HOME", "OOM: cover buffer (%u bytes)", (unsigned)needed);
    return false;
  }
  coverBufferSize = needed;
  coverBufferInverted = display.isInverted();
  if (!renderer.copyRegionToBuffer(coverRectX, coverRectY, coverRectW, coverRectH, coverBuffer, coverBufferSize)) {
    free(coverBuffer);
    coverBuffer = nullptr;
    coverBufferSize = 0;
    return false;
  }
  return true;
}

bool HomeActivity::restoreCoverBuffer() {
  if (!coverBuffer || coverRectW <= 0 || coverRectH <= 0) return false;
  return renderer.copyBufferToRegion(coverRectX, coverRectY, coverRectW, coverRectH, coverBuffer, coverBufferSize);
}

void HomeActivity::freeCoverBuffer() {
  if (coverBuffer) {
    free(coverBuffer);
    coverBuffer = nullptr;
  }
  coverBufferSize = 0;
  coverBufferStored = false;
}

void HomeActivity::loop() {
  if (hubHomeUi) {
    if (!hubWifiSyncTried && firstRenderDone) {
      hubWifiSyncTried = true;
      if (SETTINGS.weatherEnabled && weather::tryDailyHomeWifiSync(false)) {
        weather::WeatherData wd;
        if (weather::load(wd)) {
          hubWeather = weather::resolveForData(wd);
          requestUpdate();
        }
      }
    }

    auto activateHubSelection = [this] {
      if (selectorIndex == 0) {
        if (!recentBooks.empty()) {
          const int idx = std::clamp(hubBookIndex, 0, static_cast<int>(recentBooks.size()) - 1);
          onRecentBookSelected(recentBooks[idx].path);
        } else {
          onFileBrowserOpen();
        }
        return;
      }
      switch (hubHomeUi->tileActionAt(selectorIndex - 1)) {
        case HubHomeUi::TileAction::Library:
          onLibraryOpen();
          break;
        case HubHomeUi::TileAction::Apps:
          activityManager.goToAppDrawer();
          break;
        case HubHomeUi::TileAction::FileTransfer:
          onFileTransferOpen();
          break;
        case HubHomeUi::TileAction::Files:
          onFileBrowserOpen();
          break;
        case HubHomeUi::TileAction::Anki:
          activityManager.goToAnki();
          break;
        case HubHomeUi::TileAction::Settings:
          onSettingsOpen();
          break;
      }
    };

    int tapX = 0;
    int tapY = 0;
    if (mappedInput.wasScreenTapped(tapX, tapY)) {
      const int hit = hubHomeUi->hitTest(tapX, tapY);
      if (hit >= 0 && hit < HubHomeUi::TOTAL_ITEMS) {
        selectorIndex = hit;
        if (hit >= 1) hubLastCol = (hit - 1) % 3;
        haptic_feedback::touchAction();
        activateHubSelection();
        return;
      }
    }

    if (mappedInput.wasReleased(MappedInputManager::Button::Back) && !recentBooks.empty()) {
      onRecentBookSelected(recentBooks[0].path);
      return;
    }

    if (mappedInput.wasReleased(MappedInputManager::Button::Confirm)) {
      activateHubSelection();
      return;
    }

    // Remote Next / Previous step linearly through all 7 Personal Hub items so even a 2-button
    // Bluetooth clicker can reach every tile (Continue Reading + all 6 tiles).
    const RemoteButton remoteBtn = mappedInput.remoteButton();
    if (remoteBtn == RemoteButton::Next) {
      selectorIndex = (selectorIndex + 1) % HubHomeUi::TOTAL_ITEMS;
      if (selectorIndex >= 1) hubLastCol = (selectorIndex - 1) % 3;
      requestUpdate();
      return;
    }
    if (remoteBtn == RemoteButton::Previous) {
      selectorIndex = (selectorIndex + HubHomeUi::TOTAL_ITEMS - 1) % HubHomeUi::TOTAL_ITEMS;
      if (selectorIndex >= 1) hubLastCol = (selectorIndex - 1) % 3;
      requestUpdate();
      return;
    }

    const auto navUp = mappedInput.menuButton(MappedInputManager::Button::Up);
    const auto navDown = mappedInput.menuButton(MappedInputManager::Button::Down);
    const auto navLeft = mappedInput.menuButton(MappedInputManager::Button::Left);
    const auto navRight = mappedInput.menuButton(MappedInputManager::Button::Right);

    if (mappedInput.wasPressed(navUp)) {
      if (selectorIndex == 0) {
        selectorIndex = 4 + hubLastCol;
      } else if (selectorIndex <= 3) {
        hubLastCol = selectorIndex - 1;
        selectorIndex = 0;
      } else {
        hubLastCol = selectorIndex - 4;
        selectorIndex -= 3;
      }
      requestUpdate();
      return;
    }

    if (mappedInput.wasPressed(navDown)) {
      if (selectorIndex == 0) {
        selectorIndex = 1 + hubLastCol;
      } else if (selectorIndex <= 3) {
        hubLastCol = selectorIndex - 1;
        selectorIndex += 3;
      } else {
        hubLastCol = selectorIndex - 4;
        selectorIndex = 0;
      }
      requestUpdate();
      return;
    }

    if (mappedInput.wasPressed(navLeft)) {
      if (selectorIndex == 0) {
        if (recentBooks.size() > 1) {
          hubBookIndex = (hubBookIndex + static_cast<int>(recentBooks.size()) - 1) % static_cast<int>(recentBooks.size());
          continueReadingProgress = loadBookProgress(recentBooks[hubBookIndex].path);
        } else {
          selectorIndex = 6;
          hubLastCol = 2;
        }
      } else {
        const int tileIdx = selectorIndex - 1;
        const int row = tileIdx / 3;
        const int col = (tileIdx % 3 + 2) % 3;
        hubLastCol = col;
        selectorIndex = 1 + row * 3 + col;
      }
      requestUpdate();
      return;
    }

    if (mappedInput.wasPressed(navRight)) {
      if (selectorIndex == 0) {
        if (recentBooks.size() > 1) {
          hubBookIndex = (hubBookIndex + 1) % static_cast<int>(recentBooks.size());
          continueReadingProgress = loadBookProgress(recentBooks[hubBookIndex].path);
        } else {
          selectorIndex = 1;
          hubLastCol = 0;
        }
      } else {
        const int tileIdx = selectorIndex - 1;
        const int row = tileIdx / 3;
        const int col = (tileIdx % 3 + 1) % 3;
        hubLastCol = col;
        selectorIndex = 1 + row * 3 + col;
      }
      requestUpdate();
      return;
    }
    return;
  }

  const int menuCount = getMenuItemCount();
  const auto& metrics = UITheme::getInstance().getMetrics();

  auto activateSelection = [this] {
    if (selectorIndex < recentBooks.size()) {
      onRecentBookSelected(recentBooks[selectorIndex].path);
      return;
    }
    const int menuIndex = selectorIndex - static_cast<int>(recentBooks.size());
    switch (indexToMenuItem(menuIndex, slotItem())) {
      case HomeMenuItem::FILE_BROWSER:
        onFileBrowserOpen();
        break;
      case HomeMenuItem::LIBRARY:
        onLibraryOpen();
        break;
      case HomeMenuItem::APPS:
        onAppsOpen();
        break;
      case HomeMenuItem::PLUGINS:
        onPluginsOpen();
        break;
      case HomeMenuItem::OPDS_BROWSER:
        onOpdsBrowserOpen();
        break;
      case HomeMenuItem::FILE_TRANSFER:
        onFileTransferOpen();
        break;
      case HomeMenuItem::SETTINGS_MENU:
        onSettingsOpen();
        break;
      default:
        break;
    }
  };

  // Cover grid home splits navigation by button group (see below); the flat
  // next/previous cycle is for the classic list home only.
  if (!coverGridUi) {
    buttonNavigator.onNext([this, menuCount] {
      selectorIndex = ButtonNavigator::nextIndex(selectorIndex, menuCount);
      requestUpdate();
    });

    buttonNavigator.onPrevious([this, menuCount] {
      selectorIndex = ButtonNavigator::previousIndex(selectorIndex, menuCount);
      requestUpdate();
    });
  }

  const auto swipe = mappedInput.wasSwipe();
  if (swipe == MappedInputManager::SwipeDir::Up) {
    selectorIndex = ButtonNavigator::nextIndex(selectorIndex, menuCount);
    requestUpdate();
    return;
  }
  if (swipe == MappedInputManager::SwipeDir::Down) {
    selectorIndex = ButtonNavigator::previousIndex(selectorIndex, menuCount);
    requestUpdate();
    return;
  }

  // Back is otherwise unused on the home menu: open the most recently read
  // book directly (recentBooks is most-recent-first and already pruned of
  // files missing from the SD card).
  if (mappedInput.wasReleased(MappedInputManager::Button::Back) && hasContinueReading && !recentBooks.empty()) {
    onRecentBookSelected(recentBooks[0].path);
    return;
  }

  if (coverGridUi) {
    const int touched = coverGridUi->selectedAction(mappedInput);
    if (touched >= 0 && touched < menuCount) {
      selectorIndex = touched;
      activateSelection();
      return;
    }
    if (mappedInput.wasReleased(MappedInputManager::Button::Confirm)) {
      activateSelection();
      return;
    }
    const RemoteButton gridRemote = mappedInput.remoteButton();
    if (gridRemote == RemoteButton::Next) {
      selectorIndex = ButtonNavigator::nextIndex(selectorIndex, menuCount);
      requestUpdate();
      return;
    }
    if (gridRemote == RemoteButton::Previous) {
      selectorIndex = ButtonNavigator::previousIndex(selectorIndex, menuCount);
      requestUpdate();
      return;
    }
    // Side page buttons walk the covers, front Left/Right walk the tabs
    // (selectorIndex is flat: books first, then the tab items). A press while
    // selection sits in the other band jumps into this band first.
    const int bookCount = static_cast<int>(recentBooks.size());
    const auto cycleBand = [this](const int base, const int count, const int dir) {
      if (count <= 0) return;
      int idx = selectorIndex - base;
      if (idx < 0 || idx >= count) {
        idx = dir > 0 ? 0 : count - 1;
      } else {
        idx = (idx + count + dir) % count;
      }
      selectorIndex = base + idx;
      requestUpdate();
    };
    const auto navUp = mappedInput.menuButton(MappedInputManager::Button::Up);
    const auto navDown = mappedInput.menuButton(MappedInputManager::Button::Down);
    const auto navLeft = mappedInput.menuButton(MappedInputManager::Button::Left);
    const auto navRight = mappedInput.menuButton(MappedInputManager::Button::Right);
    buttonNavigator.onPressAndContinuous({navUp}, [&cycleBand, bookCount] { cycleBand(0, bookCount, -1); });
    buttonNavigator.onPressAndContinuous({navDown}, [&cycleBand, bookCount] { cycleBand(0, bookCount, +1); });
    buttonNavigator.onPressAndContinuous({navLeft}, [this, &cycleBand] {
      const int bookCount = static_cast<int>(recentBooks.size());
      cycleBand(bookCount, getMenuItemCount() - bookCount, -1);
    });
    buttonNavigator.onPressAndContinuous({navRight}, [this, &cycleBand] {
      const int bookCount = static_cast<int>(recentBooks.size());
      cycleBand(bookCount, getMenuItemCount() - bookCount, +1);
    });
    return;
  }

  // Match the rendered cover grid, which lays tiles inside getContentArea()
  // (origin content.x + contentSidePadding, span content.width). Using
  // screen-relative getScreenWidth()/contentSidePadding here offset the touch
  // targets from the drawn covers by content.x on bezel-inset panels (EEGO A4).
  const Rect content = UITheme::getInstance().getContentArea(renderer);
  const int coverColumnCount = std::max(1, metrics.homeRecentBooksCount);
  const int recentCount = std::min(static_cast<int>(recentBooks.size()), coverColumnCount);
  const int coverColumnWidth = (content.width - 2 * metrics.contentSidePadding) / coverColumnCount;
  int touchedBook = -1;
  const auto coverTouch = mappedInput.colTouch(touchedBook, content.x + metrics.contentSidePadding, coverColumnWidth,
                                               recentCount, metrics.homeTopPadding,
                                               metrics.homeTopPadding + metrics.homeCoverTileHeight, coverColumnWidth);
  if (coverTouch != MappedInputManager::RowTouch::None) {
    if (coverTouch == MappedInputManager::RowTouch::Down) {
      if (selectorIndex != touchedBook) {
        selectorIndex = touchedBook;
        requestUpdate();
      }
    } else {
      selectorIndex = touchedBook;
      haptic_feedback::touchAction();
      activateSelection();
    }
    return;
  }

  const int renderedMenuCount =
      menuCount - (metrics.homeContinueReadingInMenu ? 0 : static_cast<int>(recentBooks.size()));
  int menuRow = -1;
  // The theme's own row layout, the one drawButtonMenu draws (RoundedRaff's
  // font-derived rows, rows shrunk to fit), so the touch bands match exactly.
  const menufit::Rows rows = GUI.menuRows(renderer, listMenuRect(content), renderedMenuCount);
  const auto menuTouch =
      mappedInput.rowTouch(menuRow, rows.top, rows.pitch, renderedMenuCount, 0, INT32_MAX, rows.rowHeight);
  if (menuTouch != MappedInputManager::RowTouch::None) {
    const int touchedIndex =
        metrics.homeContinueReadingInMenu ? menuRow : menuRow + static_cast<int>(recentBooks.size());
    if (menuTouch == MappedInputManager::RowTouch::Down) {
      if (selectorIndex != touchedIndex) {
        selectorIndex = touchedIndex;
        requestUpdate();
      }
    } else {
      selectorIndex = touchedIndex;
      haptic_feedback::touchAction();
      activateSelection();
    }
    return;
  }

  if (mappedInput.wasReleased(MappedInputManager::Button::Confirm)) {
    activateSelection();
  }
}

void HomeActivity::render(RenderLock&&) {
  const auto& metrics = UITheme::getInstance().getMetrics();
  const auto pageWidth = renderer.getScreenWidth();
  // Content columns clear the bezel insets on rounded panels. The header
  // self-insets in drawHeader, so only the cover/menu need it here.
  const Rect content = UITheme::getInstance().getContentArea(renderer);

  renderer.clearScreen();
  if (hubHomeUi) {
    hubHomeUi->computeLayout();
    if (!recentsLoaded && !recentsLoading && !recentBooks.empty()) {
      recentsLoading = true;
      loadRecentCovers(hubHomeUi->heroCoverHeight());
      hubHomeUi->invalidateCoverCache();
      renderer.clearScreen();
    }
    HubHomeUi::State st;
    st.recentBooks = &recentBooks;
    st.bookIndex = hubBookIndex;
    st.selectorIndex = selectorIndex;
    st.bookProgressPercent = continueReadingProgress >= 0 ? static_cast<float>(continueReadingProgress) : -1.0f;
    st.ankiSummary = hubAnkiSummary;
    st.enabledAppCount = hubEnabledAppCount;
    st.openTodoCount = hubOpenTodoCount;
    st.weatherEnabled = SETTINGS.weatherEnabled != 0;
    st.weather = hubWeather;
    st.sdTotalBytes = hubSdTotalBytes;
    st.sdUsedBytes = hubSdUsedBytes;

    hubHomeUi->render(st);
    const auto hints = mappedInput.mapDirectionalMenuHints(recentBooks.empty() ? "" : tr(STR_RESUME), tr(STR_SELECT),
                                                           tr(STR_DIR_UP), tr(STR_DIR_DOWN), tr(STR_DIR_LEFT),
                                                           tr(STR_DIR_RIGHT));
    GUI.drawButtonHints(renderer, hints.front.btn1, hints.front.btn2, hints.front.btn3, hints.front.btn4);
    renderer.displayBuffer(cleanInitialRefresh && !firstRenderDone ? HalDisplay::HALF_REFRESH : HalDisplay::FAST_REFRESH);
    firstRenderDone = true;
    return;
  }
  if (coverGridUi) {
    const auto drawGrid = [&] {
      renderer.clearScreen();
      coverGridUi->setSelection(selectorIndex);
      UITheme::getInstance().drawCoverGridHome(*coverGridUi);
      // Front Left/Right walk the tabs, so their hints read Left/Right; the
      // side page buttons (unhinted) walk the covers.
      const auto hints = mappedInput.mapDirectionalMenuHints(hasContinueReading ? tr(STR_RESUME) : "", tr(STR_SELECT),
                                                             tr(STR_DIR_UP), tr(STR_DIR_DOWN), tr(STR_DIR_LEFT),
                                                             tr(STR_DIR_RIGHT));
      GUI.drawButtonHints(renderer, hints.front.btn1, hints.front.btn2, hints.front.btn3, hints.front.btn4);
    };
    drawGrid();
    // Slot heights are recorded during the draw above; a change (first layout
    // pass, orientation switch) means the paths must point at those sizes and
    // any missing thumbs must be generated. Resolve the covers before the
    // panel is touched and redraw into the framebuffer, so Home paints once
    // instead of three e-ink refreshes (placeholder, placeholder, covers).
    const bool heightChanged = coverGridUi->takeThumbHeightChanged();
    if (heightChanged) {
      coverGridUi->refreshCoverPaths();
      recentsLoaded = false;
    }
    // Redraw only when the covers changed: the draw above already used them.
    if (!recentsLoaded && !recentsLoading && (loadRecentCovers(CoverGridHomeUi::THUMB_HEIGHT) || heightChanged)) {
      coverGridUi->refreshCoverPaths();
      drawGrid();
      if (coverGridUi->takeThumbHeightChanged()) {
        coverGridUi->refreshCoverPaths();
        recentsLoaded = false;
        requestUpdate();
      }
    }
    renderer.displayBuffer(cleanInitialRefresh && !firstRenderDone ? HalDisplay::HALF_REFRESH : HalDisplay::FAST_REFRESH);
    firstRenderDone = true;
    return;
  }
  // A cover snapshot from the other output polarity holds the other byte form (night mode keeps images pre-inverted so
  // they stay positive): pasting it back after a theme switch showed the cover as a negative. Redraw it instead.
  if (coverBufferStored && coverBufferInverted != display.isInverted()) {
    freeCoverBuffer();
    coverRendered = false;
  }
  bool bufferRestored = coverRendered && coverBufferStored && restoreCoverBuffer();

  // Band spans topPadding..homeTopPadding: the cover tile starts at the fixed
  // homeTopPadding, so the height must shrink by topPadding or the band (and a
  // centered title, e.g. RoundedRaff's book title) sinks into the tile.
  // Home is the stack root: no back button in its header.
  GUI.drawHeader(renderer, Rect{0, metrics.topPadding, pageWidth, metrics.homeTopPadding - metrics.topPadding},
                 metrics.homeContinueReadingInMenu && !recentBooks.empty() ? recentBooks[0].title.c_str() : nullptr,
                 nullptr, false);

  // Record the tile rect so storeCoverBuffer (called from the theme) knows
  // which sub-region of the framebuffer to snapshot. ~16 KB in Portrait
  // instead of the 48 KB full framebuffer the previous bind captured.
  coverRectX = content.x;
  coverRectY = metrics.homeTopPadding;
  coverRectW = content.width;
  coverRectH = metrics.homeCoverTileHeight;

  GUI.drawRecentBookCover(renderer, Rect{content.x, metrics.homeTopPadding, content.width, metrics.homeCoverTileHeight},
                          recentBooks, selectorIndex, coverRendered, coverBufferStored, bufferRestored,
                          std::bind(&HomeActivity::storeCoverBuffer, this), continueReadingProgress);

  // Build menu items dynamically (same order as indexToMenuItem)
  std::vector<const char*> menuItems = {tr(STR_BROWSE_FILES), tr(STR_LIBRARY), tr(STR_APPS), tr(STR_FILE_TRANSFER),
                                        tr(STR_SETTINGS_TITLE)};
  std::vector<UIIcon> menuIcons = {Folder, Library, Apps, Transfer, Settings};

  if (slotItem() != HomeMenuItem::NONE) {
    menuItems.insert(menuItems.begin() + 3, hasPlugins ? tr(STR_PLUGINS) : tr(STR_OPDS_BROWSER));
    menuIcons.insert(menuIcons.begin() + 3, hasPlugins ? Plugins : Book);
  }

  if (metrics.homeContinueReadingInMenu && !recentBooks.empty()) {
    // Insert Continue Reading at the top if enabled in theme
    menuItems.insert(menuItems.begin(), tr(STR_CONTINUE_READING));
    menuIcons.insert(menuIcons.begin(), Book);
  }

  GUI.drawButtonMenu(
      renderer, listMenuRect(content), static_cast<int>(menuItems.size()),
      metrics.homeContinueReadingInMenu ? selectorIndex : selectorIndex - recentBooks.size(),
      [&menuItems](int index) { return std::string(menuItems[index]); },
      [&menuIcons](int index) { return menuIcons[index]; });

  const auto labels = mappedInput.mapLabels(recentBooks.empty() ? "" : tr(STR_RESUME), tr(STR_SELECT), tr(STR_DIR_UP),
                                            tr(STR_DIR_DOWN));
  GUI.drawButtonHints(renderer, labels.btn1, labels.btn2, labels.btn3, labels.btn4);

  renderer.displayBuffer(cleanInitialRefresh && !firstRenderDone ? HalDisplay::HALF_REFRESH : HalDisplay::FAST_REFRESH);

  firstRenderDone = true;
  if (!recentsLoaded && !recentsLoading) {
    recentsLoading = true;
    const int themeThumbHeight = GUI.homeCoverThumbHeight(renderer);
    loadRecentCovers(themeThumbHeight > 0 ? themeThumbHeight : metrics.homeCoverHeight);
  }
}

void HomeActivity::onRecentBookSelected(const std::string& path) { activityManager.goToReader(path); }

void HomeActivity::onFileBrowserOpen() { activityManager.goToFileBrowser(); }

void HomeActivity::onLibraryOpen() { activityManager.goToLibrary(); }

void HomeActivity::onSettingsOpen() { activityManager.goToSettings(); }

void HomeActivity::onFileTransferOpen() { activityManager.goToFileTransfer(); }

void HomeActivity::onAppsOpen() { activityManager.goToAppDrawer(); }

Rect HomeActivity::listMenuRect(const Rect& content) const {
  const auto& metrics = UITheme::getInstance().getMetrics();
  // A small gap keeps the last row off the button hints when rows are shrunk to fit.
  constexpr int kGapAboveHints = 4;
  const int top = metrics.homeTopPadding + metrics.homeCoverTileHeight + metrics.homeMenuTopOffset;
  const int bottom = renderer.getScreenHeight() - metrics.buttonHintsHeight - kGapAboveHints;
  return Rect{content.x, top, content.width, std::max(0, bottom - top)};
}

void HomeActivity::onOpdsBrowserOpen() { activityManager.goToBrowser(); }

void HomeActivity::onPluginsOpen() { activityManager.goToPlugins(); }
