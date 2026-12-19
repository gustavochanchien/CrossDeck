#pragma once

#include <GfxRenderer.h>
#include <I18n.h>

#include <cstdint>

#include "activities/UiListActivity.h"

class MappedInputManager;
struct Rect;

/**
 * First-boot (and Settings-relaunchable) on-device Setup Wizard.
 *
 * Guides the user through:
 *   1. Language (all boards)
 *   2. Front Button Layout (4-front-button non-touch boards only)
 *   3. Keyboard Style (4-front-button non-touch boards only)
 *   4. UI Display Mode — Efficient Mode vs Standard Mode (all boards)
 */
class SetupWizardActivity final : public UiListActivity {
 public:
  explicit SetupWizardActivity(GfxRenderer& renderer, MappedInputManager& mappedInput, bool firstBoot = true);

  void onEnter() override;
  void onExit() override;
  bool handleHomeGesture() override;

 private:
  enum class Step : uint8_t { Language = 0, Controls = 1, Keyboard = 2, DisplayMode = 3 };

  static constexpr uint8_t kLangCount = sizeof(SORTED_LANGUAGE_INDICES) / sizeof(SORTED_LANGUAGE_INDICES[0]);
  static constexpr uint8_t kControlPresetCount = 5;
  static constexpr uint8_t kCustomControlRow = kControlPresetCount;
  static constexpr uint8_t kMaxControlRows = kControlPresetCount + 1;
  static constexpr uint8_t kKeyboardStyleCount = 3;
  static constexpr uint8_t kDisplayModeCount = 2;
  static constexpr uint8_t kMaxRows = kLangCount > kMaxControlRows ? kLangCount : kMaxControlRows;

  static bool hasButtonSteps();
  bool isLastStep() const;
  int listCount() const override;
  void buildScreen(UiScreen& screen) override;
  void activateIndex(int index) override;
  void onBackButton() override;
  void drawChrome() override;
  void drawFooter() override;

  void enterStep(Step nextStep);
  void rebuildRowsForCurrentStep();
  void finishWizard(bool saveSettings);
  const char* stepSubtitle() const;
  void drawControlsPreview(const Rect& card) const;
  void drawKeyboardPreview(const Rect& card) const;
  void drawDisplayModePreview(const Rect& card) const;

  const bool firstBoot;
  Step step = Step::Language;
  bool madeChanges = false;
  bool hasCustomControls = false;
  freeink::ui::ListItem rowItems[kMaxRows]{};
};
