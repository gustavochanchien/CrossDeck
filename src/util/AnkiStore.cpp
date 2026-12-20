#include "AnkiStore.h"

#include "CompactSort.h"

#include <HalStorage.h>
#include <Logging.h>
#include <PersistableStore.h>

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <map>

#include "util/WeatherStore.h"

namespace anki {
namespace {

constexpr int32_t FALLBACK_EPOCH_DAY = 20429;  // 2025-12-07 fallback if RTC unset
constexpr size_t MAX_PROGRESS_CACHE_ENTRIES = 512;

void copyStr(char* dst, const size_t dstSize, const char* src) {
  if (!dst || dstSize == 0) return;
  if (!src) {
    dst[0] = '\0';
    return;
  }
  strncpy(dst, src, dstSize - 1);
  dst[dstSize - 1] = '\0';
}

uint32_t fnv1a32(const std::string& s) {
  uint32_t h = 2166136261u;
  for (unsigned char c : s) {
    h ^= c;
    h *= 16777619u;
  }
  return h;
}

uint64_t fnv1a64(const std::string& s) {
  uint64_t h = 14695981039346656037ULL;
  for (unsigned char c : s) {
    h ^= c;
    h *= 1099511628211ULL;
  }
  return h;
}

// Reads up to MAX_CARD_LINE_BYTES of one line (excluding \r and \n).
// If the line exceeds MAX_CARD_LINE_BYTES, sets outTruncated = true and stores the
// first overflow byte in outCarryByte without consuming the rest of the line.
bool readLineHead(HalFile& file, std::string& outLine, bool& outTruncated, int& outCarryByte) {
  outLine.clear();
  outTruncated = false;
  outCarryByte = -1;
  if (!file.available()) return false;
  while (file.available()) {
    const int c = file.read();
    if (c < 0) break;
    if (c == '\n') break;
    if (c == '\r') continue;
    if (outLine.size() < MAX_CARD_LINE_BYTES) {
      outLine.push_back(static_cast<char>(c));
    } else {
      outTruncated = true;
      outCarryByte = c;
      break;
    }
  }
  return true;
}

void skipRestOfLine(HalFile& file) {
  while (file.available()) {
    const int c = file.read();
    if (c < 0 || c == '\n') break;
  }
}

bool streamRestOfLine(HalFile& in, HalFile& out, const int carryByte) {
  uint8_t buf[256];
  size_t n = 0;
  if (carryByte >= 0 && carryByte != '\r' && carryByte != '\n') {
    buf[n++] = static_cast<uint8_t>(carryByte);
  }
  while (in.available()) {
    const int c = in.read();
    if (c < 0 || c == '\n') break;
    if (c == '\r') continue;
    buf[n++] = static_cast<uint8_t>(c);
    if (n == sizeof(buf)) {
      if (out.write(buf, n) != n) return false;
      n = 0;
    }
  }
  if (n > 0 && out.write(buf, n) != n) return false;
  return out.write('\n') == 1;
}

bool readLine(HalFile& file, std::string& outLine, bool* outTruncated = nullptr) {
  bool truncated = false;
  int carry = -1;
  if (!readLineHead(file, outLine, truncated, carry)) {
    if (outTruncated) *outTruncated = false;
    return false;
  }
  if (truncated) {
    skipRestOfLine(file);
  }
  if (outTruncated) *outTruncated = truncated;
  return true;
}

bool hasOversizedLine(const std::string& body) {
  size_t lineLen = 0;
  for (char ch : body) {
    if (ch == '\n') {
      lineLen = 0;
    } else if (ch != '\r') {
      if (++lineLen > MAX_CARD_LINE_BYTES) return true;
    }
  }
  return false;
}

bool fileHasOversizedLine(const std::string& path) {
  HalFile file;
  if (!Storage.openFileForRead("ANKI", path, file)) return true;
  size_t lineLen = 0;
  uint8_t buf[256];
  while (file.available()) {
    const int n = file.read(buf, sizeof(buf));
    if (n <= 0) break;
    for (int i = 0; i < n; ++i) {
      const uint8_t b = buf[i];
      if (b == '\n') {
        lineLen = 0;
      } else if (b != '\r') {
        if (++lineLen > MAX_CARD_LINE_BYTES) {
          file.close();
          return true;
        }
      }
    }
  }
  file.close();
  return false;
}

bool parseCardLine(const std::string& line, Card& out) {
  if (line.empty() || line[0] != '{') return false;
  JsonDocument doc;
  if (!PersistableStoreBase::parseJson(doc, line.c_str(), line.size())) return false;
  out.id = doc["id"] | 0u;
  out.ankiCardId = doc["cid"] | 0LL;
  out.front = doc["f"] | "";
  out.back = doc["b"] | "";
  out.dueDay = doc["due"] | 0;
  out.interval = doc["ivl"] | 0u;
  out.ease = doc["ease"] | 250u;
  if (out.ease < 130) out.ease = 130;
  if (out.ease > 350) out.ease = 350;
  out.reps = doc["reps"] | 0u;
  out.lapses = doc["lapses"] | 0u;
  return !out.front.empty();
}

std::string serializeCardLine(const Card& c) {
  JsonDocument doc;
  doc["id"] = c.id;
  if (c.ankiCardId != 0) doc["cid"] = c.ankiCardId;
  doc["f"] = c.front;
  doc["b"] = c.back;
  doc["due"] = c.dueDay;
  doc["ivl"] = c.interval;
  doc["ease"] = c.ease;
  doc["reps"] = c.reps;
  doc["lapses"] = c.lapses;
  std::string out;
  PersistableStoreBase::stringifyJson(doc, out);
  return out;
}

void rollOverStatsIfNewDay(Stats& stats) {
  char today[11] = {0};
  if (!weather::currentLocalDateYmd(today)) return;
  if (stats.lastStudyDay[0] == '\0') return;
  if (strcmp(stats.lastStudyDay, today) == 0) return;

  stats.doneToday = 0;
  const int32_t lastEd = weather::parseYmdToEpochDay(stats.lastStudyDay);
  const int32_t todayEd = weather::parseYmdToEpochDay(today);
  if (lastEd > 0 && todayEd > lastEd + 1) {
    stats.streakDays = 0;
  }
}

std::string trimAscii(const std::string& s) {
  size_t a = 0;
  while (a < s.size() && (s[a] == ' ' || s[a] == '\t' || s[a] == '\r' || s[a] == '\n')) a++;
  size_t b = s.size();
  while (b > a && (s[b - 1] == ' ' || s[b - 1] == '\t' || s[b - 1] == '\r' || s[b - 1] == '\n')) b--;
  return s.substr(a, b - a);
}

std::string unescapeNewlines(const std::string& s) {
  if (s.find("\\n") == std::string::npos) return s;
  std::string out;
  out.reserve(s.size());
  for (size_t i = 0; i < s.size(); ++i) {
    if (s[i] == '\\' && i + 1 < s.size() && s[i + 1] == 'n') {
      out.push_back('\n');
      ++i;
    } else {
      out.push_back(s[i]);
    }
  }
  return out;
}

std::string toLowerAscii(std::string s) {
  for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  return s;
}

bool isHeaderRow(const std::string& f, const std::string& b) {
  const std::string lf = toLowerAscii(trimAscii(f));
  const std::string lb = toLowerAscii(trimAscii(b));
  const bool frontHdr = (lf == "front" || lf == "question" || lf == "term" || lf == "hanzi" || lf == "character" ||
                         lf == "word" || lf == "chinese");
  const bool backHdr = (lb == "back" || lb == "answer" || lb == "definition" || lb == "pinyin" || lb == "meaning" ||
                        lb == "english" || lb == "translation" || lb.rfind("pinyin\n", 0) == 0);
  return frontHdr && backHdr;
}

bool hasFlashcardExt(const std::string& lowerName, std::string& outExt) {
  const size_t dot = lowerName.find_last_of('.');
  if (dot == std::string::npos) return false;
  outExt = lowerName.substr(dot);
  return outExt == ".tsv" || outExt == ".csv" || outExt == ".txt" || outExt == ".jsonl";
}

std::string prettifyDeckNameFromFilename(const std::string& fileName) {
  const size_t dot = fileName.find_last_of('.');
  std::string stem = (dot == std::string::npos) ? fileName : fileName.substr(0, dot);
  for (char& c : stem) {
    if (c == '_' || c == '-') c = ' ';
  }
  stem = trimAscii(stem);
  return stem.empty() ? "Flashcards" : stem;
}

constexpr const char* DEFAULT_BEGINNER_CHINESE_FILENAME = "Beginner Chinese.tsv";

constexpr const char* DEFAULT_BEGINNER_CHINESE_TSV =
    "# CrossDeck Flashcards (/flashcards) — Edit or add your own .tsv, .csv, .txt, or .jsonl files!\n"
    "# Format: Front<TAB>Pinyin<TAB>Meaning (extra columns join onto the card back)\n"
    "Front\tPinyin\tMeaning\n"
    "一\tyī\tOne\\nA single horizontal stroke\n"
    "二\tèr\tTwo\\nTwo horizontal strokes\n"
    "三\tsān\tThree\\nThree horizontal strokes\n"
    "人\trén\tPerson / People\\nShaped like a walking figure\n"
    "大\tdà\tBig / Large\\nPerson stretching both arms wide\n"
    "小\txiǎo\tSmall / Little\\nTiny pieces split to the sides\n"
    "口\tkǒu\tMouth / Opening\\nA square open mouth\n"
    "目\tmù\tEye\\nAn eye standing upright\n"
    "手\tshǒu\tHand\\nOutstretched fingers and palm\n"
    "心\txīn\tHeart / Mind\\nCore radical for feelings\n"
    "日\trì\tSun / Day\\nSun with a bar across the middle\n"
    "月\tyuè\tMoon / Month\\nCrescent moon shape\n"
    "明\tmíng\tBright / Clear\\nSun + Moon together\n"
    "山\tshān\tMountain\\nThree rising mountain peaks\n"
    "水\tshuǐ\tWater\\nFlowing stream with droplets\n"
    "火\thuǒ\tFire\\nRising flames and sparks\n"
    "木\tmù\tTree / Wood\\nTrunk, branches, and roots\n"
    "天\ttiān\tSky / Day / Heaven\\nLine above Big = the sky\n"
    "我\twǒ\tI / Me\n"
    "你\tnǐ\tYou\n"
    "他\ttā\tHe / Him\n"
    "好\thǎo\tGood / Well\\nRadical: woman + child\n"
    "是\tshì\tTo be (am / is / are)\n"
    "不\tbù\tNo / Not\n"
    "爱\tài\tLove\n"
    "书\tshū\tBook\n"
    "茶\tchá\tTea\n"
    "吃\tchī\tTo eat\n"
    "喝\thē\tTo drink\n"
    "学\txué\tTo learn / Study\n"
    "你好\tnǐ hǎo\tHello / Hi\\nLiterally: \"you good\"\n"
    "谢谢\txièxie\tThank you\n"
    "再见\tzàijiàn\tGoodbye\\nLiterally: \"again see\"\n"
    "中国\tZhōngguó\tChina\\nLiterally: \"Middle Kingdom\"\n"
    "学习\txuéxí\tTo study / Practice\n";

struct SdImportRecord {
  std::string deckId;
  uint32_t size = 0;
  bool deleted = false;
};

void loadSdImports(std::map<std::string, SdImportRecord>& out) {
  out.clear();
  std::string raw;
  if (!Storage.readFileToString("ANKI", SD_IMPORTS_FILE, 8192, raw) || raw.empty()) return;
  JsonDocument doc;
  if (!PersistableStoreBase::parseJson(doc, raw.c_str(), raw.size()) || !doc.is<JsonObject>()) return;
  for (JsonPairConst kv : doc.as<JsonObjectConst>()) {
    if (!kv.value().is<JsonObjectConst>()) continue;
    SdImportRecord rec;
    rec.deckId = kv.value()["id"] | "";
    rec.size = kv.value()["size"] | 0u;
    rec.deleted = kv.value()["deleted"] | false;
    if (!rec.deckId.empty()) {
      out[kv.key().c_str()] = std::move(rec);
    }
  }
}

void saveSdImports(const std::map<std::string, SdImportRecord>& recs) {
  Storage.ensureDirectoryExists("/.crossink");
  Storage.ensureDirectoryExists(ANKI_DIR);
  JsonDocument doc;
  JsonObject root = doc.to<JsonObject>();
  for (const auto& kv : recs) {
    JsonObject obj = root[kv.first].to<JsonObject>();
    obj["id"] = kv.second.deckId;
    obj["size"] = kv.second.size;
    if (kv.second.deleted) obj["deleted"] = true;
  }
  String encoded;
  PersistableStoreBase::stringifyJson(doc, encoded);
  Storage.writeFile(SD_IMPORTS_FILE, encoded);
}

void recoverBackupIfNeeded(const std::string& path) {
  const std::string bak = path + ".bak";
  if (!Storage.exists(path.c_str()) && Storage.exists(bak.c_str())) {
    Storage.rename(bak.c_str(), path.c_str());
  }
}

struct CompactProgress {
  uint64_t frontHash = 0;
  int64_t ankiCardId = 0;
  int32_t dueDay = 0;
  uint16_t interval = 0;
  uint16_t ease = 250;
  uint16_t reps = 0;
  uint16_t lapses = 0;
};

void loadExistingProgressByFront(const std::string& deckId, std::vector<CompactProgress>& out) {
  out.clear();
  const std::string path = deckFilePath(deckId);
  recoverBackupIfNeeded(path);
  HalFile file;
  if (!Storage.openFileForRead("ANKI", path, file)) return;
  std::string line;
  Card c;
  bool truncated = false;
  while (out.size() < MAX_PROGRESS_CACHE_ENTRIES && readLine(file, line, &truncated)) {
    if (truncated || !parseCardLine(line, c)) continue;
    if (c.dueDay > 0 || c.reps > 0 || c.lapses > 0) {
      if (out.empty()) out.reserve(64);
      CompactProgress p;
      p.frontHash = fnv1a64(c.front);
      p.ankiCardId = c.ankiCardId;
      p.dueDay = c.dueDay;
      p.interval = c.interval;
      p.ease = c.ease;
      p.reps = c.reps;
      p.lapses = c.lapses;
      out.push_back(p);
    }
  }
  file.close();
  compact::sort(out.begin(), out.end(),
                [](const CompactProgress& a, const CompactProgress& b) { return a.frontHash < b.frontHash; });
}

const CompactProgress* findProgressByFront(const std::vector<CompactProgress>& entries, const std::string& front) {
  if (entries.empty()) return nullptr;
  const uint64_t h = fnv1a64(front);
  auto it = std::lower_bound(entries.begin(), entries.end(), h,
                             [](const CompactProgress& e, const uint64_t key) { return e.frontHash < key; });
  if (it != entries.end() && it->frontHash == h) {
    return &(*it);
  }
  return nullptr;
}

bool publishAtomicFile(const std::string& tmpPath, const std::string& dstPath) {
  if (!Storage.replaceFile(tmpPath.c_str(), dstPath.c_str())) {
    Storage.remove(tmpPath.c_str());
    return false;
  }
  return true;
}

bool importTextDeckFile(const std::string& srcPath, const std::string& deckId, const std::string& deckName,
                        const bool isCsv, const bool isJsonl) {
  HalFile in;
  if (!Storage.openFileForRead("ANKI", srcPath, in)) return false;

  std::vector<CompactProgress> prevProgress;
  loadExistingProgressByFront(deckId, prevProgress);

  Storage.ensureDirectoryExists("/.crossink");
  Storage.ensureDirectoryExists(ANKI_DIR);
  const std::string dstPath = deckFilePath(deckId);
  const std::string tmpPath = dstPath + ".tmp";
  HalFile out;
  if (!Storage.openFileForWrite("ANKI", tmpPath, out)) {
    in.close();
    return false;
  }

  std::string line;
  uint32_t nextId = 1;
  bool firstLine = true;
  bool checkedHeader = false;
  uint32_t cardCount = 0;

  while (readLine(in, line)) {
    if (firstLine) {
      firstLine = false;
      if (line.size() >= 3 && static_cast<unsigned char>(line[0]) == 0xEF &&
          static_cast<unsigned char>(line[1]) == 0xBB && static_cast<unsigned char>(line[2]) == 0xBF) {
        line.erase(0, 3);
      }
    }
    if (line.empty()) continue;

    Card card;
    if (isJsonl) {
      if (!parseCardLine(line, card)) continue;
      if (card.id == 0) card.id = nextId;
      nextId = std::max(nextId + 1, card.id + 1);
    } else {
      std::string front, back;
      if (!parseFlashcardRow(line, isCsv, front, back)) continue;
      if (!checkedHeader) {
        checkedHeader = true;
        if (isHeaderRow(front, back)) continue;
      }
      card.id = nextId++;
      card.front = std::move(front);
      card.back = std::move(back);
      if (const CompactProgress* prev = findProgressByFront(prevProgress, card.front)) {
        card.dueDay = prev->dueDay;
        card.interval = prev->interval;
        card.ease = prev->ease;
        card.reps = prev->reps;
        card.lapses = prev->lapses;
        card.ankiCardId = prev->ankiCardId;
      }
    }

    const std::string encoded = serializeCardLine(card);
    if (out.write(reinterpret_cast<const uint8_t*>(encoded.data()), encoded.size()) != encoded.size() ||
        out.write('\n') != 1) {
      in.close();
      out.close();
      Storage.remove(tmpPath.c_str());
      return false;
    }
    cardCount++;
  }

  in.close();
  out.flush();
  const bool closed = out.close();

  if (!closed || cardCount == 0) {
    Storage.remove(tmpPath.c_str());
    return false;
  }

  if (!publishAtomicFile(tmpPath, dstPath)) {
    return false;
  }
  return recountDeck(deckId, deckName, nullptr);
}

}  // namespace

std::string sanitizeDeckId(const std::string& raw) {
  const std::string trimmed = trimAscii(raw);
  if (trimmed.empty()) return "deck";

  bool hasNonAscii = false;
  std::string cleaned;
  cleaned.reserve(trimmed.size());
  for (char ch : trimmed) {
    const unsigned char c = static_cast<unsigned char>(ch);
    if (c >= 0x80) {
      hasNonAscii = true;
      if (!cleaned.empty() && cleaned.back() != '_') cleaned.push_back('_');
    } else if (std::isalnum(c) || c == '-') {
      cleaned.push_back(static_cast<char>(std::tolower(c)));
    } else {
      if (!cleaned.empty() && cleaned.back() != '_') cleaned.push_back('_');
    }
  }
  while (!cleaned.empty() && cleaned.back() == '_') cleaned.pop_back();

  const bool wasTruncated = cleaned.size() > 32;
  if (!hasNonAscii && !wasTruncated) {
    return cleaned.empty() ? "deck" : cleaned;
  }

  char hex[9];
  std::snprintf(hex, sizeof(hex), "%08lx", static_cast<unsigned long>(fnv1a32(trimmed)));
  std::string prefix = cleaned.substr(0, std::min<size_t>(cleaned.size(), 23));
  while (!prefix.empty() && prefix.back() == '_') prefix.pop_back();
  if (prefix.empty()) prefix = "deck";
  return prefix + "_" + hex;
}

std::string deckFilePath(const std::string& deckId) {
  return std::string(ANKI_DIR) + "/deck_" + sanitizeDeckId(deckId) + ".jsonl";
}

std::string deckPartFilePath(const std::string& deckId) {
  return deckFilePath(deckId) + ".part";
}

int32_t currentEpochDay() {
  char today[11] = {0};
  if (weather::currentLocalDateYmd(today)) {
    const int32_t ed = weather::parseYmdToEpochDay(today);
    if (ed > 0) return ed;
  }
  const time_t now = time(nullptr);
  if (now >= 1704067200) {
    return static_cast<int32_t>(now / 86400);
  }
  return FALLBACK_EPOCH_DAY;
}

Card computeNextSchedule(const Card& card, const Rating rating, const int32_t todayEpochDay) {
  Card next = card;
  if (next.ease < 130) next.ease = 250;

  switch (rating) {
    case Rating::Again:
      next.reps = 0;
      next.lapses = static_cast<uint16_t>(std::min<uint32_t>(65535, next.lapses + 1));
      next.interval = 0;
      next.dueDay = todayEpochDay;
      next.ease = static_cast<uint16_t>(std::max<int>(130, static_cast<int>(next.ease) - 20));
      break;

    case Rating::Hard:
      if (next.reps == 0) {
        next.interval = 1;
      } else {
        next.interval = static_cast<uint16_t>(std::max<uint32_t>(1, (static_cast<uint32_t>(next.interval) * 12u) / 10u));
      }
      next.reps = static_cast<uint16_t>(std::min<uint32_t>(65535, next.reps + 1));
      next.ease = static_cast<uint16_t>(std::max<int>(130, static_cast<int>(next.ease) - 15));
      next.dueDay = todayEpochDay + next.interval;
      break;

    case Rating::Good:
      if (next.reps == 0) {
        next.interval = 1;
      } else if (next.reps == 1) {
        next.interval = 6;
      } else {
        const uint32_t scaled = (static_cast<uint32_t>(next.interval) * next.ease + 50u) / 100u;
        next.interval = static_cast<uint16_t>(std::min<uint32_t>(3650, std::max<uint32_t>(next.interval + 1u, scaled)));
      }
      next.reps = static_cast<uint16_t>(std::min<uint32_t>(65535, next.reps + 1));
      next.dueDay = todayEpochDay + next.interval;
      break;

    case Rating::Easy:
      if (next.reps == 0) {
        next.interval = 4;
      } else {
        const uint32_t scaled = (static_cast<uint32_t>(next.interval) * next.ease * 13u + 500u) / 1000u;
        next.interval = static_cast<uint16_t>(std::min<uint32_t>(3650, std::max<uint32_t>(next.interval + 2u, scaled)));
      }
      next.reps = static_cast<uint16_t>(std::min<uint32_t>(65535, next.reps + 1));
      next.ease = static_cast<uint16_t>(std::min<int>(350, static_cast<int>(next.ease) + 15));
      next.dueDay = todayEpochDay + next.interval;
      break;
  }
  return next;
}

void formatInterval(const uint16_t days, char* buf, const size_t bufSize) {
  if (!buf || bufSize == 0) return;
  if (days == 0) {
    snprintf(buf, bufSize, "10m");
  } else if (days < 14) {
    snprintf(buf, bufSize, "%ud", static_cast<unsigned>(days));
  } else if (days < 60) {
    snprintf(buf, bufSize, "%uw", static_cast<unsigned>((days + 3) / 7));
  } else if (days < 365) {
    snprintf(buf, bufSize, "%umo", static_cast<unsigned>((days + 15) / 30));
  } else {
    snprintf(buf, bufSize, "%.1fy", static_cast<double>(days) / 365.0);
  }
}

std::string formatClozeText(const std::string& text, const bool reveal) {
  if (text.find("{{c") == std::string::npos) return text;
  std::string out;
  out.reserve(text.size());
  size_t pos = 0;
  while (pos < text.size()) {
    const size_t open = text.find("{{c", pos);
    if (open == std::string::npos) {
      out.append(text, pos, text.size() - pos);
      break;
    }
    out.append(text, pos, open - pos);
    const size_t firstSep = text.find("::", open + 3);
    const size_t close = text.find("}}", open + 3);
    if (firstSep == std::string::npos || close == std::string::npos || firstSep >= close) {
      out.append(text, open, 3);
      pos = open + 3;
      continue;
    }
    const size_t valStart = firstSep + 2;
    const size_t hintSep = text.find("::", valStart);
    if (reveal) {
      const size_t valEnd = (hintSep != std::string::npos && hintSep < close) ? hintSep : close;
      out.push_back('[');
      out.append(text, valStart, valEnd - valStart);
      out.push_back(']');
    } else {
      if (hintSep != std::string::npos && hintSep < close) {
        out.push_back('[');
        out.append(text, hintSep + 2, close - (hintSep + 2));
        out.push_back(']');
      } else {
        out.append("[...]");
      }
    }
    pos = close + 2;
  }
  return out;
}

bool loadDecks(std::vector<DeckInfo>& out) {
  out.clear();
  std::string raw;
  if (!Storage.readFileToString("ANKI", DECKS_INDEX_FILE, 16384, raw) || raw.empty()) {
    return false;
  }
  JsonDocument doc;
  if (!PersistableStoreBase::parseJson(doc, raw.c_str(), raw.size()) || !doc.is<JsonArray>()) {
    return false;
  }
  for (JsonObjectConst obj : doc.as<JsonArrayConst>()) {
    DeckInfo d;
    d.id = sanitizeDeckId(obj["id"] | "");
    d.name = obj["name"] | d.id.c_str();
    d.total = obj["total"] | 0u;
    d.due = obj["due"] | 0u;
    d.newCount = obj["newCount"] | 0u;
    if (!d.id.empty()) out.push_back(std::move(d));
  }
  return true;
}

bool decksFilePresent() {
  const std::string bak = std::string(DECKS_INDEX_FILE) + ".bak";
  return Storage.exists(DECKS_INDEX_FILE) || Storage.exists(bak.c_str());
}

bool loadDecksForMutation(std::vector<DeckInfo>& out) {
  if (loadDecks(out)) return true;
  if (!decksFilePresent()) {
    out.clear();
    return true;
  }
  return false;
}

bool saveDecks(const std::vector<DeckInfo>& decks) {
  Storage.ensureDirectoryExists("/.crossink");
  Storage.ensureDirectoryExists(ANKI_DIR);
  JsonDocument doc;
  JsonArray arr = doc.to<JsonArray>();
  for (const auto& d : decks) {
    JsonObject obj = arr.add<JsonObject>();
    obj["id"] = d.id;
    obj["name"] = d.name;
    obj["total"] = d.total;
    obj["due"] = d.due;
    obj["newCount"] = d.newCount;
  }
  if (doc.overflowed()) return false;
  const size_t expectedLen = PersistableStoreBase::measureJsonDoc(doc);
  String encoded;
  PersistableStoreBase::stringifyJson(doc, encoded);
  if (encoded.length() != expectedLen) return false;
  return Storage.writeFile(DECKS_INDEX_FILE, encoded);
}

bool loadStats(Stats& out) {
  out = Stats{};
  std::string raw;
  if (!Storage.readFileToString("ANKI", STATS_FILE, 2048, raw) || raw.empty()) {
    return false;
  }
  JsonDocument doc;
  if (!PersistableStoreBase::parseJson(doc, raw.c_str(), raw.size())) {
    return false;
  }
  out.doneToday = doc["doneToday"] | 0u;
  out.dailyGoal = doc["dailyGoal"] | DEFAULT_DAILY_GOAL;
  if (out.dailyGoal == 0) out.dailyGoal = DEFAULT_DAILY_GOAL;
  out.streakDays = doc["streakDays"] | 0u;
  copyStr(out.lastStudyDay, sizeof(out.lastStudyDay), doc["lastStudyDay"] | "");
  out.totalReviews = doc["totalReviews"] | 0u;
  out.activeDeckId = doc["activeDeckId"] | "";
  out.activeDeckName = doc["activeDeckName"] | "";
  rollOverStatsIfNewDay(out);
  return true;
}

bool saveStats(const Stats& stats) {
  Storage.ensureDirectoryExists("/.crossink");
  Storage.ensureDirectoryExists(ANKI_DIR);
  JsonDocument doc;
  doc["doneToday"] = stats.doneToday;
  doc["dailyGoal"] = stats.dailyGoal;
  doc["streakDays"] = stats.streakDays;
  doc["lastStudyDay"] = stats.lastStudyDay;
  doc["totalReviews"] = stats.totalReviews;
  doc["activeDeckId"] = stats.activeDeckId;
  doc["activeDeckName"] = stats.activeDeckName;
  if (doc.overflowed()) return false;
  const size_t expectedLen = PersistableStoreBase::measureJsonDoc(doc);
  String encoded;
  PersistableStoreBase::stringifyJson(doc, encoded);
  if (encoded.length() != expectedLen) return false;
  return Storage.writeFile(STATS_FILE, encoded);
}

Summary loadSummary() {
  Summary s;
  Stats st;
  if (loadStats(st)) {
    s.doneToday = st.doneToday;
    s.dailyGoal = st.dailyGoal;
    s.streakDays = st.streakDays;
    s.activeDeckName = st.activeDeckName;
  }
  std::vector<DeckInfo> decks;
  if (loadDecks(decks)) {
    s.deckCount = static_cast<uint16_t>(decks.size());
    for (const auto& d : decks) {
      s.totalCards = static_cast<uint16_t>(std::min<uint32_t>(65535, s.totalCards + d.total));
      s.totalDue = static_cast<uint16_t>(std::min<uint32_t>(65535, s.totalDue + d.due));
      s.totalNew = static_cast<uint16_t>(std::min<uint32_t>(65535, s.totalNew + d.newCount));
    }
    if (s.activeDeckName.empty() && !decks.empty()) {
      s.activeDeckName = decks[0].name;
    }
  }
  return s;
}

bool recountDeck(const std::string& rawId, const std::string& deckNameHint, DeckInfo* outInfo, size_t* outSkipped) {
  const std::string id = sanitizeDeckId(rawId);
  const std::string path = deckFilePath(id);
  recoverBackupIfNeeded(path);
  HalFile file;
  if (!Storage.openFileForRead("ANKI", path, file)) {
    return false;
  }

  const int32_t today = currentEpochDay();
  DeckInfo info;
  info.id = id;
  info.name = deckNameHint.empty() ? id : deckNameHint;

  std::string line;
  Card card;
  bool truncated = false;
  size_t skipped = 0;
  while (readLine(file, line, &truncated)) {
    if (!truncated && line.empty()) continue;
    if (truncated || !parseCardLine(line, card)) {
      skipped++;
      continue;
    }
    info.total++;
    if (card.dueDay == 0) {
      info.newCount++;
    } else if (card.dueDay <= today) {
      info.due++;
    }
  }
  file.close();

  std::vector<DeckInfo> decks;
  if (!loadDecksForMutation(decks)) {
    if (outInfo) *outInfo = info;
    return false;
  }
  bool found = false;
  for (auto& d : decks) {
    if (d.id == id) {
      if (!deckNameHint.empty()) d.name = deckNameHint;
      else info.name = d.name;
      d.total = info.total;
      d.due = info.due;
      d.newCount = info.newCount;
      found = true;
      break;
    }
  }
  if (!found) {
    decks.push_back(info);
  }
  const bool saved = saveDecks(decks);
  if (outInfo) *outInfo = info;
  if (outSkipped) *outSkipped = skipped;
  return saved;
}

ChunkUploadResult uploadDeckChunk(const std::string& rawId, const std::string& name, const std::string& body,
                                  const bool append, const bool finalize, DeckInfo* outInfo, size_t* outSkipped) {
  const std::string id = sanitizeDeckId(rawId.empty() ? name : rawId);
  const std::string deckName = name.empty() ? id : name;
  Storage.ensureDirectoryExists("/.crossink");
  Storage.ensureDirectoryExists(ANKI_DIR);

  const std::string finalPath = deckFilePath(id);
  const std::string partPath = deckPartFilePath(id);

  if (hasOversizedLine(body)) {
    if (append) Storage.remove(partPath.c_str());
    return ChunkUploadResult::LineTooLong;
  }

  if (!append) {
    if (body.size() > MAX_ANKI_DECK_BYTES) {
      return ChunkUploadResult::DeckTooLarge;
    }
    HalFile out;
    if (!Storage.openFileForWrite("ANKI", partPath, out)) {
      return ChunkUploadResult::IoError;
    }
    const size_t written = out.write(reinterpret_cast<const uint8_t*>(body.data()), body.size());
    out.flush();
    const bool closed = out.close();
    if (written != body.size() || !closed) {
      Storage.remove(partPath.c_str());
      return ChunkUploadResult::IoError;
    }
  } else {
    if (!Storage.exists(partPath.c_str())) {
      return ChunkUploadResult::IoError;
    }
    HalFile f = Storage.open(partPath.c_str(), O_RDWR | O_APPEND);
    if (!f) {
      return ChunkUploadResult::IoError;
    }
    if (static_cast<size_t>(f.size()) + body.size() > MAX_ANKI_DECK_BYTES) {
      f.close();
      Storage.remove(partPath.c_str());
      return ChunkUploadResult::DeckTooLarge;
    }
    const size_t written = f.write(reinterpret_cast<const uint8_t*>(body.data()), body.size());
    f.flush();
    const bool closed = f.close();
    if (written != body.size() || !closed) {
      Storage.remove(partPath.c_str());
      return ChunkUploadResult::IoError;
    }
  }

  if (!finalize) {
    return ChunkUploadResult::Ok;
  }

  // Catch any line spanning across chunk boundaries that exceeds MAX_CARD_LINE_BYTES.
  if (fileHasOversizedLine(partPath)) {
    Storage.remove(partPath.c_str());
    return ChunkUploadResult::LineTooLong;
  }

  if (!publishAtomicFile(partPath, finalPath)) {
    return ChunkUploadResult::IoError;
  }
  return recountDeck(id, deckName, outInfo, outSkipped) ? ChunkUploadResult::Ok : ChunkUploadResult::IoError;
}

bool saveUploadedDeck(const std::string& rawId, const std::string& name, const std::string& jsonlBody,
                      DeckInfo* outInfo) {
  return uploadDeckChunk(rawId, name, jsonlBody, /*append=*/false, /*finalize=*/true, outInfo, nullptr) ==
         ChunkUploadResult::Ok;
}

bool deleteDeck(const std::string& rawId) {
  const std::string id = sanitizeDeckId(rawId);
  const std::string path = deckFilePath(id);
  const std::string partPath = deckPartFilePath(id);
  const std::string tmpPath = path + ".tmp";
  const std::string bakPath = path + ".bak";
  if (Storage.exists(path.c_str())) Storage.remove(path.c_str());
  if (Storage.exists(partPath.c_str())) Storage.remove(partPath.c_str());
  if (Storage.exists(tmpPath.c_str())) Storage.remove(tmpPath.c_str());
  if (Storage.exists(bakPath.c_str())) Storage.remove(bakPath.c_str());
  std::map<std::string, SdImportRecord> imports;
  loadSdImports(imports);
  bool touchedImports = false;
  for (auto& kv : imports) {
    if (kv.second.deckId == id) {
      kv.second.deleted = true;
      touchedImports = true;
    }
  }
  if (touchedImports) saveSdImports(imports);

  std::vector<DeckInfo> decks;
  if (!loadDecksForMutation(decks)) return false;
  decks.erase(std::remove_if(decks.begin(), decks.end(), [&](const DeckInfo& d) { return d.id == id; }), decks.end());
  return saveDecks(decks);
}

bool loadSessionQueue(const std::string& deckId, std::vector<Card>& outQueue, const size_t maxCards,
                      const uint16_t maxNew) {
  outQueue.clear();
  const std::string path = deckFilePath(deckId);
  recoverBackupIfNeeded(path);
  HalFile file;
  if (!Storage.openFileForRead("ANKI", path, file)) {
    return false;
  }

  const int32_t today = currentEpochDay();
  std::vector<Card> dueCards;
  std::vector<Card> newCards;
  dueCards.reserve(std::min<size_t>(maxCards, 32));
  newCards.reserve(std::min<size_t>(maxNew, 16));

  std::string line;
  Card card;
  while (readLine(file, line)) {
    if (!parseCardLine(line, card)) continue;
    if (card.dueDay > 0 && card.dueDay <= today) {
      if (dueCards.size() < maxCards) dueCards.push_back(card);
    } else if (card.dueDay == 0) {
      if (newCards.size() < maxNew && dueCards.size() + newCards.size() < maxCards) {
        newCards.push_back(card);
      }
    }
  }
  file.close();

  outQueue.reserve(std::min(maxCards, dueCards.size() + newCards.size()));
  for (auto& c : dueCards) {
    if (outQueue.size() >= maxCards) break;
    outQueue.push_back(std::move(c));
  }
  for (auto& c : newCards) {
    if (outQueue.size() >= maxCards) break;
    outQueue.push_back(std::move(c));
  }
  return true;
}

bool recordReviews(const std::string& rawId, const std::string& deckName, const std::vector<ReviewUpdate>& reviews) {
  if (reviews.empty()) return true;

  const std::string id = sanitizeDeckId(rawId);
  const std::string path = deckFilePath(id);
  const std::string tmpPath = path + ".tmp";
  recoverBackupIfNeeded(path);

  // Deduplicate card updates keeping the latest scheduled state per card id.
  struct PendingCard {
    uint32_t id = 0;
    const Card* card = nullptr;
    bool applied = false;
  };
  std::vector<PendingCard> pending;
  pending.reserve(reviews.size());
  for (const auto& rev : reviews) {
    bool merged = false;
    for (auto& p : pending) {
      if (p.id == rev.updatedCard.id) {
        p.card = &rev.updatedCard;
        merged = true;
        break;
      }
    }
    if (!merged) {
      pending.push_back(PendingCard{rev.updatedCard.id, &rev.updatedCard, false});
    }
  }

  HalFile in;
  if (!Storage.openFileForRead("ANKI", path, in)) {
    return false;
  }
  HalFile out;
  if (!Storage.openFileForWrite("ANKI", tmpPath, out)) {
    in.close();
    return false;
  }

  const int32_t today = currentEpochDay();
  DeckInfo info;
  info.id = id;
  info.name = deckName.empty() ? id : deckName;

  std::string line;
  Card cur;
  bool writeOk = true;
  bool truncated = false;
  int carryByte = -1;
  while (readLineHead(in, line, truncated, carryByte)) {
    if (truncated) {
      // Preserve over-long lines byte-for-byte instead of deleting them.
      if (out.write(reinterpret_cast<const uint8_t*>(line.data()), line.size()) != line.size() ||
          !streamRestOfLine(in, out, carryByte)) {
        writeOk = false;
        break;
      }
      continue;
    }
    if (line.empty()) continue;

    if (!parseCardLine(line, cur)) {
      // Preserve unparsable lines verbatim so rating another card never deletes them.
      if (out.write(reinterpret_cast<const uint8_t*>(line.data()), line.size()) != line.size() ||
          out.write('\n') != 1) {
        writeOk = false;
        break;
      }
      continue;
    }

    const Card* replacement = nullptr;
    for (auto& p : pending) {
      if (!p.applied && p.id == cur.id) {
        p.applied = true;
        replacement = p.card;
        break;
      }
    }

    const Card& counted = replacement ? *replacement : cur;
    info.total++;
    if (counted.dueDay == 0) {
      info.newCount++;
    } else if (counted.dueDay <= today) {
      info.due++;
    }

    if (replacement) {
      const std::string serialized = serializeCardLine(*replacement);
      if (out.write(reinterpret_cast<const uint8_t*>(serialized.data()), serialized.size()) != serialized.size() ||
          out.write('\n') != 1) {
        writeOk = false;
        break;
      }
    } else {
      // Untouched cards are copied verbatim to avoid unnecessary re-serialization.
      if (out.write(reinterpret_cast<const uint8_t*>(line.data()), line.size()) != line.size() ||
          out.write('\n') != 1) {
        writeOk = false;
        break;
      }
    }
  }
  in.close();
  out.flush();
  const bool closed = out.close();

  if (!writeOk || !closed || !publishAtomicFile(tmpPath, path)) {
    Storage.remove(tmpPath.c_str());
    return false;
  }

  // Update deck counts in decks.json (only if existing index loaded cleanly or did not exist)
  std::vector<DeckInfo> decks;
  if (loadDecksForMutation(decks)) {
    bool found = false;
    for (auto& d : decks) {
      if (d.id == id) {
        d.total = info.total;
        d.due = info.due;
        d.newCount = info.newCount;
        if (!deckName.empty()) d.name = deckName;
        found = true;
        break;
      }
    }
    if (!found) decks.push_back(info);
    saveDecks(decks);
  }

  // Append to reviews.jsonl for 2-way AnkiConnect sync
  {
    HalFile logFile = Storage.open(REVIEWS_LOG_FILE, O_RDWR | O_CREAT | O_APPEND);
    if (logFile) {
      const int64_t nowEpoch = static_cast<int64_t>(time(nullptr));
      char ymd[11] = {0};
      const bool hasYmd = weather::currentLocalDateYmd(ymd);
      for (const auto& r : reviews) {
        JsonDocument rev;
        rev["deck"] = id;
        rev["id"] = r.updatedCard.id;
        if (r.updatedCard.ankiCardId != 0) rev["cid"] = r.updatedCard.ankiCardId;
        rev["rating"] = static_cast<uint8_t>(r.rating);
        rev["epoch"] = nowEpoch;
        if (hasYmd) rev["day"] = ymd;
        rev["ivl"] = r.updatedCard.interval;
        std::string revLine;
        PersistableStoreBase::stringifyJson(rev, revLine);
        revLine.push_back('\n');
        logFile.write(reinterpret_cast<const uint8_t*>(revLine.data()), revLine.size());
      }
      logFile.close();
    }
  }

  // Update daily progress & streak in stats.json
  Stats stats;
  loadStats(stats);
  const uint16_t count = static_cast<uint16_t>(std::min<size_t>(reviews.size(), 65535u));
  char todayYmd[11] = {0};
  if (weather::currentLocalDateYmd(todayYmd)) {
    if (stats.lastStudyDay[0] == '\0') {
      stats.streakDays = 1;
      stats.doneToday = count;
    } else if (strcmp(stats.lastStudyDay, todayYmd) == 0) {
      stats.doneToday = static_cast<uint16_t>(std::min<uint32_t>(65535u, stats.doneToday + count));
      if (stats.streakDays == 0) stats.streakDays = 1;
    } else {
      const int32_t lastEd = weather::parseYmdToEpochDay(stats.lastStudyDay);
      const int32_t curEd = weather::parseYmdToEpochDay(todayYmd);
      stats.streakDays = (lastEd > 0 && curEd == lastEd + 1) ? static_cast<uint16_t>(stats.streakDays + 1) : 1;
      stats.doneToday = count;
    }
    copyStr(stats.lastStudyDay, sizeof(stats.lastStudyDay), todayYmd);
  } else {
    stats.doneToday = static_cast<uint16_t>(std::min<uint32_t>(65535u, stats.doneToday + count));
    if (stats.streakDays == 0) stats.streakDays = 1;
  }
  stats.totalReviews += count;
  stats.activeDeckId = id;
  stats.activeDeckName = info.name;
  saveStats(stats);

  return true;
}

bool recordReview(const std::string& rawId, const std::string& deckName, const Card& updatedCard, const Rating rating) {
  std::vector<ReviewUpdate> single;
  single.push_back(ReviewUpdate{updatedCard, rating});
  return recordReviews(rawId, deckName, single);
}

bool clearReviewsLog() {
  if (Storage.exists(REVIEWS_LOG_FILE)) {
    return Storage.remove(REVIEWS_LOG_FILE);
  }
  return true;
}

bool parseFlashcardRow(const std::string& rawLine, const bool isCsv, std::string& outFront, std::string& outBack) {
  outFront.clear();
  outBack.clear();
  const std::string trimmed = trimAscii(rawLine);
  if (trimmed.empty() || trimmed[0] == '#') return false;

  std::vector<std::string> fields;
  if (isCsv) {
    std::string cur;
    bool inQuotes = false;
    for (size_t i = 0; i < rawLine.size(); ++i) {
      const char c = rawLine[i];
      if (inQuotes) {
        if (c == '"') {
          if (i + 1 < rawLine.size() && rawLine[i + 1] == '"') {
            cur.push_back('"');
            ++i;
          } else {
            inQuotes = false;
          }
        } else {
          cur.push_back(c);
        }
      } else {
        if (c == '"' && cur.empty()) {
          inQuotes = true;
        } else if (c == ',') {
          fields.push_back(trimAscii(cur));
          cur.clear();
        } else {
          cur.push_back(c);
        }
      }
    }
    fields.push_back(trimAscii(cur));
  } else if (rawLine.find('\t') != std::string::npos) {
    size_t start = 0;
    while (start <= rawLine.size()) {
      const size_t tab = rawLine.find('\t', start);
      if (tab == std::string::npos) {
        fields.push_back(trimAscii(rawLine.substr(start)));
        break;
      }
      fields.push_back(trimAscii(rawLine.substr(start, tab - start)));
      start = tab + 1;
    }
  } else {
    // Plain .txt fallback delimiters: `::`, `|`, or `;`
    size_t sepPos = trimmed.find("::");
    size_t sepLen = 2;
    if (sepPos == std::string::npos) {
      sepPos = trimmed.find('|');
      sepLen = 1;
    }
    if (sepPos == std::string::npos) {
      sepPos = trimmed.find(';');
      sepLen = 1;
    }
    if (sepPos == std::string::npos) return false;
    fields.push_back(trimAscii(trimmed.substr(0, sepPos)));
    fields.push_back(trimAscii(trimmed.substr(sepPos + sepLen)));
  }

  if (fields.size() < 2) return false;
  outFront = unescapeNewlines(fields[0]);
  if (outFront.empty()) return false;

  for (size_t i = 1; i < fields.size(); ++i) {
    if (fields[i].empty()) continue;
    if (!outBack.empty()) outBack.push_back('\n');
    outBack += unescapeNewlines(fields[i]);
  }
  return !outBack.empty();
}

bool seedDefaultChineseFlashcards() {
  Storage.ensureDirectoryExists(FLASHCARDS_DIR);
  const std::string defaultPath = std::string(FLASHCARDS_DIR) + "/" + DEFAULT_BEGINNER_CHINESE_FILENAME;
  if (Storage.exists(defaultPath.c_str())) return false;
  return Storage.writeFile(defaultPath.c_str(), String(DEFAULT_BEGINNER_CHINESE_TSV));
}

bool syncFlashcardsFolder() {
  Storage.ensureDirectoryExists(FLASHCARDS_DIR);

  // First-run seeding: populate /flashcards/Beginner Chinese.tsv once so users can start studying right away.
  if (!Storage.exists(STARTER_SEEDED_FILE)) {
    bool hasAnyFlashcardFile = false;
    HalFile probeDir = Storage.open(FLASHCARDS_DIR, O_RDONLY);
    if (probeDir && probeDir.isDirectory()) {
      HalFile entry;
      while ((entry = probeDir.openNextFile())) {
        if (!entry.isDirectory()) {
          char nameBuf[128] = {0};
          entry.getName(nameBuf, sizeof(nameBuf));
          std::string ext;
          if (nameBuf[0] && nameBuf[0] != '.' && hasFlashcardExt(toLowerAscii(nameBuf), ext)) {
            hasAnyFlashcardFile = true;
            entry.close();
            break;
          }
        }
        entry.close();
      }
      probeDir.close();
    } else if (probeDir) {
      probeDir.close();
    }

    if (!hasAnyFlashcardFile) {
      seedDefaultChineseFlashcards();
    }
    Storage.ensureDirectoryExists("/.crossink");
    Storage.ensureDirectoryExists(ANKI_DIR);
    Storage.writeFile(STARTER_SEEDED_FILE, String("1"));
  }

  HalFile dir = Storage.open(FLASHCARDS_DIR, O_RDONLY);
  if (!dir || !dir.isDirectory()) {
    if (dir) dir.close();
    return false;
  }

  std::map<std::string, SdImportRecord> imports;
  loadSdImports(imports);
  bool importsDirty = false;
  bool anyDeckChanged = false;

  std::vector<DeckInfo> existingDecks;
  loadDecks(existingDecks);
  auto hasDeckId = [&](const std::string& id) {
    for (const auto& d : existingDecks) {
      if (d.id == id) return true;
    }
    return false;
  };

  HalFile entry;
  int scanned = 0;
  while (scanned < 64 && (entry = dir.openNextFile())) {
    if (entry.isDirectory()) {
      entry.close();
      continue;
    }
    char nameBuf[128] = {0};
    entry.getName(nameBuf, sizeof(nameBuf));
    const uint32_t fileSize = static_cast<uint32_t>(entry.size());
    entry.close();

    if (!nameBuf[0] || nameBuf[0] == '.') continue;
    const std::string fileName = nameBuf;
    std::string ext;
    if (!hasFlashcardExt(toLowerAscii(fileName), ext)) continue;
    if (fileSize == 0 || fileSize > 262144u) continue;
    scanned++;

    const std::string deckName = prettifyDeckNameFromFilename(fileName);
    const std::string deckId = sanitizeDeckId(deckName);

    auto it = imports.find(fileName);
    const bool alreadyImportedSameSize =
        (it != imports.end() && it->second.size == fileSize && it->second.deckId == deckId);
    if (alreadyImportedSameSize) {
      if (it->second.deleted) continue;
      if (hasDeckId(deckId) && Storage.exists(deckFilePath(deckId).c_str())) continue;
    }

    const std::string fullPath = std::string(FLASHCARDS_DIR) + "/" + fileName;
    const bool ok = importTextDeckFile(fullPath, deckId, deckName, ext == ".csv", ext == ".jsonl");
    if (ok) {
      SdImportRecord rec;
      rec.deckId = deckId;
      rec.size = fileSize;
      rec.deleted = false;
      imports[fileName] = std::move(rec);
      importsDirty = true;
      anyDeckChanged = true;
      LOG_INF("ANKI", "Synced SD flashcards '%s' -> deck '%s'", fileName.c_str(), deckId.c_str());
    }
  }
  dir.close();

  if (importsDirty) {
    saveSdImports(imports);
  }
  return anyDeckChanged;
}

}  // namespace anki
