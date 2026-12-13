#include <gtest/gtest.h>

#include <algorithm>
#include <cstring>
#include <string>
#include <vector>

#include "ChapterEndStats.h"
#include "ReadingStats.h"

namespace {

using chapterend::DwellTimer;
using chapterend::KeyFrame;
using chapterend::MenuKey;

const chapterend::LineFormats FORMATS = {
    {"%u s", "%u min %u s", "%u min", "%u h %u min"},
    "Chapter: %s / %u pages",
    "Session: %s / %u pages read",
    "Pace: ~%s / page",
    "%u / %u chapters read",
    "-",
    "Chapter: %s / %u page",
    "Session: %s / %u page read",
};

std::string duration(const uint32_t seconds) {
  char out[32];
  chapterend::formatDuration(out, sizeof(out), seconds, FORMATS.duration);
  return out;
}

// Reads a string in fixed-size chunks so lines straddle reads.
struct Chunks {
  std::string text;
  size_t offset = 0;
  size_t chunk = 7;
};

int readChunks(void* context, char* buffer, const size_t size) {
  auto* c = static_cast<Chunks*>(context);
  const size_t n = std::min({size, c->chunk, c->text.size() - c->offset});
  memcpy(buffer, c->text.data() + c->offset, n);
  c->offset += n;
  return static_cast<int>(n);
}

void toScanner(void* sink, const char* line, const size_t length) {
  static_cast<chapterend::HistoryScanner*>(sink)->addLine(line, length);
}

chapterend::History scan(const std::string& log, const char* path, const bool skipFirst = false) {
  chapterend::HistoryScanner scanner(path, skipFirst);
  Chunks chunks{log};
  char buffer[readingstats::LINE_BUFFER_BYTES];
  readingstats::feedLines(&toScanner, &scanner, &readChunks, &chunks, buffer, sizeof(buffer));
  return scanner.result();
}

std::string logLine(const char* path, const uint32_t secs, const int pages = -1) {
  std::string line = R"({"doc":"0123456789abcdef0123456789abcdef","start":1765000000,"secs":)" + std::to_string(secs) +
                     R"(,"tz":60,"from":0,"to":10000)";
  if (pages >= 0) line += R"(,"pages":)" + std::to_string(pages);
  line += R"(,"title":"Ch. 5","path":")" + std::string(path) + "\"}\n";
  return line;
}

constexpr const char* CH5 = "/Manga/Dorohedoro/Ch_0005.xtc";

// --- DwellTimer: ReaderSession's per-page rule, without a clock ---

TEST(DwellTimer, CountsForwardPagesInsideTheDwellWindow) {
  DwellTimer t;
  t.pageShown(1000);
  t.leavePage(13000, true);  // 12 s
  t.pageShown(14000);
  t.leavePage(15500, true);  // 1.5 s: a skim, not counted
  t.pageShown(16000);
  t.leavePage(26000, false);  // backwards: never counted
  EXPECT_EQ(t.seconds(), 12u);
  EXPECT_EQ(t.pages(), 1u);
}

TEST(DwellTimer, CapsAnIdlePage) {
  DwellTimer t;
  t.pageShown(0);
  t.leavePage(3 * 3600 * 1000u, true);
  EXPECT_EQ(t.seconds(), 1800u);
  EXPECT_EQ(t.pages(), 1u);
}

TEST(DwellTimer, RedrawsKeepThePageStart) {
  // Zoom steps redraw the same page: the dwell covers all its panels.
  DwellTimer t;
  t.pageShown(0);
  t.pageShown(5000);
  t.pageShown(9000);
  t.leavePage(20000, true);
  EXPECT_EQ(t.seconds(), 20u);
}

TEST(DwellTimer, LeavingWithoutAPageShownCountsNothing) {
  DwellTimer t;
  t.leavePage(50000, true);
  EXPECT_EQ(t.pages(), 0u);
  t.pageShown(60000);
  t.leavePage(70000, true);
  t.leavePage(90000, true);  // already left
  EXPECT_EQ(t.seconds(), 10u);
  EXPECT_EQ(t.pages(), 1u);
}

TEST(DwellTimer, SurvivesAMillisWrap) {
  DwellTimer t;
  t.pageShown(0xFFFFF000u);
  t.leavePage(0x00002000u, true);  // 12288 ms later
  EXPECT_EQ(t.seconds(), 12u);
}

// --- Session accumulation ---

DwellTimer sitting(const uint32_t pages, const uint32_t secondsEach) {
  DwellTimer t;
  uint32_t now = 0;
  for (uint32_t i = 0; i < pages; ++i) {
    t.pageShown(now);
    now += secondsEach * 1000;
    t.leavePage(now, true);
  }
  return t;
}

TEST(Session, CarriesAcrossChapters) {
  chapterend::SessionCarry carry;
  carry = chapterend::carryForward(carry, sitting(20, 15));  // chapter 1: 300 s
  carry = chapterend::carryForward(carry, sitting(10, 12));  // chapter 2: 120 s
  EXPECT_EQ(carry.seconds, 420u);
  EXPECT_EQ(carry.pages, 30u);
  EXPECT_EQ(carry.chapters, 2u);

  const auto stats = chapterend::compose({}, sitting(26, 14), carry, 26);
  EXPECT_EQ(stats.chapterSeconds, 364u);
  EXPECT_EQ(stats.chapterPages, 26u);
  EXPECT_EQ(stats.sessionSeconds, 784u);
  EXPECT_EQ(stats.sessionPages, 56u);
  EXPECT_EQ(stats.sessionChapters, 3u);
}

TEST(Session, ChapterTimeAddsEarlierSittingsButSessionDoesNot) {
  chapterend::History past{600, 30, 2};
  const auto stats = chapterend::compose(past, sitting(5, 20), {}, 40);
  EXPECT_EQ(stats.chapterSeconds, 700u);
  EXPECT_EQ(stats.sessionSeconds, 100u);
  EXPECT_EQ(stats.sessionPages, 5u);
  EXPECT_EQ(stats.sessionChapters, 1u);
}

// --- Formatting ---

TEST(Format, Durations) {
  EXPECT_EQ(duration(0), "0 s");
  EXPECT_EQ(duration(45), "45 s");
  EXPECT_EQ(duration(60), "1 min 0 s");
  EXPECT_EQ(duration(7 * 60 + 12), "7 min 12 s");
  EXPECT_EQ(duration(10 * 60 + 59), "10 min");
  EXPECT_EQ(duration(3599), "59 min");
  EXPECT_EQ(duration(3600 + 5 * 60 + 30), "1 h 5 min");
}

TEST(Format, SummaryLines) {
  chapterend::Stats stats;
  stats.chapterSeconds = 432;
  stats.chapterPages = 26;
  stats.sessionSeconds = 784;
  stats.sessionPages = 56;
  stats.seriesRead = 6;
  stats.seriesTotal = 50;
  chapterend::Lines lines;
  chapterend::formatLines(stats, FORMATS, lines);
  ASSERT_EQ(lines.count, 4);
  EXPECT_STREQ(lines.text[0], "Chapter: 7 min 12 s / 26 pages");
  EXPECT_STREQ(lines.text[1], "Session: 13 min / 56 pages read");
  EXPECT_STREQ(lines.text[2], "Pace: ~14 s / page");  // 784 / 56
  EXPECT_STREQ(lines.text[3], "6 / 50 chapters read");
}

TEST(Format, NothingTimedShowsADashAndNoPace) {
  chapterend::Stats stats;
  stats.chapterPages = 18;
  chapterend::Lines lines;
  chapterend::formatLines(stats, FORMATS, lines);
  ASSERT_EQ(lines.count, 2);
  EXPECT_STREQ(lines.text[0], "Chapter: - / 18 pages");
  EXPECT_STREQ(lines.text[1], "Session: - / 0 pages read");
}

TEST(Format, OneUsesTheSingular) {
  chapterend::Stats stats;
  stats.chapterSeconds = 7;
  stats.chapterPages = 1;
  stats.sessionSeconds = 7;
  stats.sessionPages = 1;
  chapterend::Lines lines;
  chapterend::formatLines(stats, FORMATS, lines);
  ASSERT_GE(lines.count, 2);
  EXPECT_STREQ(lines.text[0], "Chapter: 7 s / 1 page");
  EXPECT_STREQ(lines.text[1], "Session: 7 s / 1 page read");

  chapterend::LineFormats pluralOnly = FORMATS;
  pluralOnly.chapterOne = nullptr;
  pluralOnly.sessionOne = nullptr;
  chapterend::formatLines(stats, pluralOnly, lines);
  EXPECT_STREQ(lines.text[1], "Session: 7 s / 1 pages read");
}

TEST(Format, InconsistentSeriesCountIsHidden) {
  chapterend::Stats stats;
  stats.seriesRead = 9;
  stats.seriesTotal = 4;
  EXPECT_FALSE(stats.hasSeries());
  stats.seriesTotal = 0;
  stats.seriesRead = 0;
  EXPECT_FALSE(stats.hasSeries());
}

TEST(Format, SlowPaceUsesMinutes) {
  chapterend::Stats stats;
  stats.sessionSeconds = 300;
  stats.sessionPages = 2;
  chapterend::Lines lines;
  chapterend::formatLines(stats, FORMATS, lines);
  ASSERT_EQ(lines.count, 3);
  EXPECT_STREQ(lines.text[2], "Pace: ~2 min 30 s / page");
}

// --- Session log scan ---

TEST(History, SumsOnlyThisChaptersSittings) {
  const std::string log = logLine(CH5, 240, 12) + logLine("/Manga/Dorohedoro/Ch_0006.xtc", 300, 20) +
                          logLine(CH5, 180) +  // an older line without pages
                          logLine("/Manga/Other/Ch_0005.xtc", 999, 9) + "not json\n" + logLine(CH5, 60, 4);
  const auto history = scan(log, CH5);
  EXPECT_EQ(history.sittings, 3u);
  EXPECT_EQ(history.seconds, 480u);
  EXPECT_EQ(history.pages, 16u);
}

TEST(History, MatchesThePathExactly) {
  // The file name appears in both, but only one is this chapter.
  const std::string log = logLine("/Manga/Dorohedoro/Ch_0005.xtc.bak", 100, 1) + logLine(CH5, 50, 2);
  const auto history = scan(log, CH5);
  EXPECT_EQ(history.sittings, 1u);
  EXPECT_EQ(history.seconds, 50u);
}

TEST(History, SkipsTheFragmentAtATailStart) {
  // Starting mid-file, the first line is the end of a line that happened to name this chapter.
  const std::string full = logLine(CH5, 400, 10);
  const std::string fragment = full.substr(full.size() / 2);
  const auto history = scan(fragment + logLine(CH5, 30, 3), CH5, true);
  EXPECT_EQ(history.sittings, 1u);
  EXPECT_EQ(history.seconds, 30u);
}

TEST(History, EscapedPathsStillMatch) {
  // A quote in the name is escaped in the JSON, so the name filter is off and the line is parsed.
  const char* path = "/Manga/Odd \"Title\"/Ch_1.xtc";
  const std::string line =
      R"({"doc":"0123456789abcdef0123456789abcdef","start":1765000000,"secs":90,"path":"/Manga/Odd \"Title\"/Ch_1.xtc"})"
      "\n";
  const auto history = scan(line, path);
  EXPECT_EQ(history.sittings, 1u);
  EXPECT_EQ(history.seconds, 90u);
}

TEST(History, RejectsBrokenDurations) {
  const std::string log = logLine(CH5, 0, 3) + logLine(CH5, 8 * 86400, 3);
  EXPECT_EQ(scan(log, CH5).sittings, 0u);
}

TEST(History, OverlongLinesAreIgnored) {
  std::string huge = R"({"path":")" + std::string(CH5) + R"(","secs":50,"title":")" + std::string(900, 'x') + "\"}\n";
  const auto history = scan(huge + logLine(CH5, 20, 1), CH5);
  EXPECT_EQ(history.sittings, 1u);
  EXPECT_EQ(history.seconds, 20u);
}

// --- Carry hand-over ---

TEST(CarryHandoff, OnlyTheStashedPathReceivesTheCarry) {
  chapterend::CarryHandoff slot;
  slot.stash("/Manga/S/Ch_2.xtc", {300, 20, 1});
  EXPECT_TRUE(slot.pending());
  const auto carry = slot.take("/Manga/S/Ch_2.xtc");
  EXPECT_EQ(carry.seconds, 300u);
  EXPECT_EQ(carry.pages, 20u);
  EXPECT_EQ(carry.chapters, 1u);
  EXPECT_FALSE(slot.pending());
  // Taken once: reopening the chapter later starts a new session.
  EXPECT_EQ(slot.take("/Manga/S/Ch_2.xtc").seconds, 0u);
}

TEST(CarryHandoff, AnotherBookClearsTheSlot) {
  chapterend::CarryHandoff slot;
  slot.stash("/Manga/S/Ch_2.xtc", {300, 20, 1});
  EXPECT_EQ(slot.take("/Books/novel.xtc").seconds, 0u);
  EXPECT_FALSE(slot.pending());
  EXPECT_EQ(slot.take("/Manga/S/Ch_2.xtc").seconds, 0u);
}

// --- End-of-chapter key routing ---

TEST(Routing, TheEntryPressReleaseDoesNotContinue) {
  bool armed = false;  // entering the screen
  KeyFrame release;
  release.continueReleased = true;
  EXPECT_EQ(chapterend::routeMenuKeys(release, armed), MenuKey::None);
  // A fresh press, then its release, continues.
  KeyFrame press;
  press.continuePressed = true;
  EXPECT_EQ(chapterend::routeMenuKeys(press, armed), MenuKey::None);
  EXPECT_TRUE(armed);
  EXPECT_EQ(chapterend::routeMenuKeys(release, armed), MenuKey::Activate);
  EXPECT_FALSE(armed);
  // Each activation needs its own press.
  EXPECT_EQ(chapterend::routeMenuKeys(release, armed), MenuKey::None);
}

TEST(Routing, PressAndReleaseInOneFrameContinues) {
  bool armed = false;
  KeyFrame click;
  click.continuePressed = true;
  click.continueReleased = true;
  EXPECT_EQ(chapterend::routeMenuKeys(click, armed), MenuKey::Activate);
}

TEST(Routing, ConfirmBackAndSelection) {
  bool armed = false;
  KeyFrame confirm;
  confirm.confirmReleased = true;
  EXPECT_EQ(chapterend::routeMenuKeys(confirm, armed), MenuKey::Activate);
  KeyFrame back;
  back.backShortReleased = true;
  EXPECT_EQ(chapterend::routeMenuKeys(back, armed), MenuKey::LastPage);
  KeyFrame up;
  up.previousTriggered = true;
  EXPECT_EQ(chapterend::routeMenuKeys(up, armed), MenuKey::Previous);
  KeyFrame down;
  down.nextTriggered = true;
  EXPECT_EQ(chapterend::routeMenuKeys(down, armed), MenuKey::Next);
  EXPECT_EQ(chapterend::routeMenuKeys(KeyFrame{}, armed), MenuKey::None);
}

TEST(Routing, MovingTheSelectionKeepsAPendingContinue) {
  bool armed = false;
  KeyFrame press;
  press.continuePressed = true;
  chapterend::routeMenuKeys(press, armed);
  KeyFrame down;
  down.nextTriggered = true;
  EXPECT_EQ(chapterend::routeMenuKeys(down, armed), MenuKey::Next);
  KeyFrame release;
  release.continueReleased = true;
  EXPECT_EQ(chapterend::routeMenuKeys(release, armed), MenuKey::Activate);
}

// --- Next streamed chapter ---

const char* numberAt(const void* list, const size_t index) {
  return (*static_cast<const std::vector<std::string>*>(list))[index].c_str();
}

TEST(NextChapter, SkipsOtherGroupsCopiesOfTheSameChapter) {
  const std::vector<std::string> chapters = {"4", "5", "5", "5.5", "6"};
  EXPECT_EQ(chapterend::nextDistinctChapter(&chapters, chapters.size(), 1, &numberAt), 3u);
  EXPECT_EQ(chapterend::nextDistinctChapter(&chapters, chapters.size(), 3, &numberAt), 4u);
  EXPECT_EQ(chapterend::nextDistinctChapter(&chapters, chapters.size(), 4, &numberAt), chapters.size());
  EXPECT_EQ(chapterend::nextDistinctChapter(&chapters, chapters.size(), 9, &numberAt), chapters.size());
}

TEST(NextChapter, OneshotsAreAlwaysDistinct) {
  const std::vector<std::string> chapters = {"", "", "1"};
  EXPECT_EQ(chapterend::nextDistinctChapter(&chapters, chapters.size(), 0, &numberAt), 1u);
}

}  // namespace
