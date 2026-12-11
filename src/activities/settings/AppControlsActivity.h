#pragma once

#include <I18n.h>

#include <string>
#include <vector>

#include "activities/UiListActivity.h"
#include "components/OptionPopup.h"
#include "util/AppControls.h"

// Simple per-app control overrides stored on SD card (/.crossink/app_controls.json).
// When scope == Global, lists each app/context; selecting one opens its detail screen.
class AppControlsActivity final : public UiListActivity {
 public:
  AppControlsActivity(GfxRenderer& renderer, MappedInputManager& mappedInput,
                      AppControlScope scope = AppControlScope::Global);

  void onEnter() override;
  void render(RenderLock&& lock) override;

 protected:
  const char* headerTitle() const override;
  int listCount() const override { return static_cast<int>(rowItems_.size()); }
  void activateIndex(int index) override;
  bool handleCustomInput() override;
  void buildScreen(UiScreen& screen) override;
  void drawFooter() override;

 private:
  AppControlScope scope_;
  OptionPopup optionPopup_;
  std::vector<freeink::ui::ListItem> rowItems_;
  std::vector<std::string> rowValues_;

  void rebuildRows();
  static StrId scopeLabelId(AppControlScope scope);
  static StrId frontPresetLabelId(uint8_t preset);
  static StrId sideAxisLabelId(uint8_t axis);
  std::string scopeSummary(AppControlScope scope) const;
};
