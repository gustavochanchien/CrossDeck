#pragma once

// End-of-chapter reading summary for manga chapters: the offline .xtc end screen
// (EndOfBookOptions, fed by XtcReaderActivity) and Neko-Lite's streamed chapters.
//
// Data comes from two places, neither of them a new store:
//  - the sitting in progress, timed in RAM by DwellTimer (same per-page rule as
//    ReaderSession, but independent of the wall clock, which may be unset);
//  - earlier sittings of the same chapter, read back from the session log that
//    ReaderActivity already appends (/.crosspoint/reading_sessions.jsonl, see
//    src/sync/ReadingSessionLog.h), matched on its "path" field.
// The session total carried from chapter to chapter lives only in RAM (CarryHandoff).
//
// Everything in this header is pure logic so the host tests build it without the HAL;
// the SD and directory helpers are in ChapterEndStatsSd.cpp.

#include <ArduinoJson.h>

#include <cstddef>
#include <cstdint>
#include <string>

namespace chapterend {

// Times active reading page by page. A page's dwell counts only when the reader
// moves forward off it, between ReaderSession's MIN and MAX dwell, so idle time on
// one page and quick skims add nothing. Unlike ReaderSession it needs no clock, and
// the dwell ends when the reader leaves the page rather than when the next page has
// drawn, so a slow next page (a streamed one) is not counted as reading.
class DwellTimer {
 public:
  // A page finished drawing. Redraws of the same page (zoom steps, overlays) keep the
  // original start, so they don't restart its dwell.
  void pageShown(uint32_t monotonicMs);
  // The reader leaves the page on screen; credit=true counts its dwell (a forward turn).
  void leavePage(uint32_t monotonicMs, bool credit);
  void reset() { *this = DwellTimer{}; }

  uint32_t seconds() const { return totalSeconds; }
  uint32_t pages() const { return totalPages; }

 private:
  uint32_t anchorMs = 0;
  uint32_t totalSeconds = 0;
  uint32_t totalPages = 0;
  bool hasAnchor = false;
};

// Reading carried from earlier chapters of the current session.
struct SessionCarry {
  uint32_t seconds = 0;
  uint32_t pages = 0;
  uint16_t chapters = 0;  // finished chapters before this one
};

// The carry to hand to the chapter opened next: earlier chapters plus this sitting.
SessionCarry carryForward(const SessionCarry& carry, const DwellTimer& sitting);

// Earlier sittings of one chapter, from the session log.
struct History {
  uint32_t seconds = 0;
  uint32_t pages = 0;
  uint16_t sittings = 0;
};

struct Stats {
  uint32_t chapterSeconds = 0;   // every recorded sitting of this chapter, this one included
  uint16_t chapterPages = 0;     // pages in the chapter
  uint32_t sessionSeconds = 0;   // this session: carried chapters + this sitting
  uint32_t sessionPages = 0;     // pages read this session
  uint16_t sessionChapters = 0;  // chapters finished this session, this one included
  uint16_t seriesRead = 0;       // series progress; shown only when seriesTotal > 0
  uint16_t seriesTotal = 0;

  bool hasSeries() const { return seriesTotal > 0 && seriesRead <= seriesTotal; }
};

Stats compose(const History& past, const DwellTimer& sitting, const SessionCarry& carry, uint16_t chapterPages);

// --- Formatting. The format strings are parameters so the device passes tr(STR_*)
// and the host tests pass literals. ---

struct DurationFormats {
  const char* seconds;         // "%u s", under a minute
  const char* minutesSeconds;  // "%u min %u s", under ten minutes
  const char* minutes;         // "%u min", under an hour
  const char* hoursMinutes;    // "%u h %u min"
};

void formatDuration(char* out, size_t size, uint32_t seconds, const DurationFormats& formats);

struct LineFormats {
  DurationFormats duration;
  const char* chapter;  // "Chapter: %s · %u pages"      (duration, pages in chapter)
  const char* session;  // "Session: %s · %u pages read" (duration, pages this session)
  const char* pace;     // "Pace: ~%s / page"            (duration per page)
  const char* series;   // "%u / %u chapters read"
  const char* noTime;   // shown for a duration that was never measured, e.g. "-"
  // Singular forms for a count of exactly 1 ("%u page"); null falls back to the plural.
  const char* chapterOne = nullptr;
  const char* sessionOne = nullptr;
};

constexpr size_t LINE_BYTES = 80;
constexpr size_t MAX_LINES = 4;

struct Lines {
  char text[MAX_LINES][LINE_BYTES] = {};
  uint8_t count = 0;
};

// Chapter, session, then pace (only once a page was timed) and series (when known).
void formatLines(const Stats& stats, const LineFormats& formats, Lines& out);

// --- Session log scan ---

// Sums the log lines whose "path" is bookPath. Lines are prefiltered on the file name
// so unrelated sittings are skipped without parsing their JSON.
class HistoryScanner {
 public:
  // skipFirstLine: the stream starts mid-file, so its first line is a fragment.
  HistoryScanner(const char* bookPath, bool skipFirstLine);

  void addLine(const char* line, size_t length);
  const History& result() const { return history; }

 private:
  std::string path;
  std::string needle;  // empty: no safe prefilter, parse every line
  JsonDocument doc;    // reused for every line
  History history;
  bool skipNext;
};

// --- Session carry between chapters (RAM only) ---

// Holds the carry for one hand-over: the end screen stashes it with the path it is
// opening, and the reader that opens next takes it. A reader opened any other way (the
// path differs, or nothing was stashed) starts a new session; either way the slot empties.
class CarryHandoff {
 public:
  void stash(const std::string& nextPath, const SessionCarry& carry);
  SessionCarry take(const std::string& bookPath);
  bool pending() const { return !path.empty(); }

 private:
  std::string path;
  SessionCarry carry;
};

// --- End-of-chapter key routing ---

enum class MenuKey : uint8_t { None, Activate, Previous, Next, LastPage };

// One frame of input, already resolved to the end screen's roles.
struct KeyFrame {
  bool confirmReleased = false;
  // The side page-forward button (page-back when the chapter ended zoomed in), or a
  // page turner's Next click.
  bool continuePressed = false;
  bool continueReleased = false;
  bool previousTriggered = false;  // the front "previous page" button (Up)
  bool nextTriggered = false;      // the front "next page" button (Down)
  bool backShortReleased = false;  // Back released before the go-home hold, or the other side button
};

// Routes one frame. The Continue button activates on its release, and only after its
// press was seen on this screen (continueArmed, false on entry): the press that turned
// the final page arrives before the screen and its release must not open the next
// chapter straight away.
MenuKey routeMenuKeys(const KeyFrame& frame, bool& continueArmed);

// --- Streamed chapter lists ---

// Index of the first entry after current whose chapter number differs (MangaDex lists
// one chapter once per scanlation group), or count when there is none.
using ChapterNumberFn = const char* (*)(const void* list, size_t index);
size_t nextDistinctChapter(const void* list, size_t count, size_t current, ChapterNumberFn numberAt);

}  // namespace chapterend

// --- Device half (ChapterEndStatsSd.cpp): SD, directory, UI strings and drawing ---
class GfxRenderer;
struct Rect;

namespace chapterend {

// formatLines() with the translated UI strings.
void formatSummary(const Stats& stats, Lines& out);
// Height of the summary block drawn by drawSummary(); 0 when it has no lines.
int summaryHeight(const GfxRenderer& renderer, const Lines& lines);
// Draws the summary lines centered in area, the first one at y.
void drawSummary(const GfxRenderer& renderer, const Rect& area, int y, const Lines& lines);

// Log bytes read back from the end: about 60 sittings, so a chapter's earlier sittings
// are found without reading a history that is never trimmed.
constexpr size_t HISTORY_TAIL_BYTES = 16 * 1024;

// Sums the earlier sittings of bookPath found in the tail of the session log. False
// only when memory or the file failed (logged); a missing log is an empty history.
bool loadChapterHistory(const std::string& bookPath, History& out);

// The process-wide hand-over slot (see CarryHandoff).
void stashCarry(const std::string& nextPath, const SessionCarry& carry);
SessionCarry takeCarry(const std::string& bookPath);

// Marks a /Manga/ chapter read (as NekoReadStore::markReadAndSave does) and counts the
// .xtc chapters in its folder and how many of those are read. False for a path outside
// /Manga/ or when the folder can't be listed; read/total are then left at 0.
bool markReadAndCountSeries(const std::string& xtcPath, uint16_t& read, uint16_t& total);

}  // namespace chapterend
