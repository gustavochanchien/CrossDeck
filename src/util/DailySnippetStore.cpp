#include "DailySnippetStore.h"

#include "CompactSort.h"

#include <ArduinoJson.h>
#include <HalStorage.h>
#include <Logging.h>
#include <PersistableStore.h>

#include <algorithm>
#include <cctype>
#include <ctime>

#include "util/WeatherStore.h"

namespace daily {
namespace {

std::string trimAscii(const std::string& s) {
  size_t a = 0;
  while (a < s.size() && (s[a] == ' ' || s[a] == '\t' || s[a] == '\r' || s[a] == '\n')) a++;
  size_t b = s.size();
  while (b > a && (s[b - 1] == ' ' || s[b - 1] == '\t' || s[b - 1] == '\r' || s[b - 1] == '\n')) b--;
  return s.substr(a, b - a);
}

std::string toLowerAscii(std::string s) {
  for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
  return s;
}

bool readLine(HalFile& file, std::string& outLine) {
  outLine.clear();
  if (!file.available()) return false;
  while (file.available()) {
    const int c = file.read();
    if (c < 0) break;
    if (c == '\n') break;
    if (c == '\r') continue;
    if (outLine.size() < 1024) {
      outLine.push_back(static_cast<char>(c));
    }
  }
  return true;
}

bool hasSupportedExt(const std::string& fileName, std::string& outExt) {
  const std::string low = toLowerAscii(fileName);
  const size_t dot = low.find_last_of('.');
  if (dot == std::string::npos) return false;
  outExt = low.substr(dot);
  return outExt == ".txt" || outExt == ".tsv" || outExt == ".csv" || outExt == ".jsonl";
}

std::string prettifyLabel(const std::string& fileName) {
  const size_t dot = fileName.find_last_of('.');
  std::string stem = (dot == std::string::npos) ? fileName : fileName.substr(0, dot);
  for (char& c : stem) {
    if (c == '_' || c == '-') c = ' ';
  }
  stem = trimAscii(stem);
  return stem.empty() ? "Quotes" : stem;
}

bool isHeaderPair(const std::string& a, const std::string& b) {
  const std::string la = toLowerAscii(trimAscii(a));
  const std::string lb = toLowerAscii(trimAscii(b));
  const bool kA = (la == "word" || la == "term" || la == "title" || la == "quote" || la == "front");
  const bool kB = (lb == "definition" || lb == "meaning" || lb == "body" || lb == "author" || lb == "back" ||
                   lb == "description");
  return kA && kB;
}

// Deterministic hash mix so rotation feels varied rather than rigidly alphabetical across files.
uint32_t mixIndex(uint32_t v, const uint32_t total) {
  if (total <= 1) return 0;
  v ^= v >> 16;
  v *= 0x7feb352du;
  v ^= v >> 15;
  v *= 0x846ca68bu;
  v ^= v >> 16;
  return v % total;
}

int64_t currentTimeBucket(const RotationCadence cadence) {
  const time_t now = std::time(nullptr);
  int64_t epoch = (now >= 1704067200) ? static_cast<int64_t>(now) : 0;
  char ymd[11] = {0};
  const int32_t localDay = weather::currentLocalDateYmd(ymd) ? weather::parseYmdToEpochDay(ymd) : -1;

  switch (cadence) {
    case RotationCadence::EverySleep:
      return -1;
    case RotationCadence::Hourly:
      return epoch > 0 ? (epoch / 3600) : (localDay > 0 ? localDay * 24 : 0);
    case RotationCadence::Every6Hours:
      return epoch > 0 ? (epoch / 21600) : (localDay > 0 ? localDay * 4 : 0);
    case RotationCadence::Weekly:
      if (localDay > 0) return localDay / 7;
      return epoch > 0 ? (epoch / (86400 * 7)) : 0;
    case RotationCadence::Daily:
    default:
      if (localDay > 0) return localDay;
      return epoch > 0 ? (epoch / 86400) : 0;
  }
}

constexpr const char* DEFAULT_QUOTES_TXT =
    "# CrossDeck Quotes (/quotes/Quotes.txt) — Add one quote per line (Quote -- Author)\n"
    "We suffer more often in imagination than in reality. -- Seneca\n"
    "The impediment to action advances action. What stands in the way becomes the way. -- Marcus Aurelius\n"
    "Simplicity is prerequisite for reliability. -- Edsger W. Dijkstra\n"
    "A room without books is like a body without a soul. -- Marcus Tullius Cicero\n"
    "Well begun is half done. -- Aristotle\n"
    "What we observe is not nature itself, but nature exposed to our method of questioning. -- Werner Heisenberg\n"
    "How we spend our days is, of course, how we spend our lives. -- Annie Dillard\n"
    "The secret of getting ahead is getting started. -- Mark Twain\n"
    "Make everything as simple as possible, but not simpler. -- Albert Einstein\n"
    "Not all those who wander are lost. -- J. R. R. Tolkien\n"
    "In the middle of difficulty lies opportunity. -- Albert Einstein\n"
    "Luck is what happens when preparation meets opportunity. -- Seneca\n"
    "Stay hungry, stay foolish. -- Stewart Brand\n"
    "It does not matter how slowly you go as long as you do not stop. -- Confucius\n"
    "Attention is the rarest and purest form of generosity. -- Simone Weil\n"
    "Knowledge speaks, but wisdom listens. -- Jimi Hendrix\n"
    "An investment in knowledge pays the best interest. -- Benjamin Franklin\n"
    "The best time to plant a tree was 20 years ago. The second best time is now. -- Proverb\n";

constexpr const char* DEFAULT_WORDS_TSV =
    "# CrossDeck English Vocabulary (/quotes/English Words.tsv)\n"
    "Word\tDefinition\n"
    "Sonder\tnoun — The realization that each random passerby is living a life as vivid and complex as your own.\n"
    "Petrichor\tnoun — The pleasant, earthy scent produced when rain falls on dry soil.\n"
    "Vellichor\tnoun — The strange wistfulness of used bookstores, filled with thousands of old books.\n"
    "Apricity\tnoun — The warmth of the sun in winter.\n"
    "Ephemeral\tadj. — Lasting for a very short time; fleeting.\n"
    "Ineffable\tadj. — Too great or extreme to be expressed or described in words.\n"
    "Serendipity\tnoun — The occurrence of finding valuable or agreeable things not sought for.\n"
    "Liminal\tadj. — Occupying a position at, or on both sides of, a boundary or threshold.\n"
    "Perspicacious\tadj. — Having a ready insight into and keen understanding of things.\n"
    "Equanimity\tnoun — Mental calmness, composure, and evenness of temper, especially in difficulty.\n"
    "Halcyon\tadj. — Denoting a period of time in the past that was idyllically happy and peaceful.\n"
    "Mellifluous\tadj. — Sweet or musical; pleasant to hear.\n"
    "Susurrus\tnoun — A soft whispering or rustling sound, like wind in leaves.\n"
    "Luminous\tadj. — Full of or shedding steady light; bright and shining in the dark.\n"
    "Ubiquitous\tadj. — Present, appearing, or found everywhere.\n"
    "Resilient\tadj. — Able to withstand or recover quickly from difficult conditions.\n";

constexpr const char* DEFAULT_MEDICAL_TSV =
    "# CrossDeck Medical Dictionary (/quotes/Medical Terms.tsv)\n"
    "Term\tDefinition\n"
    "Tachycardia\tAn abnormally rapid resting heart rate, typically above 100 beats per minute in adults.\n"
    "Bradycardia\tA slower than normal resting heart rate, usually below 60 beats per minute in adults.\n"
    "Homeostasis\tThe body's dynamic tendency to maintain internal stability across temperature, pH, and fluids.\n"
    "Dyspnea\tShortness of breath or the subjective sensation of labored, uncomfortable breathing.\n"
    "Syncope\tA brief, temporary loss of consciousness caused by a sudden drop in blood flow to the brain.\n"
    "Aphasia\tImpairment of language comprehension or expression following injury to language areas of the brain.\n"
    "Anosmia\tPartial or complete loss of the sense of smell.\n"
    "Edema\tSwelling caused by excess fluid trapped within the body's interstitial tissues.\n"
    "Hypoxia\tDeficiency in the amount of oxygen reaching bodily tissues.\n"
    "Ischemia\tInadequate blood supply to an organ or tissue, especially the heart muscle or brain.\n"
    "Cyanosis\tA bluish discoloration of skin or mucous membranes due to low oxygen saturation in blood.\n"
    "Ataxia\tLoss of full control and coordination of voluntary muscular movements.\n"
    "Paresthesia\tAn abnormal tingling, prickling, or pins-and-needles sensation on the skin.\n"
    "Diaphoresis\tExcessive, abnormal sweating unrelated to exercise or ambient heat.\n"
    "Auscultation\tListening to internal body sounds (heart, lungs, bowel), typically using a stethoscope.\n"
    "Prophylaxis\tAction or treatment taken proactively to prevent a disease or medical complication.\n";

uint32_t countEntriesInFile(const std::string& fullPath, const std::string& ext) {
  HalFile f;
  if (!Storage.openFileForRead("QTE", fullPath, f)) return 0;
  const bool isCsv = (ext == ".csv");
  const bool isJsonl = (ext == ".jsonl");
  std::string line, title, body, attr;
  uint32_t count = 0;
  bool firstLine = true;
  bool checkedHeader = false;
  while (readLine(f, line)) {
    if (firstLine) {
      firstLine = false;
      if (line.size() >= 3 && static_cast<unsigned char>(line[0]) == 0xEF &&
          static_cast<unsigned char>(line[1]) == 0xBB && static_cast<unsigned char>(line[2]) == 0xBF) {
        line.erase(0, 3);
      }
    }
    if (!parseSnippetLine(line, isCsv, isJsonl, title, body, attr)) continue;
    if (!checkedHeader && !isJsonl) {
      checkedHeader = true;
      if (isHeaderPair(title, body)) continue;
    }
    count++;
  }
  f.close();
  return count;
}

bool readNthEntryInFile(const std::string& fullPath, const std::string& ext, const uint32_t targetIdx,
                        std::string& outTitle, std::string& outBody, std::string& outAttr) {
  HalFile f;
  if (!Storage.openFileForRead("QTE", fullPath, f)) return false;
  const bool isCsv = (ext == ".csv");
  const bool isJsonl = (ext == ".jsonl");
  std::string line;
  uint32_t idx = 0;
  bool firstLine = true;
  bool checkedHeader = false;
  while (readLine(f, line)) {
    if (firstLine) {
      firstLine = false;
      if (line.size() >= 3 && static_cast<unsigned char>(line[0]) == 0xEF &&
          static_cast<unsigned char>(line[1]) == 0xBB && static_cast<unsigned char>(line[2]) == 0xBF) {
        line.erase(0, 3);
      }
    }
    if (!parseSnippetLine(line, isCsv, isJsonl, outTitle, outBody, outAttr)) continue;
    if (!checkedHeader && !isJsonl) {
      checkedHeader = true;
      if (isHeaderPair(outTitle, outBody)) continue;
    }
    if (idx == targetIdx) {
      f.close();
      return true;
    }
    idx++;
  }
  f.close();
  return false;
}

}  // namespace

const char* cadenceLabel(const RotationCadence cadence) {
  switch (cadence) {
    case RotationCadence::EverySleep:
      return "Every Sleep";
    case RotationCadence::Hourly:
      return "Hourly";
    case RotationCadence::Every6Hours:
      return "Every 6 Hours";
    case RotationCadence::Weekly:
      return "Weekly";
    case RotationCadence::Daily:
    default:
      return "Daily";
  }
}

RotationCadence parseCadence(const std::string& raw) {
  const std::string low = toLowerAscii(trimAscii(raw));
  if (low == "sleep" || low == "everysleep" || low == "every sleep" || low == "every_sleep") {
    return RotationCadence::EverySleep;
  }
  if (low == "hourly" || low == "hour" || low == "1h") return RotationCadence::Hourly;
  if (low == "6h" || low == "every6hours" || low == "every 6 hours" || low == "every_6_hours") {
    return RotationCadence::Every6Hours;
  }
  if (low == "weekly" || low == "week") return RotationCadence::Weekly;
  return RotationCadence::Daily;
}

bool parseSnippetLine(const std::string& rawLine, const bool isCsv, const bool isJsonl, std::string& outTitle,
                      std::string& outBody, std::string& outAttribution) {
  outTitle.clear();
  outBody.clear();
  outAttribution.clear();
  const std::string trimmed = trimAscii(rawLine);
  if (trimmed.empty() || trimmed[0] == '#') return false;

  if (isJsonl) {
    if (trimmed[0] != '{') return false;
    JsonDocument doc;
    if (!PersistableStoreBase::parseJson(doc, trimmed.c_str(), trimmed.size()) || !doc.is<JsonObject>()) {
      return false;
    }
    outTitle = doc["title"] | (doc["word"] | (doc["term"] | ""));
    outBody = doc["body"] | (doc["definition"] | (doc["quote"] | (doc["text"] | "")));
    outAttribution = doc["attribution"] | (doc["author"] | "");
    return !outBody.empty();
  }

  std::vector<std::string> cols;
  if (isCsv) {
    std::string cur;
    bool inQ = false;
    for (size_t i = 0; i < rawLine.size(); ++i) {
      const char c = rawLine[i];
      if (inQ) {
        if (c == '"') {
          if (i + 1 < rawLine.size() && rawLine[i + 1] == '"') {
            cur.push_back('"');
            ++i;
          } else {
            inQ = false;
          }
        } else {
          cur.push_back(c);
        }
      } else {
        if (c == '"' && cur.empty()) {
          inQ = true;
        } else if (c == ',') {
          cols.push_back(trimAscii(cur));
          cur.clear();
        } else {
          cur.push_back(c);
        }
      }
    }
    cols.push_back(trimAscii(cur));
  } else if (rawLine.find('\t') != std::string::npos) {
    size_t start = 0;
    while (start <= rawLine.size()) {
      const size_t tab = rawLine.find('\t', start);
      if (tab == std::string::npos) {
        cols.push_back(trimAscii(rawLine.substr(start)));
        break;
      }
      cols.push_back(trimAscii(rawLine.substr(start, tab - start)));
      start = tab + 1;
    }
  } else {
    // Plain .txt line: check ` :: ` or ` | ` for Term :: Definition, else ` -- ` or ` — ` for Quote -- Author
    size_t sep = trimmed.find("::");
    size_t sepLen = 2;
    if (sep == std::string::npos) {
      sep = trimmed.find('|');
      sepLen = 1;
    }
    if (sep != std::string::npos) {
      outTitle = trimAscii(trimmed.substr(0, sep));
      outBody = trimAscii(trimmed.substr(sep + sepLen));
      return !outBody.empty();
    }
    size_t dash = trimmed.rfind(" -- ");
    size_t dashLen = 4;
    if (dash == std::string::npos) {
      dash = trimmed.rfind(" \xE2\x80\x94 ");  // UTF-8 em-dash " — "
      dashLen = 5;
    }
    if (dash != std::string::npos && dash > 8) {
      outBody = trimAscii(trimmed.substr(0, dash));
      outAttribution = trimAscii(trimmed.substr(dash + dashLen));
    } else {
      outBody = trimmed;
    }
    return !outBody.empty();
  }

  if (cols.size() >= 3) {
    outTitle = cols[0];
    outBody = cols[1];
    outAttribution = cols[2];
    return !outBody.empty();
  }
  if (cols.size() == 2) {
    outTitle = cols[0];
    outBody = cols[1];
    return !outBody.empty();
  }
  if (cols.size() == 1 && !cols[0].empty()) {
    outBody = cols[0];
    return true;
  }
  return false;
}

void ensureSeeded() {
  Storage.ensureDirectoryExists(QUOTES_DIR);
  if (Storage.exists(QUOTES_SEEDED_FILE)) return;

  bool hasAny = false;
  HalFile dir = Storage.open(QUOTES_DIR, O_RDONLY);
  if (dir && dir.isDirectory()) {
    HalFile entry;
    while ((entry = dir.openNextFile())) {
      if (!entry.isDirectory()) {
        char nameBuf[128] = {0};
        entry.getName(nameBuf, sizeof(nameBuf));
        std::string ext;
        if (nameBuf[0] && nameBuf[0] != '.' && hasSupportedExt(nameBuf, ext)) {
          hasAny = true;
          entry.close();
          break;
        }
      }
      entry.close();
    }
    dir.close();
  } else if (dir) {
    dir.close();
  }

  if (!hasAny) {
    Storage.writeFile("/quotes/Quotes.txt", String(DEFAULT_QUOTES_TXT));
    Storage.writeFile("/quotes/English Words.tsv", String(DEFAULT_WORDS_TSV));
    Storage.writeFile("/quotes/Medical Terms.tsv", String(DEFAULT_MEDICAL_TSV));
  }
  Storage.ensureDirectoryExists("/.crossink");
  Storage.writeFile(QUOTES_SEEDED_FILE, String("1"));
}

bool loadConfig(DailyConfig& out) {
  out = DailyConfig{};
  std::string raw;
  if (!Storage.readFileToString("QTE", DAILY_CONFIG_FILE, 4096, raw) || raw.empty()) {
    return false;
  }
  JsonDocument doc;
  if (!PersistableStoreBase::parseJson(doc, raw.c_str(), raw.size()) || !doc.is<JsonObject>()) {
    return false;
  }
  if (doc["cadence"].is<const char*>()) {
    out.cadence = parseCadence(doc["cadence"].as<const char*>());
  } else if (!doc["cadence"].isNull()) {
    const int c = std::clamp(doc["cadence"].as<int>(), 0, 4);
    out.cadence = static_cast<RotationCadence>(c);
  }
  out.showOnSleepDashboard = doc["showOnSleep"] | true;
  out.hasExplicitFileSelection = doc["explicitFiles"] | false;
  out.cursor = doc["cursor"] | 0u;
  out.lastBucket = doc["lastBucket"] | -1LL;
  out.sleepRotationCount = doc["sleepCount"] | 0u;
  if (doc["enabledFiles"].is<JsonArrayConst>()) {
    for (JsonVariantConst v : doc["enabledFiles"].as<JsonArrayConst>()) {
      const char* s = v.as<const char*>();
      if (s && s[0]) out.enabledFiles.emplace_back(s);
    }
  }
  return true;
}

bool saveConfig(const DailyConfig& cfg) {
  Storage.ensureDirectoryExists("/.crossink");
  JsonDocument doc;
  doc["cadence"] = cadenceLabel(cfg.cadence);
  doc["showOnSleep"] = cfg.showOnSleepDashboard;
  doc["explicitFiles"] = cfg.hasExplicitFileSelection;
  doc["cursor"] = cfg.cursor;
  doc["lastBucket"] = cfg.lastBucket;
  doc["sleepCount"] = cfg.sleepRotationCount;
  JsonArray arr = doc["enabledFiles"].to<JsonArray>();
  for (const auto& f : cfg.enabledFiles) arr.add(f);
  if (doc.overflowed()) return false;
  const size_t expectedLen = PersistableStoreBase::measureJsonDoc(doc);
  if (expectedLen == 0 || expectedLen > 4096) return false;
  String encoded;
  PersistableStoreBase::stringifyJson(doc, encoded);
  if (encoded.length() != expectedLen) return false;
  return Storage.writeFile(DAILY_CONFIG_FILE, encoded);
}

bool listSourceFiles(std::vector<QuoteSourceFile>& out, const DailyConfig* cfgOverride) {
  out.clear();
  ensureSeeded();

  DailyConfig localCfg;
  const DailyConfig* cfg = cfgOverride;
  if (!cfg) {
    loadConfig(localCfg);
    cfg = &localCfg;
  }

  HalFile dir = Storage.open(QUOTES_DIR, O_RDONLY);
  if (!dir || !dir.isDirectory()) {
    if (dir) dir.close();
    return false;
  }

  HalFile entry;
  while (out.size() < 32 && (entry = dir.openNextFile())) {
    if (entry.isDirectory()) {
      entry.close();
      continue;
    }
    char nameBuf[128] = {0};
    entry.getName(nameBuf, sizeof(nameBuf));
    entry.close();
    if (!nameBuf[0] || nameBuf[0] == '.') continue;
    std::string ext;
    if (!hasSupportedExt(nameBuf, ext)) continue;

    QuoteSourceFile src;
    src.fileName = nameBuf;
    src.label = prettifyLabel(src.fileName);
    src.entryCount = countEntriesInFile(std::string(QUOTES_DIR) + "/" + src.fileName, ext);
    if (src.entryCount == 0) continue;

    if (!cfg->hasExplicitFileSelection) {
      src.enabled = true;
    } else {
      src.enabled = std::find(cfg->enabledFiles.begin(), cfg->enabledFiles.end(), src.fileName) !=
                    cfg->enabledFiles.end();
    }
    out.push_back(std::move(src));
  }
  dir.close();

  compact::sort(out.begin(), out.end(),
                [](const QuoteSourceFile& a, const QuoteSourceFile& b) { return a.label < b.label; });
  return true;
}

static bool pickByCursor(const std::vector<QuoteSourceFile>& files, const uint32_t cursor, DailySnippet& out) {
  out = DailySnippet{};
  uint32_t total = 0;
  for (const auto& f : files) {
    if (f.enabled) total += f.entryCount;
  }
  if (total == 0) return false;

  const uint32_t pickedGlobal = mixIndex(cursor, total);
  uint32_t offset = pickedGlobal;
  for (const auto& f : files) {
    if (!f.enabled) continue;
    if (offset < f.entryCount) {
      std::string ext;
      hasSupportedExt(f.fileName, ext);
      const std::string fullPath = std::string(QUOTES_DIR) + "/" + f.fileName;
      if (!readNthEntryInFile(fullPath, ext, offset, out.title, out.body, out.attribution)) {
        return false;
      }
      out.valid = true;
      out.sourceFile = f.fileName;
      out.sourceLabel = f.label;
      out.index = pickedGlobal;
      out.totalEntries = total;
      return true;
    }
    offset -= f.entryCount;
  }
  return false;
}

bool resolveCurrentSnippet(const bool isSleepTrigger, DailySnippet& out) {
  out = DailySnippet{};
  ensureSeeded();

  DailyConfig cfg;
  const std::string cfgBak = std::string(DAILY_CONFIG_FILE) + ".bak";
  const bool cfgPresent = Storage.exists(DAILY_CONFIG_FILE) || Storage.exists(cfgBak.c_str());
  const bool cfgLoaded = loadConfig(cfg);
  const bool canSaveCfg = cfgLoaded || !cfgPresent;

  std::vector<QuoteSourceFile> files;
  if (!listSourceFiles(files, &cfg) || files.empty()) return false;

  bool cfgDirty = false;
  if (cfg.cadence == RotationCadence::EverySleep) {
    if (isSleepTrigger) {
      cfg.sleepRotationCount++;
      cfg.cursor = cfg.sleepRotationCount;
      cfgDirty = true;
    }
  } else {
    const int64_t bucket = currentTimeBucket(cfg.cadence);
    if (cfg.lastBucket != bucket) {
      cfg.lastBucket = bucket;
      cfg.cursor = static_cast<uint32_t>(bucket >= 0 ? bucket : 0);
      cfgDirty = true;
    }
  }

  const bool ok = pickByCursor(files, cfg.cursor, out);
  if (cfgDirty && canSaveCfg) {
    saveConfig(cfg);
  }
  return ok;
}

bool stepSnippet(const int delta, DailySnippet& out) {
  out = DailySnippet{};
  ensureSeeded();
  DailyConfig cfg;
  const std::string cfgBak = std::string(DAILY_CONFIG_FILE) + ".bak";
  const bool cfgPresent = Storage.exists(DAILY_CONFIG_FILE) || Storage.exists(cfgBak.c_str());
  const bool cfgLoaded = loadConfig(cfg);
  const bool canSaveCfg = cfgLoaded || !cfgPresent;

  std::vector<QuoteSourceFile> files;
  if (!listSourceFiles(files, &cfg) || files.empty()) return false;

  cfg.cursor = static_cast<uint32_t>(static_cast<int64_t>(cfg.cursor) + delta);
  if (cfg.cadence != RotationCadence::EverySleep) {
    cfg.lastBucket = currentTimeBucket(cfg.cadence);
  }
  if (canSaveCfg) {
    saveConfig(cfg);
  }
  return pickByCursor(files, cfg.cursor, out);
}

}  // namespace daily
