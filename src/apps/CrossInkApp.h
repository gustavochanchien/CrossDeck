#pragma once

#include <cstdint>
#include <memory>
#include <string>

class Activity;
class GfxRenderer;
class MappedInputManager;

namespace apps {

enum class AppCategory : uint8_t {
  Study = 0,
  Tools = 1,
  Games = 2,
  Reference = 3,
  Wasm = 4,
};

enum class AppSource : uint8_t {
  Native = 0,
  Wasm = 1,
};

enum class AppIconId : uint8_t {
  Apps = 0,
  Anki = 1,
  Qr = 2,
  Todo = 3,
  News = 4,
  Calc = 5,
  Dice = 6,
  Benchmark = 7,
  Minesweeper = 8,
  Book = 9,
  Gamepad = 10,
  Wasm = 11,
};

struct AppWidgetSummary {
  bool valid = false;
  std::string title;
  std::string line1;
  std::string line2;
};

using ActivityFactoryFn = std::unique_ptr<Activity> (*)(GfxRenderer&, MappedInputManager&);
using WidgetSummaryFn = AppWidgetSummary (*)();

struct AppDescriptor {
  std::string id;
  std::string name;
  std::string subtitle;
  std::string author;
  std::string version;
  AppCategory category = AppCategory::Tools;
  AppSource source = AppSource::Native;
  AppIconId icon = AppIconId::Apps;
  bool supportsWidget = false;
  std::string wasmPath;    // Only populated for AppSource::Wasm
  uint32_t wasmBytes = 0;  // Only populated for AppSource::Wasm
  ActivityFactoryFn createActivity = nullptr;
  WidgetSummaryFn getWidgetSummary = nullptr;
};

inline const char* categoryLabel(const AppCategory category) {
  switch (category) {
    case AppCategory::Study:
      return "Study";
    case AppCategory::Tools:
      return "Tools";
    case AppCategory::Games:
      return "Games";
    case AppCategory::Reference:
      return "Reference";
    case AppCategory::Wasm:
      return "WASM";
    default:
      return "Apps";
  }
}

inline AppCategory parseCategory(const std::string& raw) {
  if (raw == "study" || raw == "Study") return AppCategory::Study;
  if (raw == "games" || raw == "Games") return AppCategory::Games;
  if (raw == "reference" || raw == "Reference") return AppCategory::Reference;
  if (raw == "wasm" || raw == "WASM") return AppCategory::Wasm;
  return AppCategory::Tools;
}

}  // namespace apps
