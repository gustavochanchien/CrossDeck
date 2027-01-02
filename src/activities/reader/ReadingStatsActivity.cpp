#include "ReadingStatsActivity.h"

#include <BoardConfig.h>
#include <GfxRenderer.h>
#include <I18n.h>
#include <Logging.h>

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <limits>

#include "CrossPointSettings.h"
#include "EpubProgressMath.h"
#include "MappedInputManager.h"
#include "components/UITheme.h"
#include "fontIds.h"

namespace {
constexpr int SECTION_GAP = 12;
constexpr int BAR_HEIGHT = 11;
constexpr int CHART_HEIGHT = 76;
constexpr uint32_t EST_WORDS_PER_PAGE = 250;

void formatDuration(char* out, const size_t size, const uint32_t seconds) {
  const unsigned minutes = seconds / 60;
  if (seconds > 0 && minutes == 0) {
    snprintf(out, size, "%us", static_cast<unsigned>(seconds));
  } else if (minutes < 60) {
    snprintf(out, size, tr(STR_STATS_MINUTES_FORMAT), minutes);
  } else {
    snprintf(out, size, tr(STR_STATS_HOURS_MINUTES_FORMAT), minutes / 60, minutes % 60);
  }
}

void formatCompactCount(char* out, const size_t size, const uint32_t count) {
  if (count == 0) {
    snprintf(out, size, "-");
  } else if (count >= 1000000u) {
    snprintf(out, size, "%.1fM", static_cast<double>(count) / 1000000.0);
  } else if (count >= 10000u) {
    snprintf(out, size, "%.1fk", static_cast<double>(count) / 1000.0);
  } else if (count >= 1000u) {
    snprintf(out, size, "%.2fk", static_cast<double>(count) / 1000.0);
  } else {
    snprintf(out, size, "%lu", static_cast<unsigned long>(count));
  }
}

const char* timeBucketLabel(const uint8_t bucket) {
  switch (bucket) {
    case readingstats::TIME_BUCKET_MORNING:
      return "Morning";
    case readingstats::TIME_BUCKET_AFTERNOON:
      return "Afternoon";
    case readingstats::TIME_BUCKET_EVENING:
      return "Evening";
    case readingstats::TIME_BUCKET_NIGHT:
      return "Night";
    default:
      return "-";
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
  const std::string lbl = renderer.truncatedText(SMALL_FONT_ID, label, width);
  renderer.drawText(SMALL_FONT_ID, x, y + renderer.getLineHeight(UI_12_FONT_ID) + 2, lbl.c_str(), true);
}

int metricHeight(const GfxRenderer& renderer) {
  return renderer.getLineHeight(UI_12_FONT_ID) + 2 + renderer.getLineHeight(SMALL_FONT_ID);
}

void drawSevenDayChart(const GfxRenderer& renderer, const int x, int y, const int width,
                       const readingstats::Summary& summary) {
  static constexpr const char* kDayChars[7] = {"M", "T", "W", "T", "F", "S", "S"};
  const int smallH = renderer.getLineHeight(SMALL_FONT_ID);

  uint32_t maxSec = summary.goalMinutes > 0 ? static_cast<uint32_t>(summary.goalMinutes) * 60u : 600u;
  uint32_t peakSec = 0;
  for (int i = 0; i < 7; ++i) {
    if (summary.last7DaysSeconds[i] > peakSec) peakSec = summary.last7DaysSeconds[i];
    if (summary.last7DaysSeconds[i] > maxSec) maxSec = summary.last7DaysSeconds[i];
  }
  if (maxSec == 0) maxSec = 600u;

  renderer.drawText(SMALL_FONT_ID, x, y, "Last 7 Days", true);
  char peakBuf[32];
  if (peakSec > 0) {
    char dur[20];
    formatDuration(dur, sizeof(dur), peakSec);
    snprintf(peakBuf, sizeof(peakBuf), "Peak %s", dur);
  } else {
    snprintf(peakBuf, sizeof(peakBuf), "No recent days");
  }
  renderer.drawText(SMALL_FONT_ID, x + width - renderer.getTextWidth(SMALL_FONT_ID, peakBuf), y, peakBuf, true);
  y += smallH + 4;

  const int plotH = CHART_HEIGHT - smallH - 4;
  const int baselineY = y + plotH;
  const int colW = width / 7;
  const int barW = std::max(12, colW - 14);

  // Dashed goal line when a daily goal is configured.
  if (summary.goalMinutes > 0) {
    const uint32_t goalSec = static_cast<uint32_t>(summary.goalMinutes) * 60u;
    const int goalPx = static_cast<int>(static_cast<uint64_t>(plotH - 4) * std::min(goalSec, maxSec) / maxSec);
    const int goalY = baselineY - goalPx;
    for (int dx = 0; dx < width; dx += 8) {
      renderer.drawLine(x + dx, goalY, std::min(x + width, x + dx + 4), goalY, true);
    }
  }

  renderer.drawLine(x, baselineY, x + width, baselineY, true);

  for (int i = 0; i < 7; ++i) {
    const int colX = x + i * colW;
    const int bx = colX + (colW - barW) / 2;
    const uint32_t sec = summary.last7DaysSeconds[i];
    if (sec > 0) {
      int bh = static_cast<int>(static_cast<uint64_t>(plotH - 4) * sec / maxSec);
      if (bh < 3) bh = 3;
      const int by = baselineY - bh;
      const bool metGoal = summary.goalMinutes > 0 && sec >= static_cast<uint32_t>(summary.goalMinutes) * 60u;
      if (metGoal || i == 6) {
        renderer.fillRect(bx, by, barW, bh, true);
      } else {
        renderer.drawRect(bx, by, barW, bh, true);
        if (barW > 4 && bh > 4) {
          renderer.drawRect(bx + 1, by + 1, barW - 2, bh - 2, true);
        }
      }
    }

    const int wd = (static_cast<int>(summary.todayWeekday) - (6 - i) + 7) % 7;
    const EpdFontFamily::Style style = (i == 6) ? EpdFontFamily::BOLD : EpdFontFamily::REGULAR;
    const int lw = renderer.getTextWidth(SMALL_FONT_ID, kDayChars[wd], style);
    renderer.drawText(SMALL_FONT_ID, colX + (colW - lw) / 2, baselineY + 3, kDayChars[wd], true, style);
  }
}

}  // namespace

void ReadingStatsActivity::onEnter() {
  Activity::onEnter();
  confirmPressed = false;
  activePage = PAGE_OVERVIEW;
  archivedScroll = 0;
  reload();
  requestUpdate();
}

void ReadingStatsActivity::onExit() {
  cachedAccumulator.reset();
  archivedBooks.clear();
  archivedBooks.shrink_to_fit();
  Activity::onExit();
}

void ReadingStatsActivity::reload() {
  // Read the SD session log and archived book stats off the render lock, then
  // publish briefly under RenderLock so the render task never blocks on SD I/O.
  readingstats::Summary nextSummary;
  std::unique_ptr<readingstats::Accumulator> nextAccumulator;
  readingstats::loadFromSd(nextSummary, &nextAccumulator);
  std::vector<archivedstats::ArchivedBookRecord> nextArchived;
  archivedstats::load(nextArchived);
  cachedAccumulator = std::move(nextAccumulator);
  {
    RenderLock lock(*this);
    summary = nextSummary;
    archivedBooks = std::move(nextArchived);
    archivedScroll = 0;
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

void ReadingStatsActivity::switchPage(const int target) {
  const int next = ((target % PAGE_COUNT) + PAGE_COUNT) % PAGE_COUNT;
  if (next == activePage) return;
  {
    RenderLock lock(*this);
    activePage = next;
    archivedScroll = 0;
  }
  requestUpdate();
}

void ReadingStatsActivity::scrollArchived(const int delta) {
  if (activePage != PAGE_ARCHIVED || archivedBooks.empty()) return;
  const int total = static_cast<int>(archivedBooks.size());
  const int visible = std::max(1, archivedVisibleRows);
  const int maxScroll = std::max(0, total - visible);
  const int next = std::clamp(archivedScroll + delta, 0, maxScroll);
  if (next == archivedScroll) return;
  {
    RenderLock lock(*this);
    archivedScroll = next;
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
    if (activePage == PAGE_ARCHIVED) {
      if (!BoardConfig::hasHorizontalKeys() &&
          static_cast<int>(archivedBooks.size()) > std::max(1, archivedVisibleRows)) {
        const int visible = std::max(1, archivedVisibleRows);
        const int total = static_cast<int>(archivedBooks.size());
        const int next = (archivedScroll + visible >= total) ? 0 : (archivedScroll + visible);
        {
          RenderLock lock(*this);
          archivedScroll = next;
        }
        requestUpdate();
      }
    } else {
      cycleGoal();
    }
    return;
  }

  const bool hasHoriz = BoardConfig::hasHorizontalKeys();
  const auto navPrev =
      hasHoriz ? mappedInput.menuButton(MappedInputManager::Button::Left) : MappedInputManager::Button::Up;
  const auto navNext =
      hasHoriz ? mappedInput.menuButton(MappedInputManager::Button::Right) : MappedInputManager::Button::Down;
  const auto navUp = hasHoriz ? mappedInput.menuButton(MappedInputManager::Button::Up) : MappedInputManager::Button::Up;
  const auto navDown =
      hasHoriz ? mappedInput.menuButton(MappedInputManager::Button::Down) : MappedInputManager::Button::Down;

  if (mappedInput.wasPressed(navNext)) {
    switchPage(activePage + 1);
    return;
  }
  if (mappedInput.wasPressed(navPrev)) {
    switchPage(activePage - 1);
    return;
  }
  if (hasHoriz && mappedInput.wasPressed(navDown)) {
    if (activePage == PAGE_ARCHIVED) {
      scrollArchived(1);
    } else {
      switchPage(activePage + 1);
    }
    return;
  }
  if (hasHoriz && mappedInput.wasPressed(navUp)) {
    if (activePage == PAGE_ARCHIVED) {
      scrollArchived(-1);
    } else {
      switchPage(activePage - 1);
    }
    return;
  }

  // Touch support: tap any tab in the top strip or swipe between pages/rows.
  int tx = 0, ty = 0;
  if (mappedInput.wasScreenTapped(tx, ty) && ty >= tabBandTop && ty <= tabBandBottom) {
    const int tabW = std::max(1, renderer.getScreenWidth() / PAGE_COUNT);
    switchPage(std::clamp(tx / tabW, 0, PAGE_COUNT - 1));
    return;
  }
  const auto swipe = mappedInput.wasSwipe();
  if (swipe == MappedInputManager::SwipeDir::Left) {
    switchPage(activePage + 1);
  } else if (swipe == MappedInputManager::SwipeDir::Right) {
    switchPage(activePage - 1);
  } else if (activePage == PAGE_ARCHIVED && swipe == MappedInputManager::SwipeDir::Up) {
    scrollArchived(std::max(1, archivedVisibleRows));
  } else if (activePage == PAGE_ARCHIVED && swipe == MappedInputManager::SwipeDir::Down) {
    scrollArchived(-std::max(1, archivedVisibleRows));
  }
}

void ReadingStatsActivity::renderOverviewPage(const int x, int y, const int width, const int bottom) const {
  const int smallH = renderer.getLineHeight(SMALL_FONT_ID);
  const int ui10H = renderer.getLineHeight(UI_10_FONT_ID);
  const int ui12H = renderer.getLineHeight(UI_12_FONT_ID);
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
  y += smallH + 3;

  if (!summary.clockKnown) {
    renderer.drawText(UI_10_FONT_ID, x, y, tr(STR_STATS_CLOCK_HINT), true);
    y += ui10H + SECTION_GAP;
  } else {
    formatDuration(value, sizeof(value), summary.todaySeconds);
    renderer.drawText(UI_12_FONT_ID, x, y, value, true, EpdFontFamily::BOLD);
    y += ui12H + 4;
    if (goal > 0) {
      const uint32_t target = goal * 60u;
      const int fill =
          static_cast<int>(static_cast<uint64_t>(width - 4) * std::min(summary.todaySeconds, target) / target);
      renderer.drawRect(x, y, width, BAR_HEIGHT);
      if (fill > 0) renderer.fillRect(x + 2, y + 2, fill, BAR_HEIGHT - 4);
      y += BAR_HEIGHT;
    }
    y += SECTION_GAP;
  }

  // --- Key Metrics (2-column grid) ---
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

  // --- Speed row: Avg WPM + Pages/hr ---
  const char* wpmLabel = "Avg WPM";
  if (summary.avgWpm > 0) {
    snprintf(value, sizeof(value), "%u wpm", static_cast<unsigned>(summary.avgWpm));
  } else if (summary.pagesPerHour > 0) {
    const uint32_t estWpm =
        std::min<uint32_t>(1500u, (static_cast<uint32_t>(summary.pagesPerHour) * EST_WORDS_PER_PAGE + 30u) / 60u);
    snprintf(value, sizeof(value), "~%lu wpm", static_cast<unsigned long>(estWpm));
    wpmLabel = "Est. WPM";
  } else {
    snprintf(value, sizeof(value), "-");
  }
  drawMetric(renderer, x, y, column, value, wpmLabel);

  if (summary.pagesPerHour > 0) {
    if (summary.secondsPerPage > 0) {
      snprintf(value, sizeof(value), "%u pg/h (%us)", static_cast<unsigned>(summary.pagesPerHour),
               static_cast<unsigned>(summary.secondsPerPage));
    } else {
      snprintf(value, sizeof(value), "%u pg/hr", static_cast<unsigned>(summary.pagesPerHour));
    }
  } else {
    snprintf(value, sizeof(value), "-");
  }
  drawMetric(renderer, x + column + SECTION_GAP, y, column, value, "Reading Pace");
  y += rowH;

  // --- 7-Day Activity Chart ---
  if (summary.clockKnown && y + smallH + CHART_HEIGHT + SECTION_GAP <= bottom) {
    renderer.drawLine(x, y, x + width, y, true);
    y += SECTION_GAP;
    drawSevenDayChart(renderer, x, y, width, summary);
    y += smallH + 4 + CHART_HEIGHT + SECTION_GAP;
  }

  if (!summary.hasSessions() && y + 2 * ui10H + SECTION_GAP <= bottom) {
    renderer.drawLine(x, y, x + width, y, true);
    y += SECTION_GAP;
    renderer.drawText(UI_10_FONT_ID, x, y, tr(STR_STATS_NO_SESSIONS), true, EpdFontFamily::BOLD);
    y += ui10H + 4;
    renderer.drawText(UI_10_FONT_ID, x, y, tr(STR_STATS_NO_SESSIONS_HINT), true);
    return;
  }

  // --- Now Reading ---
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
    if (summary.current.avgWpm > 0) {
      char speedBuf[24];
      snprintf(speedBuf, sizeof(speedBuf), " · %u wpm", static_cast<unsigned>(summary.current.avgWpm));
      strncat(text, speedBuf, sizeof(text) - strlen(text) - 1);
    }
    const std::string clipped = renderer.truncatedText(UI_10_FONT_ID, text, width);
    renderer.drawText(UI_10_FONT_ID, x, y, clipped.c_str(), true);
  }
}

void ReadingStatsActivity::renderDetailsPage(const int x, int y, const int width, const int bottom) const {
  const int smallH = renderer.getLineHeight(SMALL_FONT_ID);
  const int ui10H = renderer.getLineHeight(UI_10_FONT_ID);
  const int column = (width - SECTION_GAP) / 2;
  const int rowH = metricHeight(renderer) + SECTION_GAP;
  char value[48];
  char detail[96];

  // --- Row 1: Words Read & Pages Read ---
  formatCompactCount(value, sizeof(value), summary.wordsRead);
  drawMetric(renderer, x, y, column, value, "Words Read");
  formatCompactCount(value, sizeof(value), summary.pagesRead);
  drawMetric(renderer, x + column + SECTION_GAP, y, column, value, tr(STR_STATS_PAGES_READ));
  y += rowH;

  // --- Row 2: Avg Session & Longest Session ---
  if (summary.avgSessionSeconds > 0) {
    formatDuration(value, sizeof(value), summary.avgSessionSeconds);
  } else {
    snprintf(value, sizeof(value), "-");
  }
  drawMetric(renderer, x, y, column, value, "Avg Session");

  if (summary.longestSessionSeconds > 0) {
    formatDuration(value, sizeof(value), summary.longestSessionSeconds);
  } else {
    snprintf(value, sizeof(value), "-");
  }
  drawMetric(renderer, x + column + SECTION_GAP, y, column, value, "Longest Session");
  y += rowH;

  // --- Row 3: Active Days & Daily Average ---
  if (summary.clockKnown && summary.activeDays > 0) {
    snprintf(value, sizeof(value), "%u", static_cast<unsigned>(summary.activeDays));
  } else {
    snprintf(value, sizeof(value), "-");
  }
  drawMetric(renderer, x, y, column, value, "Active Days");

  if (summary.clockKnown && summary.avgActiveDaySeconds > 0) {
    formatDuration(value, sizeof(value), summary.avgActiveDaySeconds);
  } else {
    snprintf(value, sizeof(value), "-");
  }
  drawMetric(renderer, x + column + SECTION_GAP, y, column, value, "Daily Average");
  y += rowH;

  // --- Row 4: Sessions & Peak Time of Day ---
  snprintf(value, sizeof(value), "%lu", static_cast<unsigned long>(summary.sessions));
  drawMetric(renderer, x, y, column, value, tr(STR_STATS_SESSIONS));
  drawMetric(renderer, x + column + SECTION_GAP, y, column, timeBucketLabel(summary.peakTimeBucket), "Peak Reading Time");
  y += rowH;

  // --- Most-read recent books (with per-book pace & progress) ---
  if (summary.topCount > 0 && y + smallH + ui10H + SECTION_GAP <= bottom) {
    renderer.drawLine(x, y, x + width, y, true);
    y += SECTION_GAP;
    renderer.drawText(SMALL_FONT_ID, x, y, tr(STR_MENU_RECENT_BOOKS), true);
    y += smallH + 6;

    const int bookRowH = ui10H + smallH + 8;
    for (uint8_t i = 0; i < summary.topCount && y + bookRowH <= bottom; ++i) {
      const auto& book = summary.top[i];
      formatDuration(value, sizeof(value), book.seconds);
      const int valueW = renderer.getTextWidth(UI_10_FONT_ID, value);
      const std::string title =
          renderer.truncatedText(UI_10_FONT_ID, book.title, std::max(0, width - valueW - 12), EpdFontFamily::BOLD);
      renderer.drawText(UI_10_FONT_ID, x, y, title.c_str(), true, EpdFontFamily::BOLD);
      renderer.drawText(UI_10_FONT_ID, x + width - valueW, y, value, true);

      // Compact per-book breakdown line: progress %, WPM or pg/hr, time left.
      int pos = 0;
      if (book.progressBp >= 10000) {
        pos += snprintf(detail + pos, sizeof(detail) - pos, "%s", tr(STR_STATS_FINISHED));
      } else {
        pos += snprintf(detail + pos, sizeof(detail) - pos, "%d%%", bookPercent(book.progressBp));
      }
      if (book.avgWpm > 0) {
        pos += snprintf(detail + pos, sizeof(detail) - pos, " · %u wpm", static_cast<unsigned>(book.avgWpm));
      } else if (book.pagesPerHour > 0) {
        pos += snprintf(detail + pos, sizeof(detail) - pos, " · %u pg/hr", static_cast<unsigned>(book.pagesPerHour));
      }
      if (book.progressBp < 10000 && book.secondsLeft > 0) {
        char leftBuf[24];
        formatDuration(leftBuf, sizeof(leftBuf), book.secondsLeft);
        snprintf(detail + pos, sizeof(detail) - pos, " · %s left", leftBuf);
      }
      const std::string sub = renderer.truncatedText(SMALL_FONT_ID, detail, width);
      renderer.drawText(SMALL_FONT_ID, x, y + ui10H + 1, sub.c_str(), true);
      y += bookRowH;
    }
  }
}

void ReadingStatsActivity::renderArchivedPage(const int x, int y, const int width, const int bottom) const {
  const int smallH = renderer.getLineHeight(SMALL_FONT_ID);
  const int ui10H = renderer.getLineHeight(UI_10_FONT_ID);

  if (archivedBooks.empty()) {
    renderer.drawText(UI_10_FONT_ID, x, y, tr(STR_STATS_NO_ARCHIVED), true, EpdFontFamily::BOLD);
    y += ui10H + 6;
    const std::string hint = renderer.truncatedText(SMALL_FONT_ID, tr(STR_STATS_NO_ARCHIVED_HINT), width);
    renderer.drawText(SMALL_FONT_ID, x, y, hint.c_str(), true);
    archivedVisibleRows = 1;
    return;
  }

  uint32_t totalArchivedSec = 0;
  for (const auto& rec : archivedBooks) {
    if (std::numeric_limits<uint32_t>::max() - totalArchivedSec < rec.totalSeconds) {
      totalArchivedSec = std::numeric_limits<uint32_t>::max();
    } else {
      totalArchivedSec += rec.totalSeconds;
    }
  }

  char headerBuf[96];
  char durBuf[24];
  int hPos = snprintf(headerBuf, sizeof(headerBuf), tr(STR_STATS_ARCHIVED_COUNT_FORMAT),
                      static_cast<unsigned>(archivedBooks.size()));
  if (totalArchivedSec > 0 && hPos > 0 && static_cast<size_t>(hPos) < sizeof(headerBuf)) {
    formatDuration(durBuf, sizeof(durBuf), totalArchivedSec);
    snprintf(headerBuf + hPos, sizeof(headerBuf) - static_cast<size_t>(hPos), " · %s", durBuf);
  }
  const int bookRowH = ui10H + smallH + 10;
  const int listTopY = y + smallH + 10;
  const int visible = std::max(1, (bottom - listTopY) / bookRowH);
  archivedVisibleRows = visible;

  const int total = static_cast<int>(archivedBooks.size());
  const int start = std::clamp(archivedScroll, 0, std::max(0, total - visible));

  char rangeBuf[24] = {};
  if (total > visible) {
    const int end = std::min(total, start + visible);
    snprintf(rangeBuf, sizeof(rangeBuf), "%d-%d/%d", start + 1, end, total);
  }
  const int rangeW = rangeBuf[0] ? renderer.getTextWidth(SMALL_FONT_ID, rangeBuf) : 0;
  const std::string headerClip =
      renderer.truncatedText(SMALL_FONT_ID, headerBuf, std::max(0, width - rangeW - (rangeW > 0 ? 8 : 0)));
  renderer.drawText(SMALL_FONT_ID, x, y, headerClip.c_str(), true);
  if (rangeW > 0) {
    renderer.drawText(SMALL_FONT_ID, x + width - rangeW, y, rangeBuf, true);
  }
  y += smallH + 4;
  renderer.drawLine(x, y, x + width, y, true);
  y += 6;

  char value[32];
  char detail[128];
  for (int i = start; i < total && y + bookRowH <= bottom + 2; ++i) {
    const auto& rec = archivedBooks[static_cast<size_t>(i)];
    if (rec.totalSeconds > 0) {
      formatDuration(value, sizeof(value), rec.totalSeconds);
    } else if (rec.percent >= 100) {
      snprintf(value, sizeof(value), "%s", tr(STR_STATS_FINISHED));
    } else {
      snprintf(value, sizeof(value), "%u%%", static_cast<unsigned>(rec.percent));
    }
    const int valueW = renderer.getTextWidth(UI_10_FONT_ID, value);
    const std::string title =
        renderer.truncatedText(UI_10_FONT_ID, rec.title.c_str(), std::max(0, width - valueW - 12), EpdFontFamily::BOLD);
    renderer.drawText(UI_10_FONT_ID, x, y, title.c_str(), true, EpdFontFamily::BOLD);
    renderer.drawText(UI_10_FONT_ID, x + width - valueW, y, value, true);

    size_t pos = 0;
    detail[0] = '\0';
    auto appendPart = [&](const char* part) {
      if (!part || part[0] == '\0' || pos >= sizeof(detail) - 1) return;
      if (pos > 0) {
        const int sep = snprintf(detail + pos, sizeof(detail) - pos, " · ");
        if (sep <= 0) return;
        pos = std::min(sizeof(detail) - 1, pos + static_cast<size_t>(sep));
      }
      if (pos < sizeof(detail) - 1) {
        const int n = snprintf(detail + pos, sizeof(detail) - pos, "%s", part);
        if (n > 0) pos = std::min(sizeof(detail) - 1, pos + static_cast<size_t>(n));
      }
    };

    if (!rec.author.empty()) {
      appendPart(rec.author.c_str());
    }
    if (!rec.format.empty()) {
      char fmtUpper[12];
      size_t k = 0;
      for (; k < rec.format.size() && k + 1 < sizeof(fmtUpper); ++k) {
        fmtUpper[k] = static_cast<char>(std::toupper(static_cast<unsigned char>(rec.format[k])));
      }
      fmtUpper[k] = '\0';
      appendPart(fmtUpper);
    }
    char pctBuf[24];
    if (rec.percent >= 100) {
      snprintf(pctBuf, sizeof(pctBuf), "%s", tr(STR_STATS_FINISHED));
    } else {
      snprintf(pctBuf, sizeof(pctBuf), "%u%%", static_cast<unsigned>(rec.percent));
    }
    appendPart(pctBuf);
    if (rec.pagesRead > 0) {
      char pgBuf[24];
      snprintf(pgBuf, sizeof(pgBuf), "%lu pg", static_cast<unsigned long>(rec.pagesRead));
      appendPart(pgBuf);
    }
    if (rec.avgWpm > 0) {
      char wpmBuf[24];
      snprintf(wpmBuf, sizeof(wpmBuf), "%u wpm", static_cast<unsigned>(rec.avgWpm));
      appendPart(wpmBuf);
    }
    const std::string sub = renderer.truncatedText(SMALL_FONT_ID, detail, width);
    renderer.drawText(SMALL_FONT_ID, x, y + ui10H + 2, sub.c_str(), true);
    y += bookRowH;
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
  int y = safe.y + metrics.topPadding + metrics.headerHeight + 6;

  // Compact 3-tab bar: Overview | Details | Archived
  const int tabH = smallH + 12;
  tabBandTop = y;
  tabBandBottom = y + tabH;
  const int tabW = width / PAGE_COUNT;
  const char* kTabLabels[PAGE_COUNT] = {"Overview", "Details", tr(STR_STATS_ARCHIVED_TAB)};
  for (int t = 0; t < PAGE_COUNT; ++t) {
    const bool active = (t == activePage);
    const EpdFontFamily::Style style = active ? EpdFontFamily::BOLD : EpdFontFamily::REGULAR;
    const int tx = x + t * tabW;
    const int tw = renderer.getTextWidth(SMALL_FONT_ID, kTabLabels[t], style);
    renderer.drawText(SMALL_FONT_ID, tx + (tabW - tw) / 2, y + 4, kTabLabels[t], true, style);
    if (active) {
      renderer.fillRect(tx + 6, y + tabH - 3, tabW - 12, 3, true);
    }
  }
  renderer.drawLine(x, y + tabH, x + width, y + tabH, true);
  y += tabH + SECTION_GAP;

  if (activePage == PAGE_OVERVIEW) {
    renderOverviewPage(x, y, width, bottom);
  } else if (activePage == PAGE_DETAILS) {
    renderDetailsPage(x, y, width, bottom);
  } else {
    renderArchivedPage(x, y, width, bottom);
  }

  const bool archivedCanScroll =
      activePage == PAGE_ARCHIVED && static_cast<int>(archivedBooks.size()) > std::max(1, archivedVisibleRows);
  const char* confirmHint =
      activePage == PAGE_ARCHIVED ? ((!BoardConfig::hasHorizontalKeys() && archivedCanScroll) ? tr(STR_NEXT_PAGE) : "")
                                  : tr(STR_STATS_GOAL_BUTTON);

  if (BoardConfig::hasHorizontalKeys()) {
    const bool sideHoriz = mappedInput.usesHorizontalSideButtonsInMenus();
    const char* upHint = sideHoriz ? (activePage == PAGE_ARCHIVED ? tr(STR_DIR_UP) : "Tab") : "^";
    const char* downHint = sideHoriz ? (activePage == PAGE_ARCHIVED ? tr(STR_DIR_DOWN) : "Tab") : "v";
    const auto hints = mappedInput.mapMenuHints(tr(STR_BACK), confirmHint, upHint, downHint,
                                                sideHoriz ? "<" : tr(STR_DIR_LEFT), sideHoriz ? ">" : tr(STR_DIR_RIGHT));
    GUI.drawButtonHints(renderer, hints.front.btn1, hints.front.btn2, hints.front.btn3, hints.front.btn4);
    GUI.drawSideButtonHints(renderer, hints.sideTop, hints.sideBottom);
  } else {
    const auto labels = mappedInput.mapLabels(tr(STR_BACK), confirmHint, tr(STR_DIR_LEFT), tr(STR_DIR_RIGHT));
    GUI.drawButtonHints(renderer, labels.btn1, labels.btn2, labels.btn3, labels.btn4);
  }
  renderer.displayBuffer();
}
