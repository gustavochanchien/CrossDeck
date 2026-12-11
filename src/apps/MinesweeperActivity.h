#pragma once

#include <cstdint>

#include "MinesweeperGame.h"
#include "activities/Activity.h"

namespace apps {

class MinesweeperActivity final : public Activity {
 public:
  MinesweeperActivity(GfxRenderer& renderer, MappedInputManager& mappedInput)
      : Activity("Minesweeper", renderer, mappedInput) {}

  void onEnter() override;
  void loop() override;
  void render(RenderLock&& lock) override;

 private:
  void startNewGame(minesweeper::Difficulty diff);
  void loadBestTimes();
  void saveBestTimeIfRecord(uint32_t elapsedSec);

  minesweeper::Game game;
  int curX = 4;
  int curY = 4;  // -1 means top toolbar focused (curX 0 = Reveal/Flag mode, curX 1 = New/Size)
  bool flagMode = false;
  unsigned long startMs = 0;
  uint32_t finalSec = 0;
  uint32_t bestSec[3] = {0, 0, 0};

  bool confirmHeld = false;
  bool confirmHoldConsumed = false;
  unsigned long confirmDownMs = 0;
};

}  // namespace apps
