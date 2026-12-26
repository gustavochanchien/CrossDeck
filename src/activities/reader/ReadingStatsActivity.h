#pragma once

// Adapted under the MIT License from InkPointX
// src/activities/reader/ReadingStatsActivity.{h,cpp}
// (https://github.com/yokki-vans/InkPointX, branch dev) as a single CrossDeck
// screen over the existing session log; achievements are left out.
// See licenses/borrowed-code.txt.

#include <memory>

#include "activities/Activity.h"
#include "util/ReadingStats.h"

// One-page reading summary: today against the daily goal, streaks, totals,
// the book being read with its time left, and the most-read recent books.
// Select steps through the daily goal choices.
class ReadingStatsActivity final : public Activity {
 public:
  ReadingStatsActivity(GfxRenderer& renderer, MappedInputManager& mappedInput)
      : Activity("ReadingStats", renderer, mappedInput) {}

  void onEnter() override;
  void onExit() override;
  void loop() override;
  void render(RenderLock&&) override;

 private:
  void reload();
  void cycleGoal();

  readingstats::Summary summary;
  std::unique_ptr<readingstats::Accumulator> cachedAccumulator;
  // The App Drawer opens apps on the Select press, so its release arrives here
  // first; only a press seen by this screen changes the goal.
  bool confirmPressed = false;
};
