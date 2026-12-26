#include "ReadingStatsActivity.h"

#include <GfxRenderer.h>
#include <I18n.h>
#include <Logging.h>

#include <algorithm>
#include <cstdio>

#include "CrossPointSettings.h"
#include "EpubProgressMath.h"
#include "MappedInputManager.h"
#include "components/UITheme.h"
#include "fontIds.h"

namespace {
constexpr int SECTION_GAP = 14;
constexpr int BAR_HEIGHT = 12;

void formatDuration(char* out, const size_t size, const uint32_t seconds) {
  const unsigned minutes = seconds / 60;
  if (minutes < 60) {
    snprintf(out, size, tr(STR_STATS_MINUTES_FORMAT), minutes);
  } else {
    snprintf(out, size, tr(STR_STATS_HOURS_MINUTES_FORMAT), minutes / 60, minutes % 60);
  }
}

// Whole-book percent of a session-log position, by the reader's display rule.
int bookPercent(const uint16_t basisPoints) {
  return EpubProgressMath::displayPercent(static_cast<float>(basisPoints) / 10000.0f, basisPoints >= 10000);
}

// Bold value over a small label.
void drawMetric(const GfxRenderer& renderer, const int x, const int y, const int width, const char* value,
                const char* label) {
  const std::string shown = renderer.truncatedText(UI_12_FONT_ID, value, width, EpdFontFamily::BOLD);
  renderer.drawText(UI_12_FONT_ID, x, y, shown.c_str(), true, EpdFontFamily::BOLD);
  renderer.drawText(SMALL_FONT_ID, x, y + renderer.getLineHeight(UI_12_FONT_ID) + 2, label, true);
}

int metricHeight(const GfxRenderer& renderer) {
  return renderer.getLineHeight(UI_12_FONT_ID) + 2 + renderer.getLineHeight(SMALL_FONT_ID);
}
}  // namespace

void ReadingStatsActivity::onEnter() {
  Activity::onEnter();
  confirmPressed = false;
  reload();
  requestUpdate();
}

void ReadingStatsActivity::onExit() {
  cachedAccumulator.reset();
  Activity::onExit();
}

void ReadingStatsActivity::reload() {
  // Read the SD session log off the render lock, then publish the new summary
  // briefly under RenderLock so the render task never blocks on SD I/O.
  readingstats::Summary nextSummary;
  std::unique_ptr<readingstats::Accumulator> nextAccumulator;
  readingstats::loadFromSd(nextSummary, &nextAccumulator);
  cachedAccumulator = std::move(nextAccumulator);
  {
    RenderLock lock(*this);
    summary = nextSummary;
  }
}

void ReadingStatsActivity::cycleGoal() {
  SETTINGS.readingGoal = static_cast<uint8_t>((SETTINGS.readingGoal + 1) % sizeof(readingstats::GOAL_MINUTES));
  if (!SETTINGS.saveToFile()) LOG_ERR("STATS", "Failed to save the reading goal");
  // Streaks depend on the goal; recompute from the cached day table without re-reading SD.
  if (cachedAccumulator) {
    cachedAccumulator->setGoalMinutes(readingstats::goalMinutesForIndex(SETTINGS.readingGoal));
    readingstats::Summary nextSummary;
    cachedAccumulator->finish(nextSummary);
    RenderLock lock(*this);
    summary = nextSummary;
  } else {
    reload();
  }
  requestUpdate();
}

void ReadingStatsActivity::loop() {
  if (mappedInput.wasReleased(MappedInputManager::Button::Back)) {
    finish();
    return;
  }
  if (mappedInput.wasPressed(MappedInputManager::Button::Confirm)) confirmPressed = true;
  if (confirmPressed && mappedInput.wasReleased(MappedInputManager::Button::Confirm)) {
    confirmPressed = false;
    cycleGoal();
  }
}

void ReadingStatsActivity::render(RenderLock&&) {
  renderer.clearScreen();
  auto& theme = UITheme::getInstance();
  const auto& metrics = theme.getMetrics();
  const Rect safe = theme.getScreenSafeArea(renderer, true, false);
  GUI.drawHeader(renderer, theme.getHeaderRect(renderer, true, false), tr(STR_READING_STATS));

  const int x = safe.x + metrics.contentSidePadding;
  const int width = safe.width - 2 * metrics.contentSidePadding;
  const int bottom = safe.y + safe.height - metrics.verticalSpacing;
  const int smallH = renderer.getLineHeight(SMALL_FONT_ID);
  const int ui10H = renderer.getLineHeight(UI_10_FONT_ID);
  const int ui12H = renderer.getLineHeight(UI_12_FONT_ID);
  int y = safe.y + metrics.topPadding + metrics.headerHeight + metrics.verticalSpacing;
  char value[48];
  char text[96];

  // --- Today against the goal ---
  const uint16_t goal = summary.goalMinutes;
  renderer.drawText(SMALL_FONT_ID, x, y, tr(STR_STATS_TODAY), true);
  if (goal == 0) {
    snprintf(text, sizeof(text), "%s", tr(STR_STATS_NO_GOAL));
  } else if (summary.goalMetToday()) {
    snprintf(text, sizeof(text), "%s", tr(STR_STATS_GOAL_MET));
  } else {
    snprintf(text, sizeof(text), tr(STR_STATS_GOAL_FORMAT), static_cast<unsigned>(goal));
  }
  renderer.drawText(SMALL_FONT_ID, x + width - renderer.getTextWidth(SMALL_FONT_ID, text), y, text, true);
  y += smallH + 4;

  if (!summary.clockKnown) {
    renderer.drawText(UI_10_FONT_ID, x, y, tr(STR_STATS_CLOCK_HINT), true);
    y += ui10H + SECTION_GAP;
  } else {
    formatDuration(value, sizeof(value), summary.todaySeconds);
    renderer.drawText(UI_12_FONT_ID, x, y, value, true, EpdFontFamily::BOLD);
    y += ui12H + 6;
    if (goal > 0) {
      const uint32_t target = goal * 60u;
      const int fill = static_cast<int>(static_cast<uint64_t>(width - 4) * std::min(summary.todaySeconds, target) /
                                        target);
      renderer.drawRect(x, y, width, BAR_HEIGHT);
      if (fill > 0) renderer.fillRect(x + 2, y + 2, fill, BAR_HEIGHT - 4);
      y += BAR_HEIGHT;
    }
    y += SECTION_GAP;
  }

  // --- Streaks and totals, two metrics a row ---
  const int column = (width - SECTION_GAP) / 2;
  const int rowH = metricHeight(renderer) + SECTION_GAP;
  renderer.drawLine(x, y, x + width, y, true);
  y += SECTION_GAP;
  if (summary.clockKnown) {
    snprintf(value, sizeof(value), "%u", static_cast<unsigned>(summary.currentStreak));
    drawMetric(renderer, x, y, column, value, tr(STR_STATS_STREAK));
    snprintf(value, sizeof(value), "%u", static_cast<unsigned>(summary.longestStreak));
    drawMetric(renderer, x + column + SECTION_GAP, y, column, value, tr(STR_STATS_BEST_STREAK));
    y += rowH;
    formatDuration(value, sizeof(value), summary.weekSeconds);
    drawMetric(renderer, x, y, column, value, tr(STR_STATS_THIS_WEEK));
  }
  formatDuration(value, sizeof(value), summary.totalSeconds);
  drawMetric(renderer, summary.clockKnown ? x + column + SECTION_GAP : x, y, column, value, tr(STR_STATS_TOTAL_TIME));
  y += rowH;
  snprintf(value, sizeof(value), "%lu", static_cast<unsigned long>(summary.sessions));
  drawMetric(renderer, x, y, column, value, tr(STR_STATS_SESSIONS));
  // Older log lines carry no page count; show a dash rather than a false 0.
  if (summary.pagesRead > 0) {
    snprintf(value, sizeof(value), "%lu", static_cast<unsigned long>(summary.pagesRead));
  } else {
    snprintf(value, sizeof(value), "-");
  }
  drawMetric(renderer, x + column + SECTION_GAP, y, column, value, tr(STR_STATS_PAGES_READ));
  y += rowH;

  if (!summary.hasSessions()) {
    renderer.drawLine(x, y, x + width, y, true);
    y += SECTION_GAP;
    renderer.drawText(UI_10_FONT_ID, x, y, tr(STR_STATS_NO_SESSIONS), true, EpdFontFamily::BOLD);
    y += ui10H + 4;
    renderer.drawText(UI_10_FONT_ID, x, y, tr(STR_STATS_NO_SESSIONS_HINT), true);
  }

  // --- The book being read ---
  if (summary.current.title[0] != '\0' && y + smallH + 2 * ui10H + SECTION_GAP <= bottom) {
    renderer.drawLine(x, y, x + width, y, true);
    y += SECTION_GAP;
    renderer.drawText(SMALL_FONT_ID, x, y, tr(STR_STATS_NOW_READING), true);
    y += smallH + 4;
    const std::string title = renderer.truncatedText(UI_10_FONT_ID, summary.current.title, width, EpdFontFamily::BOLD);
    renderer.drawText(UI_10_FONT_ID, x, y, title.c_str(), true, EpdFontFamily::BOLD);
    y += ui10H + 2;
    if (summary.current.progressBp >= 10000) {
      snprintf(text, sizeof(text), "%s", tr(STR_STATS_FINISHED));
    } else if (summary.current.secondsLeft > 0) {
      formatDuration(value, sizeof(value), summary.current.secondsLeft);
      snprintf(text, sizeof(text), tr(STR_STATS_TIME_LEFT_FORMAT), bookPercent(summary.current.progressBp), value);
    } else {
      snprintf(text, sizeof(text), tr(STR_STATS_PERCENT_FORMAT), bookPercent(summary.current.progressBp));
    }
    renderer.drawText(UI_10_FONT_ID, x, y, text, true);
    y += ui10H + SECTION_GAP;
  }

  // --- Most-read recent books ---
  if (summary.topCount > 0 && y + smallH + ui10H + SECTION_GAP <= bottom) {
    renderer.drawLine(x, y, x + width, y, true);
    y += SECTION_GAP;
    renderer.drawText(SMALL_FONT_ID, x, y, tr(STR_MENU_RECENT_BOOKS), true);
    y += smallH + 6;
    for (uint8_t i = 0; i < summary.topCount && y + ui10H <= bottom; ++i) {
      const auto& book = summary.top[i];
      formatDuration(value, sizeof(value), book.seconds);
      const int valueW = renderer.getTextWidth(UI_10_FONT_ID, value);
      const std::string title = renderer.truncatedText(UI_10_FONT_ID, book.title, std::max(0, width - valueW - 12));
      renderer.drawText(UI_10_FONT_ID, x, y, title.c_str(), true);
      renderer.drawText(UI_10_FONT_ID, x + width - valueW, y, value, true);
      y += ui10H + 8;
    }
  }

  const auto labels = mappedInput.mapLabels(tr(STR_BACK), tr(STR_STATS_GOAL_BUTTON), "", "");
  GUI.drawButtonHints(renderer, labels.btn1, labels.btn2, labels.btn3, labels.btn4);
  renderer.displayBuffer();
}
