#include <gtest/gtest.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <memory>
#include <string>

#include "ReadingStats.h"

namespace {

using readingstats::Accumulator;
using readingstats::Params;
using readingstats::Summary;

// 2026-12-10, a Thursday: the fixture's "today".
constexpr int32_t TODAY = 20797;

int readFile(void* context, char* buffer, const size_t size) {
  return static_cast<int>(fread(buffer, 1, size, static_cast<FILE*>(context)));
}

Summary summarizeFixture(const Params& params) {
  FILE* file = fopen(READING_STATS_FIXTURE, "rb");
  EXPECT_NE(file, nullptr);
  auto accumulator = std::make_unique<Accumulator>(params);
  char buffer[readingstats::LINE_BUFFER_BYTES];
  const size_t lines = readingstats::feedLines(*accumulator, &readFile, file, buffer, sizeof(buffer));
  fclose(file);
  EXPECT_EQ(lines, 18u);
  Summary summary;
  accumulator->finish(summary);
  return summary;
}

Params paramsFor(const uint16_t goalMinutes, const int32_t today = TODAY) {
  Params params;
  params.today = today;
  params.goalMinutes = goalMinutes;
  return params;
}

// Serves a string in chunks of `step` bytes, to cross line boundaries.
struct Chunks {
  std::string text;
  size_t offset = 0;
  size_t step = 7;
};

int readChunks(void* context, char* buffer, const size_t size) {
  auto* chunks = static_cast<Chunks*>(context);
  const size_t n = std::min({size, chunks->step, chunks->text.size() - chunks->offset});
  memcpy(buffer, chunks->text.data() + chunks->offset, n);
  chunks->offset += n;
  return static_cast<int>(n);
}

std::string sessionLine(const char* doc, const long long start, const unsigned seconds, const char* title = "Book") {
  char line[256];
  snprintf(line, sizeof(line), R"({"doc":"%s","start":%lld,"secs":%u,"tz":0,"from":0,"to":100,"title":"%s"})", doc,
           start, seconds, title);
  return line;
}

TEST(ReadingStats, EpochDayAndIsoWeekday) {
  EXPECT_EQ(readingstats::epochDay(0, 0), 0);
  EXPECT_EQ(readingstats::epochDay(86399, 0), 0);
  EXPECT_EQ(readingstats::epochDay(86400, 0), 1);
  EXPECT_EQ(readingstats::epochDay(0, -60), -1);
  EXPECT_EQ(readingstats::epochDay(1796772600, 60), 20796);   // 00:30 local on Dec 9
  EXPECT_EQ(readingstats::epochDay(1796871600, -300), 20796);  // 22:00 local on Dec 9
  EXPECT_EQ(readingstats::weekdayFromMonday(0), 3);             // 1970-01-01, Thursday
  EXPECT_EQ(readingstats::weekdayFromMonday(TODAY), 3);
  EXPECT_EQ(readingstats::weekdayFromMonday(TODAY - 3), 0);  // Monday
  EXPECT_EQ(readingstats::weekdayFromMonday(-1), 2);
}

TEST(ReadingStats, GoalChoicesMatchTheSetting) {
  EXPECT_EQ(readingstats::goalMinutesForIndex(0), 0);
  EXPECT_EQ(readingstats::goalMinutesForIndex(3), 30);
  EXPECT_EQ(readingstats::goalMinutesForIndex(5), 60);
  EXPECT_EQ(readingstats::goalMinutesForIndex(6), 0);
}

TEST(ReadingStats, FixtureTotalsSkipMalformedLines) {
  const Summary s = summarizeFixture(paramsFor(0));
  EXPECT_TRUE(s.clockKnown);
  EXPECT_EQ(s.sessions, 11u);
  EXPECT_EQ(s.totalSeconds, 14340u);
  EXPECT_EQ(s.pagesRead, 212u);
  // Prose, a line without secs, one without doc, an empty line, a torn line,
  // an array and a week-long session.
  EXPECT_EQ(s.skippedLines, 7u);
}

TEST(ReadingStats, DayBoundariesFollowEachSessionsZone) {
  const Summary s = summarizeFixture(paramsFor(0));
  // Today: 07:00 UTC (1200 s) and the unterminated 06:00 UTC line (240 s). The
  // 03:00 UTC session at UTC-5 was still Dec 9 where it was read.
  EXPECT_EQ(s.todaySeconds, 1440u);
  // Monday Dec 7 to today: Dec 8 (600), Dec 9 (900 at UTC+1, 300 at UTC-5), today.
  EXPECT_EQ(s.weekSeconds, 3240u);
}

TEST(ReadingStats, StreaksWithoutAGoalCountAnyReadingDay) {
  const Summary s = summarizeFixture(paramsFor(0));
  EXPECT_EQ(s.currentStreak, 3u);  // Dec 8, 9, 10
  EXPECT_EQ(s.longestStreak, 5u);  // Nov 20-24
  EXPECT_FALSE(s.goalMetToday());
}

TEST(ReadingStats, StreaksFollowTheDailyGoal) {
  const Summary twenty = summarizeFixture(paramsFor(20));
  EXPECT_EQ(twenty.goalMinutes, 20);
  EXPECT_TRUE(twenty.goalMetToday());   // 24 min
  EXPECT_EQ(twenty.currentStreak, 2u);  // Dec 8 had only 10 min
  EXPECT_EQ(twenty.longestStreak, 5u);  // 25 min a day in November

  const Summary ten = summarizeFixture(paramsFor(10));
  EXPECT_EQ(ten.currentStreak, 3u);  // exactly 10 min on Dec 8 counts

  const Summary thirty = summarizeFixture(paramsFor(30));
  EXPECT_FALSE(thirty.goalMetToday());
  EXPECT_EQ(thirty.currentStreak, 0u);
  EXPECT_EQ(thirty.longestStreak, 0u);

  // Cycling goals on the same cached Accumulator produces identical results without re-reading.
  FILE* file = fopen(READING_STATS_FIXTURE, "rb");
  ASSERT_NE(file, nullptr);
  auto acc = std::make_unique<Accumulator>(paramsFor(0));
  char buffer[readingstats::LINE_BUFFER_BYTES];
  readingstats::feedLines(*acc, &readFile, file, buffer, sizeof(buffer));
  fclose(file);
  acc->releaseParser();

  Summary s;
  acc->setGoalMinutes(20);
  acc->finish(s);
  EXPECT_EQ(s.currentStreak, 2u);
  EXPECT_EQ(s.longestStreak, 5u);
  acc->setGoalMinutes(10);
  acc->finish(s);
  EXPECT_EQ(s.currentStreak, 3u);
  acc->setGoalMinutes(30);
  acc->finish(s);
  EXPECT_EQ(s.currentStreak, 0u);
  EXPECT_EQ(s.longestStreak, 0u);
}

TEST(ReadingStats, TodayShortOfTheGoalKeepsYesterdaysStreak) {
  // A streak is only broken once a day ends without the goal.
  Accumulator acc(paramsFor(10));
  const long long day = 86400LL * TODAY;
  for (int ago = 1; ago <= 4; ++ago) {
    const std::string line = sessionLine("dddddddddddddddddddddddddddddddd", day - ago * 86400LL + 3600, 700);
    ASSERT_TRUE(acc.addLine(line.data(), line.size()));
  }
  const std::string shortToday = sessionLine("dddddddddddddddddddddddddddddddd", day + 3600, 120);
  ASSERT_TRUE(acc.addLine(shortToday.data(), shortToday.size()));
  Summary s;
  acc.finish(s);
  EXPECT_EQ(s.currentStreak, 4u);
  EXPECT_FALSE(s.goalMetToday());
}

TEST(ReadingStats, BooksRankByTimeAndTheLatestIsNowReading) {
  const Summary s = summarizeFixture(paramsFor(0));
  ASSERT_EQ(s.topCount, 3u);
  EXPECT_STREQ(s.top[0].title, "Piranesi");
  EXPECT_EQ(s.top[0].seconds, 7740u);
  EXPECT_STREQ(s.top[1].title, "The Left Hand of Darkness");
  EXPECT_EQ(s.top[1].seconds, 3600u);
  EXPECT_STREQ(s.top[2].title, "Dune");
  EXPECT_EQ(s.top[2].seconds, 3000u);

  // Piranesi's last line was appended last but started earlier that day.
  EXPECT_STREQ(s.current.title, "Dune");
  EXPECT_EQ(s.current.progressBp, 3200u);
  // 3000 s moved Dune 12 %; the remaining 68 % at that pace.
  EXPECT_EQ(s.current.secondsLeft, 17000u);
}

TEST(ReadingStats, EmptyLogIsAnEmptySummary) {
  Chunks empty;
  Accumulator acc(paramsFor(30));
  char buffer[64];
  EXPECT_EQ(readingstats::feedLines(acc, &readChunks, &empty, buffer, sizeof(buffer)), 0u);
  Summary s;
  acc.finish(s);
  EXPECT_FALSE(s.hasSessions());
  EXPECT_EQ(s.totalSeconds, 0u);
  EXPECT_EQ(s.currentStreak, 0u);
  EXPECT_EQ(s.topCount, 0u);
  EXPECT_EQ(s.current.title[0], '\0');
  EXPECT_EQ(s.goalMinutes, 30);
}

TEST(ReadingStats, UnsetClockKeepsTotalsOnly) {
  const Summary s = summarizeFixture(paramsFor(20, readingstats::UNKNOWN_DAY));
  EXPECT_FALSE(s.clockKnown);
  EXPECT_EQ(s.totalSeconds, 14340u);
  EXPECT_EQ(s.todaySeconds, 0u);
  EXPECT_EQ(s.weekSeconds, 0u);
  EXPECT_EQ(s.currentStreak, 0u);
  EXPECT_EQ(s.longestStreak, 0u);
}

TEST(ReadingStats, OverlongLinesAreSkippedAcrossSmallReads) {
  Chunks chunks;
  chunks.text = sessionLine("eeeeeeeeeeeeeeeeeeeeeeeeeeeeeeee", 1796886000, 60) + "\n" + std::string(700, 'x') + "\n" +
                sessionLine("ffffffffffffffffffffffffffffffff", 1796887000, 90) + "\r\n";
  Accumulator acc(paramsFor(0));
  char buffer[160];
  EXPECT_EQ(readingstats::feedLines(acc, &readChunks, &chunks, buffer, sizeof(buffer)), 3u);
  Summary s;
  acc.finish(s);
  EXPECT_EQ(s.sessions, 2u);
  EXPECT_EQ(s.totalSeconds, 150u);
  EXPECT_EQ(s.skippedLines, 1u);
}

TEST(ReadingStats, TitlesAreCutOnACharacterBoundary) {
  // 62 ASCII bytes then a 3-byte character: it would straddle the 63-byte limit.
  const std::string title = std::string(62, 'a') + "\xE2\x80\x94" + "tail";
  const std::string line = sessionLine("1234567890abcdef1234567890abcdef", 1796886000, 60, title.c_str());
  JsonDocument doc;
  readingstats::Session session;
  ASSERT_TRUE(readingstats::parseSession(doc, line.data(), line.size(), session));
  EXPECT_EQ(strlen(session.title), 62u);
}

TEST(ReadingStats, OnlyTheMostRecentBooksAreTracked) {
  Accumulator acc(paramsFor(0));
  // Fifteen books, one session each, oldest first.
  for (int i = 0; i < 15; ++i) {
    char doc[33];
    snprintf(doc, sizeof(doc), "%032x", i + 1);
    char title[8];
    snprintf(title, sizeof(title), "B%d", i);
    const std::string line = sessionLine(doc, 1796800000LL + i * 1000, 60u + i, title);
    ASSERT_TRUE(acc.addLine(line.data(), line.size()));
  }
  Summary s;
  acc.finish(s);
  EXPECT_EQ(s.sessions, 15u);
  EXPECT_STREQ(s.current.title, "B14");
  EXPECT_STREQ(s.top[0].title, "B14");
  EXPECT_STREQ(s.top[2].title, "B12");
}

}  // namespace
