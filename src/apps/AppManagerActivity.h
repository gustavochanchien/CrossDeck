#pragma once

#include <string>
#include <vector>

#include "CrossInkApp.h"
#include "activities/Activity.h"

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
  std::string pendingDeleteId;  // 2-step confirmation for deleting a WASM app
  std::string statusBanner;

  void reload();
  void reloadLocked();
};

}  // namespace apps
