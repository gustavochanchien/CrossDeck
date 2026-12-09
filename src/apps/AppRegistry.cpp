#include "AppRegistry.h"

#include <Memory.h>

#include <algorithm>
#include <cstdio>

#include "CalculatorActivity.h"
#include "DailyQuotesActivity.h"
#include "FluidLabActivity.h"
#include "Magic8BallActivity.h"
#include "MinesweeperActivity.h"
#include "QrWalletActivity.h"
#include "TodoActivity.h"
#include "WasmAppActivity.h"
#include "ZMachineActivity.h"
#include "activities/anki/AnkiActivity.h"
#include "util/AnkiStore.h"
#include "util/DailySnippetStore.h"
#include "util/TodoStore.h"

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

  // App #2: To-Do List (Wi-Fi / PWA sync on update + Zero-Wi-Fi QR export)
  AppDescriptor todoApp;
  todoApp.id = "todo";
  todoApp.name = "To-Do List";
  todoApp.subtitle = "Tasks synced with your phone";
  todoApp.author = "CrossInk";
  todoApp.version = "1.0";
  todoApp.category = AppCategory::Tools;
  todoApp.source = AppSource::Native;
  todoApp.icon = AppIconId::Todo;
  todoApp.supportsWidget = true;
  todoApp.createActivity = [](GfxRenderer& r, MappedInputManager& in) -> std::unique_ptr<Activity> {
    return makeUniqueNoThrow<TodoActivity>(r, in);
  };
  todoApp.getWidgetSummary = []() -> AppWidgetSummary {
    AppWidgetSummary ws;
    const todo::TodoSummary s = todo::loadSummary();
    ws.valid = true;
    ws.title = "To-Do";
    char buf[48];
    if (s.openCount == 0 && s.doneCount == 0) {
      ws.line1 = "No tasks yet";
      ws.line2 = "Add in Companion App";
    } else if (s.openCount == 0) {
      std::snprintf(buf, sizeof(buf), "All %u tasks done!", static_cast<unsigned>(s.doneCount));
      ws.line1 = buf;
      ws.line2 = "Nice work";
    } else {
      std::snprintf(buf, sizeof(buf), "%u open · %u done", static_cast<unsigned>(s.openCount),
                    static_cast<unsigned>(s.doneCount));
      ws.line1 = buf;
      ws.line2 = s.topOpenText;
    }
    return ws;
  };
  nativeApps.push_back(std::move(todoApp));

  // App #3: QR Wallet (Links, Wi-Fi codes, cleaned photo QR codes)
  AppDescriptor qrApp;
  qrApp.id = "qr_wallet";
  qrApp.name = "QR Wallet";
  qrApp.subtitle = "Saved links, Wi-Fi & passes";
  qrApp.author = "CrossInk";
  qrApp.version = "1.0";
  qrApp.category = AppCategory::Tools;
  qrApp.source = AppSource::Native;
  qrApp.icon = AppIconId::Qr;
  qrApp.supportsWidget = false;
  qrApp.createActivity = [](GfxRenderer& r, MappedInputManager& in) -> std::unique_ptr<Activity> {
    return makeUniqueNoThrow<QrWalletActivity>(r, in);
  };
  nativeApps.push_back(std::move(qrApp));

  // App #4: Daily Quotes & Dictionary (/quotes SD folder, multi-file & cadence picker)
  AppDescriptor quotesApp;
  quotesApp.id = "daily_quotes";
  quotesApp.name = "Daily Quotes";
  quotesApp.subtitle = "Quotes, words & med terms";
  quotesApp.author = "CrossInk";
  quotesApp.version = "1.0";
  quotesApp.category = AppCategory::Study;
  quotesApp.source = AppSource::Native;
  quotesApp.icon = AppIconId::Book;
  quotesApp.supportsWidget = true;
  quotesApp.createActivity = [](GfxRenderer& r, MappedInputManager& in) -> std::unique_ptr<Activity> {
    return makeUniqueNoThrow<DailyQuotesActivity>(r, in);
  };
  quotesApp.getWidgetSummary = []() -> AppWidgetSummary {
    AppWidgetSummary ws;
    daily::DailySnippet sn;
    if (daily::resolveCurrentSnippet(false, sn)) {
      ws.valid = true;
      ws.title = sn.sourceLabel;
      ws.line1 = sn.title.empty() ? sn.body : sn.title;
      ws.line2 = sn.title.empty() ? sn.attribution : sn.body;
    }
    return ws;
  };
  nativeApps.push_back(std::move(quotesApp));

  // App #5: Calculator (Scientific & RPN-friendly expression evaluator + history tape)
  AppDescriptor calcApp;
  calcApp.id = "calculator";
  calcApp.name = "Calculator";
  calcApp.subtitle = "Scientific math & history tape";
  calcApp.author = "CrossInk";
  calcApp.version = "1.0";
  calcApp.category = AppCategory::Tools;
  calcApp.source = AppSource::Native;
  calcApp.icon = AppIconId::Calc;
  calcApp.supportsWidget = false;
  calcApp.createActivity = [](GfxRenderer& r, MappedInputManager& in) -> std::unique_ptr<Activity> {
    return makeUniqueNoThrow<CalculatorActivity>(r, in);
  };
  nativeApps.push_back(std::move(calcApp));

  // App #6: Magic 8-Ball (IMU shake detector + classic 20 mystic answers)
  AppDescriptor eightBallApp;
  eightBallApp.id = "magic_8ball";
  eightBallApp.name = "Magic 8-Ball";
  eightBallApp.subtitle = "Shake X3 or tap to ask fate";
  eightBallApp.author = "CrossInk";
  eightBallApp.version = "1.0";
  eightBallApp.category = AppCategory::Games;
  eightBallApp.source = AppSource::Native;
  eightBallApp.icon = AppIconId::Dice;
  eightBallApp.supportsWidget = false;
  eightBallApp.createActivity = [](GfxRenderer& r, MappedInputManager& in) -> std::unique_ptr<Activity> {
    return makeUniqueNoThrow<Magic8BallActivity>(r, in);
  };
  nativeApps.push_back(std::move(eightBallApp));

  // App #7: IMU Fluid Simulation & E-Ink Refresh Lab
  AppDescriptor fluidApp;
  fluidApp.id = "fluid_lab";
  fluidApp.name = "IMU Fluid Lab";
  fluidApp.subtitle = "Gravity particles & Hz refresh test";
  fluidApp.author = "CrossInk";
  fluidApp.version = "1.0";
  fluidApp.category = AppCategory::Tools;
  fluidApp.source = AppSource::Native;
  fluidApp.icon = AppIconId::Fluid;
  fluidApp.supportsWidget = false;
  fluidApp.createActivity = [](GfxRenderer& r, MappedInputManager& in) -> std::unique_ptr<Activity> {
    return makeUniqueNoThrow<FluidLabActivity>(r, in);
  };
  nativeApps.push_back(std::move(fluidApp));

  // App #8: Minesweeper (3 difficulties, 3x3 safe start, best-time tracking)
  AppDescriptor mineApp;
  mineApp.id = "minesweeper";
  mineApp.name = "Minesweeper";
  mineApp.subtitle = "Classic puzzle with best times";
  mineApp.author = "CrossInk";
  mineApp.version = "1.0";
  mineApp.category = AppCategory::Games;
  mineApp.source = AppSource::Native;
  mineApp.icon = AppIconId::Minesweeper;
  mineApp.supportsWidget = false;
  mineApp.createActivity = [](GfxRenderer& r, MappedInputManager& in) -> std::unique_ptr<Activity> {
    return makeUniqueNoThrow<MinesweeperActivity>(r, in);
  };
  nativeApps.push_back(std::move(mineApp));

  // App #9: Interactive Fiction (Z-Machine v3/v4/v5 engine for Hitchhiker's Guide & /games/*.z3/.z5)
  AppDescriptor zmApp;
  zmApp.id = "zmachine";
  zmApp.name = "Interactive Fiction";
  zmApp.subtitle = "Hitchhiker's & /games .z3/.z5";
  zmApp.author = "CrossInk";
  zmApp.version = "1.0";
  zmApp.category = AppCategory::Games;
  zmApp.source = AppSource::Native;
  zmApp.icon = AppIconId::Book;
  zmApp.supportsWidget = false;
  zmApp.createActivity = [](GfxRenderer& r, MappedInputManager& in) -> std::unique_ptr<Activity> {
    return makeUniqueNoThrow<ZMachineActivity>(r, in);
  };
  nativeApps.push_back(std::move(zmApp));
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
