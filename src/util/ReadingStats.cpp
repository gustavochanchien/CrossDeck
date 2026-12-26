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
  copyTitle(out.title, sizeof(out.title), doc["title"] | "");
  return true;
}

Accumulator::Accumulator(const Params& params) : params(params) {}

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
  pagesRead = addSaturated(pagesRead, session.pages);

  // A session counts on the local day it started, in the zone it was read in.
  if (params.today != UNKNOWN_DAY && session.start >= MIN_START) {
    const int64_t age = static_cast<int64_t>(params.today) - epochDay(session.start, session.tzMinutes);
    if (age == 0) todaySeconds = addSaturated(todaySeconds, session.seconds);
    if (age >= 0 && age <= weekdayFromMonday(params.today)) weekSeconds = addSaturated(weekSeconds, session.seconds);
    if (age >= 0 && age < STREAK_WINDOW_DAYS) {
      daySeconds[age] = static_cast<uint16_t>(std::min<uint32_t>(0xFFFF, daySeconds[age] + session.seconds));
    }
  }

  BookSlot* slot = slotFor(session);
  if (!slot) return;
  slot->seconds = addSaturated(slot->seconds, session.seconds);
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
  out.todaySeconds = todaySeconds;
  out.weekSeconds = weekSeconds;
  out.skippedLines = skipped;

  if (out.clockKnown) {
    // Today still counts toward the streak until it ends, so start from
    // yesterday while today's reading is short of the goal.
    int day = qualifies(daySeconds[0]) ? 0 : 1;
    while (day < STREAK_WINDOW_DAYS && qualifies(daySeconds[day])) {
      ++out.currentStreak;
      ++day;
    }
    uint16_t run = 0;
    for (int i = 0; i < STREAK_WINDOW_DAYS; ++i) {
      run = qualifies(daySeconds[i]) ? static_cast<uint16_t>(run + 1) : 0;
      out.longestStreak = std::max(out.longestStreak, run);
    }
  }

  const auto toLine = [](const BookSlot& slot) {
    BookLine line;
    memcpy(line.title, slot.title, sizeof(line.title));
    line.seconds = slot.seconds;
    line.progressBp = slot.progressBp;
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
