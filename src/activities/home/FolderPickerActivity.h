#pragma once

// Adapted from yokki-vans/InkPointX src/activities/home/FolderPickerActivity.h
// (dev branch), used under the MIT License (see licenses/borrowed-code.txt).
// CrossDeck version: a UiListActivity with pull-based rows, like the File Browser.

#include <cstddef>
#include <memory>
#include <string>
#include <vector>

#include "activities/UiListActivity.h"

// Directory-only browser for choosing a destination folder. Row 0 picks the
// folder on screen; the rows below open its subfolders. Picking returns
// FilePathResult{folder}; Back goes up one level and cancels at the SD root.
class FolderPickerActivity final : public UiListActivity {
 public:
  // `title` must outlive the activity (a tr() string does).
  FolderPickerActivity(GfxRenderer& renderer, MappedInputManager& mappedInput, std::string initialPath,
                       const char* title);
  void onEnter() override;
  void onExit() override;

 protected:
  // Row 0 is "Select This Folder".
  int listCount() const override { return static_cast<int>(folders.size()) + 1; }
  void buildScreen(UiScreen& screen) override;
  void activateIndex(int index) override;
  bool handleButtons() override;
  void drawChrome() override;
  void drawFooter() override;

 private:
  static constexpr size_t NAME_BUFFER_SIZE = 500;  // matches the File Browser's FAT long-name buffer
  static void provideRow(void* ctx, uint16_t index, freeink::ui::ListItem& item);
  // Lists basepath's subfolders, sorted like the File Browser. Callers hold the render lock.
  void loadFolders();
  void showFolder(std::string path, int selected);
  void goUp();

  std::string basepath;
  const char* title;
  std::vector<std::string> folders;
  std::unique_ptr<char[]> nameBuffer;
  char rowNameBuf[NAME_BUFFER_SIZE + 4]{};
};
