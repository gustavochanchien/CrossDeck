#pragma once

// Reading Stats summary built from the session history that ReaderActivity
// already appends to /.crosspoint/reading_sessions.jsonl (src/sync/ReadingSessionLog.h).
// There is no second store: the log is streamed one line at a time into a
// fixed-size Accumulator, so memory stays bounded however long the history is.
//
// Adapted under the MIT License from InkPointX
// src/activities/reader/ReadingStatsSummary.h, src/activities/reader/ReadingStatsUtils.cpp
// and src/reading_goal/ReadingGoalSystem.cpp (https://github.com/yokki-vans/InkPointX,
// branch dev): today/week totals, goal-day streaks, top books and the whole-book
// time left. The log-based streaming implementation is CrossDeck's own.
// See licenses/borrowed-code.txt.

#include <ArduinoJson.h>

#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>

namespace readingstats {

constexpr int32_t UNKNOWN_DAY = std::numeric_limits<int32_t>::min();
// Days kept per day for streaks, counting today: the best streak looks back two years.
constexpr int STREAK_WINDOW_DAYS = 731;
// Most recently read books whose totals are tracked while streaming.
constexpr size_t BOOK_SLOTS = 12;
constexpr size_t TOP_BOOKS = 5;
constexpr size_t TITLE_BYTES = 64;
// Longest line kept; ReadingSessionLog writes at most 512 bytes plus the newline.
constexpr size_t LINE_BUFFER_BYTES = 640;

// Daily goal choices; the settings enum stores an index into this table.
constexpr uint8_t GOAL_MINUTES[] = {0, 10, 20, 30, 45, 60};
constexpr uint16_t goalMinutesForIndex(const uint8_t index) {
  return index < sizeof(GOAL_MINUTES) ? GOAL_MINUTES[index] : 0;
}

// Local calendar day (days since 1970-01-01) of a Unix time in a UTC offset.
constexpr int32_t epochDay(const int64_t utcSeconds, const int tzMinutes) {
  // Not named "local": zlib (via PNGdec) defines that as a macro.
  const int64_t shifted = utcSeconds + static_cast<int64_t>(tzMinutes) * 60;
  return static_cast<int32_t>(shifted >= 0 ? shifted / 86400 : -((-shifted + 86399) / 86400));
}

// Days since Monday (ISO week): 1970-01-01 was a Thursday.
constexpr int weekdayFromMonday(const int32_t day) { return static_cast<int>(((day % 7) + 7 + 3) % 7); }

// Time-of-day bucket derived from session local start hour.
constexpr uint8_t TIME_BUCKET_UNKNOWN = 0;
constexpr uint8_t TIME_BUCKET_MORNING = 1;    // 05:00 - 11:59
constexpr uint8_t TIME_BUCKET_AFTERNOON = 2;  // 12:00 - 16:59
constexpr uint8_t TIME_BUCKET_EVENING = 3;    // 17:00 - 21:59
constexpr uint8_t TIME_BUCKET_NIGHT = 4;      // 22:00 - 04:59

struct Session {
  uint64_t book = 0;  // hash of the line's document id
  int64_t start = 0;
  uint32_t seconds = 0;
  uint32_t words = 0;
  int16_t tzMinutes = 0;
  uint16_t fromBp = 0;
  uint16_t toBp = 0;
  uint16_t pages = 0;
  char title[TITLE_BYTES] = {};
};

struct BookLine {
  char title[TITLE_BYTES] = {};
  uint32_t seconds = 0;
  uint32_t pages = 0;
  uint32_t words = 0;
  uint16_t progressBp = 0;    // where the latest session ended
  uint16_t avgWpm = 0;        // words per minute for this book (0 when unknown)
  uint16_t pagesPerHour = 0;  // pages per hour for this book (0 when unknown)
  uint32_t secondsLeft = 0;   // whole-book estimate; 0 when finished or unknown
};

struct Summary {
  bool clockKnown = false;  // today, week and streaks need a set clock
  uint16_t goalMinutes = 0;
  uint32_t sessions = 0;
  uint32_t totalSeconds = 0;
  uint32_t pagesRead = 0;
  uint32_t wordsRead = 0;
  uint32_t wordSeconds = 0;           // active seconds from sessions that recorded word counts
  uint32_t pagedSeconds = 0;          // active seconds from sessions that recorded page counts
  uint16_t avgWpm = 0;                // exact WPM from measured words (0 when no word data yet)
  uint16_t pagesPerHour = 0;          // average reading pace in pages/hour
  uint16_t secondsPerPage = 0;        // average seconds per page
  uint32_t avgSessionSeconds = 0;     // average duration per session
  uint32_t longestSessionSeconds = 0; // longest single session
  uint32_t todaySeconds = 0;
  uint32_t weekSeconds = 0;   // since Monday, today included
  uint32_t monthSeconds = 0;  // current calendar month, today included
  uint32_t yearSeconds = 0;   // current calendar year, today included
  uint16_t currentStreak = 0;
  uint16_t longestStreak = 0;  // within STREAK_WINDOW_DAYS
  uint16_t activeDays = 0;     // distinct days read within STREAK_WINDOW_DAYS
  uint32_t avgActiveDaySeconds = 0;
  uint16_t last7DaysSeconds[7] = {};  // [0]=6 days ago .. [6]=today
  uint8_t todayWeekday = 0;           // 0=Mon .. 6=Sun
  uint8_t peakTimeBucket = TIME_BUCKET_UNKNOWN;
  uint32_t skippedLines = 0;
  BookLine current;  // most recently read book; title empty when there is none
  BookLine top[TOP_BOOKS];
  uint8_t topCount = 0;

  bool hasSessions() const { return sessions > 0; }
  bool goalMetToday() const { return goalMinutes > 0 && todaySeconds >= goalMinutes * 60u; }
};

struct Params {
  int32_t today = UNKNOWN_DAY;  // local day now, UNKNOWN_DAY while the clock is unset
  uint16_t goalMinutes = 0;     // 0 = no goal: any reading keeps a streak
};

// Parses one log line. False for a line that is not a usable session.
bool parseSession(JsonDocument& doc, const char* line, size_t length, Session& out);

// About 3 KB: allocate it on the heap (makeUniqueNoThrow) and drop it after finish().
class Accumulator {
 public:
  explicit Accumulator(const Params& params);

  // Adds one log line; false when it was skipped as malformed.
  bool addLine(const char* line, size_t length);
  void addSession(const Session& session);
  void noteSkipped() { ++skipped; }
  void setGoalMinutes(const uint16_t minutes) { params.goalMinutes = minutes; }
  void releaseParser() { doc.clear(); }
  void finish(Summary& out) const;

 private:
  struct BookSlot {
    uint64_t book;
    int64_t lastStart;
    uint32_t seconds;
    uint32_t pages;
    uint32_t pagedSeconds;
    uint32_t words;
    uint32_t wordSeconds;
    uint32_t gainedBp;
    uint16_t progressBp;
    char title[TITLE_BYTES];
  };

  BookSlot* slotFor(const Session& session);
  bool qualifies(uint32_t seconds) const;

  Params params;
  JsonDocument doc;  // reused for every line
  uint32_t sessions = 0;
  uint32_t totalSeconds = 0;
  uint32_t pagesRead = 0;
  uint32_t pagedSeconds = 0;
  uint32_t wordsRead = 0;
  uint32_t wordSeconds = 0;
  uint32_t longestSessionSeconds = 0;
  uint32_t todaySeconds = 0;
  uint32_t weekSeconds = 0;
  uint32_t monthSeconds = 0;
  uint32_t yearSeconds = 0;
  int32_t todayYear = 0;
  uint8_t todayMonth = 0;
  uint32_t timeBucketSeconds[4] = {};  // Morning, Afternoon, Evening, Night
  uint32_t skipped = 0;
  // Reading seconds per local day, index 0 = today; saturates at 18 hours,
  // well above the largest goal.
  uint16_t daySeconds[STREAK_WINDOW_DAYS] = {};
  BookSlot books[BOOK_SLOTS] = {};
  size_t bookCount = 0;
};

// Reads a stream (read returns bytes read, <= 0 at the end) and feeds every
// line to the accumulator. buffer holds one line; a longer line is skipped.
// A last line without a newline is still read. Returns the lines seen.
using ReadFn = int (*)(void* context, char* buffer, size_t size);
size_t feedLines(Accumulator& accumulator, ReadFn read, void* context, char* buffer, size_t bufferSize);

// The same stream reader for any consumer of log lines (the end-of-chapter summary
// reads the same log). A line longer than the buffer arrives as line == nullptr.
using LineFn = void (*)(void* sink, const char* line, size_t length);
size_t feedLines(LineFn onLine, void* sink, ReadFn read, void* context, char* buffer, size_t bufferSize);

// Device: summarizes the SD session log with the current clock and goal setting.
// False only when memory or the file could not be opened (logged); a missing
// log is an empty summary. When outAccumulator is supplied, retains the populated
// day/book accumulator (with its JSON parser buffer released) so goal changes can
// recompute streaks without re-reading the SD card.
bool loadFromSd(Summary& out, std::unique_ptr<Accumulator>* outAccumulator = nullptr);

}  // namespace readingstats
