#include "AppDrawerActivity.h"

#include <BoardConfig.h>
#include <GfxRenderer.h>
#include <HalStorage.h>
#include <I18n.h>
#include <Logging.h>
#include <Memory.h>

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <utility>

#include "AppRegistry.h"
#include "CrossPointSettings.h"
#include "UnifiedStoreInstallActivity.h"
#include "XtAppActivity.h"
#include "XtAppStore.h"
#include "activities/plugins/PluginCatalogActivity.h"
#include "activities/util/ConfirmationActivity.h"
#include "activities/util/KeyboardEntryActivity.h"
#include "components/UITheme.h"
#include "fontIds.h"
#include "util/CompactSort.h"
#include "util/HoldGestures.h"
#include "util/PluginEvents.h"
#include "util/PluginLocations.h"

namespace fui = freeink::ui;

namespace apps {
namespace {

constexpr int SIDE_PADDING = 12;
constexpr unsigned long LONG_PRESS_MS = hold_gestures::LONG_MS;

int bottomCornerClearance() {
  const auto& board = BoardConfig::ACTIVE;
  return board.bottomCornerRadius != 0 ? board.bottomCornerRadius : board.cornerRadius;
}

bool asciiEqualsIgnoreCase(const std::string& a, const char* b) {
  size_t i = 0;
  for (; i < a.size() && b[i] != '\0'; ++i) {
    if (std::tolower(static_cast<unsigned char>(a[i])) != std::tolower(static_cast<unsigned char>(b[i]))) {
      return false;
    }
  }
  return i == a.size() && b[i] == '\0';
}

bool isSafePluginUninstallDir(const std::string& name, const std::string& dir) {
  if (name.empty() || name == "." || name == ".." || name.find_first_of("/\\") != std::string::npos) {
    return false;
  }
  for (const char* root : PluginLocations::ROOTS) {
    if (dir == std::string(root) + "/" + name) return true;
  }
  return false;
}

std::string stripLeadingV(const std::string& ver) {
  if (!ver.empty() && (ver[0] == 'v' || ver[0] == 'V')) {
    return ver.substr(1);
  }
  return ver;
}

std::string trimWhitespace(const std::string& s) {
  size_t start = 0;
  while (start < s.size() && std::isspace(static_cast<unsigned char>(s[start]))) ++start;
  size_t end = s.size();
  while (end > start && std::isspace(static_cast<unsigned char>(s[end - 1]))) --end;
  return s.substr(start, end - start);
}

}  // namespace

AppDrawerActivity::AppDrawerActivity(GfxRenderer& renderer, MappedInputManager& mappedInput, const int initialTab,
                                     const StoreFilter initialFilter)
    : UiTabListActivity("AppDrawer", renderer, mappedInput, /*wantsTouchLongPress=*/true),
      initialTab(std::clamp(initialTab, TAB_INSTALLED, TAB_STORE)),
      storeFilter(initialFilter) {
  tabPillMaxPad = 12;
}

const char* AppDrawerActivity::headerTitle() const {
  return headerTitleBuf.empty() ? tr(STR_APPS) : headerTitleBuf.c_str();
}

const char* AppDrawerActivity::tabLabel(const int index) const {
  return (index == TAB_STORE) ? "Store" : tr(STR_INSTALLED);
}

int AppDrawerActivity::listCount() const { return static_cast<int>(rowItems.size()); }

int AppDrawerActivity::installedEntryIndexForRow(const int index) const {
  const int rel = index - installedRowOffset();
  if (rel < 0 || rel >= static_cast<int>(installedEntries.size())) return -1;
  return rel;
}

std::vector<StorePackage> AppDrawerActivity::collectUpdatableXtApps() const {
  std::vector<StorePackage> out;
  for (const auto& inst : installedEntries) {
    if (inst.kind != InstalledKind::XtApp || !inst.hasUpdate) continue;
    const StorePackage* pkg = findCrossDeckStorePackage(inst.itemId);
    if (pkg != nullptr) {
      out.push_back(*pkg);
    }
  }
  return out;
}

bool AppDrawerActivity::isStoreSyncRow(const int index) const {
  if (!hasPluginHubCache) return index == 2;
  return index == 2 + static_cast<int>(filteredStoreIndices.size());
}

int AppDrawerActivity::storePackageIndexForRow(const int index) const {
  const int rel = index - storePackageRowOffset();
  if (rel < 0 || rel >= static_cast<int>(filteredStoreIndices.size())) return -1;
  return static_cast<int>(filteredStoreIndices[static_cast<size_t>(rel)]);
}

void AppDrawerActivity::onEnter() {
  RenderLock lock(*this);
  activeTabIndex = initialTab;
  triedOnlineCatalogRefresh = false;
  optionPopup.dismiss();
  UiTabListActivity::onEnter();
  AppRegistry::instance().ensureInitialized();
  reloadAllDataLocked();
  if (listCount() > 0) {
    activeNav().reset(1);
  }
  lockNextConfirmRelease = mappedInput.isPressed(MappedInputManager::Button::Confirm);
  lockNextBackRelease = mappedInput.isPressed(MappedInputManager::Button::Back);
  requestUpdate(true);
}

void AppDrawerActivity::reloadAllData() {
  RenderLock lock(*this);
  reloadAllDataLocked();
}

void AppDrawerActivity::reloadAllDataLocked() {
  auto& reg = AppRegistry::instance();
  reg.reloadAll();
  seenGeneration = reg.generation();

  xtapp::XtLockscreenSelection lockSel;
  activeLockscreenId = xtapp::loadLockscreenSelection(lockSel) ? lockSel.appId : "";
  loadCrossDeckCatalogVersions(crossDeckVersions);

  installedEntries.clear();
  hasHiddenBuiltinTools = false;

  // 1. Installed Licorice XTApps
  const auto allRegApps = reg.allApps();
  for (const AppDescriptor* d : allRegApps) {
    if (!d || d->source != AppSource::XtApp) continue;
    const xtapp::XtAppManifest* m = reg.findXtManifest(d->id);
    if (!m) continue;
    InstalledEntry e;
    e.kind = InstalledKind::XtApp;
    e.pinId = d->id;
    e.itemId = m->id;
    e.title = m->displayName;
    e.installedVersion = m->version;
    const bool isX3Port = (m->author == "CrossDeck X3 PORT");
    const bool isLicoriceTouch = (m->author != "CrossDeck" && !isX3Port);
    const std::string baseDesc =
        !m->description.empty() ? m->description : (!m->author.empty() ? m->author : "Lua XTApp");
    e.subtitle = isX3Port ? ("[X3 PORT] " + baseDesc) : (isLicoriceTouch ? ("[Licorice · Touch] " + baseDesc) : baseDesc);
    e.lockscreenCapable = m->lockscreenEnabled;
    e.lockscreenIntervalSec = m->lockscreenIntervalSec;
    e.isActiveLockscreen = (!activeLockscreenId.empty() && activeLockscreenId == m->id);
    e.badge = e.isActiveLockscreen
                  ? "Lockscreen"
                  : (isX3Port ? "X3 PORT" : (isLicoriceTouch ? "Licorice" : (e.lockscreenCapable ? "Widget" : "App")));
    e.iconDir = m->rootDir;
    if (!loadAppIconFromDir(e.iconDir, e.icon) && !renderBuiltinAppIcon(e.itemId, e.icon)) {
      renderMonogramIcon(e.title, e.icon);
    }
    installedEntries.push_back(std::move(e));
  }

  // 2. Installed CrossPoint Plugins (excluding pluginhub and quarantined .installing dirs)
  const auto rawPlugins = PluginLocations::scanPluginsOnDisk();
  std::vector<PluginLocations::Entry> validPlugins;
  validPlugins.reserve(rawPlugins.size());
  for (const auto& p : rawPlugins) {
    if (asciiEqualsIgnoreCase(p.name, "pluginhub")) continue;
    if (!PluginLocations::isDiscoverableEntry(PluginLocations::isPluginQuarantined(p.dir), p.hasPluginJs, p.hasDevice,
                                              p.hasManifest)) {
      continue;
    }
    validPlugins.push_back(p);
  }
  const auto pluginRefs = discoverPlugins(validPlugins);
  for (const auto& ref : pluginRefs) {
    InstalledEntry e;
    e.kind = InstalledKind::CrossPointPlugin;
    e.pinId = "plugin:" + ref.name;
    e.itemId = ref.name;
    e.title = ref.title;
    e.isWebOnlyPlugin = (ref.deviceKind == PluginLocations::DeviceKind::None);
    e.subtitle =
        !ref.description.empty() ? ref.description : (e.isWebOnlyPlugin ? tr(STR_PLUGIN_WEB_ONLY) : "CrossPoint Plugin");
    e.badge = e.isWebOnlyPlugin ? "Web" : "Plugin";
    e.pluginDir = ref.dir;
    e.iconDir = ref.dir;
    loadOrRenderAppIcon(e.iconDir, e.title, e.icon);
    installedEntries.push_back(std::move(e));
  }

  // 3. Built-in Tools (Reading Stats, Display Bench) if not hidden
  for (const AppDescriptor* d : allRegApps) {
    if (!d || d->source != AppSource::Native) continue;
    if (!reg.isEnabled(d->id)) {
      hasHiddenBuiltinTools = true;
      continue;
    }
    InstalledEntry e;
    e.kind = InstalledKind::BuiltinTool;
    e.pinId = d->id;
    e.itemId = d->id;
    e.title = d->name;
    e.subtitle = d->subtitle;
    e.badge = "Tool";
    if (!renderBuiltinAppIcon(e.itemId, e.icon)) {
      renderMonogramIcon(e.title, e.icon);
    }
    installedEntries.push_back(std::move(e));
  }

  // Pinned items float to the top in pinned rank order.
  compact::stableSort(installedEntries.begin(), installedEntries.end(),
                      [&reg](const InstalledEntry& a, const InstalledEntry& b) {
                        const int ra = reg.userConfig().pinnedRank(a.pinId);
                        const int rb = reg.userConfig().pinnedRank(b.pinId);
                        if (ra >= 0 && rb >= 0) return ra < rb;
                        if (ra >= 0) return true;
                        if (rb >= 0) return false;
                        return false;
                      });

  // 4. Unified Store packages: CrossDeck XTApps + 12 Licorice XTApps + Plugin Hub (or curated Suggested plugins)
  storePackages = curatedCrossDeckPackages();
  {
    auto licoricePkgs = curatedLicoricePackages();
    storePackages.reserve(storePackages.size() + licoricePkgs.size());
    for (auto& p : licoricePkgs) storePackages.push_back(std::move(p));
  }
  hasPluginHubCache = hasCachedPluginHubCatalog();
  pluginHubCachedCount = 0;
  if (hasPluginHubCache) {
    std::vector<StorePackage> hubPkgs;
    if (loadCachedPluginHubCatalog(hubPkgs, /*summaryOnly=*/true) && !hubPkgs.empty()) {
      pluginHubCachedCount = hubPkgs.size();
      storePackages.reserve(storePackages.size() + hubPkgs.size());
      for (auto& p : hubPkgs) storePackages.push_back(std::move(p));
    } else {
      hasPluginHubCache = false;
    }
  }
  if (!hasPluginHubCache) {
    auto suggestedPlugins = curatedSuggestedPlugins();
    storePackages.reserve(storePackages.size() + suggestedPlugins.size());
    for (auto& p : suggestedPlugins) storePackages.push_back(std::move(p));
  }

  refreshVersionStateLocked();
  applyStoreFilterLocked();
  rebuildRowItemsLocked();
}

void AppDrawerActivity::refreshVersionStateLocked() {
  applyCrossDeckCatalogVersions(storePackages, crossDeckVersions);

  xtAppUpdateCount = 0;
  updatablePackageCount = 0;
  for (auto& inst : installedEntries) {
    inst.remoteVersion.clear();
    inst.hasUpdate = false;
    if (inst.kind != InstalledKind::XtApp) continue;
    inst.remoteVersion = remoteVersionForApp(crossDeckVersions, inst.itemId);
    if (!inst.remoteVersion.empty() && isVersionNewer(inst.installedVersion, inst.remoteVersion)) {
      inst.hasUpdate = true;
      ++xtAppUpdateCount;
      if (findCrossDeckStorePackage(inst.itemId) != nullptr) {
        ++updatablePackageCount;
      }
    }
  }

  if (xtAppUpdateCount > 0) {
    char buf[48];
    std::snprintf(buf, sizeof(buf), "%s · %u %s", tr(STR_APPS), static_cast<unsigned>(xtAppUpdateCount),
                  (xtAppUpdateCount == 1) ? "update" : "updates");
    headerTitleBuf = buf;
  } else {
    headerTitleBuf.clear();
  }

  refreshStoreInstalledFlagsLocked();
}

const StorePackage* AppDrawerActivity::findCrossDeckStorePackage(const std::string& xtId) const {
  for (const auto& pkg : storePackages) {
    if (pkg.kind == StorePackageKind::CrossDeckXtApp && pkg.id == xtId) {
      return &pkg;
    }
  }
  return nullptr;
}

void AppDrawerActivity::refreshStoreInstalledFlagsLocked() {
  storeInstalled.assign(storePackages.size(), false);
  storeInstalledVersion.assign(storePackages.size(), std::string{});
  storeHasUpdate.assign(storePackages.size(), false);
  for (size_t i = 0; i < storePackages.size(); ++i) {
    const auto& pkg = storePackages[i];
    const InstalledKind wantedKind =
        (pkg.kind == StorePackageKind::CrossPointPlugin) ? InstalledKind::CrossPointPlugin : InstalledKind::XtApp;
    for (const auto& inst : installedEntries) {
      if (inst.kind == wantedKind && inst.itemId == pkg.id) {
        storeInstalled[i] = true;
        storeInstalledVersion[i] = inst.installedVersion;
        if (pkg.kind == StorePackageKind::CrossDeckXtApp && !pkg.version.empty() &&
            isVersionNewer(inst.installedVersion, pkg.version)) {
          storeHasUpdate[i] = true;
        }
        break;
      }
    }
  }
}

void AppDrawerActivity::applyStoreFilterLocked() {
  const StoreFilter effectiveFilter =
      (!storeQuery.empty() && storeFilter == StoreFilter::Featured) ? StoreFilter::All : storeFilter;
  filteredStoreIndices = filterStorePackages(storePackages, effectiveFilter, storeQuery);
}

void AppDrawerActivity::rebuildRowItemsLocked() {
  closeRouting();
  rowLabels.clear();
  rowSubtitles.clear();
  rowValues.clear();
  rowIcons.clear();
  rowHasIcon.clear();
  rowItems.clear();

  const auto& reg = AppRegistry::instance();

  if (activeTabIndex == TAB_INSTALLED) {
    const size_t n = installedEntries.size();
    const size_t utilRows = hasUpdateAllRow() ? 2u : 1u;
    const size_t total = utilRows + n;
    rowLabels.reserve(total);
    rowSubtitles.reserve(total);
    rowValues.reserve(total);
    rowIcons.reserve(total);
    rowHasIcon.reserve(total);
    rowItems.reserve(total);

    // Row 0 (when >= 1 installed XTApp has an update): immediate 1-tap Update row at the very top.
    if (hasUpdateAllRow()) {
      if (updatablePackageCount == 1) {
        const InstalledEntry* single = nullptr;
        for (const auto& e : installedEntries) {
          if (e.kind == InstalledKind::XtApp && e.hasUpdate && findCrossDeckStorePackage(e.itemId) != nullptr) {
            single = &e;
            break;
          }
        }
        if (single) {
          rowLabels.push_back("Update " + single->title);
          const std::string verDiff = !single->installedVersion.empty()
                                          ? ("v" + stripLeadingV(single->installedVersion) + " -> v" +
                                             stripLeadingV(single->remoteVersion) + " · Keeps saved files")
                                          : ("Update to v" + stripLeadingV(single->remoteVersion));
          rowSubtitles.push_back(verDiff);
        } else {
          rowLabels.emplace_back("Update 1 App");
          rowSubtitles.emplace_back("Update outdated app (keeps saved files)");
        }
      } else {
        char allBuf[40];
        std::snprintf(allBuf, sizeof(allBuf), "Update All (%u)", static_cast<unsigned>(updatablePackageCount));
        rowLabels.emplace_back(allBuf);
        rowSubtitles.emplace_back("Update all outdated apps (keeps saved files)");
      }
      rowValues.emplace_back("Update");
      rowIcons.emplace_back();
      rowHasIcon.push_back(false);
    }

    // Fast CrossDeck app update check (checks and offers 1-tap Update Now over the same Wi-Fi session).
    rowLabels.emplace_back("Check for Updates");
    if (xtAppUpdateCount > 0) {
      char subBuf[64];
      std::snprintf(subBuf, sizeof(subBuf), "%u update%s ready · Recheck via Wi-Fi",
                    static_cast<unsigned>(xtAppUpdateCount), xtAppUpdateCount == 1 ? "" : "s");
      rowSubtitles.emplace_back(subBuf);
    } else if (!crossDeckVersions.entries.empty()) {
      rowSubtitles.emplace_back("Up to date · Check & update apps via Wi-Fi");
    } else {
      rowSubtitles.emplace_back("Check & update CrossDeck apps via Wi-Fi");
    }
    rowValues.emplace_back("Wi-Fi");
    rowIcons.emplace_back();
    rowHasIcon.push_back(false);

    for (size_t i = 0; i < n; ++i) {
      const auto& e = installedEntries[i];
      rowLabels.push_back(reg.isPinned(e.pinId) ? ("* " + e.title) : e.title);
      if (e.hasUpdate) {
        const std::string verDiff = !e.installedVersion.empty()
                                        ? ("Update " + e.installedVersion + " -> " + e.remoteVersion)
                                        : ("Update -> " + e.remoteVersion);
        rowSubtitles.push_back(e.subtitle.empty() ? verDiff : (verDiff + " · " + e.subtitle));
        rowValues.push_back("[Update] " + e.remoteVersion);
      } else {
        rowSubtitles.push_back(e.subtitle);
        rowValues.push_back(e.badge);
      }
      rowIcons.push_back(e.icon);
      rowHasIcon.push_back(true);
    }
  } else {
    const size_t pkgCount = filteredStoreIndices.size();
    const size_t total = 2 + pkgCount + 1;  // Search + Filter + packages + Sync/Refresh
    rowLabels.reserve(total);
    rowSubtitles.reserve(total);
    rowValues.reserve(total);
    rowIcons.reserve(total);
    rowHasIcon.reserve(total);
    rowItems.reserve(total);

    // Row 0: Search
    if (storeQuery.empty()) {
      rowLabels.emplace_back("Search apps & plugins...");
      rowSubtitles.emplace_back("");
      rowValues.emplace_back(">");
    } else {
      rowLabels.push_back("Search: \"" + storeQuery + "\"");
      rowSubtitles.emplace_back("Hold Select to clear");
      rowValues.emplace_back("Clear");
    }
    rowIcons.emplace_back();
    rowHasIcon.push_back(false);

    // Row 1: Filter
    rowLabels.push_back(std::string("Filter: ") + storeFilterLabel(storeFilter));
    rowSubtitles.emplace_back("");
    char countBuf[24];
    std::snprintf(countBuf, sizeof(countBuf), "%u shown", static_cast<unsigned>(pkgCount));
    rowValues.emplace_back(countBuf);
    rowIcons.emplace_back();
    rowHasIcon.push_back(false);

    // Row 2 (when uncached): Sync Store & CrossPoint Plugin Hub
    if (!hasPluginHubCache) {
      rowLabels.emplace_back("Sync Store & Plugin Hub");
      rowSubtitles.emplace_back("Check CrossDeck updates & fetch 60+ plugins");
      rowValues.emplace_back("Wi-Fi");
      rowIcons.emplace_back();
      rowHasIcon.push_back(false);
    }

    // Matching packages from CrossDeck, Licorice XTApps, and CrossPoint Plugins
    for (const size_t idx : filteredStoreIndices) {
      const auto& pkg = storePackages[idx];
      const bool installed = (idx < storeInstalled.size()) && storeInstalled[idx];
      const bool hasUpdate = (idx < storeHasUpdate.size()) && storeHasUpdate[idx];
      rowLabels.push_back(pkg.title);
      std::string tag;
      if (pkg.kind == StorePackageKind::LicoriceXtApp) {
        tag = pkg.isLockscreen ? "[Licorice · Touch · Lock] " : "[Licorice · Touch] ";
      } else if (pkg.kind == StorePackageKind::CrossDeckXtApp && pkg.isX3Port) {
        tag = pkg.isLockscreen ? "[X3 PORT · Lock] " : "[X3 PORT] ";
      } else if (pkg.kind == StorePackageKind::CrossDeckXtApp) {
        tag = pkg.isLockscreen ? "[CrossDeck · Lock] " : "[CrossDeck] ";
      } else {
        tag = "[Plugin] ";
      }
      rowSubtitles.push_back(tag + pkg.description);
      if (hasUpdate) {
        if (idx < storeInstalledVersion.size() && !storeInstalledVersion[idx].empty()) {
          rowValues.push_back("Update (" + storeInstalledVersion[idx] + "->" + pkg.version + ")");
        } else {
          rowValues.push_back("Update (" + pkg.version + ")");
        }
      } else if (installed) {
        rowValues.emplace_back("Installed");
      } else if (pkg.kind == StorePackageKind::CrossPointPlugin) {
        rowValues.emplace_back("Plugin");
      } else if (pkg.isX3Port) {
        rowValues.emplace_back("X3 PORT");
      } else if (pkg.kind == StorePackageKind::CrossDeckXtApp) {
        rowValues.emplace_back("CrossDeck");
      } else if (pkg.usesTouch) {
        rowValues.emplace_back("Licorice/Touch");
      } else {
        rowValues.emplace_back("Licorice");
      }

      AppIconBitmap icon;
      bool copiedInstalled = false;
      if (installed) {
        const InstalledKind wantedKind =
            (pkg.kind == StorePackageKind::CrossPointPlugin) ? InstalledKind::CrossPointPlugin : InstalledKind::XtApp;
        for (const auto& inst : installedEntries) {
          if (inst.kind == wantedKind && inst.itemId == pkg.id) {
            icon = inst.icon;
            copiedInstalled = true;
            break;
          }
        }
      }
      if (!copiedInstalled && !renderBuiltinAppIcon(pkg.id, icon)) {
        renderMonogramIcon(pkg.title, icon);
      }
      rowIcons.push_back(icon);
      rowHasIcon.push_back(true);
    }

    // Bottom row (when cached): compact Refresh Store & Plugin Hub row
    if (hasPluginHubCache) {
      char refreshBuf[48];
      std::snprintf(refreshBuf, sizeof(refreshBuf), "Refresh Store & Hub (%u)",
                    static_cast<unsigned>(pluginHubCachedCount));
      rowLabels.emplace_back(refreshBuf);
      rowSubtitles.emplace_back("Check CrossDeck app updates & new plugins");
      rowValues.emplace_back("Wi-Fi");
      rowIcons.emplace_back();
      rowHasIcon.push_back(false);
    }
  }

  for (size_t i = 0; i < rowLabels.size(); ++i) {
    fui::ListItem item;
    item.label = rowLabels[i].c_str();
    item.subtitle = rowSubtitles[i].empty() ? nullptr : rowSubtitles[i].c_str();
    item.value = rowValues[i].empty() ? nullptr : rowValues[i].c_str();
    if (i < rowHasIcon.size() && rowHasIcon[i] && i < rowIcons.size()) {
      item.icon = fui::BitmapRef{rowIcons[i].bits, AppIconBitmap::kSize, AppIconBitmap::kSize,
                                 fui::BitmapFormat::BW1, /*progmem=*/false};
    }
    item.actionValue = static_cast<int16_t>(i);
    rowItems.push_back(item);
  }

  const int maxRing = static_cast<int>(rowItems.size());
  if (activeNav().selected > maxRing) {
    activeNav().selected = maxRing;
  }
  rowsDirty = false;
}

void AppDrawerActivity::switchTabTo(const int targetTab) {
  const int clamped = std::clamp(targetTab, TAB_INSTALLED, TAB_STORE);
  if (clamped == activeTabIndex) return;
  {
    RenderLock lock(*this);
    const bool wasInList = (ringPos() > 0);
    activeTabIndex = clamped;
    // Pure in-RAM tab switch: zero SD rescans.
    rebuildRowItemsLocked();
    if (wasInList && activeNav().selected == 0 && listCount() > 0) {
      activeNav().selected = 1;
    }
  }
  requestUpdate();
}

void AppDrawerActivity::onTabAction(const int index) { switchTabTo(index); }

void AppDrawerActivity::stepTab(const int direction) {
  switchTabTo((activeTabIndex + TAB_COUNT + direction) % TAB_COUNT);
}

void AppDrawerActivity::releaseDataForChild() {
  RenderLock lock(*this);
  installedEntries.clear();
  installedEntries.shrink_to_fit();
  crossDeckVersions.entries.clear();
  crossDeckVersions.entries.shrink_to_fit();
  storePackages.clear();
  storePackages.shrink_to_fit();
  storeInstalled.clear();
  storeInstalled.shrink_to_fit();
  storeInstalledVersion.clear();
  storeInstalledVersion.shrink_to_fit();
  storeHasUpdate.clear();
  storeHasUpdate.shrink_to_fit();
  filteredStoreIndices.clear();
  filteredStoreIndices.shrink_to_fit();
  rowLabels.clear();
  rowLabels.shrink_to_fit();
  rowSubtitles.clear();
  rowSubtitles.shrink_to_fit();
  rowValues.clear();
  rowValues.shrink_to_fit();
  rowIcons.clear();
  rowIcons.shrink_to_fit();
  rowHasIcon.clear();
  rowHasIcon.shrink_to_fit();
  rowItems.clear();
  rowItems.shrink_to_fit();
  rowsDirty = true;
}

void AppDrawerActivity::launchXtAppById(const std::string& xtId) {
  xtapp::XtAppManifest manifest;
  const xtapp::XtAppManifest* cached = AppRegistry::instance().findXtManifest("xtapp:" + xtId);
  if (cached) {
    manifest = *cached;
  } else if (!xtapp::findAppById(xtId, manifest)) {
    LOG_ERR("APPS", "XTApp manifest not found: %s", xtId.c_str());
    return;
  }
  // Free Apps/Store vectors before entering Lua so ESP32-C3 gets maximum SRAM.
  releaseDataForChild();
  auto act = makeUniqueNoThrow<XtAppActivity>(renderer, mappedInput, manifest);
  if (!act) {
    LOG_ERR("APPS", "OOM: XtAppActivity");
    reloadAllData();
    return;
  }
  app.clearTapFlash();
  startActivityForResult(std::move(act), [this](const ActivityResult&) {
    reloadAllData();
    requestUpdate();
  });
}

void AppDrawerActivity::launchCrossPointPlugin(const std::string& pluginName) {
  if (SETTINGS.pluginsEnabled == 0) {
    SETTINGS.pluginsEnabled = 1;
    SETTINGS.saveToFile();
  }
  const std::string targetName = pluginName;
  releaseDataForChild();
  auto act = makeUniqueNoThrow<PluginCatalogActivity>(renderer, mappedInput, /*rootMode=*/false, targetName);
  if (!act) {
    LOG_ERR("APPS", "OOM: PluginCatalogActivity");
    reloadAllData();
    return;
  }
  app.clearTapFlash();
  startActivityForResult(std::move(act), [this](const ActivityResult&) {
    reloadAllData();
    requestUpdate();
  });
}

void AppDrawerActivity::launchBuiltinTool(const std::string& toolId) {
  const std::string targetId = toolId;
  releaseDataForChild();
  auto act = AppRegistry::instance().createAppActivity(targetId, renderer, mappedInput);
  if (!act) {
    reloadAllData();
    return;
  }
  app.clearTapFlash();
  startActivityForResult(std::move(act), [this](const ActivityResult&) {
    reloadAllData();
    requestUpdate();
  });
}

void AppDrawerActivity::launchInstalledEntry(const InstalledEntry& entry) {
  switch (entry.kind) {
    case InstalledKind::XtApp:
      launchXtAppById(entry.itemId);
      break;
    case InstalledKind::CrossPointPlugin:
      launchCrossPointPlugin(entry.itemId);
      break;
    case InstalledKind::BuiltinTool:
    default:
      launchBuiltinTool(entry.itemId);
      break;
  }
}

void AppDrawerActivity::launchStoreInstall(const StorePackage& pkg, const bool returnToInstalled) {
  StorePackage pkgCopy = pkg;
  releaseDataForChild();
  const auto retTab = returnToInstalled ? UnifiedStoreInstallActivity::ReturnTab::Installed
                                        : UnifiedStoreInstallActivity::ReturnTab::Store;
  auto installer = makeUniqueNoThrow<UnifiedStoreInstallActivity>(renderer, mappedInput, std::move(pkgCopy), retTab);
  if (!installer) {
    LOG_ERR("APPS", "OOM: UnifiedStoreInstallActivity");
    reloadAllData();
    return;
  }
  app.clearTapFlash();
  startActivityForResult(std::move(installer), [this](const ActivityResult&) {
    reloadAllData();
    requestUpdate();
  });
}

void AppDrawerActivity::launchCheckAppUpdates() {
  releaseDataForChild();
  auto checker = makeUniqueNoThrow<UnifiedStoreInstallActivity>(
      renderer, mappedInput, UnifiedStoreInstallActivity::Mode::CheckAppUpdates,
      UnifiedStoreInstallActivity::ReturnTab::Installed);
  if (!checker) {
    LOG_ERR("APPS", "OOM: UnifiedStoreInstallActivity check updates");
    reloadAllData();
    return;
  }
  app.clearTapFlash();
  startActivityForResult(std::move(checker), [this](const ActivityResult&) {
    reloadAllData();
    requestUpdate();
  });
}

void AppDrawerActivity::launchUpdateAllApps() {
  auto pkgs = collectUpdatableXtApps();
  if (pkgs.empty()) return;
  if (pkgs.size() == 1) {
    launchStoreInstall(pkgs.front(), /*returnToInstalled=*/true);
    return;
  }
  releaseDataForChild();
  auto updater = makeUniqueNoThrow<UnifiedStoreInstallActivity>(
      renderer, mappedInput, std::move(pkgs), UnifiedStoreInstallActivity::ReturnTab::Installed);
  if (!updater) {
    LOG_ERR("APPS", "OOM: UnifiedStoreInstallActivity update all");
    reloadAllData();
    return;
  }
  app.clearTapFlash();
  startActivityForResult(std::move(updater), [this](const ActivityResult&) {
    reloadAllData();
    requestUpdate();
  });
}

void AppDrawerActivity::launchPluginHubSync() {
  releaseDataForChild();
  auto syncer = makeUniqueNoThrow<UnifiedStoreInstallActivity>(renderer, mappedInput);
  if (!syncer) {
    LOG_ERR("APPS", "OOM: UnifiedStoreInstallActivity sync");
    reloadAllData();
    return;
  }
  app.clearTapFlash();
  startActivityForResult(std::move(syncer), [this](const ActivityResult&) {
    reloadAllData();
    requestUpdate();
  });
}

void AppDrawerActivity::openStoreSearch() {
  const std::string initialQuery = storeQuery;
  releaseDataForChild();
  auto kb = makeUniqueNoThrow<KeyboardEntryActivity>(renderer, mappedInput, tr(STR_SEARCH), initialQuery, 48);
  if (!kb) {
    LOG_ERR("APPS", "OOM: KeyboardEntryActivity");
    reloadAllData();
    return;
  }
  app.clearTapFlash();
  startActivityForResult(std::move(kb), [this](const ActivityResult& res) {
    {
      RenderLock lock(*this);
      if (!res.isCancelled) {
        if (const auto* kr = std::get_if<KeyboardResult>(&res.data)) {
          storeQuery = trimWhitespace(kr->text);
        }
      }
      reloadAllDataLocked();
      activeNav().selected = 1;
      activeNav().top = 0;
    }
    requestUpdate();
  });
}

void AppDrawerActivity::confirmUninstallXtApp(const std::string& xtId, const std::string& title) {
  auto confirmation = makeUniqueNoThrow<ConfirmationActivity>(
      renderer, mappedInput, "Uninstall", "Remove " + title + " from SD card?", tr(STR_CANCEL), "Uninstall");
  if (!confirmation) {
    LOG_ERR("APPS", "OOM: uninstall XTApp confirmation");
    return;
  }
  app.clearTapFlash();
  startActivityForResult(std::move(confirmation), [this, xtId](const ActivityResult& res) {
    if (!res.isCancelled) {
      xtapp::uninstallApp(xtId);
      AppRegistry::instance().refreshXtApps();
      reloadAllData();
    }
    requestUpdate();
  });
}

void AppDrawerActivity::confirmUninstallPlugin(const std::string& pluginName, const std::string& pluginDir,
                                               const std::string& title) {
  if (!isSafePluginUninstallDir(pluginName, pluginDir)) {
    LOG_ERR("APPS", "Refusing unsafe plugin uninstall path: %s", pluginDir.c_str());
    return;
  }
  auto confirmation = makeUniqueNoThrow<ConfirmationActivity>(
      renderer, mappedInput, "Uninstall", "Remove " + title + " from SD card?", tr(STR_CANCEL), "Uninstall");
  if (!confirmation) {
    LOG_ERR("APPS", "OOM: uninstall plugin confirmation");
    return;
  }
  app.clearTapFlash();
  startActivityForResult(std::move(confirmation), [this, pluginDir](const ActivityResult& res) {
    if (!res.isCancelled) {
      if (Storage.exists(pluginDir.c_str()) && !Storage.removeDir(pluginDir.c_str())) {
        LOG_ERR("APPS", "Failed removing plugin dir: %s", pluginDir.c_str());
      }
      pluginevents::refreshSubscriptions();
      reloadAllData();
    }
    requestUpdate();
  });
}

void AppDrawerActivity::showInstalledOptions(const int entryIndex) {
  if (entryIndex < 0 || entryIndex >= static_cast<int>(installedEntries.size())) return;
  const InstalledEntry entry = installedEntries[static_cast<size_t>(entryIndex)];
  const bool pinned = AppRegistry::instance().isPinned(entry.pinId);
  const StorePackage* updatePkgPtr =
      (entry.kind == InstalledKind::XtApp && entry.hasUpdate) ? findCrossDeckStorePackage(entry.itemId) : nullptr;
  const bool canUpdate = (updatePkgPtr != nullptr);
  StorePackage updatePkgCopy;
  if (canUpdate) updatePkgCopy = *updatePkgPtr;

  enum class Opt : uint8_t {
    Update,
    UpdateAll,
    Open,
    CheckUpdates,
    ToggleLockscreen,
    TogglePin,
    Hide,
    Uninstall,
    RestoreTools
  };
  std::vector<Opt> opts;
  std::vector<const char*> labels;
  opts.reserve(8);
  labels.reserve(8);

  std::string updateLabel;
  if (canUpdate) {
    updateLabel = "Update to v" + stripLeadingV(entry.remoteVersion);
    opts.push_back(Opt::Update);
    labels.push_back(updateLabel.c_str());
  }

  std::string updateAllLabel;
  if (hasUpdateAllRow()) {
    char buf[40];
    std::snprintf(buf, sizeof(buf), "Update All (%u)", static_cast<unsigned>(updatablePackageCount));
    updateAllLabel = buf;
    opts.push_back(Opt::UpdateAll);
    labels.push_back(updateAllLabel.c_str());
  }

  opts.push_back(Opt::Open);
  labels.push_back("Open");

  if (entry.kind == InstalledKind::XtApp && entry.lockscreenCapable) {
    opts.push_back(Opt::ToggleLockscreen);
    labels.push_back(entry.isActiveLockscreen ? "Clear Lockscreen" : "Set as Lockscreen");
  }

  opts.push_back(Opt::TogglePin);
  labels.push_back(pinned ? "Unpin" : "Pin to Top");

  opts.push_back(Opt::CheckUpdates);
  labels.push_back("Check for Updates");

  if (entry.kind == InstalledKind::BuiltinTool) {
    opts.push_back(Opt::Hide);
    labels.push_back("Hide");
  } else {
    opts.push_back(Opt::Uninstall);
    labels.push_back("Uninstall");
  }

  if (hasHiddenBuiltinTools) {
    opts.push_back(Opt::RestoreTools);
    labels.push_back("Restore Hidden Tools");
  }

  optionPopup.show(entry.title.c_str(), labels.data(), static_cast<int>(labels.size()), 0,
                   [this, opts, entry, updatePkgCopy](const int choice) {
                     if (choice < 0 || choice >= static_cast<int>(opts.size())) return;
                     switch (opts[static_cast<size_t>(choice)]) {
                       case Opt::Update:
                         launchStoreInstall(updatePkgCopy, /*returnToInstalled=*/true);
                         return;
                       case Opt::UpdateAll:
                         launchUpdateAllApps();
                         return;
                       case Opt::Open:
                         launchInstalledEntry(entry);
                         return;
                       case Opt::CheckUpdates:
                         launchCheckAppUpdates();
                         return;
                       case Opt::ToggleLockscreen:
                         if (entry.isActiveLockscreen) {
                           xtapp::clearLockscreenSelection();
                         } else if (xtapp::saveLockscreenSelection({entry.itemId, entry.lockscreenIntervalSec})) {
                           SETTINGS.sleepScreen = CrossPointSettings::SLEEP_SCREEN_MODE::DASHBOARD_SLEEP;
                           SETTINGS.saveToFile();
                         }
                         reloadAllData();
                         requestUpdate();
                         return;
                       case Opt::TogglePin:
                         AppRegistry::instance().togglePinned(entry.pinId);
                         reloadAllData();
                         requestUpdate();
                         return;
                       case Opt::Hide:
                         AppRegistry::instance().setEnabled(entry.pinId, false);
                         reloadAllData();
                         requestUpdate();
                         return;
                       case Opt::Uninstall:
                         if (entry.kind == InstalledKind::XtApp) {
                           confirmUninstallXtApp(entry.itemId, entry.title);
                         } else {
                           confirmUninstallPlugin(entry.itemId, entry.pluginDir, entry.title);
                         }
                         return;
                       case Opt::RestoreTools: {
                         auto& reg = AppRegistry::instance();
                         for (const AppDescriptor* d : reg.allApps()) {
                           if (d && d->source == AppSource::Native && !reg.isEnabled(d->id)) {
                             reg.setEnabled(d->id, true);
                           }
                         }
                         reloadAllData();
                         requestUpdate();
                         return;
                       }
                     }
                   });
  lockNextConfirmRelease = mappedInput.isPressed(MappedInputManager::Button::Confirm);
  requestUpdate();
}

void AppDrawerActivity::showStorePackageOptions(const size_t pkgIdx) {
  if (pkgIdx >= storePackages.size()) return;
  const StorePackage pkg = storePackages[pkgIdx];
  const bool hasUpdate = (pkgIdx < storeHasUpdate.size()) && storeHasUpdate[pkgIdx] && !pkg.version.empty();
  std::string updateLabel;
  const char* opts[3];
  if (hasUpdate) {
    updateLabel = "Update to v" + stripLeadingV(pkg.version);
    opts[0] = updateLabel.c_str();
    opts[1] = "Open";
    opts[2] = "Uninstall";
  } else {
    opts[0] = "Open";
    opts[1] = "Reinstall";
    opts[2] = "Uninstall";
  }
  optionPopup.show(pkg.title.c_str(), opts, 3, 0, [this, pkg, hasUpdate](const int choice) {
    const int openChoice = hasUpdate ? 1 : 0;
    const int installChoice = hasUpdate ? 0 : 1;
    if (choice == openChoice) {
      if (pkg.kind == StorePackageKind::CrossPointPlugin) {
        launchCrossPointPlugin(pkg.id);
      } else {
        launchXtAppById(pkg.id);
      }
    } else if (choice == installChoice) {
      launchStoreInstall(pkg);
    } else if (choice == 2) {
      if (pkg.kind == StorePackageKind::CrossPointPlugin) {
        const std::string dir = PluginLocations::findPluginDirOnDisk(pkg.id.c_str());
        if (!dir.empty()) confirmUninstallPlugin(pkg.id, dir, pkg.title);
      } else {
        confirmUninstallXtApp(pkg.id, pkg.title);
      }
    }
  });
  lockNextConfirmRelease = mappedInput.isPressed(MappedInputManager::Button::Confirm);
  requestUpdate();
}

void AppDrawerActivity::activateIndex(const int index) {
  if (index < 0 || index >= listCount()) return;

  if (activeTabIndex == TAB_INSTALLED) {
    if (isInstalledCheckUpdatesRow(index)) {
      launchCheckAppUpdates();
      return;
    }
    if (isInstalledUpdateAllRow(index)) {
      launchUpdateAllApps();
      return;
    }
    const int entryIdx = installedEntryIndexForRow(index);
    if (entryIdx >= 0) {
      const InstalledEntry entry = installedEntries[static_cast<size_t>(entryIdx)];
      launchInstalledEntry(entry);
    }
    return;
  }

  // Tab 1: Store
  if (index == 0) {
    openStoreSearch();
    return;
  }
  if (index == 1) {
    {
      RenderLock lock(*this);
      storeFilter = nextStoreFilter(storeFilter);
      applyStoreFilterLocked();
      rebuildRowItemsLocked();
      activeNav().selected = 2;  // Keep focus on Filter row (ring index 2 = row 1)
    }
    requestUpdate();
    return;
  }
  if (isStoreSyncRow(index)) {
    launchPluginHubSync();
    return;
  }
  const int pkgIdx = storePackageIndexForRow(index);
  if (pkgIdx < 0 || static_cast<size_t>(pkgIdx) >= storePackages.size()) return;
  const size_t idx = static_cast<size_t>(pkgIdx);
  const bool hasUpdate = (idx < storeHasUpdate.size()) && storeHasUpdate[idx];
  if (hasUpdate) {
    const StorePackage pkg = storePackages[idx];
    launchStoreInstall(pkg);
  } else if (idx < storeInstalled.size() && storeInstalled[idx]) {
    showStorePackageOptions(idx);
  } else {
    const StorePackage pkg = storePackages[idx];
    launchStoreInstall(pkg);
  }
}

void AppDrawerActivity::onRowLongPress(const int index) {
  if (index < 0 || index >= listCount()) return;

  if (activeTabIndex == TAB_INSTALLED) {
    if (isInstalledCheckUpdatesRow(index)) {
      launchCheckAppUpdates();
      return;
    }
    if (isInstalledUpdateAllRow(index)) {
      launchUpdateAllApps();
      return;
    }
    const int entryIdx = installedEntryIndexForRow(index);
    if (entryIdx >= 0) {
      showInstalledOptions(entryIdx);
    }
    return;
  }

  // Tab 1: Store
  if (index == 0) {
    if (!storeQuery.empty()) {
      {
        RenderLock lock(*this);
        storeQuery.clear();
        applyStoreFilterLocked();
        rebuildRowItemsLocked();
        activeNav().selected = 1;
        activeNav().top = 0;
      }
      requestUpdate();
    } else {
      openStoreSearch();
    }
    return;
  }
  const int pkgIdx = storePackageIndexForRow(index);
  if (pkgIdx >= 0 && static_cast<size_t>(pkgIdx) < storePackages.size()) {
    const size_t idx = static_cast<size_t>(pkgIdx);
    if (idx < storeInstalled.size() && storeInstalled[idx]) {
      showStorePackageOptions(idx);
    } else {
      const StorePackage pkg = storePackages[idx];
      launchStoreInstall(pkg);
    }
  }
}

bool AppDrawerActivity::handleCustomInput() {
  if (optionPopup.handleInput(mappedInput, [this] { requestUpdate(); })) return true;

  if (lockNextConfirmRelease) {
    if (mappedInput.wasReleased(MappedInputManager::Button::Confirm) ||
        !mappedInput.isPressed(MappedInputManager::Button::Confirm)) {
      lockNextConfirmRelease = false;
      return true;
    }
  }
  if (lockNextBackRelease) {
    if (mappedInput.wasReleased(MappedInputManager::Button::Back) ||
        !mappedInput.isPressed(MappedInputManager::Button::Back)) {
      lockNextBackRelease = false;
      return true;
    }
  }

  if (AppRegistry::instance().generation() != seenGeneration) {
    reloadAllData();
    requestUpdate();
  }

  // Opportunistic version refresh when entering Store while Wi-Fi is already connected.
  // fetchCrossDeckCatalogVersions() is an instant no-op when Wi-Fi is disconnected.
  if (activeTabIndex == TAB_STORE && !triedOnlineCatalogRefresh) {
    triedOnlineCatalogRefresh = true;
    CrossDeckCatalogCache refreshed;
    if (fetchCrossDeckCatalogVersions(refreshed)) {
      {
        RenderLock lock(*this);
        crossDeckVersions = std::move(refreshed);
        refreshVersionStateLocked();
        rebuildRowItemsLocked();
      }
      requestUpdate();
    }
  }

  return false;
}

bool AppDrawerActivity::handleButtons() {
  const int count = listCount();

  if (mappedInput.wasLongPressed(MappedInputManager::Button::Confirm, LONG_PRESS_MS)) {
    if (ringPos() > 0 && count > 0) {
      onRowLongPress(ringPos() - 1);
    }
    return true;
  }

  if (mappedInput.wasReleased(MappedInputManager::Button::Back)) {
    if (activeTabIndex == TAB_STORE && !storeQuery.empty()) {
      {
        RenderLock lock(*this);
        storeQuery.clear();
        applyStoreFilterLocked();
        rebuildRowItemsLocked();
        activeNav().selected = 1;
        activeNav().top = 0;
      }
      requestUpdate();
      return true;
    }
    onGoHome(HomeMenuItem::APPS);
    return true;
  }

  if (mappedInput.wasReleased(MappedInputManager::Button::Confirm)) {
    if (ringPos() == 0) {
      stepTab(1);
      return true;
    }
    if (count > 0) {
      activateIndex(ringPos() - 1);
    }
    return true;
  }

  return false;
}

void AppDrawerActivity::render(RenderLock&& lock) {
  if (optionPopup.processRender(renderer, mappedInput)) return;
  UiTabListActivity::render(std::move(lock));
}

void AppDrawerActivity::buildScreen(UiScreen& screen) {
  const auto& metrics = UITheme::getInstance().getMetrics();
  constexpr int READOUT_GAP = 4;
  const int16_t readoutReserved = static_cast<int16_t>(renderer.getLineHeight(SMALL_FONT_ID) + READOUT_GAP);
  const Rect area = UITheme::getContentArea(renderer);
  const auto bottomInset = static_cast<int16_t>(renderer.getScreenHeight() - area.y - area.height);

  screen.setContentMarginFromScreen(
      fui::Insets{static_cast<int16_t>(metrics.topPadding + metrics.headerHeight), 0,
                  static_cast<int16_t>(bottomInset + metrics.buttonHintsHeight + readoutReserved), 0});

  buildTabBar(screen);

  if (rowsDirty) {
    rebuildRowItemsLocked();
  }

  if (rowItems.empty()) {
    screen.centeredText("No apps installed. Open Store tab.", screen.theme().bodyText);
    return;
  }

  fui::ListProps props;
  props.items = rowItems.data();
  props.count = static_cast<uint16_t>(rowItems.size());
  props.action = ACTION_ROW;
  props.inputMask = static_cast<uint16_t>(fui::InputTouch | fui::InputLongPress);
  props.iconSize = AppIconBitmap::kSize;
  props.valueInset = 8;
  props.partialTrailingRow = false;
  props.subtitleText = screen.theme().smallText;
  props.subtitleText.maxLines = 1;
  syncTabListViewport(screen, props);
  screen.list(props);
}

void AppDrawerActivity::drawPositionReadout() const {
  const int count = listCount();
  if (count <= 0 || ringPos() <= 0) return;

  char buf[24];
  std::snprintf(buf, sizeof(buf), "%d/%d", ringPos(), count);
  const auto& metrics = UITheme::getInstance().getMetrics();
  const int width = renderer.getTextWidth(SMALL_FONT_ID, buf);
  const Rect area = UITheme::getContentArea(renderer);
  const int right = std::max(renderer.getScreenWidth() - area.x - area.width, bottomCornerClearance());
  const int x = renderer.getScreenWidth() - right - width - SIDE_PADDING;
  const int y = area.y + area.height - metrics.buttonHintsHeight - renderer.getLineHeight(SMALL_FONT_ID);
  renderer.drawText(SMALL_FONT_ID, x, y, buf, true);
}

void AppDrawerActivity::drawHoldHelp() const {
  if (mappedInput.hasTouch()) return;
  const char* help = nullptr;
  if (ringPos() == 0) {
    help = "Select: Switch Tab";
  } else if (activeTabIndex == TAB_INSTALLED && listCount() > 0) {
    const int row = ringPos() - 1;
    if (isInstalledCheckUpdatesRow(row)) {
      help = "Select: Check & update apps";
    } else if (isInstalledUpdateAllRow(row)) {
      help = (updatablePackageCount == 1) ? "Select: Update app now" : "Select: Update all outdated apps";
    } else {
      const int entryIdx = installedEntryIndexForRow(row);
      const bool hasUpd = entryIdx >= 0 && installedEntries[static_cast<size_t>(entryIdx)].hasUpdate;
      help = hasUpd ? "Select: Open · Hold: Update/Manage" : "Select: Open · Hold: Manage";
    }
  } else if (activeTabIndex == TAB_STORE) {
    const int row = ringPos() - 1;
    if (row == 0 && !storeQuery.empty()) {
      help = "Hold Select: Clear search";
    } else if (row == 1) {
      help = "Select: Cycle filter";
    } else {
      const int pkgIdx = storePackageIndexForRow(row);
      const bool hasUpd = pkgIdx >= 0 && static_cast<size_t>(pkgIdx) < storeHasUpdate.size() &&
                          storeHasUpdate[static_cast<size_t>(pkgIdx)];
      help = hasUpd ? "Select: Update · Hold: Options" : "Select: Install · Hold: Options";
    }
  }
  if (!help) return;

  const auto& metrics = UITheme::getInstance().getMetrics();
  const int lineHeight = renderer.getLineHeight(SMALL_FONT_ID);
  const Rect area = UITheme::getContentArea(renderer);
  const int left = std::max(area.x, bottomCornerClearance());
  const int y = area.y + area.height - metrics.buttonHintsHeight - lineHeight;
  GUI.drawHelpText(renderer,
                   Rect{left + SIDE_PADDING, y, renderer.getScreenWidth() - left * 2 - SIDE_PADDING * 2 - 48,
                        lineHeight},
                   help);
}

void AppDrawerActivity::drawFooter() {
  drawPositionReadout();
  drawHoldHelp();

  const bool onTabs = (ringPos() == 0);
  const char* backLabel = (activeTabIndex == TAB_STORE && !storeQuery.empty()) ? "Clear" : tr(STR_HOME);
  const char* confirmLabel = tr(STR_SELECT);
  if (onTabs) {
    confirmLabel = (activeTabIndex == TAB_INSTALLED) ? "Store" : tr(STR_INSTALLED);
  } else if (activeTabIndex == TAB_INSTALLED) {
    const int row = ringPos() - 1;
    if (isInstalledCheckUpdatesRow(row)) {
      confirmLabel = "Check";
    } else if (isInstalledUpdateAllRow(row)) {
      confirmLabel = (updatablePackageCount == 1) ? "Update" : tr(STR_UPDATE_ALL);
    } else {
      confirmLabel = tr(STR_OPEN);
    }
  } else {
    const int row = ringPos() - 1;
    if (row == 0) {
      confirmLabel = tr(STR_SEARCH);
    } else if (row == 1) {
      confirmLabel = "Filter";
    } else if (isStoreSyncRow(row)) {
      confirmLabel = "Sync";
    } else {
      const int pkgIdx = storePackageIndexForRow(row);
      const bool hasUpd = pkgIdx >= 0 && static_cast<size_t>(pkgIdx) < storeHasUpdate.size() &&
                          storeHasUpdate[static_cast<size_t>(pkgIdx)];
      const bool inst = pkgIdx >= 0 && static_cast<size_t>(pkgIdx) < storeInstalled.size() &&
                        storeInstalled[static_cast<size_t>(pkgIdx)];
      confirmLabel = hasUpd ? "Update" : (inst ? "Options" : tr(STR_INSTALL));
    }
  }

  if (!BoardConfig::hasHorizontalKeys()) {
    const auto labels = mappedInput.mapLabels(backLabel, confirmLabel, tr(STR_DIR_UP), tr(STR_DIR_DOWN));
    GUI.drawButtonHints(renderer, labels.btn1, labels.btn2, labels.btn3, labels.btn4);
    return;
  }

  const bool sideHoriz = mappedInput.usesHorizontalSideButtonsInMenus();
  const auto hints =
      mappedInput.mapMenuHints(backLabel, confirmLabel, sideHoriz ? tr(STR_DIR_UP) : "^",
                               sideHoriz ? tr(STR_DIR_DOWN) : "v", sideHoriz ? "<" : tr(STR_DIR_LEFT),
                               sideHoriz ? ">" : tr(STR_DIR_RIGHT));
  GUI.drawButtonHints(renderer, hints.front.btn1, hints.front.btn2, hints.front.btn3, hints.front.btn4);
  GUI.drawSideButtonHints(renderer, hints.sideTop, hints.sideBottom);
}

}  // namespace apps
