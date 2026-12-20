#include "AppRegistry.h"

#include "util/CompactSort.h"

#include <Memory.h>

#include <algorithm>
#include <cstdio>

#include "BattleshipActivity.h"
#include "BenchmarkActivity.h"
#include "CalculatorActivity.h"
#include "ChessActivity.h"
#include "DailyQuotesActivity.h"
#include "FreeBooksActivity.h"
#include "Magic8BallActivity.h"
#include "MastermindActivity.h"
#include "MinesweeperActivity.h"
#include "NekoLiteActivity.h"
#include "QrWalletActivity.h"
#include "TicTacToeActivity.h"
#include "TodoActivity.h"
#include "WasmAppActivity.h"
#include "ZMachineActivity.h"
#include "activities/anki/AnkiActivity.h"
#include "activities/reader/ReadingStatsActivity.h"
#include "util/AnkiStore.h"
#include "util/DailySnippetStore.h"
#include "util/TodoStore.h"

namespace apps {
namespace {

template <typename T>
std::unique_ptr<Activity> makeNative(GfxRenderer& r, MappedInputManager& in) {
  return makeUniqueNoThrow<T>(r, in);
}

AppWidgetSummary ankiWidgetSummary() {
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
}

AppWidgetSummary todoWidgetSummary() {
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
}

AppWidgetSummary quotesWidgetSummary() {
  AppWidgetSummary ws;
  daily::DailySnippet sn;
  if (daily::resolveCurrentSnippet(false, sn)) {
    ws.valid = true;
    ws.title = sn.sourceLabel;
    ws.line1 = sn.title.empty() ? sn.body : sn.title;
    ws.line2 = sn.title.empty() ? sn.attribution : sn.body;
  }
  return ws;
}

struct NativeAppSpec {
  const char* id;
  const char* name;
  const char* subtitle;
  AppCategory category;
  AppIconId icon;
  ActivityFactoryFn factory;
  WidgetSummaryFn widget;
};

constexpr NativeAppSpec kNativeSpecs[] = {
    {"anki", "Anki", "Spaced-repetition flashcards", AppCategory::Study, AppIconId::Anki, &makeNative<AnkiActivity>,
     &ankiWidgetSummary},
    {"todo", "To-Do List", "Tasks synced with your phone", AppCategory::Tools, AppIconId::Todo,
     &makeNative<TodoActivity>, &todoWidgetSummary},
    {"qr_wallet", "QR Wallet", "Saved links, Wi-Fi & passes", AppCategory::Tools, AppIconId::Qr,
     &makeNative<QrWalletActivity>, nullptr},
    {"daily_quotes", "Daily Quotes", "Quotes, words & med terms", AppCategory::Study, AppIconId::Book,
     &makeNative<DailyQuotesActivity>, &quotesWidgetSummary},
    {"reading_stats", "Reading Stats", "Reading time, streaks & daily goal", AppCategory::Study, AppIconId::Book,
     &makeNative<ReadingStatsActivity>, nullptr},
    {"neko_lite", "Neko-Lite", "MangaDex downloader & reader", AppCategory::Study, AppIconId::Book,
     &makeNative<NekoLiteActivity>, nullptr},
    {"free_books", "FreeBooks", "Public-domain EPUBs & classics", AppCategory::Study, AppIconId::Book,
     &makeNative<FreeBooksActivity>, nullptr},
    {"calculator", "Calculator", "Scientific math & history tape", AppCategory::Tools, AppIconId::Calc,
     &makeNative<CalculatorActivity>, nullptr},
    {"magic_8ball", "Magic 8-Ball", "Shake X3 or tap to ask fate", AppCategory::Games, AppIconId::Dice,
     &makeNative<Magic8BallActivity>, nullptr},
    {"display_bench", "Display Bench", "Refresh, grayscale & diagnostics", AppCategory::Tools, AppIconId::Benchmark,
     &makeNative<BenchmarkActivity>, nullptr},
    {"minesweeper", "Minesweeper", "Classic puzzle with best times", AppCategory::Games, AppIconId::Minesweeper,
     &makeNative<MinesweeperActivity>, nullptr},
    {"zmachine", "Interactive Fiction", "Hitchhiker's & /games .z3/.z5", AppCategory::Games, AppIconId::Book,
     &makeNative<ZMachineActivity>, nullptr},
    {"tictactoe", "Tic-Tac-Toe", "Solo AI, Pass & Play & P2P", AppCategory::Games, AppIconId::Gamepad,
     &makeNative<TicTacToeActivity>, nullptr},
    {"mastermind", "Code Breaker", "Guess the 4-symbol sequence", AppCategory::Games, AppIconId::Gamepad,
     &makeNative<MastermindActivity>, nullptr},
    {"battleship", "Battleship", "8x8 naval duel · AI & P2P", AppCategory::Games, AppIconId::Gamepad,
     &makeNative<BattleshipActivity>, nullptr},
    {"chess", "Chess", "Full rules · 2-ply AI & P2P", AppCategory::Games, AppIconId::Gamepad,
     &makeNative<ChessActivity>, nullptr},
};

}  // namespace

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
  nativeApps.reserve(sizeof(kNativeSpecs) / sizeof(kNativeSpecs[0]));
  for (const auto& s : kNativeSpecs) {
    AppDescriptor d;
    d.id = s.id;
    d.name = s.name;
    d.subtitle = s.subtitle;
    d.author = "CrossDeck";
    d.version = "1.0";
    d.category = s.category;
    d.source = AppSource::Native;
    d.icon = s.icon;
    d.supportsWidget = (s.widget != nullptr);
    d.createActivity = s.factory;
    d.getWidgetSummary = s.widget;
    nativeApps.push_back(std::move(d));
  }
}

void AppRegistry::loadWasmApps() {
  wasmApps.clear();
  wasmManifests.clear();
  ++generation_;
  if (!scanInstalledWasmApps(wasmManifests)) return;

  // Drop any WASM app whose id collides with a built-in native app (APP-12).
  wasmManifests.erase(
      std::remove_if(wasmManifests.begin(), wasmManifests.end(),
                     [this](const WasmAppManifest& m) {
                       return std::any_of(nativeApps.begin(), nativeApps.end(),
                                          [&](const AppDescriptor& n) { return n.id == m.id; });
                     }),
      wasmManifests.end());

  wasmApps.reserve(wasmManifests.size());
  for (const auto& m : wasmManifests) {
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
    wasmApps.push_back(std::move(desc));
  }
}

std::vector<const AppDescriptor*> AppRegistry::allApps() const {
  std::vector<const AppDescriptor*> list;
  list.reserve(nativeApps.size() + wasmApps.size());
  for (const auto& a : nativeApps) list.push_back(&a);
  for (const auto& a : wasmApps) list.push_back(&a);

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
  for (const auto& a : nativeApps) {
    if (a.id == id && a.createActivity) return a.createActivity(renderer, mappedInput);
  }
  for (const auto& m : wasmManifests) {
    if (m.id == id) return makeUniqueNoThrow<WasmAppActivity>(renderer, mappedInput, m);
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

void AppRegistry::setActiveWidget(const std::string& id) {
  config.activeWidgetId = id;
  saveAppConfig(config);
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
  for (const auto& a : wasmApps) {
    if (!config.isDisabled(a.id)) ++c;
  }
  return c;
}

size_t AppRegistry::wasmCount() const { return wasmApps.size(); }

}  // namespace apps
