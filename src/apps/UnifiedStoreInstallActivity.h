#pragma once

#include <cstddef>
#include <string>
#include <vector>

#include "UnifiedStore.h"
#include "activities/CatalogActivity.h"

namespace apps {

// One-shot Wi-Fi installer & updater for the unified Apps Hub.
// Supports four modes:
//   1. InstallPackage: downloads a CrossDeck/Licorice XTApp (/xtapps/<id>/) or CrossPoint
//      Plugin (existing plugin dir or /.crosspoint/plugins/<id>/) atomically.
//   2. SyncPluginHubCatalog: refreshes CrossDeck app versions and fetches catalog.json into
//      /.crosspoint/pluginhub_catalog_cache.json, then returns to the Store tab.
//   3. CheckAppUpdates: fast Wi-Fi check calling apps::fetchCrossDeckCatalogVersions() ONLY
//      (skips the full Plugin Hub download), reporting update count and returning to Installed.
//   4. UpdateAllPackages: iterates through outdated CrossDeck XTApps, preserving
//      /xtapps/<id>/files/ and invalidating stale .luac caches on each.
class UnifiedStoreInstallActivity final : public CatalogActivity {
 public:
  enum class Mode : uint8_t {
    InstallPackage = 0,
    SyncPluginHubCatalog = 1,
    CheckAppUpdates = 2,
    UpdateAllPackages = 3,
  };

  enum class ReturnTab : uint8_t {
    Store = 0,
    Installed = 1,
  };

  // Mode 1: 1-click install/update of a CrossDeck/Licorice XTApp or CrossPoint Plugin.
  UnifiedStoreInstallActivity(GfxRenderer& renderer, MappedInputManager& mappedInput, StorePackage pkg,
                              ReturnTab returnTab = ReturnTab::Store);

  // Mode 2 / Mode 3: SyncPluginHubCatalog (default) or fast CheckAppUpdates.
  UnifiedStoreInstallActivity(GfxRenderer& renderer, MappedInputManager& mappedInput,
                              Mode mode = Mode::SyncPluginHubCatalog, ReturnTab returnTab = ReturnTab::Store);

  // Mode 4: batch update multiple outdated CrossDeck XTApps.
  UnifiedStoreInstallActivity(GfxRenderer& renderer, MappedInputManager& mappedInput,
                              std::vector<StorePackage> batchPackages, ReturnTab returnTab = ReturnTab::Installed);

  void onEnter() override;
  void onExit() override;

 private:
  Mode mode = Mode::SyncPluginHubCatalog;
  ReturnTab returnTab = ReturnTab::Store;
  StorePackage package;
  std::vector<StorePackage> batchPackages;
  size_t batchResumeIndex = 0;
  size_t batchUpdatedCount = 0;
  size_t checkedUpdateCount = 0;
  size_t checkedInstalledCount = 0;
  std::vector<StorePackage> checkedUpdatablePackages;
  bool wasUpdate = false;
  std::string doneTitle;
  std::string doneDetail;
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

  HttpDownloader::DownloadError installSinglePackage(StorePackage& pkg, const std::string& progressTitle);
  HttpDownloader::DownloadError installPackage();
  HttpDownloader::DownloadError updateAllPackages();
  HttpDownloader::DownloadError checkAppUpdates();
  HttpDownloader::DownloadError syncPluginHubCatalog();
};

}  // namespace apps
