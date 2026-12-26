#pragma once

#include <string>
#include <vector>

#include "CrossInkApp.h"
#include "activities/Activity.h"

namespace apps {

class AppDrawerActivity final : public Activity {
 public:
  explicit AppDrawerActivity(GfxRenderer& renderer, MappedInputManager& mappedInput)
      : Activity("AppDrawer", renderer, mappedInput) {}

  void onEnter() override;
  void loop() override;
  void render(RenderLock&&) override;

 private:
  static constexpr int TAB_COUNT = 5;  // All, Study, Tools, Games, WASM
  int activeTab = 0;
  int selectedIdx = 0;  // 0..items.size()-1 = apps, items.size() = "App Manager" card
  uint32_t seenGeneration = 0;
  std::vector<const AppDescriptor*> items;

  void reloadItems();
  void filterItems();
  void filterItemsLocked();
  int tabCategoryFilter() const;
  static const char* tabTitle(int tab);
  void launchSelected();
};

}  // namespace apps
