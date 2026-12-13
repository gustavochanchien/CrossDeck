#pragma once

#include <memory>
#include <string>
#include <vector>

#include "AppStore.h"
#include "CrossInkApp.h"

class Activity;
class GfxRenderer;
class MappedInputManager;

namespace apps {

class AppRegistry final {
 public:
  static AppRegistry& instance();

  // Register built-in C++ apps once, load /.crossink/apps.json, and scan /.crossink/apps/*.
  void ensureInitialized();

  // Re-read /.crossink/apps.json and re-scan /.crossink/apps/ (e.g. after web install/delete).
  void reloadAll();

  // Monotonically increases whenever wasmApps is rebuilt, so UI activities can
  // detect external reloads and drop stale AppDescriptor* pointers (APP-17).
  uint32_t generation() const { return generation_; }

  // Filter: categoryFilter < 0 returns all enabled apps; >= 0 filters to that AppCategory.
  // Pinned apps appear first in pinned order, followed by remaining enabled apps.
  std::vector<const AppDescriptor*> visibleApps(int categoryFilter = -1) const;

  // All registered apps (including disabled ones) for App Manager.
  std::vector<const AppDescriptor*> allApps() const;

  const AppDescriptor* findById(const std::string& id) const;

  std::unique_ptr<Activity> createAppActivity(const std::string& id, GfxRenderer& renderer,
                                              MappedInputManager& mappedInput) const;

  bool isEnabled(const std::string& id) const { return !config.isDisabled(id); }
  bool isPinned(const std::string& id) const { return config.isPinned(id); }
  bool isCompactDrawer() const { return config.compactDrawer; }
  const AppUserConfig& userConfig() const { return config; }

  void setEnabled(const std::string& id, bool enabled);
  void togglePinned(const std::string& id);
  bool movePinned(const std::string& id, int delta);
  void setActiveWidget(const std::string& id);
  void setCompactDrawer(bool compact);

  size_t enabledCount() const;
  size_t wasmCount() const;

 private:
  AppRegistry() = default;
  void registerNativeApps();
  void loadWasmApps();

  bool initialized = false;
  uint32_t generation_ = 0;
  std::vector<AppDescriptor> nativeApps;
  std::vector<AppDescriptor> wasmApps;
  std::vector<WasmAppManifest> wasmManifests;
  AppUserConfig config;
};

}  // namespace apps
