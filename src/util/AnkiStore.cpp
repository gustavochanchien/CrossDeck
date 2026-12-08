#include "AnkiStore.h"

#include <HalStorage.h>
#include <Logging.h>

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <ctime>

#include "util/WeatherStore.h"

namespace anki {
namespace {

constexpr int32_t FALLBACK_EPOCH_DAY = 20429;  // 2025-12-07 fallback if RTC unset

void copyStr(char* dst, const size_t dstSize, const char* src) {
  if (!dst || dstSize == 0) return;
  if (!src) {
    dst[0] = '\0';
    return;
  }
  strncpy(dst, src, dstSize - 1);
  dst[dstSize - 1] = '\0';
}

bool readLine(HalFile& file, std::string& outLine) {
  outLine.clear();
  if (!file.available()) return false;
  char buf[128];
  while (file.available()) {
    const int c = file.read();
    if (c < 0) break;
    if (c == '\n') break;
    if (c == '\r') continue;
    if (outLine.size() < 1536) {
      outLine.push_back(static_cast<char>(c));
    }
  }
  (void)buf;
  return true;
}

bool parseCardLine(const std::string& line, Card& out) {
  if (line.empty() || line[0] != '{') return false;
  JsonDocument doc;
  if (deserializeJson(doc, line.c_str(), line.size())) return false;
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
  serializeJson(doc, out);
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

}  // namespace

std::string sanitizeDeckId(const std::string& raw) {
  std::string out;
  out.reserve(std::min<size_t>(raw.size(), 32));
  for (char ch : raw) {
    const unsigned char c = static_cast<unsigned char>(ch);
    if (std::isalnum(c)) {
      out.push_back(static_cast<char>(std::tolower(c)));
    } else if (c == '-' || c == '_' || c == ' ') {
      if (!out.empty() && out.back() != '_') out.push_back('_');
    }
    if (out.size() >= 32) break;
  }
  while (!out.empty() && out.back() == '_') out.pop_back();
  if (out.empty()) out = "deck";
  return out;
}

std::string deckFilePath(const std::string& deckId) {
  return std::string(ANKI_DIR) + "/deck_" + sanitizeDeckId(deckId) + ".jsonl";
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
  if (deserializeJson(doc, raw.c_str(), raw.size()) || !doc.is<JsonArray>()) {
    return false;
  }
  for (JsonObjectConst obj : doc.as<JsonArrayConst>()) {
    DeckInfo d;
    d.id = sanitizeDeckId(obj["id"] | "");
    d.name = obj["name"] | d.id;
    d.total = obj["total"] | 0u;
    d.due = obj["due"] | 0u;
    d.newCount = obj["newCount"] | 0u;
    if (!d.id.empty()) out.push_back(std::move(d));
  }
  return true;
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
  String encoded;
  serializeJson(doc, encoded);
  return Storage.writeFile(DECKS_INDEX_FILE, encoded);
}

bool loadStats(Stats& out) {
  out = Stats{};
  std::string raw;
  if (!Storage.readFileToString("ANKI", STATS_FILE, 2048, raw) || raw.empty()) {
    return false;
  }
  JsonDocument doc;
  if (deserializeJson(doc, raw.c_str(), raw.size())) {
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
  String encoded;
  serializeJson(doc, encoded);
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

bool recountDeck(const std::string& rawId, const std::string& deckNameHint, DeckInfo* outInfo) {
  const std::string id = sanitizeDeckId(rawId);
  const std::string path = deckFilePath(id);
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
  while (readLine(file, line)) {
    if (!parseCardLine(line, card)) continue;
    info.total++;
    if (card.dueDay == 0) {
      info.newCount++;
    } else if (card.dueDay <= today) {
      info.due++;
    }
  }
  file.close();

  std::vector<DeckInfo> decks;
  loadDecks(decks);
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
  return saved;
}

bool saveUploadedDeck(const std::string& rawId, const std::string& name, const std::string& jsonlBody,
                      DeckInfo* outInfo) {
  const std::string id = sanitizeDeckId(rawId.empty() ? name : rawId);
  Storage.ensureDirectoryExists("/.crossink");
  Storage.ensureDirectoryExists(ANKI_DIR);

  const std::string path = deckFilePath(id);
  const std::string tmpPath = path + ".tmp";
  HalFile out;
  if (!Storage.openFileForWrite("ANKI", tmpPath, out)) {
    return false;
  }
  const size_t written = out.write(reinterpret_cast<const uint8_t*>(jsonlBody.data()), jsonlBody.size());
  out.close();
  if (written != jsonlBody.size()) {
    Storage.remove(tmpPath.c_str());
    return false;
  }
  Storage.remove(path.c_str());
  if (!Storage.rename(tmpPath.c_str(), path.c_str())) {
    Storage.remove(tmpPath.c_str());
    return false;
  }
  return recountDeck(id, name.empty() ? id : name, outInfo);
}

bool deleteDeck(const std::string& rawId) {
  const std::string id = sanitizeDeckId(rawId);
  const std::string path = deckFilePath(id);
  if (Storage.exists(path.c_str())) {
    Storage.remove(path.c_str());
  }
  std::vector<DeckInfo> decks;
  loadDecks(decks);
  decks.erase(std::remove_if(decks.begin(), decks.end(), [&](const DeckInfo& d) { return d.id == id; }), decks.end());
  return saveDecks(decks);
}

bool loadSessionQueue(const std::string& deckId, std::vector<Card>& outQueue, const size_t maxCards,
                      const uint16_t maxNew) {
  outQueue.clear();
  const std::string path = deckFilePath(deckId);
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

bool recordReview(const std::string& rawId, const std::string& deckName, const Card& updatedCard, const Rating rating) {
  const std::string id = sanitizeDeckId(rawId);
  const std::string path = deckFilePath(id);
  const std::string tmpPath = path + ".tmp";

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
  bool replaced = false;
  while (readLine(in, line)) {
    if (line.empty()) continue;
    if (parseCardLine(line, cur)) {
      const Card& toWrite = (!replaced && cur.id == updatedCard.id) ? updatedCard : cur;
      if (!replaced && cur.id == updatedCard.id) replaced = true;

      info.total++;
      if (toWrite.dueDay == 0) {
        info.newCount++;
      } else if (toWrite.dueDay <= today) {
        info.due++;
      }

      const std::string serialized = serializeCardLine(toWrite);
      out.write(reinterpret_cast<const uint8_t*>(serialized.data()), serialized.size());
      out.write('\n');
    }
  }
  in.close();
  out.close();

  Storage.remove(path.c_str());
  if (!Storage.rename(tmpPath.c_str(), path.c_str())) {
    Storage.remove(tmpPath.c_str());
    return false;
  }

  // Update deck counts in decks.json
  std::vector<DeckInfo> decks;
  loadDecks(decks);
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

  // Append to reviews.jsonl for 2-way AnkiConnect sync
  {
    HalFile logFile = Storage.open(REVIEWS_LOG_FILE, O_RDWR | O_CREAT | O_APPEND);
    if (logFile) {
      JsonDocument rev;
      rev["deck"] = id;
      rev["id"] = updatedCard.id;
      if (updatedCard.ankiCardId != 0) rev["cid"] = updatedCard.ankiCardId;
      rev["rating"] = static_cast<uint8_t>(rating);
      rev["epoch"] = static_cast<int64_t>(time(nullptr));
      char ymd[11] = {0};
      if (weather::currentLocalDateYmd(ymd)) rev["day"] = ymd;
      rev["ivl"] = updatedCard.interval;
      std::string revLine;
      serializeJson(rev, revLine);
      revLine.push_back('\n');
      logFile.write(reinterpret_cast<const uint8_t*>(revLine.data()), revLine.size());
      logFile.close();
    }
  }

  // Update daily progress & streak in stats.json
  Stats stats;
  loadStats(stats);
  char todayYmd[11] = {0};
  if (weather::currentLocalDateYmd(todayYmd)) {
    if (stats.lastStudyDay[0] == '\0') {
      stats.streakDays = 1;
      stats.doneToday = 1;
    } else if (strcmp(stats.lastStudyDay, todayYmd) == 0) {
      stats.doneToday++;
      if (stats.streakDays == 0) stats.streakDays = 1;
    } else {
      const int32_t lastEd = weather::parseYmdToEpochDay(stats.lastStudyDay);
      const int32_t curEd = weather::parseYmdToEpochDay(todayYmd);
      stats.streakDays = (lastEd > 0 && curEd == lastEd + 1) ? static_cast<uint16_t>(stats.streakDays + 1) : 1;
      stats.doneToday = 1;
    }
    copyStr(stats.lastStudyDay, sizeof(stats.lastStudyDay), todayYmd);
  } else {
    stats.doneToday++;
    if (stats.streakDays == 0) stats.streakDays = 1;
  }
  stats.totalReviews++;
  stats.activeDeckId = id;
  stats.activeDeckName = info.name;
  saveStats(stats);

  return true;
}

bool clearReviewsLog() {
  if (Storage.exists(REVIEWS_LOG_FILE)) {
    return Storage.remove(REVIEWS_LOG_FILE);
  }
  return true;
}

}  // namespace anki
