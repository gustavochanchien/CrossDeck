#pragma once

#include <ArduinoJson.h>

#include <cstdint>
#include <string>
#include <vector>

namespace anki {

constexpr const char* ANKI_DIR = "/.crossink/anki";
constexpr const char* FLASHCARDS_DIR = "/flashcards";
constexpr const char* DECKS_INDEX_FILE = "/.crossink/anki/decks.json";
constexpr const char* STATS_FILE = "/.crossink/anki/stats.json";
constexpr const char* REVIEWS_LOG_FILE = "/.crossink/anki/reviews.jsonl";
constexpr const char* SD_IMPORTS_FILE = "/.crossink/anki/sd_imports.json";
constexpr const char* STARTER_SEEDED_FILE = "/.crossink/anki/.starter_seeded";
constexpr uint16_t DEFAULT_DAILY_GOAL = 20;
constexpr uint16_t DEFAULT_DAILY_NEW_LIMIT = 15;
constexpr size_t MAX_SESSION_CARDS = 30;
constexpr size_t MAX_CARD_LINE_BYTES = 4096;
constexpr size_t MAX_ANKI_DECK_BYTES = 524288;  // 512 KB

enum class Rating : uint8_t {
  Again = 1,
  Hard = 2,
  Good = 3,
  Easy = 4,
};

enum class ChunkUploadResult : uint8_t {
  Ok = 0,
  LineTooLong = 1,
  DeckTooLarge = 2,
  IoError = 3,
};

struct DeckInfo {
  std::string id;
  std::string name;
  uint16_t total = 0;
  uint16_t due = 0;
  uint16_t newCount = 0;
};

struct Card {
  uint32_t id = 0;
  int64_t ankiCardId = 0;
  std::string front;
  std::string back;
  int32_t dueDay = 0;      // 0 = new card, >0 = epoch day (days since 1970-01-01)
  uint16_t interval = 0;   // days
  uint16_t ease = 250;     // ease factor * 100 (250 = 2.50)
  uint16_t reps = 0;
  uint16_t lapses = 0;
};

struct Stats {
  uint16_t doneToday = 0;
  uint16_t dailyGoal = DEFAULT_DAILY_GOAL;
  uint16_t streakDays = 0;
  char lastStudyDay[11] = {0};  // "YYYY-MM-DD"
  uint32_t totalReviews = 0;
  std::string activeDeckId;
  std::string activeDeckName;
};

struct Summary {
  uint16_t deckCount = 0;
  uint16_t totalCards = 0;
  uint16_t totalDue = 0;
  uint16_t totalNew = 0;
  uint16_t doneToday = 0;
  uint16_t dailyGoal = DEFAULT_DAILY_GOAL;
  uint16_t streakDays = 0;
  std::string activeDeckName;
};

struct ReviewUpdate {
  Card updatedCard;
  Rating rating = Rating::Good;
};

// Sanitize a deck ID into safe filename chars [a-z0-9_-] (max 32 chars).
// Preserves short pure-ASCII slugs and appends a deterministic FNV-1a 32-bit
// hash suffix when non-ASCII characters or truncation would otherwise collide.
std::string sanitizeDeckId(const std::string& raw);
std::string deckFilePath(const std::string& deckId);
std::string deckPartFilePath(const std::string& deckId);

// Current epoch day (days since 1970-01-01) in local timezone, or fallback day if clock unset.
int32_t currentEpochDay();

// Compute SM-2 next scheduling state for a card without mutating it.
Card computeNextSchedule(const Card& card, Rating rating, int32_t todayEpochDay);

// Format an interval in days ("10m" for 0, "1d", "6d", "2w", "3mo", "1.2y").
void formatInterval(uint16_t days, char* buf, size_t bufSize);

// Format Anki cloze deletions ({{c1::answer}} or {{c1::answer::hint}}) for front or back display.
std::string formatClozeText(const std::string& text, bool reveal);

// Deck & stats operations
bool loadDecks(std::vector<DeckInfo>& out);
bool saveDecks(const std::vector<DeckInfo>& decks);
bool loadStats(Stats& out);
bool saveStats(const Stats& stats);
Summary loadSummary();

// Scan a deck JSONL file to refresh its exact total / due / new counts in decks.json.
// When outSkipped is non-null, reports the count of non-empty lines that could not be parsed.
bool recountDeck(const std::string& deckId, const std::string& deckNameHint, DeckInfo* outInfo = nullptr,
                 size_t* outSkipped = nullptr);

// Atomically stage and (when finalize==true) publish a single- or multi-chunk deck upload.
// Writes to deck_<id>.jsonl.part without modifying the live deck until finalize succeeds.
ChunkUploadResult uploadDeckChunk(const std::string& rawId, const std::string& name, const std::string& body,
                                  bool append, bool finalize, DeckInfo* outInfo = nullptr,
                                  size_t* outSkipped = nullptr);

// Save raw deck JSONL uploaded by Companion App / sync script, then update decks.json.
bool saveUploadedDeck(const std::string& rawId, const std::string& name, const std::string& jsonlBody,
                      DeckInfo* outInfo = nullptr);

// Delete a deck and its JSONL file.
bool deleteDeck(const std::string& rawId);

// Stream due + capped new cards from a deck for a study session.
bool loadSessionQueue(const std::string& deckId, std::vector<Card>& outQueue,
                      size_t maxCards = MAX_SESSION_CARDS, uint16_t maxNew = DEFAULT_DAILY_NEW_LIMIT);

// Persist one or more reviewed cards back to their deck JSONL in a single atomic rewrite,
// append reviews.jsonl, and update stats + decks.json. Never drops unparsed or over-long lines.
bool recordReviews(const std::string& deckId, const std::string& deckName, const std::vector<ReviewUpdate>& reviews);
bool recordReview(const std::string& deckId, const std::string& deckName, const Card& updatedCard, Rating rating);

// Parse one human-readable flashcard row (.tsv, .csv, or .txt) into front & back text.
// Supports 2+ columns (joining extra columns onto back with newlines), quoted CSV fields,
// escaped \n sequences, and fallback `::` / `|` delimiters for .txt files.
bool parseFlashcardRow(const std::string& rawLine, bool isCsv, std::string& outFront, std::string& outBack);

// Ensure /flashcards exists (seeding the default Beginner Chinese deck on first run) and
// auto-import any new or modified .tsv/.csv/.txt/.jsonl files into the Anki deck store
// while preserving existing SM-2 review schedules. Returns true if any deck changed.
bool syncFlashcardsFolder();

// Seed /flashcards/Beginner Chinese.tsv if missing (returns true on write).
bool seedDefaultChineseFlashcards();

// Clear reviews.jsonl after a successful 2-way AnkiConnect sync.
bool clearReviewsLog();

}  // namespace anki
