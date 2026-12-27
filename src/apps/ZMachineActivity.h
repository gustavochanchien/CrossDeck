#pragma once

#include <string>
#include <vector>

#include "activities/Activity.h"
#include "util/ZMachine.h"

namespace apps {

class ZMachineActivity final : public Activity {
 public:
  explicit ZMachineActivity(GfxRenderer& renderer, MappedInputManager& mappedInput)
      : Activity("ZMachine", renderer, mappedInput) {}

  void onEnter() override;
  void onExit() override;
  void loop() override;
  void render(RenderLock&&) override;
  bool handleHomeGesture() override {
    if (mode == Mode::Playing) {
      {
        RenderLock lock(*this);
        vm.close();
        mode = Mode::StoryList;
      }
      scanStories();
      dirty = true;
      requestUpdate();
      return true;
    }
    return false;
  }

 private:
  struct StoryEntry {
    std::string title;
    std::string path;
    std::string savePath;
    std::string ext;
    uint32_t sizeBytes = 0;
    bool hasSave = false;
  };

  enum class Mode : uint8_t {
    StoryList = 0,
    Playing = 1,
  };

  void ensureGamesSeeded();
  void scanStories();
  bool openStory(int idx);
  void stepVmSlice();
  void stepVmSliceLocked();
  void flushVmOutput();
  void appendWrappedText(const std::string& raw);
  void submitCommand(const std::string& cmd);
  void openKeyboardCommand();

  void renderStoryList() const;
  void renderPlaying() const;

  Mode mode = Mode::StoryList;
  std::vector<StoryEntry> stories;
  int selectedStory = 0;
  int activeStory = -1;

  zmachine::ZMachine vm;
  zmachine::StatusBar status;
  std::vector<std::string> transcript;
  int scrollFromBottom = 0;
  int cmdIdx = 0;
  std::string lastTypedCmd;
  std::string bannerMsg;
  uint32_t turnWorkUsed = 0;
  bool workingBannerShown = false;
  bool pendingSaveRefresh = false;
  bool dirty = true;
};

}  // namespace apps
