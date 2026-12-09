#include "AppRegistry.h"

#include <Memory.h>

#include <algorithm>
#include <cstdio>

#include "WasmAppActivity.h"
#include "activities/anki/AnkiActivity.h"
#include "util/AnkiStore.h"

namespace apps {

AppRegistry& AppRegistry::instance() {
  static AppRegistry reg;
  return reg;
}

void AppRegistry::ensureInitialized() {
  if (initialized) return;
  registerNativeApps();
  loadAppConfig(config);
  loadWasmApps();
  initialized = true;
}

void AppRegistry::reloadAll() {
  if (!initialized) {
    ensureInitialized();
    return;
  }
  loadAppConfig(config);
  loadWasmApps();
}

void AppRegistry::registerNativeApps() {
  nativeApps.clear();

  // App #1: Native Anki Flashcards (migrated into the unified CrossInkApp platform)
  AppDescriptor ankiApp;
  ankiApp.id = "anki";
  ankiApp.name = "Anki";
  ankiApp.subtitle = "Spaced-repetition flashcards";
  ankiApp.author = "CrossInk";
  ankiApp.version = "1.0";
  ankiApp.category = AppCategory::Study;
  ankiApp.source = AppSource::Native;
  ankiApp.icon = AppIconId::Anki;
  ankiApp.supportsWidget = true;
  ankiApp.createActivity = [](GfxRenderer& r, MappedInputManager& in) -> std::unique_ptr<Activity> {
    return makeUniqueNoThrow<AnkiActivity>(r, in);
  };
  ankiApp.getWidgetSummary = []() -> AppWidgetSummary {
    AppWidgetSummary ws;
    const anki::Summary s = anki::loadSummary();
    ws.valid = true;
    ws.title = "Anki";
    char buf[48];
    if (s.totalCards == 0) {
      ws.line1 = "No decks yet";
      ws.line2 = "Drop .apkg via Companion App";
    } else {
      const unsigned ready = static_cast<unsigned>(s.totalDue + s.totalNew);
      std::snprintf(buf, sizeof(buf), "%u due · %u/%u today", ready,
                    static_cast<unsigned>(s.doneToday), static_cast<unsigned>(s.dailyGoal));
      ws.line1 = buf;
      std::snprintf(buf, sizeof(buf), "%u decks · %ud streak", static_cast<unsigned>(s.deckCount),
                    static_cast<unsigned>(s.streakDays));
      ws.line2 = buf;
    }
    return ws;
  };
  nativeApps.push_back(std::move(ankiApp));
}

void AppRegistry::loadWasmApps() {
  wasmApps.clear();
  std::vector<WasmAppManifest> manifests;
  if (!scanInstalledWasmApps(manifests)) return;

  wasmApps.reserve(manifests.size());
  for (const auto& m : manifests) {
    AppDescriptor desc;
    desc.id = m.id;
    desc.name = m.name;
    desc.subtitle = m.subtitle.empty() ? "WASM App" : m.subtitle;
    desc.author = m.author;
    desc.version = m.version;
    desc.category = m.category;
    desc.source = AppSource::Wasm;
    desc.icon = AppIconId::Wasm;
    desc.supportsWidget = false;
    desc.wasmPath = m.wasmPath;
    desc.wasmBytes = m.wasmBytes;
    const WasmAppManifest copy = m;
    desc.createActivity = [copy](GfxRenderer& r, MappedInputManager& in) -> std::unique_ptr<Activity> {
      return makeUniqueNoThrow<WasmAppActivity>(r, in, copy);
    };
    wasmApps.push_back(std::move(desc));
  }
}

std::vector<const AppDescriptor*> AppRegistry::allApps() const {
  std::vector<const AppDescriptor*> list;
  list.reserve(nativeApps.size() + wasmApps.size());
  for (const auto& a : nativeApps) list.push_back(&a);
  for (const auto& a : wasmApps) list.push_back(&a);

  std::stable_sort(list.begin(), list.end(), [this](const AppDescriptor* a, const AppDescriptor* b) {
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
    if (categoryFilter >= 0) {
      if (categoryFilter == static_cast<int>(AppCategory::Wasm)) {
        if (app->source != AppSource::Wasm) continue;
      } else if (static_cast<int>(app->category) != categoryFilter) {
        continue;
      }
    }
    list.push_back(app);
  }
  return list;
}

const AppDescriptor* AppRegistry::findById(const std::string& id) const {
  for (const auto& a : nativeApps) {
    if (a.id == id) return &a;
  }
  for (const auto& a : wasmApps) {
    if (a.id == id) return &a;
  }
  return nullptr;
}

std::unique_ptr<Activity> AppRegistry::createAppActivity(const std::string& id, GfxRenderer& renderer,
                                                         MappedInputManager& mappedInput) const {
  const AppDescriptor* desc = findById(id);
  if (!desc || !desc->createActivity) return nullptr;
  return desc->createActivity(renderer, mappedInput);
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

void AppRegistry::setActiveWidget(const std::string& id) {
  config.activeWidgetId = id;
  saveAppConfig(config);
}

size_t AppRegistry::enabledCount() const {
  size_t count = 0;
  for (const auto& a : nativeApps) {
    if (!config.isDisabled(a.id)) ++count;
  }
  for (const auto& a : wasmApps) {
    if (!config.isDisabled(a.id)) ++count;
  }
  return count;
}

size_t AppRegistry::wasmCount() const { return wasmApps.size(); }

}  // namespace apps
