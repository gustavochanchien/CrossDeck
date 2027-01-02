#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "AppIcon.h"
#include "UnifiedStore.h"
#include "activities/UiTabListActivity.h"
#include "components/OptionPopup.h"

namespace apps {

// Unified 2-tab Apps Hub:
//   Tab 0 (Installed): Licorice XTApps, CrossPoint Plugins, and built-in tools
//                      with inline OptionPopup management (lockscreen, pin, hide/uninstall).
//   Tab 1 (Store):     Search, filter, and 1-click install from both Licorice XTApps
//                      and the cached CrossPoint Plugin Hub catalog.
class AppDrawerActivity final : public UiTabListActivity {
 public:
  explicit AppDrawerActivity(GfxRenderer& renderer, MappedInputManager& mappedInput, int initialTab = 0,
                             StoreFilter initialFilter = StoreFilter::Featured);

  void onEnter() override;

 protected:
  int listCount() const override;
  void buildScreen(UiScreen& screen) override;
  void activateIndex(int index) override;
  void onRowLongPress(int index) override;
  int tabCount() const override { return TAB_COUNT; }
  int activeTab() const override { return activeTabIndex; }
  const char* tabLabel(int index) const override;
  void onTabAction(int index) override;
  void stepTab(int direction) override;
  bool handleCustomInput() override;
  bool handleButtons() override;
  const char* headerTitle() const override;
  void drawFooter() override;
  void render(RenderLock&& lock) override;

 private:
  static constexpr int TAB_INSTALLED = 0;
  static constexpr int TAB_STORE = 1;
  static constexpr int TAB_COUNT = 2;

  enum class InstalledKind : uint8_t {
    XtApp = 0,
    CrossPointPlugin = 1,
    BuiltinTool = 2,
  };

  struct InstalledEntry {
    InstalledKind kind = InstalledKind::BuiltinTool;
    std::string pinId;
    std::string itemId;
    std::string title;
    std::string subtitle;
    std::string badge;
    std::string installedVersion;
    std::string remoteVersion;
    bool hasUpdate = false;
    std::string pluginDir;
    std::string iconDir;
    AppIconBitmap icon;
    bool lockscreenCapable = false;
    bool isActiveLockscreen = false;
    uint32_t lockscreenIntervalSec = 60;
    bool isWebOnlyPlugin = false;
  };

  int initialTab = TAB_INSTALLED;
  int activeTabIndex = TAB_INSTALLED;
  uint32_t seenGeneration = 0;

  // Tab 0 (Installed) state
  std::vector<InstalledEntry> installedEntries;
  std::string activeLockscreenId;
  bool hasHiddenBuiltinTools = false;
  CrossDeckCatalogCache crossDeckVersions;
  size_t xtAppUpdateCount = 0;
  size_t updatablePackageCount = 0;
  std::string headerTitleBuf;
  bool triedOnlineCatalogRefresh = false;

  // Tab 1 (Store) state
  std::vector<StorePackage> storePackages;
  std::vector<bool> storeInstalled;
  std::vector<std::string> storeInstalledVersion;
  std::vector<bool> storeHasUpdate;
  std::vector<size_t> filteredStoreIndices;
  bool hasPluginHubCache = false;
  size_t pluginHubCachedCount = 0;
  StoreFilter storeFilter = StoreFilter::Featured;
  std::string storeQuery;

  // Rendered row storage (kept alive across renders so ListItem const char* pointers stay valid)
  std::vector<std::string> rowLabels;
  std::vector<std::string> rowSubtitles;
  std::vector<std::string> rowValues;
  std::vector<AppIconBitmap> rowIcons;
  std::vector<bool> rowHasIcon;
  std::vector<freeink::ui::ListItem> rowItems;
  bool rowsDirty = true;

  bool lockNextConfirmRelease = false;
  bool lockNextBackRelease = false;
  OptionPopup optionPopup;

  void reloadAllData();
  void reloadAllDataLocked();
  void releaseDataForChild();
  void refreshVersionStateLocked();
  void refreshStoreInstalledFlagsLocked();
  const StorePackage* findCrossDeckStorePackage(const std::string& xtId) const;
  void applyStoreFilterLocked();
  void rebuildRowItemsLocked();
  void switchTabTo(int targetTab);

  // Installed row mapping:
  // When >= 1 update is ready: Row 0 = Update <App> / Update All (N), Row 1 = Check for Updates.
  // When 0 updates ready:      Row 0 = Check for Updates.
  bool hasUpdateAllRow() const { return updatablePackageCount >= 1; }
  int installedRowOffset() const { return hasUpdateAllRow() ? 2 : 1; }
  bool isInstalledUpdateAllRow(int index) const { return hasUpdateAllRow() && index == 0; }
  bool isInstalledCheckUpdatesRow(int index) const { return hasUpdateAllRow() ? (index == 1) : (index == 0); }
  int installedEntryIndexForRow(int index) const;
  std::vector<StorePackage> collectUpdatableXtApps() const;

  // Store row mapping
  int storePackageRowOffset() const { return hasPluginHubCache ? 2 : 3; }
  bool isStoreSyncRow(int index) const;
  int storePackageIndexForRow(int index) const;

  // Launch & manage actions
  void launchInstalledEntry(const InstalledEntry& entry);
  void launchXtAppById(const std::string& xtId);
  void launchCrossPointPlugin(const std::string& pluginName);
  void launchBuiltinTool(const std::string& toolId);
  void launchStoreInstall(const StorePackage& pkg, bool returnToInstalled = false);
  void launchCheckAppUpdates();
  void launchUpdateAllApps();
  void launchPluginHubSync();
  void openStoreSearch();
  void showInstalledOptions(int entryIndex);
  void showStorePackageOptions(size_t pkgIdx);
  void confirmUninstallXtApp(const std::string& xtId, const std::string& title);
  void confirmUninstallPlugin(const std::string& pluginName, const std::string& pluginDir, const std::string& title);

  void drawPositionReadout() const;
  void drawHoldHelp() const;
};

}  // namespace apps
