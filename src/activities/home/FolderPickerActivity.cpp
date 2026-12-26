// Adapted from yokki-vans/InkPointX src/activities/home/FolderPickerActivity.cpp
// (dev branch), used under the MIT License (see licenses/borrowed-code.txt).

#include "FolderPickerActivity.h"

#include <FsHelpers.h>
#include <GfxRenderer.h>
#include <HalStorage.h>
#include <I18n.h>
#include <Logging.h>
#include <Memory.h>
#include <Utf8.h>

#include <cstdio>
#include <utility>

#include "CrossPointSettings.h"
#include "MappedInputManager.h"
#include "components/UITheme.h"
#include "components/UiAppHelpers.h"
#include "fontIds.h"
#include "util/BookPathUtils.h"

namespace fui = freeink::ui;

FolderPickerActivity::FolderPickerActivity(GfxRenderer& renderer, MappedInputManager& mappedInput,
                                           std::string initialPath, const char* title)
    : UiListActivity("FolderPicker", renderer, mappedInput),
      basepath(book_path::normalizeDirectory(initialPath)),
      title(title) {}

void FolderPickerActivity::onEnter() {
  // The base schedules the first paint; the render task must not read
  // `folders` until it is filled.
  RenderLock lock(*this);
  UiListActivity::onEnter();
  nameBuffer = makeUniqueNoThrow<char[]>(NAME_BUFFER_SIZE);
  if (!nameBuffer) {
    LOG_ERR("FolderPicker", "OOM: name buffer");
    return;
  }
  {
    auto dir = Storage.open(basepath.c_str());
    const bool isDirectory = dir && dir.isDirectory();
    if (dir) dir.close();
    if (!isDirectory) basepath = "/";
  }
  loadFolders();
}

void FolderPickerActivity::onExit() {
  Activity::onExit();
  folders.clear();
  folders.shrink_to_fit();
  nameBuffer.reset();
}

void FolderPickerActivity::loadFolders() {
  folders.clear();
  if (!nameBuffer) return;
  auto root = Storage.open(basepath.c_str());
  if (!root || !root.isDirectory()) return;

  // Count first so the fill loop never regrows the vector (see the File Browser).
  size_t entryCount = 0;
  for (auto entry = root.openNextFile(); entry; entry = root.openNextFile()) {
    if (entry.isDirectory()) ++entryCount;
  }
  root.rewindDirectory();
  folders.reserve(entryCount);

  for (auto entry = root.openNextFile(); entry; entry = root.openNextFile()) {
    if (!entry.isDirectory()) continue;
    entry.getName(nameBuffer.get(), NAME_BUFFER_SIZE);
    const char* name = nameBuffer.get();
    if (name[0] == '\0' || (!SETTINGS.showHiddenFiles && name[0] == '.') || book_path::isSystemFolderName(name)) {
      continue;
    }
    // Trailing '/' so sortFileList and the folder icon treat these as folders.
    folders.emplace_back(std::string(name) + "/");
  }
  root.close();
  FsHelpers::sortFileList(folders);
}

void FolderPickerActivity::showFolder(std::string path, const int selected) {
  {
    // buildScreen() reads basepath and `folders` on the render task.
    RenderLock lock(*this);
    basepath = std::move(path);
    loadFolders();
    nav.selected = selected < listCount() ? selected : 0;
    nav.top = 0;
    nav.follow(listCount());
  }
  requestUpdate();
}

void FolderPickerActivity::goUp() {
  const std::string child = book_path::baseName(basepath) + "/";
  std::string parent = book_path::parentPath(basepath);
  showFolder(std::move(parent), 0);
  // Land on the folder we came out of.
  RenderLock lock(*this);
  for (size_t i = 0; i < folders.size(); i++) {
    if (folders[i] == child) {
      nav.selected = static_cast<int>(i) + 1;
      nav.follow(listCount());
      break;
    }
  }
}

void FolderPickerActivity::activateIndex(const int index) {
  app.clearTapFlash();
  if (index == 0) {
    setResult(ActivityResult{FilePathResult{basepath}});
    finish();
    return;
  }
  if (index < 1 || index > static_cast<int>(folders.size())) return;
  const std::string& entry = folders[static_cast<size_t>(index - 1)];
  showFolder(book_path::joinPath(basepath, std::string_view(entry).substr(0, entry.size() - 1)), 0);
}

bool FolderPickerActivity::handleButtons() {
  if (mappedInput.wasReleased(MappedInputManager::Button::Back)) {
    if (basepath != "/") {
      goUp();
    } else {
      ActivityResult result;
      result.isCancelled = true;
      setResult(std::move(result));
      finish();
    }
    return true;
  }
  if (mappedInput.wasReleased(MappedInputManager::Button::Confirm)) {
    const int selected = nav.selected;
    if (selected >= 0 && selected < listCount()) activateIndex(selected);
    return true;
  }
  return false;
}

void FolderPickerActivity::provideRow(void* ctx, const uint16_t index, fui::ListItem& item) {
  auto* self = static_cast<FolderPickerActivity*>(ctx);
  if (index == 0) {
    item.label = tr(STR_SELECT_THIS_FOLDER);
    item.bold = true;
    item.icon = listIconFor(UIIcon::Folder);
    item.actionValue = 0;
    return;
  }
  if (index > self->folders.size()) return;
  const std::string& entry = self->folders[index - 1];
  snprintf(self->rowNameBuf, sizeof(self->rowNameBuf), "%.*s", static_cast<int>(entry.size() - 1), entry.c_str());
  utf8ComposeNfcInPlace(self->rowNameBuf);
  item.label = self->rowNameBuf;
  item.icon = listIconFor(UIIcon::Folder);
  item.actionValue = static_cast<int16_t>(index);
}

void FolderPickerActivity::buildScreen(UiScreen& screen) {
  const auto& metrics = UITheme::getInstance().getMetrics();
  screen.setContentMarginFromScreen(fui::Insets{static_cast<int16_t>(metrics.topPadding + metrics.headerHeight), 0,
                                                static_cast<int16_t>(metrics.buttonHintsHeight), 0});
  screen.spacer(static_cast<int16_t>(metrics.verticalSpacing));

  // Current folder along the bottom, like the File Browser's path band; the
  // start is dropped so the deepest folder stays visible.
  {
    const int pathLineHeight = renderer.getLineHeight(SMALL_FONT_ID);
    const fui::Rect band = screen.takeBottom(static_cast<int16_t>(pathLineHeight + metrics.verticalSpacing));
    screen.target().fill(fui::Rect{band.x, band.y, band.width, 3}, fui::Paint::solid(fui::Color::Black));
    const int pathY =
        band.y + metrics.verticalSpacing / 2 + (band.height - metrics.verticalSpacing / 2 - pathLineHeight) / 2;
    const int pathMaxWidth = band.width - metrics.contentSidePadding * 2;
    const char* path = basepath.c_str();
    while (*path && renderer.getTextWidth(SMALL_FONT_ID, path) > pathMaxWidth) {
      ++path;
      while (*path && (static_cast<unsigned char>(*path) & 0xC0) == 0x80) ++path;  // whole UTF-8 characters
    }
    renderer.drawText(SMALL_FONT_ID, band.x + metrics.contentSidePadding, pathY, path);
  }

  fui::ListProps props;
  props.rowProvider = &FolderPickerActivity::provideRow;
  props.rowProviderCtx = this;
  props.count = static_cast<uint16_t>(listCount());
  props.action = ACTION_ROW;
  props.inputMask = fui::InputTouch;
  fui::TextStyle label = screen.theme().smallText;
  label.maxLines = 2;
  props.labelText = label;
  syncListViewport(screen, props);
  screen.list(props);
}

void FolderPickerActivity::drawChrome() {
  const auto& metrics = UITheme::getInstance().getMetrics();
  GUI.drawHeader(renderer, Rect{0, metrics.topPadding, renderer.getScreenWidth(), metrics.headerHeight}, title);
}

void FolderPickerActivity::drawFooter() {
  const char* backLabel = basepath == "/" ? tr(STR_CANCEL) : tr(STR_BACK);
  const char* confirmLabel = nav.selected == 0 ? tr(STR_SELECT) : tr(STR_OPEN);
  const auto labels = mappedInput.mapLabels(backLabel, confirmLabel, tr(STR_DIR_UP), tr(STR_DIR_DOWN));
  GUI.drawButtonHints(renderer, labels.btn1, labels.btn2, labels.btn3, labels.btn4);
}
