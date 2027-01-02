#include "ArchivedBookStats.h"

#include <ArduinoJson.h>

#include <algorithm>
#include <cctype>
#include <cstring>
#include <limits>

#include "ReadingStats.h"

#if defined(ESP_PLATFORM)
#include <HalStorage.h>
#include <Logging.h>
#include <Memory.h>
#include <PersistableStore.h>

#include "sync/ReadingSessionLog.h"
#endif

namespace archivedstats {
namespace {

// Clamps UTF-8 text to at most maxBytes without splitting a multi-byte sequence.
std::string clampUtf8(const char* text, const size_t maxBytes) {
  if (!text || text[0] == '\0' || maxBytes == 0) return {};
  const size_t len = strlen(text);
  size_t n = std::min(len, maxBytes);
  while (n > 0 && n < len && (static_cast<uint8_t>(text[n]) & 0xC0) == 0x80) {
    --n;
  }
  return std::string(text, n);
}

std::string clampUtf8(const std::string& text, const size_t maxBytes) {
  if (text.size() <= maxBytes) return text;
  size_t n = maxBytes;
  while (n > 0 && (static_cast<uint8_t>(text[n]) & 0xC0) == 0x80) {
    --n;
  }
  return text.substr(0, n);
}

std::string trimAscii(const std::string& s) {
  size_t begin = 0;
  while (begin < s.size() && std::isspace(static_cast<unsigned char>(s[begin]))) ++begin;
  size_t end = s.size();
  while (end > begin && std::isspace(static_cast<unsigned char>(s[end - 1]))) --end;
  return s.substr(begin, end - begin);
}

bool equalsIgnoreCase(const std::string& a, const std::string& b) {
  if (a.size() != b.size()) return false;
  for (size_t i = 0; i < a.size(); ++i) {
    if (std::tolower(static_cast<unsigned char>(a[i])) != std::tolower(static_cast<unsigned char>(b[i]))) {
      return false;
    }
  }
  return true;
}

bool matchesReadingStatsTitle(const char* lineTitle, const std::string& bookTitle) {
  if (!lineTitle || lineTitle[0] == '\0' || bookTitle.empty()) return false;
  const std::string trimmed = trimAscii(bookTitle);
  const std::string candidate = trimAscii(lineTitle);
  if (trimmed.empty() || candidate.empty()) return false;
  if (equalsIgnoreCase(trimmed, candidate)) return true;
  // ReadingStats truncates titles to TITLE_BYTES - 1 (63) bytes.
  constexpr size_t kTruncLimit = readingstats::TITLE_BYTES - 1;
  if (trimmed.size() > kTruncLimit && candidate.size() <= kTruncLimit && candidate.size() >= kTruncLimit - 3) {
    return equalsIgnoreCase(trimmed.substr(0, candidate.size()), candidate);
  }
  return false;
}

uint8_t bpToPercent(const uint16_t bp) {
  if (bp >= 10000) return 100;
  return static_cast<uint8_t>((static_cast<uint32_t>(bp) + 50u) / 100u);
}

ArchivedBookRecord sanitizeRecord(const ArchivedBookRecord& in) {
  ArchivedBookRecord rec;
  rec.title = clampUtf8(trimAscii(in.title), MAX_TITLE_BYTES);
  rec.author = clampUtf8(trimAscii(in.author), MAX_AUTHOR_BYTES);
  rec.format = clampUtf8(trimAscii(in.format), MAX_FORMAT_BYTES);
  for (char& c : rec.format) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  rec.percent = std::min<uint8_t>(in.percent, 100);
  rec.totalSeconds = in.totalSeconds;
  rec.pagesRead = in.pagesRead;
  rec.wordsRead = in.wordsRead;
  rec.avgWpm = std::min<uint16_t>(in.avgWpm, 2000u);
  rec.sessions = in.sessions;
  rec.archivedEpoch = in.archivedEpoch > 0 ? in.archivedEpoch : 0;
  return rec;
}

void fillJsonDocument(const std::vector<ArchivedBookRecord>& records, JsonDocument& doc) {
  JsonArray arr = doc.to<JsonArray>();
  const size_t count = std::min(records.size(), MAX_RECORDS);
  for (size_t i = 0; i < count; ++i) {
    const ArchivedBookRecord rec = sanitizeRecord(records[i]);
    if (rec.title.empty()) continue;
    JsonObject obj = arr.add<JsonObject>();
    obj["title"] = rec.title;
    if (!rec.author.empty()) obj["author"] = rec.author;
    if (!rec.format.empty()) obj["fmt"] = rec.format;
    obj["pct"] = rec.percent;
    if (rec.totalSeconds > 0) obj["secs"] = rec.totalSeconds;
    if (rec.pagesRead > 0) obj["pages"] = rec.pagesRead;
    if (rec.wordsRead > 0) obj["words"] = rec.wordsRead;
    if (rec.avgWpm > 0) obj["wpm"] = rec.avgWpm;
    if (rec.sessions > 0) obj["sessions"] = rec.sessions;
    if (rec.archivedEpoch > 0) obj["epoch"] = rec.archivedEpoch;
  }
}

}  // namespace

std::string extractFormat(const std::string& path) {
  const size_t slash = path.find_last_of('/');
  const size_t dot = path.find_last_of('.');
  if (dot == std::string::npos || (slash != std::string::npos && dot < slash) || dot + 1 >= path.size()) {
    return {};
  }
  std::string ext = path.substr(dot + 1);
  for (char& c : ext) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  if (ext == "xtch") return "xtc";
  return clampUtf8(ext, MAX_FORMAT_BYTES);
}

std::string fallbackTitleFromPath(const std::string& path) {
  const size_t slash = path.find_last_of('/');
  std::string base = slash == std::string::npos ? path : path.substr(slash + 1);
  const size_t dot = base.find_last_of('.');
  if (dot != std::string::npos && dot > 0) {
    base.resize(dot);
  }
  return clampUtf8(trimAscii(base), MAX_TITLE_BYTES);
}

ArchivedBookRecord buildRecord(const std::string& path, const std::string& title, const std::string& author,
                               const uint8_t percent, const readingstats::Summary* summary,
                               const int64_t archivedEpoch) {
  ArchivedBookRecord rec;
  rec.title = clampUtf8(trimAscii(title), MAX_TITLE_BYTES);
  if (rec.title.empty()) rec.title = fallbackTitleFromPath(path);
  rec.author = clampUtf8(trimAscii(author), MAX_AUTHOR_BYTES);
  rec.format = extractFormat(path);
  rec.percent = std::min<uint8_t>(percent, 100);
  rec.archivedEpoch = archivedEpoch > 0 ? archivedEpoch : 0;

  if (summary && !rec.title.empty()) {
    const readingstats::BookLine* best = nullptr;
    auto consider = [&](const readingstats::BookLine& line) {
      if (!matchesReadingStatsTitle(line.title, rec.title)) return;
      if (!best || line.seconds > best->seconds) best = &line;
    };
    consider(summary->current);
    const uint8_t topCount = std::min<uint8_t>(summary->topCount, static_cast<uint8_t>(readingstats::TOP_BOOKS));
    for (uint8_t i = 0; i < topCount; ++i) {
      consider(summary->top[i]);
    }
    if (best) {
      rec.totalSeconds = best->seconds;
      rec.pagesRead = best->pages;
      rec.wordsRead = best->words;
      rec.avgWpm = best->avgWpm;
      const uint8_t summaryPct = bpToPercent(best->progressBp);
      if (summaryPct > rec.percent) rec.percent = summaryPct;
      if (best->seconds > 0) rec.sessions = 1;
    }
  }
  return rec;
}

void upsertRecord(std::vector<ArchivedBookRecord>& records, const ArchivedBookRecord& record, const size_t maxRecords) {
  if (maxRecords == 0) {
    records.clear();
    return;
  }
  ArchivedBookRecord incoming = sanitizeRecord(record);
  if (incoming.title.empty()) return;

  for (size_t i = 0; i < records.size(); ++i) {
    const auto& existing = records[i];
    if (!equalsIgnoreCase(existing.title, incoming.title) || !equalsIgnoreCase(existing.author, incoming.author)) {
      continue;
    }
    ArchivedBookRecord merged = incoming;
    if (merged.format.empty()) merged.format = existing.format;
    merged.percent = std::max(existing.percent, incoming.percent);
    merged.totalSeconds = std::max(existing.totalSeconds, incoming.totalSeconds);
    merged.pagesRead = std::max(existing.pagesRead, incoming.pagesRead);
    merged.wordsRead = std::max(existing.wordsRead, incoming.wordsRead);
    merged.sessions = std::max(existing.sessions, incoming.sessions);
    if (merged.avgWpm == 0) merged.avgWpm = existing.avgWpm;
    if (merged.archivedEpoch == 0) merged.archivedEpoch = existing.archivedEpoch;
    records.erase(records.begin() + static_cast<std::ptrdiff_t>(i));
    records.insert(records.begin(), std::move(merged));
    if (records.size() > maxRecords) records.resize(maxRecords);
    return;
  }

  records.insert(records.begin(), std::move(incoming));
  if (records.size() > maxRecords) records.resize(maxRecords);
}

bool parseJson(const char* data, const size_t length, std::vector<ArchivedBookRecord>& out, const size_t maxRecords) {
  out.clear();
  if (!data || length == 0) return true;

  JsonDocument doc;
#if defined(ESP_PLATFORM)
  if (!PersistableStoreBase::parseJson(doc, data, length)) return false;
#else
  if (deserializeJson(doc, data, length) != DeserializationError::Ok) return false;
#endif
  if (!doc.is<JsonArrayConst>()) return false;

  JsonArrayConst arr = doc.as<JsonArrayConst>();
  const size_t cap = std::min<size_t>(arr.size(), maxRecords);
  out.reserve(cap);
  for (JsonVariantConst item : arr) {
    if (out.size() >= maxRecords) break;
    if (!item.is<JsonObjectConst>()) continue;
    JsonObjectConst obj = item.as<JsonObjectConst>();
    const char* title = obj["title"] | "";
    if (title[0] == '\0') continue;

    ArchivedBookRecord rec;
    rec.title = clampUtf8(title, MAX_TITLE_BYTES);
    rec.author = clampUtf8(obj["author"] | "", MAX_AUTHOR_BYTES);
    rec.format = clampUtf8(obj["fmt"] | "", MAX_FORMAT_BYTES);
    for (char& c : rec.format) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    rec.percent = static_cast<uint8_t>(std::clamp(obj["pct"] | 0, 0, 100));
    rec.totalSeconds = obj["secs"] | static_cast<uint32_t>(0);
    rec.pagesRead = obj["pages"] | static_cast<uint32_t>(0);
    rec.wordsRead = obj["words"] | static_cast<uint32_t>(0);
    rec.avgWpm = static_cast<uint16_t>(std::clamp(obj["wpm"] | 0, 0, 2000));
    rec.sessions = obj["sessions"] | static_cast<uint32_t>(0);
    rec.archivedEpoch = obj["epoch"] | static_cast<int64_t>(0);
    if (rec.archivedEpoch < 0) rec.archivedEpoch = 0;
    out.push_back(std::move(rec));
  }
  return true;
}

bool serializeJson(const std::vector<ArchivedBookRecord>& records, std::string& out) {
  out.clear();
  JsonDocument doc;
  fillJsonDocument(records, doc);
  ArduinoJson::serializeJson(doc, out);
  return !out.empty();
}

#if defined(ESP_PLATFORM)
namespace {

uint32_t addSaturated(const uint32_t a, const uint32_t b) {
  return std::numeric_limits<uint32_t>::max() - a < b ? std::numeric_limits<uint32_t>::max() : a + b;
}

uint16_t computeWpm(const uint32_t words, const uint32_t seconds) {
  if (words == 0 || seconds == 0) return 0;
  const uint64_t raw = (static_cast<uint64_t>(words) * 60ull + seconds / 2u) / seconds;
  return static_cast<uint16_t>(std::min<uint64_t>(raw, 2000ull));
}

struct SessionAccum {
  uint32_t seconds = 0;
  uint32_t pages = 0;
  uint32_t words = 0;
  uint32_t wordSeconds = 0;
  uint32_t sessions = 0;
  uint16_t maxToBp = 0;
};

struct SessionScanCtx {
  const std::vector<BookToArchive>* books = nullptr;
  std::vector<std::string> resolvedTitles;
  std::vector<SessionAccum> accums;
  JsonDocument doc;
};

int readHalFile(void* context, char* buffer, const size_t size) {
  return static_cast<HalFile*>(context)->read(buffer, size);
}

void onSessionLine(void* sink, const char* line, const size_t length) {
  if (!line || length == 0) return;
  auto* ctx = static_cast<SessionScanCtx*>(sink);
  if (!PersistableStoreBase::parseJson(ctx->doc, line, length) || !ctx->doc.is<JsonObject>()) return;

  const uint32_t secs = ctx->doc["secs"] | static_cast<uint32_t>(0);
  if (secs == 0 || secs > 7u * 86400u) return;

  const char* linePath = ctx->doc["path"] | "";
  const char* lineTitle = ctx->doc["title"] | "";
  const uint16_t pages = static_cast<uint16_t>(std::clamp(ctx->doc["pages"] | 0, 0, 0xFFFF));
  const uint32_t words = std::min<uint32_t>(ctx->doc["words"] | static_cast<uint32_t>(0), 1000000u);
  const uint16_t toBp = static_cast<uint16_t>(std::clamp(ctx->doc["to"] | 0, 0, 10000));

  for (size_t i = 0; i < ctx->books->size(); ++i) {
    const auto& target = (*ctx->books)[i];
    bool matched = false;
    if (linePath[0] != '\0' && !target.path.empty() && target.path == linePath) {
      matched = true;
    } else if (lineTitle[0] != '\0' && matchesReadingStatsTitle(lineTitle, ctx->resolvedTitles[i])) {
      matched = true;
    }
    if (!matched) continue;

    auto& acc = ctx->accums[i];
    ++acc.sessions;
    acc.seconds = addSaturated(acc.seconds, secs);
    acc.pages = addSaturated(acc.pages, pages);
    if (words > 0) {
      acc.words = addSaturated(acc.words, words);
      acc.wordSeconds = addSaturated(acc.wordSeconds, secs);
    }
    if (toBp > acc.maxToBp) acc.maxToBp = toBp;
  }
}

}  // namespace

bool load(std::vector<ArchivedBookRecord>& out) {
  out.clear();
  if (!Storage.exists(ARCHIVE_PATH) && !Storage.exists((std::string(ARCHIVE_PATH) + ".bak").c_str())) {
    return true;
  }
  std::string raw;
  if (!Storage.readFileToString("ARCH", ARCHIVE_PATH, MAX_FILE_BYTES, raw)) {
    LOG_ERR("ARCH", "Failed reading %s", ARCHIVE_PATH);
    return false;
  }
  if (!parseJson(raw.data(), raw.size(), out, MAX_RECORDS)) {
    LOG_ERR("ARCH", "Failed parsing %s", ARCHIVE_PATH);
    return false;
  }
  return true;
}

bool save(const std::vector<ArchivedBookRecord>& records) {
  if (!Storage.ensureDirectoryExists("/.crosspoint")) {
    LOG_ERR("ARCH", "Failed to ensure /.crosspoint directory");
    return false;
  }
  JsonDocument doc;
  fillJsonDocument(records, doc);
  String content;
  const size_t approxSize = ArduinoJson::measureJson(doc);
  if (approxSize > 0 && !content.reserve(approxSize)) {
    LOG_ERR("ARCH", "OOM reserving %u bytes for archived stats", static_cast<unsigned>(approxSize));
    return false;
  }
  ArduinoJson::serializeJson(doc, content);
  doc.clear();
  if (!Storage.writeFile(ARCHIVE_PATH, content)) {
    LOG_ERR("ARCH", "Failed writing %s", ARCHIVE_PATH);
    return false;
  }
  return true;
}

bool archiveBooks(const std::vector<BookToArchive>& books, const readingstats::Summary* summary) {
  if (books.empty()) return true;

  std::vector<ArchivedBookRecord> records;
  load(records);

  // Single streaming pass over reading_sessions.jsonl to capture exact per-book stats
  // (including session count and books outside ReadingStats's top-5 summary slots).
  auto scan = makeUniqueNoThrow<SessionScanCtx>();
  const auto lineBuf = makeUniqueNoThrow<char[]>(readingstats::LINE_BUFFER_BYTES);
  if (scan && lineBuf && Storage.exists(readingSessionLog::LOG_PATH)) {
    scan->books = &books;
    scan->resolvedTitles.reserve(books.size());
    for (const auto& b : books) {
      std::string t = clampUtf8(trimAscii(b.title), MAX_TITLE_BYTES);
      if (t.empty()) t = fallbackTitleFromPath(b.path);
      scan->resolvedTitles.push_back(std::move(t));
    }
    scan->accums.resize(books.size());
    HalFile file = Storage.open(readingSessionLog::LOG_PATH);
    if (file) {
      readingstats::feedLines(&onSessionLine, scan.get(), &readHalFile, &file, lineBuf.get(),
                              readingstats::LINE_BUFFER_BYTES);
      file.close();
    }
    scan->doc.clear();
  }

  const int64_t nowEpoch = readingSessionLog::clockNow();
  for (size_t i = 0; i < books.size(); ++i) {
    const auto& b = books[i];
    ArchivedBookRecord rec = buildRecord(b.path, b.title, b.author, b.percent, summary, nowEpoch);
    if (scan && i < scan->accums.size()) {
      const auto& acc = scan->accums[i];
      if (acc.sessions > rec.sessions) rec.sessions = acc.sessions;
      if (acc.seconds > rec.totalSeconds) rec.totalSeconds = acc.seconds;
      if (acc.pages > rec.pagesRead) rec.pagesRead = acc.pages;
      if (acc.words > rec.wordsRead) rec.wordsRead = acc.words;
      const uint16_t wpm = computeWpm(acc.words, acc.wordSeconds);
      if (wpm > 0) rec.avgWpm = wpm;
      const uint8_t pct = bpToPercent(acc.maxToBp);
      if (pct > rec.percent) rec.percent = pct;
    }
    upsertRecord(records, rec, MAX_RECORDS);
  }
  scan.reset();

  return save(records);
}

bool archiveBook(const std::string& path, const std::string& title, const std::string& author, const uint8_t percent,
                 const readingstats::Summary* summary) {
  std::vector<BookToArchive> single;
  single.push_back({path, title, author, percent});
  return archiveBooks(single, summary);
}
#endif

}  // namespace archivedstats
