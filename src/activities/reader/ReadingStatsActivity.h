#pragma once

// Adapted under the MIT License from InkPointX
// src/activities/reader/ReadingStatsActivity.{h,cpp}
// (https://github.com/yokki-vans/InkPointX, branch dev) as a compact CrossDeck
// dashboard over the existing session log.
// See licenses/borrowed-code.txt.

#include <memory>

#include "activities/Activity.h"
#include "util/ReadingStats.h"

// Two-page reading analytics dashboard over /.crosspoint/reading_sessions.jsonl:
//   Page 0 (Overview): Today vs daily goal, streaks, WPM & pace, 7-day bar chart, Now Reading.
//   Page 1 (Details):  Words/pages totals, session averages, active days, peak time of day,
//                      and top 5 books with per-book pace & remaining time.
// Select cycles the daily goal; directional keys / swipes / tab taps switch pages.
class ReadingStatsActivity final : public Activity {
 public:
  ReadingStatsActivity(GfxRenderer& renderer, MappedInputManager& mappedInput)
      : Activity("ReadingStats", renderer, mappedInput) {}

  void onEnter() override;
  void onExit() override;
  void loop() override;
  void render(RenderLock&&) override;

 private:
  static constexpr int PAGE_OVERVIEW = 0;
  static constexpr int PAGE_DETAILS = 1;
  static constexpr int PAGE_COUNT = 2;

  void reload();
  void cycleGoal();
  void switchPage(int target);
  void renderOverviewPage(int x, int y, int width, int bottom) const;
  void renderDetailsPage(int x, int y, int width, int bottom) const;

  readingstats::Summary summary;
  std::unique_ptr<readingstats::Accumulator> cachedAccumulator;
  int activePage = PAGE_OVERVIEW;
  int tabBandTop = 0;
  int tabBandBottom = 0;
  // The App Drawer opens apps on the Select press, so its release arrives here
  // first; only a press seen by this screen changes the goal.
  bool confirmPressed = false;
};
