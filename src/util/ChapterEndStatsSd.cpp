// Device half of ChapterEndStats: the session log on SD, the series folder, the RAM
// hand-over slot, and the translated, drawn summary. Kept apart from
// ChapterEndStats.cpp so the host tests build without the HAL.
#include <FsHelpers.h>
#include <GfxRenderer.h>
#include <HalStorage.h>
#include <I18n.h>
#include <Logging.h>
#include <Memory.h>

#include <algorithm>

#include "ChapterEndStats.h"
#include "CrossPointSettings.h"
#include "ReadingStats.h"
#include "components/UITheme.h"
#include "fontIds.h"
#include "sync/ReadingSessionLog.h"
#include "util/NekoReadStore.h"

namespace chapterend {
namespace {
// RAM only, never persisted: a session ends with a sleep or a reboot.
CarryHandoff carrySlot;

constexpr size_t NAME_BUFFER_SIZE = 256;
constexpr int SUMMARY_LINE_GAP = 4;

int readFile(void* context, char* buffer, const size_t size) {
  return static_cast<HalFile*>(context)->read(buffer, size);
}

void toScanner(void* sink, const char* line, const size_t length) {
  static_cast<HistoryScanner*>(sink)->addLine(line, length);
}
}  // namespace

bool loadChapterHistory(const std::string& bookPath, History& out) {
  out = History{};
  if (!Storage.exists(readingSessionLog::LOG_PATH)) return true;
  HalFile file = Storage.open(readingSessionLog::LOG_PATH);
  if (!file) {
    LOG_ERR("CHEND", "Failed to open the reading session log");
    return false;
  }
  const size_t size = file.size();
  const size_t start = size > HISTORY_TAIL_BYTES ? size - HISTORY_TAIL_BYTES : 0;
  if (start > 0 && !file.seek(start)) {
    LOG_ERR("CHEND", "Failed to seek the reading session log");
    file.close();
    return false;
  }

  // Heap, not stack: the line buffer matches ReadingStats' and the scanner owns a
  // JsonDocument; both are freed before returning.
  const auto buffer = makeUniqueNoThrow<char[]>(readingstats::LINE_BUFFER_BYTES);
  const auto scanner = makeUniqueNoThrow<HistoryScanner>(bookPath.c_str(), start > 0);
  if (!buffer || !scanner) {
    LOG_ERR("CHEND", "OOM: chapter history");
    file.close();
    return false;
  }
  readingstats::feedLines(&toScanner, scanner.get(), &readFile, &file, buffer.get(), readingstats::LINE_BUFFER_BYTES);
  file.close();
  out = scanner->result();
  LOG_DBG("CHEND", "Chapter history: %u sittings, %lu s", static_cast<unsigned>(out.sittings),
          static_cast<unsigned long>(out.seconds));
  return true;
}

void formatSummary(const Stats& stats, Lines& out) {
  LineFormats formats;
  formats.duration = {tr(STR_STATS_SECONDS_FORMAT), tr(STR_STATS_MINUTES_SECONDS_FORMAT), tr(STR_STATS_MINUTES_FORMAT),
                      tr(STR_STATS_HOURS_MINUTES_FORMAT)};
  formats.chapter = tr(STR_CHAPTER_END_CHAPTER_FORMAT);
  formats.session = tr(STR_CHAPTER_END_SESSION_FORMAT);
  formats.chapterOne = tr(STR_CHAPTER_END_CHAPTER_ONE_FORMAT);
  formats.sessionOne = tr(STR_CHAPTER_END_SESSION_ONE_FORMAT);
  formats.pace = tr(STR_CHAPTER_END_PACE_FORMAT);
  formats.series = tr(STR_CHAPTER_END_SERIES_FORMAT);
  formats.noTime = "-";
  formatLines(stats, formats, out);
}

int summaryHeight(const GfxRenderer& renderer, const Lines& lines) {
  if (lines.count == 0) return 0;
  const int lineH = renderer.getLineHeight(UI_10_FONT_ID);
  return lines.count * lineH + (lines.count - 1) * SUMMARY_LINE_GAP;
}

void drawSummary(const GfxRenderer& renderer, const Rect& area, const int y, const Lines& lines) {
  const int lineH = renderer.getLineHeight(UI_10_FONT_ID);
  const int width = area.width - 2 * UITheme::getInstance().getMetrics().contentSidePadding;
  int lineY = y;
  for (uint8_t i = 0; i < lines.count; ++i) {
    const std::string shown = renderer.truncatedText(UI_10_FONT_ID, lines.text[i], width);
    UITheme::drawCenteredText(renderer, area, UI_10_FONT_ID, lineY, shown.c_str());
    lineY += lineH + SUMMARY_LINE_GAP;
  }
}

void stashCarry(const std::string& nextPath, const SessionCarry& carry) { carrySlot.stash(nextPath, carry); }

SessionCarry takeCarry(const std::string& bookPath) { return carrySlot.take(bookPath); }

bool markReadAndCountSeries(const std::string& xtcPath, uint16_t& read, uint16_t& total) {
  read = 0;
  total = 0;
  const std::string key = neko::extractMangaKey(xtcPath);
  const size_t keySlash = key.find('/');
  if (key.empty() || keySlash == std::string::npos) return false;
  const std::string seriesDir = key.substr(0, keySlash);

  neko::NekoReadStore store;
  store.load();
  if (store.setReadKey(key, true) && !store.save()) {
    LOG_ERR("CHEND", "Failed to save read state for %s", xtcPath.c_str());
  }

  const std::string folder = FsHelpers::extractFolderPath(xtcPath);
  auto dir = Storage.open(folder.c_str());
  if (!dir || !dir.isDirectory()) {
    LOG_ERR("CHEND", "Cannot open series folder: %s", folder.c_str());
    if (dir) dir.close();
    return false;
  }
  const auto name = makeUniqueNoThrow<char[]>(NAME_BUFFER_SIZE);
  if (!name) {
    LOG_ERR("CHEND", "OOM: series folder scan");
    dir.close();
    return false;
  }
  // Counts the chapters on the card, not the read list: chapters deleted after reading
  // stay in the read list but are no longer part of this folder.
  uint32_t chapters = 0;
  uint32_t readChapters = 0;
  dir.rewindDirectory();
  for (auto file = dir.openNextFile(); file; file = dir.openNextFile()) {
    if (file.isDirectory()) continue;
    file.getName(name.get(), NAME_BUFFER_SIZE);
    if ((!SETTINGS.showHiddenFiles && name[0] == '.') || !FsHelpers::hasXtcExtension(name.get())) continue;
    ++chapters;
    if (store.isReadKey(neko::makeMangaKey(seriesDir, name.get()))) ++readChapters;
  }
  dir.close();
  total = static_cast<uint16_t>(std::min<uint32_t>(chapters, 0xFFFF));
  read = static_cast<uint16_t>(std::min<uint32_t>(readChapters, total));
  return true;
}

}  // namespace chapterend
