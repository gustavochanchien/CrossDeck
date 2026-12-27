#include "AppRegistry.h"

#include <Memory.h>

#include "BenchmarkActivity.h"
#include "XtAppActivity.h"
#include "XtAppCatalogActivity.h"
#include "activities/plugins/PluginCatalogActivity.h"
#include "activities/reader/ReadingStatsActivity.h"
#include "util/CompactSort.h"

namespace apps {
namespace {

template <typename T>
std::unique_ptr<Activity> makeNative(GfxRenderer& r, MappedInputManager& in) {
  return makeUniqueNoThrow<T>(r, in);
}

std::unique_ptr<Activity> makePlugins(GfxRenderer& r, MappedInputManager& in) {
  return makeUniqueNoThrow<PluginCatalogActivity>(r, in, /*rootMode=*/false);
}

struct NativeAppSpec {
  const char* id;
  const char* name;
  const char* subtitle;
  AppCategory category;
  AppIconId icon;
  ActivityFactoryFn factory;
};

constexpr NativeAppSpec kNativeSpecs[] = {
    {"plugins", "Plugins & Hub", "SD plugins & Plugin Hub", AppCategory::Plugins, AppIconId::Plugins, &makePlugins},
    {"licorice_store", "Get Licorice Apps", "1-click Lua apps & lockscreens", AppCategory::Plugins, AppIconId::Store,
     &makeNative<XtAppCatalogActivity>},
    {"reading_stats", "Reading Stats", "Reading time, streaks & daily goal", AppCategory::Reading, AppIconId::Book,
     &makeNative<ReadingStatsActivity>},
    {"display_bench", "Display Bench", "Refresh, grayscale & diagnostics", AppCategory::Tools, AppIconId::Benchmark,
     &makeNative<BenchmarkActivity>},
};

}  // namespace

AppRegistry& AppRegistry::instance() {
  static AppRegistry reg;
  return reg;
}

void AppRegistry::ensureInitialized() {
  if (initialized) return;
  registerNativeApps();
  scanXtApps();
  loadAppConfig(config);
  ++generation_;
  initialized = true;
}

void AppRegistry::reloadAll() {
  if (!initialized) {
    ensureInitialized();
    return;
  }
  scanXtApps();
  loadAppConfig(config);
  ++generation_;
}

void AppRegistry::refreshXtApps() {
  if (!initialized) {
    ensureInitialized();
    return;
  }
  scanXtApps();
  ++generation_;
}

void AppRegistry::scanXtApps() {
  xtManifests = xtapp::discoverApps();
  xtApps.clear();
  xtApps.reserve(xtManifests.size());
  for (const auto& m : xtManifests) {
    AppDescriptor d;
    d.id = "xtapp:" + m.id;
    d.name = m.displayName;
    d.subtitle = !m.description.empty() ? m.description : ("Lua XTApp" + (m.author.empty() ? "" : " · " + m.author));
    d.author = m.author.empty() ? "Community" : m.author;
    d.version = m.version.empty() ? "1.0" : m.version;
    d.category = AppCategory::Plugins;
    d.source = AppSource::XtApp;
    d.icon = AppIconId::XtApp;
    d.createActivity = nullptr;
    xtApps.push_back(std::move(d));
  }
}

void AppRegistry::registerNativeApps() {
  nativeApps.clear();
  nativeApps.reserve(sizeof(kNativeSpecs) / sizeof(kNativeSpecs[0]));
  for (const auto& s : kNativeSpecs) {
    AppDescriptor d;
    d.id = s.id;
    d.name = s.name;
    d.subtitle = s.subtitle;
    d.author = "CrossDeck";
    d.version = "2.0";
    d.category = s.category;
    d.source = AppSource::Native;
    d.icon = s.icon;
    d.createActivity = s.factory;
    nativeApps.push_back(std::move(d));
  }
}

std::vector<const AppDescriptor*> AppRegistry::allApps() const {
  std::vector<const AppDescriptor*> list;
  list.reserve(nativeApps.size() + xtApps.size());
  for (const auto& a : nativeApps) list.push_back(&a);
  for (const auto& a : xtApps) list.push_back(&a);

  compact::stableSort(list.begin(), list.end(), [this](const AppDescriptor* a, const AppDescriptor* b) {
    const int ra = config.pinnedRank(a->id);
    const int rb = config.pinnedRank(b->id);
    if (ra >= 0 && rb >= 0) return ra < rb;
    if (ra >= 0) return true;
    if (rb >= 0) return false;
    return false;
  });
  return list;
}

std::vector<const AppDescriptor*> AppRegistry::visibleApps(const int categoryFilter) const {
  std::vector<const AppDescriptor*> list;
  for (const auto* app : allApps()) {
    if (config.isDisabled(app->id)) continue;
    if (categoryFilter >= 0 && static_cast<int>(app->category) != categoryFilter) {
      continue;
    }
    list.push_back(app);
  }
  return list;
}

const AppDescriptor* AppRegistry::findById(const std::string& id) const {
  for (const auto& a : nativeApps) {
    if (a.id == id) return &a;
  }
  for (const auto& a : xtApps) {
    if (a.id == id) return &a;
  }
  return nullptr;
}

const xtapp::XtAppManifest* AppRegistry::findXtManifest(const std::string& id) const {
  for (size_t i = 0; i < xtApps.size() && i < xtManifests.size(); ++i) {
    if (xtApps[i].id == id || xtManifests[i].id == id) {
      return &xtManifests[i];
    }
  }
  return nullptr;
}

std::unique_ptr<Activity> AppRegistry::createAppActivity(const std::string& id, GfxRenderer& renderer,
                                                         MappedInputManager& mappedInput) const {
  for (const auto& a : nativeApps) {
    if (a.id == id && a.createActivity) return a.createActivity(renderer, mappedInput);
  }
  for (size_t i = 0; i < xtApps.size() && i < xtManifests.size(); ++i) {
    if (xtApps[i].id == id) {
      return makeUniqueNoThrow<XtAppActivity>(renderer, mappedInput, xtManifests[i]);
    }
  }
  return nullptr;
}

void AppRegistry::setEnabled(const std::string& id, const bool enabled) {
  config.setEnabled(id, enabled);
  saveAppConfig(config);
}

void AppRegistry::togglePinned(const std::string& id) {
  config.setPinned(id, !config.isPinned(id));
  saveAppConfig(config);
}

bool AppRegistry::movePinned(const std::string& id, const int delta) {
  if (!config.movePinned(id, delta)) return false;
  saveAppConfig(config);
  return true;
}

void AppRegistry::setCompactDrawer(const bool compact) {
  config.compactDrawer = compact;
  saveAppConfig(config);
}

size_t AppRegistry::enabledCount() const {
  size_t c = 0;
  for (const auto& a : nativeApps) {
    if (!config.isDisabled(a.id)) ++c;
  }
  for (const auto& a : xtApps) {
    if (!config.isDisabled(a.id)) ++c;
  }
  return c;
}

}  // namespace apps
