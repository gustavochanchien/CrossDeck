#pragma once

#include <array>
#include <string>

#include "activities/CatalogActivity.h"

namespace apps {

// On-device 1-click Licorice Lua XTApp catalog (Home -> Apps -> Get Licorice Apps).
// Inherits CatalogActivity for automatic Wi-Fi connection, progress UI, cancellation,
// and verified-TLS HTTPS downloads.
class XtAppCatalogActivity final : public CatalogActivity {
 public:
  explicit XtAppCatalogActivity(GfxRenderer& renderer, MappedInputManager& mappedInput);

  void onEnter() override;

 private:
  static constexpr size_t CATALOG_COUNT = 12;

  std::array<bool, CATALOG_COUNT> installed{};
  std::array<freeink::ui::ListItem, CATALOG_COUNT> rowItems{};
  bool rowsDirty = true;
  int pendingInstallIndex = -1;
  std::string doneTitle;

  int listCount() const override { return static_cast<int>(CATALOG_COUNT); }
  bool hasSearch() const override { return false; }
  void activateIndex(int index) override;
  void buildScreen(UiScreen& screen) override;
  void drawFooter() override;
  bool handleCustomInput() override;
  void onBackButton() override;
  void startBrowse() override;
  void retryBrowse() override { startBrowse(); }
  void performSearch(const std::string&) override {}
  void downloadFinished(bool cancelled) override;
  void wifiSelectionCancelled() override;

  void refreshInstalledFlags();
  void rebuildRowItems();
  HttpDownloader::DownloadError installAppByIndex(int index);
};

}  // namespace apps
