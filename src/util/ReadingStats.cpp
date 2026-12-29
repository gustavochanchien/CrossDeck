#include "ReadingStats.h"

#if defined(ESP_PLATFORM)
#include <PersistableStore.h>
#endif

#include <algorithm>
#include <cstring>

#include "activities/reader/EpubProgressMath.h"

namespace readingstats {
namespace {
// Matches ReadingSessionLog's upload limits: older starts are an unset clock,
// longer sessions a broken one.
constexpr int64_t MIN_START = 946684800;  // 2000-01-01
constexpr uint32_t MAX_SESSION_SECONDS = 7 * 86400;

uint32_t addSaturated(const uint32_t a, const uint32_t b) {
  return std::numeric_limits<uint32_t>::max() - a < b ? std::numeric_limits<uint32_t>::max() : a + b;
}

// FNV-1a: books are told apart by their 32-hex document id without storing it.
uint64_t hashDocument(const char* text) {
  uint64_t hash = 1469598103934665603ull;
  for (; *text; ++text) {
    hash ^= static_cast<uint8_t>(*text);
    hash *= 1099511628211ull;
  }
  return hash;
}

uint16_t computeWpm(const uint32_t words, const uint32_t seconds) {
  if (words == 0 || seconds == 0) return 0;
  const uint64_t raw = (static_cast<uint64_t>(words) * 60ull + seconds / 2u) / seconds;
  return static_cast<uint16_t>(std::min<uint64_t>(raw, 2000ull));
}

uint16_t computePagesPerHour(const uint32_t pages, const uint32_t seconds) {
  if (pages == 0 || seconds == 0) return 0;
  const uint64_t raw = (static_cast<uint64_t>(pages) * 3600ull + seconds / 2u) / seconds;
  return static_cast<uint16_t>(std::min<uint64_t>(raw, 9999ull));
}

uint16_t computeSecondsPerPage(const uint32_t pages, const uint32_t seconds) {
  if (pages == 0 || seconds == 0) return 0;
  const uint64_t raw = (static_cast<uint64_t>(seconds) + pages / 2u) / pages;
  return static_cast<uint16_t>(std::min<uint64_t>(raw, 9999ull));
}

int localHour(const int64_t utcSeconds, const int tzMinutes) {
  const int64_t shifted = utcSeconds + static_cast<int64_t>(tzMinutes) * 60;
  int64_t secOfDay = shifted % 86400;
  if (secOfDay < 0) secOfDay += 86400;
  return static_cast<int>(secOfDay / 3600);
}

size_t timeBucketIndexForHour(const int hour) {
  if (hour >= 5 && hour < 12) return 0;   // Morning
  if (hour >= 12 && hour < 17) return 1;  // Afternoon
  if (hour >= 17 && hour < 22) return 2;  // Evening
  return 3;                               // Night
}

// Howard Hinnant's civil-from-days algorithm: converts days since 1970-01-01 to (year, month 1..12, day 1..31).
void civilFromDays(const int32_t zDays, int32_t& outYear, uint8_t& outMonth) {
  const int64_t z = static_cast<int64_t>(zDays) + 719468;
  const int64_t era = (z >= 0 ? z : z - 146096) / 146097;
  const uint32_t doe = static_cast<uint32_t>(z - era * 146097);
  const uint32_t yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
  const int64_t y = static_cast<int64_t>(yoe) + era * 400;
  const uint32_t doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
  const uint32_t mp = (5 * doy + 2) / 153;
  const uint32_t m = mp < 10 ? mp + 3 : mp - 9;
  outYear = static_cast<int32_t>(y + (m <= 2 ? 1 : 0));
  outMonth = static_cast<uint8_t>(m);
}

// Copies at most size - 1 bytes without splitting a UTF-8 sequence.
void copyTitle(char* out, const size_t size, const char* title) {
  const size_t length = strlen(title);
  size_t n = std::min(length, size - 1);
  while (n > 0 && n < length && (static_cast<uint8_t>(title[n]) & 0xC0) == 0x80) --n;
  memcpy(out, title, n);
  out[n] = '\0';
}
}  // namespace

bool parseSession(JsonDocument& doc, const char* line, size_t length, Session& out) {
  while (length > 0 && (line[length - 1] == '\r' || line[length - 1] == ' ')) --length;
  if (length == 0) return false;
#if defined(ESP_PLATFORM)
  if (!PersistableStoreBase::parseJson(doc, line, length) || !doc.is<JsonObject>()) return false;
#else
  if (deserializeJson(doc, line, length) != DeserializationError::Ok || !doc.is<JsonObject>()) return false;
#endif

  const char* document = doc["doc"] | "";
  const uint32_t seconds = doc["secs"] | static_cast<uint32_t>(0);
  if (document[0] == '\0' || seconds == 0 || seconds > MAX_SESSION_SECONDS) return false;

  out = Session{};
  out.book = hashDocument(document);
  out.start = doc["start"] | static_cast<int64_t>(0);
  out.seconds = seconds;
  out.tzMinutes = static_cast<int16_t>(std::clamp(doc["tz"] | 0, -720, 840));
  out.fromBp = static_cast<uint16_t>(std::clamp(doc["from"] | 0, 0, 10000));
  out.toBp = static_cast<uint16_t>(std::clamp(doc["to"] | 0, 0, 10000));
  out.pages = static_cast<uint16_t>(std::clamp(doc["pages"] | 0, 0, 0xFFFF));
  out.words = std::min<uint32_t>(doc["words"] | static_cast<uint32_t>(0), 1000000u);
  copyTitle(out.title, sizeof(out.title), doc["title"] | "");
  return true;
}

Accumulator::Accumulator(const Params& params) : params(params) {
  if (params.today != UNKNOWN_DAY) {
    civilFromDays(params.today, todayYear, todayMonth);
  }
}

bool Accumulator::addLine(const char* line, const size_t length) {
  Session session;
  if (!parseSession(doc, line, length, session)) {
    ++skipped;
    return false;
  }
  addSession(session);
  return true;
}

bool Accumulator::qualifies(const uint32_t seconds) const {
  return params.goalMinutes > 0 ? seconds >= params.goalMinutes * 60u : seconds > 0;
}

Accumulator::BookSlot* Accumulator::slotFor(const Session& session) {
  for (size_t i = 0; i < bookCount; ++i) {
    if (books[i].book == session.book) return &books[i];
  }
  BookSlot* slot = nullptr;
  if (bookCount < BOOK_SLOTS) {
    slot = &books[bookCount++];
  } else {
    // Full: the least recently read book makes room, unless this line is older still.
    slot = std::min_element(books, books + BOOK_SLOTS,
                            [](const BookSlot& a, const BookSlot& b) { return a.lastStart < b.lastStart; });
    if (session.start < slot->lastStart) return nullptr;
  }
  *slot = BookSlot{};
  slot->book = session.book;
  slot->lastStart = std::numeric_limits<int64_t>::min();
  return slot;
}

void Accumulator::addSession(const Session& session) {
  ++sessions;
  totalSeconds = addSaturated(totalSeconds, session.seconds);
  if (session.seconds > longestSessionSeconds) longestSessionSeconds = session.seconds;
  if (session.pages > 0) {
    pagesRead = addSaturated(pagesRead, session.pages);
    pagedSeconds = addSaturated(pagedSeconds, session.seconds);
  }
  if (session.words > 0) {
    wordsRead = addSaturated(wordsRead, session.words);
    wordSeconds = addSaturated(wordSeconds, session.seconds);
  }

  // Track time-of-day reading habits whenever the session has a valid wall-clock timestamp.
  if (session.start >= MIN_START) {
    const size_t bucket = timeBucketIndexForHour(localHour(session.start, session.tzMinutes));
    timeBucketSeconds[bucket] = addSaturated(timeBucketSeconds[bucket], session.seconds);
  }

  // A session counts on the local day it started, in the zone it was read in.
  if (params.today != UNKNOWN_DAY && session.start >= MIN_START) {
    const int32_t sDay = epochDay(session.start, session.tzMinutes);
    const int64_t age = static_cast<int64_t>(params.today) - sDay;
    if (age == 0) todaySeconds = addSaturated(todaySeconds, session.seconds);
    if (age >= 0 && age <= weekdayFromMonday(params.today)) weekSeconds = addSaturated(weekSeconds, session.seconds);
    if (age >= 0) {
      int32_t sYear = 0;
      uint8_t sMonth = 0;
      civilFromDays(sDay, sYear, sMonth);
      if (sYear == todayYear) {
        yearSeconds = addSaturated(yearSeconds, session.seconds);
        if (sMonth == todayMonth) {
          monthSeconds = addSaturated(monthSeconds, session.seconds);
        }
      }
    }
    if (age >= 0 && age < STREAK_WINDOW_DAYS) {
      daySeconds[age] = static_cast<uint16_t>(std::min<uint32_t>(0xFFFF, daySeconds[age] + session.seconds));
    }
  }

  BookSlot* slot = slotFor(session);
  if (!slot) return;
  slot->seconds = addSaturated(slot->seconds, session.seconds);
  if (session.pages > 0) {
    slot->pages = addSaturated(slot->pages, session.pages);
    slot->pagedSeconds = addSaturated(slot->pagedSeconds, session.seconds);
  }
  if (session.words > 0) {
    slot->words = addSaturated(slot->words, session.words);
    slot->wordSeconds = addSaturated(slot->wordSeconds, session.seconds);
  }
  if (session.toBp > session.fromBp) slot->gainedBp = addSaturated(slot->gainedBp, session.toBp - session.fromBp);
  if (session.start >= slot->lastStart) {
    slot->lastStart = session.start;
    slot->progressBp = session.toBp;
    if (session.title[0] != '\0') memcpy(slot->title, session.title, sizeof(slot->title));
  }
}

void Accumulator::finish(Summary& out) const {
  out = Summary{};
  out.clockKnown = params.today != UNKNOWN_DAY;
  out.goalMinutes = params.goalMinutes;
  out.sessions = sessions;
  out.totalSeconds = totalSeconds;
  out.pagesRead = pagesRead;
  out.wordsRead = wordsRead;
  out.wordSeconds = wordSeconds;
  out.pagedSeconds = pagedSeconds;
  out.avgWpm = computeWpm(wordsRead, wordSeconds);
  out.pagesPerHour = computePagesPerHour(pagesRead, pagedSeconds);
  out.secondsPerPage = computeSecondsPerPage(pagesRead, pagedSeconds);
  out.avgSessionSeconds = sessions > 0 ? totalSeconds / sessions : 0;
  out.longestSessionSeconds = longestSessionSeconds;
  out.todaySeconds = todaySeconds;
  out.weekSeconds = weekSeconds;
  out.monthSeconds = monthSeconds;
  out.yearSeconds = yearSeconds;
  out.skippedLines = skipped;

  uint32_t bestBucketSec = 0;
  for (size_t b = 0; b < 4; ++b) {
    if (timeBucketSeconds[b] > bestBucketSec) {
      bestBucketSec = timeBucketSeconds[b];
      out.peakTimeBucket = static_cast<uint8_t>(b + 1);
    }
  }

  if (out.clockKnown) {
    out.todayWeekday = static_cast<uint8_t>(weekdayFromMonday(params.today));
    for (int i = 0; i < 7; ++i) {
      out.last7DaysSeconds[6 - i] = daySeconds[i];
    }
    // Today still counts toward the streak until it ends, so start from
    // yesterday while today's reading is short of the goal.
    int day = qualifies(daySeconds[0]) ? 0 : 1;
    while (day < STREAK_WINDOW_DAYS && qualifies(daySeconds[day])) {
      ++out.currentStreak;
      ++day;
    }
    uint16_t run = 0;
    uint64_t activeTotalSec = 0;
    for (int i = 0; i < STREAK_WINDOW_DAYS; ++i) {
      if (daySeconds[i] > 0) {
        ++out.activeDays;
        activeTotalSec += daySeconds[i];
      }
      run = qualifies(daySeconds[i]) ? static_cast<uint16_t>(run + 1) : 0;
      out.longestStreak = std::max(out.longestStreak, run);
    }
    if (out.activeDays > 0) {
      out.avgActiveDaySeconds = static_cast<uint32_t>(activeTotalSec / out.activeDays);
    }
  }

  const auto toLine = [](const BookSlot& slot) {
    BookLine line;
    memcpy(line.title, slot.title, sizeof(line.title));
    line.seconds = slot.seconds;
    line.pages = slot.pages;
    line.words = slot.words;
    line.progressBp = slot.progressBp;
    line.avgWpm = computeWpm(slot.words, slot.wordSeconds);
    line.pagesPerHour = computePagesPerHour(slot.pages, slot.pagedSeconds);
    line.secondsLeft = EpubProgressMath::estimateSecondsLeft(slot.seconds, slot.gainedBp, slot.progressBp);
    return line;
  };
  if (bookCount == 0) return;
  const BookSlot* latest = std::max_element(
      books, books + bookCount, [](const BookSlot& a, const BookSlot& b) { return a.lastStart < b.lastStart; });
  out.current = toLine(*latest);

  // Up to TOP_BOOKS slots by reading time, most first.
  bool taken[BOOK_SLOTS] = {};
  for (size_t rank = 0; rank < TOP_BOOKS && rank < bookCount; ++rank) {
    size_t best = BOOK_SLOTS;
    for (size_t i = 0; i < bookCount; ++i) {
      if (!taken[i] && (best == BOOK_SLOTS || books[i].seconds > books[best].seconds)) best = i;
    }
    taken[best] = true;
    out.top[out.topCount++] = toLine(books[best]);
  }
}

size_t feedLines(const LineFn onLine, void* sink, const ReadFn read, void* context, char* buffer,
                 const size_t bufferSize) {
  if (bufferSize < 2 || !onLine) return 0;
  size_t lines = 0;
  size_t used = 0;
  bool overlong = false;  // dropping the rest of a line longer than the buffer
  while (true) {
    const int got = read(context, buffer + used, bufferSize - used);
    if (got <= 0) break;
    used += static_cast<size_t>(got);
    size_t begin = 0;
    while (const void* newline = memchr(buffer + begin, '\n', used - begin)) {
      const size_t length = static_cast<const char*>(newline) - (buffer + begin);
      ++lines;
      if (overlong) {
        onLine(sink, nullptr, 0);
        overlong = false;
      } else {
        onLine(sink, buffer + begin, length);
      }
      begin += length + 1;
    }
    memmove(buffer, buffer + begin, used - begin);
    used -= begin;
    if (used == bufferSize) {
      overlong = true;
      used = 0;
    }
  }
  if (used > 0) {
    ++lines;
    if (overlong) {
      onLine(sink, nullptr, 0);
    } else {
      onLine(sink, buffer, used);
    }
  }
  return lines;
}

size_t feedLines(Accumulator& accumulator, const ReadFn read, void* context, char* buffer, const size_t bufferSize) {
  const auto toAccumulator = [](void* sink, const char* line, const size_t length) {
    auto* target = static_cast<Accumulator*>(sink);
    if (line) {
      target->addLine(line, length);
    } else {
      target->noteSkipped();
    }
  };
  return feedLines(toAccumulator, &accumulator, read, context, buffer, bufferSize);
}

}  // namespace readingstats
