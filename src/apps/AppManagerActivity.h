#pragma once

#include <string>
#include <vector>

#include "CrossInkApp.h"
#include "activities/Activity.h"
#include "components/OptionPopup.h"

namespace apps {

class AppManagerActivity final : public Activity {
 public:
  explicit AppManagerActivity(GfxRenderer& renderer, MappedInputManager& mappedInput)
      : Activity("AppManager", renderer, mappedInput) {}

  void onEnter() override;
  void loop() override;
  void render(RenderLock&&) override;

 private:
  std::vector<const AppDescriptor*> allItems;
  uint32_t seenGeneration = 0;
  int selectedIdx = 0;
  std::string statusBanner;
  std::string activeLockscreenId;
  OptionPopup xtActionPopup;
  bool waitConfirmRelease = false;

  void reload();
  void reloadLocked();
  void openXtAppActions(const std::string& descriptorId);
  void confirmUninstallXtApp(const std::string& xtAppId, const std::string& displayName);
};

}  // namespace apps
