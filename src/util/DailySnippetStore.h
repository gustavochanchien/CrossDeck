#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace daily {

constexpr const char* QUOTES_DIR = "/quotes";
constexpr const char* DAILY_CONFIG_FILE = "/.crossink/daily_quotes.json";
constexpr const char* QUOTES_SEEDED_FILE = "/.crossink/.quotes_seeded";
constexpr size_t MAX_QUOTE_FILE_BYTES = 512 * 1024;

enum class RotationCadence : uint8_t {
  EverySleep = 0,
  Hourly = 1,
  Every6Hours = 2,
  Daily = 3,
  Weekly = 4,
};

struct QuoteSourceFile {
  std::string fileName;   // e.g. "Medical Terms.tsv"
  std::string label;      // e.g. "Medical Terms"
  uint32_t entryCount = 0;
  bool enabled = true;
};

struct FileCountCacheEntry {
  std::string fileName;
  uint32_t fileSize = 0;
  uint32_t mtime = 0;
  uint32_t entryCount = 0;
};

struct DailyConfig {
  RotationCadence cadence = RotationCadence::Daily;
  bool showOnSleepDashboard = true;
  std::vector<std::string> enabledFiles;  // empty + customized==false means all discovered files
  bool hasExplicitFileSelection = false;
  uint32_t cursor = 0;
  int64_t lastBucket = -1;
  uint32_t sleepRotationCount = 0;
  std::vector<FileCountCacheEntry> fileCounts;
};

struct DailySnippet {
  bool valid = false;
  std::string sourceLabel;  // e.g. "Medical Terms"
  std::string sourceFile;   // e.g. "Medical Terms.tsv"
  std::string title;        // Word / Term (empty for plain quotes)
  std::string body;         // Definition or quote text
  std::string attribution;  // Optional author / etymology
  uint32_t index = 0;
  uint32_t totalEntries = 0;
};

const char* cadenceLabel(RotationCadence cadence);
RotationCadence parseCadence(const std::string& raw);

// Parse one line from a .txt / .tsv / .csv / .jsonl quotes or dictionary file.
bool parseSnippetLine(const std::string& rawLine, bool isCsv, bool isJsonl, std::string& outTitle,
                      std::string& outBody, std::string& outAttribution);

// Ensure /quotes exists and seed default Quotes.txt, English Words.tsv, and Medical Terms.tsv once.
void ensureSeeded();

// Load & save user file selection and rotation cadence (/.crossink/daily_quotes.json).
bool loadConfig(DailyConfig& out);
bool saveConfig(const DailyConfig& cfg);

// Scan /quotes for supported .txt/.tsv/.csv/.jsonl files (with entry counts and enabled state).
bool listSourceFiles(std::vector<QuoteSourceFile>& out, const DailyConfig* cfgOverride = nullptr);

// Resolve the current quote/definition across enabled files in /quotes/, rotating automatically
// when the configured time bucket (or EverySleep trigger) advances.
bool resolveCurrentSnippet(bool isSleepTrigger, DailySnippet& out);

// Manually step forward/backward by `delta` entries and persist the new cursor.
bool stepSnippet(int delta, DailySnippet& out);

}  // namespace daily
