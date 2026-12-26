#pragma once

#include <vector>

#include "activities/Activity.h"
#include "util/DailySnippetStore.h"

namespace apps {

class DailyQuotesActivity final : public Activity {
 public:
  DailyQuotesActivity(GfxRenderer& renderer, MappedInputManager& mappedInput)
      : Activity("DailyQuotes", renderer, mappedInput) {}

  void onEnter() override;
  void loop() override;
  void render(RenderLock&& lock) override;
  bool handleHomeGesture() override {
    if (mode == Mode::Settings) {
      daily::DailySnippet next;
      daily::resolveCurrentSnippet(false, next);
      {
        RenderLock lock(*this);
        mode = Mode::Card;
        current = std::move(next);
      }
      requestUpdate();
      return true;
    }
    return false;
  }

 private:
  enum class Mode : uint8_t {
    Card = 0,
    Settings = 1,
  };

  void reloadData();
  void persistEnabledFiles();
  void renderCardView();
  void renderSettingsView();

  Mode mode = Mode::Card;
  daily::DailyConfig config;
  daily::DailySnippet current;
  std::vector<daily::QuoteSourceFile> sources;
  int selectedRow = 0;
};

}  // namespace apps
