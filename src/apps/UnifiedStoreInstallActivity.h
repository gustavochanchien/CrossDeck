#pragma once

#include <string>

#include "UnifiedStore.h"
#include "activities/CatalogActivity.h"

namespace apps {

// One-shot Wi-Fi installer for the unified Apps -> Store tab.
// Supports two modes:
//   1. InstallPackage: downloads a Licorice XTApp (/xtapps/<id>/) or CrossPoint
//      Plugin (existing plugin dir or /.crosspoint/plugins/<id>/) atomically.
//   2. SyncPluginHubCatalog: fetches catalog.json into
//      /.crosspoint/pluginhub_catalog_cache.json and returns to the Store tab.
class UnifiedStoreInstallActivity final : public CatalogActivity {
 public:
  enum class Mode : uint8_t {
    InstallPackage = 0,
    SyncPluginHubCatalog = 1,
  };

  // Mode 1: 1-click install of a Licorice XTApp or CrossPoint Plugin.
  UnifiedStoreInstallActivity(GfxRenderer& renderer, MappedInputManager& mappedInput, StorePackage pkg);

  // Mode 2: fetch & cache CrossPoint Plugin Hub catalog.json.
  UnifiedStoreInstallActivity(GfxRenderer& renderer, MappedInputManager& mappedInput);

  void onEnter() override;
  void onExit() override;

 private:
  Mode mode = Mode::SyncPluginHubCatalog;
  StorePackage package;
  std::string doneTitle;
  std::string lastErrorReason;
  std::string wifiDiagLine;
  std::string heapDiagLine;

  int listCount() const override { return 0; }
  bool hasSearch() const override { return false; }
  void activateIndex(int) override {}
  void buildScreen(UiScreen& screen) override;
  void drawFooter() override;
  bool handleCustomInput() override;
  void onBackButton() override;
  void startBrowse() override;
  void retryBrowse() override { startBrowse(); }
  void performSearch(const std::string&) override {}
  void downloadFinished(bool cancelled) override;
  void wifiSelectionCancelled() override;

  HttpDownloader::DownloadError installPackage();
  HttpDownloader::DownloadError syncPluginHubCatalog();
};

}  // namespace apps
