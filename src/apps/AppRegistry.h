#pragma once

#include <memory>
#include <string>
#include <vector>

#include "AppStore.h"
#include "CrossInkApp.h"
#include "XtAppStore.h"

class Activity;
class GfxRenderer;
class MappedInputManager;

namespace apps {

class AppRegistry final {
 public:
  static AppRegistry& instance();

  // Register built-in apps once and load /.crossink/apps.json.
  void ensureInitialized();

  // Re-read /.crossink/apps.json and refresh dynamic app sources.
  void reloadAll();

  // Rescan /xtapps and /.xtapps without reloading static app config.
  void refreshXtApps();

  // Release cached XTApp manifests/descriptors to free SRAM while an XTApp runs.
  void clearXtCache();

  // Monotonically increases whenever the registry is reloaded so UI activities
  // can detect external reloads and drop stale AppDescriptor* pointers.
  uint32_t generation() const { return generation_; }

  // Filter: categoryFilter < 0 returns all enabled apps; >= 0 filters to that AppCategory.
  // Pinned apps appear first in pinned order, followed by remaining enabled apps.
  std::vector<const AppDescriptor*> visibleApps(int categoryFilter = -1) const;

  // All registered apps (including disabled ones) for App Manager.
  std::vector<const AppDescriptor*> allApps() const;

  const AppDescriptor* findById(const std::string& id) const;
  const xtapp::XtAppManifest* findXtManifest(const std::string& id) const;

  std::unique_ptr<Activity> createAppActivity(const std::string& id, GfxRenderer& renderer,
                                              MappedInputManager& mappedInput) const;

  bool isEnabled(const std::string& id) const { return !config.isDisabled(id); }
  bool isPinned(const std::string& id) const { return config.isPinned(id); }
  bool isCompactDrawer() const { return config.compactDrawer; }
  const AppUserConfig& userConfig() const { return config; }

  void setEnabled(const std::string& id, bool enabled);
  void togglePinned(const std::string& id);
  bool movePinned(const std::string& id, int delta);
  void setCompactDrawer(bool compact);

  size_t enabledCount() const;

 private:
  AppRegistry() = default;
  void registerNativeApps();
  void scanXtApps();

  bool initialized = false;
  uint32_t generation_ = 0;
  std::vector<AppDescriptor> nativeApps;
  std::vector<xtapp::XtAppManifest> xtManifests;
  std::vector<AppDescriptor> xtApps;
  AppUserConfig config;
};

}  // namespace apps
