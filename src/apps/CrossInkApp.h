#pragma once

#include <cstdint>
#include <memory>
#include <string>

class Activity;
class GfxRenderer;
class MappedInputManager;

namespace apps {

enum class AppCategory : uint8_t {
  Plugins = 0,
  Tools = 1,
  Reading = 2,
};

enum class AppSource : uint8_t {
  Native = 0,
  XtApp = 1,
};

enum class AppIconId : uint8_t {
  Apps = 0,
  Plugins = 1,
  Book = 2,
  Benchmark = 3,
  XtApp = 4,
  Store = 5,
};

using ActivityFactoryFn = std::unique_ptr<Activity> (*)(GfxRenderer&, MappedInputManager&);

struct AppDescriptor {
  std::string id;
  std::string name;
  std::string subtitle;
  std::string author;
  std::string version;
  AppCategory category = AppCategory::Tools;
  AppSource source = AppSource::Native;
  AppIconId icon = AppIconId::Apps;
  ActivityFactoryFn createActivity = nullptr;
};

inline const char* categoryLabel(const AppCategory category) {
  switch (category) {
    case AppCategory::Plugins:
      return "Plugins";
    case AppCategory::Reading:
      return "Reading";
    case AppCategory::Tools:
    default:
      return "Tools";
  }
}

inline AppCategory parseCategory(const std::string& raw) {
  if (raw == "plugins" || raw == "Plugins") return AppCategory::Plugins;
  if (raw == "reading" || raw == "Reading" || raw == "study" || raw == "Study") return AppCategory::Reading;
  return AppCategory::Tools;
}

}  // namespace apps
