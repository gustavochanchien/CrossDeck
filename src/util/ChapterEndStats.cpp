#include "ChapterEndStats.h"

#if defined(ESP_PLATFORM)
#include <PersistableStore.h>
#endif

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <limits>
#include <string_view>

#include "activities/reader/ReaderSession.h"

namespace chapterend {
namespace {
uint32_t addSaturated(const uint32_t a, const uint32_t b) {
  return std::numeric_limits<uint32_t>::max() - a < b ? std::numeric_limits<uint32_t>::max() : a + b;
}

uint16_t saturate16(const uint32_t value) { return static_cast<uint16_t>(std::min<uint32_t>(value, 0xFFFF)); }

// Same limit as ReadingStats: a longer "session" is a broken clock, not reading.
constexpr uint32_t MAX_SESSION_SECONDS = 7 * 86400;
}  // namespace

void DwellTimer::pageShown(const uint32_t monotonicMs) {
  if (hasAnchor) return;
  anchorMs = monotonicMs;
  hasAnchor = true;
}

void DwellTimer::leavePage(const uint32_t monotonicMs, const bool credit) {
  if (credit && hasAnchor) {
    // Unsigned subtraction stays right across a millis() wrap.
    const uint32_t elapsedSeconds = (monotonicMs - anchorMs) / 1000;
    if (elapsedSeconds >= ReaderSession::MIN_DWELL_SECONDS) {
      totalSeconds = addSaturated(totalSeconds, std::min(elapsedSeconds, ReaderSession::MAX_DWELL_SECONDS));
      totalPages = addSaturated(totalPages, 1);
    }
  }
  hasAnchor = false;
}

SessionCarry carryForward(const SessionCarry& carry, const DwellTimer& sitting) {
  SessionCarry next;
  next.seconds = addSaturated(carry.seconds, sitting.seconds());
  next.pages = addSaturated(carry.pages, sitting.pages());
  next.chapters = saturate16(static_cast<uint32_t>(carry.chapters) + 1);
  return next;
}

Stats compose(const History& past, const DwellTimer& sitting, const SessionCarry& carry, const uint16_t chapterPages) {
  Stats stats;
  stats.chapterSeconds = addSaturated(past.seconds, sitting.seconds());
  stats.chapterPages = chapterPages;
  stats.sessionSeconds = addSaturated(carry.seconds, sitting.seconds());
  stats.sessionPages = addSaturated(carry.pages, sitting.pages());
  stats.sessionChapters = saturate16(static_cast<uint32_t>(carry.chapters) + 1);
  return stats;
}

void formatDuration(char* out, const size_t size, const uint32_t seconds, const DurationFormats& formats) {
  if (!out || size == 0) return;
  const unsigned minutes = seconds / 60;
  if (seconds < 60) {
    snprintf(out, size, formats.seconds, static_cast<unsigned>(seconds));
  } else if (minutes < 10) {
    snprintf(out, size, formats.minutesSeconds, minutes, static_cast<unsigned>(seconds % 60));
  } else if (minutes < 60) {
    snprintf(out, size, formats.minutes, minutes);
  } else {
    snprintf(out, size, formats.hoursMinutes, minutes / 60, minutes % 60);
  }
}

void formatLines(const Stats& stats, const LineFormats& formats, Lines& out) {
  out = Lines{};
  char duration[32];

  const auto durationOrDash = [&](const uint32_t seconds) {
    if (seconds == 0) {
      snprintf(duration, sizeof(duration), "%s", formats.noTime);
    } else {
      formatDuration(duration, sizeof(duration), seconds, formats.duration);
    }
  };

  const auto pick = [](const unsigned count, const char* plural, const char* one) {
    return (count == 1 && one != nullptr) ? one : plural;
  };

  durationOrDash(stats.chapterSeconds);
  snprintf(out.text[out.count++], LINE_BYTES, pick(stats.chapterPages, formats.chapter, formats.chapterOne), duration,
           static_cast<unsigned>(stats.chapterPages));

  durationOrDash(stats.sessionSeconds);
  snprintf(out.text[out.count++], LINE_BYTES, pick(stats.sessionPages, formats.session, formats.sessionOne), duration,
           static_cast<unsigned>(stats.sessionPages));

  // Seconds and pages come from the same timed pages, so their ratio is the average dwell.
  if (stats.sessionPages > 0 && stats.sessionSeconds > 0) {
    const uint32_t perPage = (stats.sessionSeconds + stats.sessionPages / 2) / stats.sessionPages;
    formatDuration(duration, sizeof(duration), std::max<uint32_t>(perPage, 1), formats.duration);
    snprintf(out.text[out.count++], LINE_BYTES, formats.pace, duration);
  }

  if (stats.hasSeries()) {
    snprintf(out.text[out.count++], LINE_BYTES, formats.series, static_cast<unsigned>(stats.seriesRead),
             static_cast<unsigned>(stats.seriesTotal));
  }
}

HistoryScanner::HistoryScanner(const char* bookPath, const bool skipFirstLine)
    : path(bookPath ? bookPath : ""), skipNext(skipFirstLine) {
  // The log is JSON, which escapes '"', '\' and control characters inside the path;
  // other bytes (UTF-8 included) are written as they are. A file name free of those
  // appears verbatim in every matching line, so it is a safe filter; otherwise every
  // line is parsed.
  const size_t slash = path.find_last_of('/');
  const std::string name = slash == std::string::npos ? path : path.substr(slash + 1);
  const bool verbatim = std::none_of(name.begin(), name.end(), [](const char c) {
    return c == '"' || c == '\\' || static_cast<unsigned char>(c) < 0x20;
  });
  if (verbatim) needle = name;
}

void HistoryScanner::addLine(const char* line, size_t length) {
  if (skipNext) {
    skipNext = false;
    return;
  }
  if (!line || path.empty()) return;
  while (length > 0 && (line[length - 1] == '\r' || line[length - 1] == ' ')) --length;
  if (length == 0) return;
  if (!needle.empty() && std::string_view(line, length).find(needle) == std::string_view::npos) return;

#if defined(ESP_PLATFORM)
  if (!PersistableStoreBase::parseJson(doc, line, length) || !doc.is<JsonObject>()) return;
#else
  if (deserializeJson(doc, line, length) != DeserializationError::Ok || !doc.is<JsonObject>()) return;
#endif
  const char* linePath = doc["path"] | "";
  if (path != linePath) return;
  const uint32_t seconds = doc["secs"] | static_cast<uint32_t>(0);
  if (seconds == 0 || seconds > MAX_SESSION_SECONDS) return;
  history.seconds = addSaturated(history.seconds, seconds);
  history.pages = addSaturated(history.pages, doc["pages"] | static_cast<uint32_t>(0));
  history.sittings = saturate16(static_cast<uint32_t>(history.sittings) + 1);
}

void CarryHandoff::stash(const std::string& nextPath, const SessionCarry& value) {
  path = nextPath;
  carry = value;
}

SessionCarry CarryHandoff::take(const std::string& bookPath) {
  const SessionCarry value = (!path.empty() && path == bookPath) ? carry : SessionCarry{};
  path.clear();
  path.shrink_to_fit();
  carry = SessionCarry{};
  return value;
}

MenuKey routeMenuKeys(const KeyFrame& frame, bool& continueArmed) {
  if (frame.continuePressed) continueArmed = true;
  if (frame.confirmReleased) return MenuKey::Activate;
  if (frame.continueReleased) {
    const bool armed = continueArmed;
    continueArmed = false;
    if (armed) return MenuKey::Activate;
  }
  if (frame.backShortReleased) return MenuKey::LastPage;
  if (frame.previousTriggered) return MenuKey::Previous;
  if (frame.nextTriggered) return MenuKey::Next;
  return MenuKey::None;
}

size_t nextDistinctChapter(const void* list, const size_t count, const size_t current, const ChapterNumberFn numberAt) {
  if (!numberAt || current >= count) return count;
  const char* currentNumber = numberAt(list, current);
  if (!currentNumber) currentNumber = "";
  for (size_t i = current + 1; i < count; ++i) {
    const char* number = numberAt(list, i);
    if (!number) number = "";
    // Oneshots carry no number: the next entry is always a different chapter.
    if (currentNumber[0] == '\0' || strcmp(number, currentNumber) != 0) return i;
  }
  return count;
}

}  // namespace chapterend
