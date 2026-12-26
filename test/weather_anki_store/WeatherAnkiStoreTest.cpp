#include <CrossPointSettings.h>
#include <GfxRenderer.h>
#include <HalClock.h>
#include <HalStorage.h>
#include <gtest/gtest.h>

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "network/StatusJson.h"
#include "util/AnkiStore.h"
#include "util/BeginnerHanziBitmaps.h"
#include "util/DailySnippetStore.h"
#include "util/QrWalletStore.h"
#include "util/TodoStore.h"
#include "util/WeatherStore.h"

namespace {

class WeatherAnkiStoreTest : public testing::Test {
 protected:
  void SetUp() override {
    fake_storage::clear();
    SETTINGS.clockUtcOffsetQ = 48;  // UTC+0
    SETTINGS.weatherEnabled = 1;    // Existing weather tests exercise the opted-in path
    halClock.available = true;
    halClock.year = 2026;
    halClock.month = 12;
    halClock.day = 7;
    halClock.hour = 15;
    halClock.minute = 0;
  }
};

std::string buildOpenMeteoPayload(const int startDay) {
  std::string times, codes, highs, lows, precips;
  for (int i = 0; i < 14; ++i) {
    char d[16];
    std::snprintf(d, sizeof(d), "\"2026-12-%02d\"", startDay + i);
    if (i > 0) {
      times += ",";
      codes += ",";
      highs += ",";
      lows += ",";
      precips += ",";
    }
    times += d;
    codes += std::to_string((i == 0) ? 2 : (i % 2 == 0 ? 61 : 0));
    highs += std::to_string(50 - i);
    lows += std::to_string(35 - i);
    precips += std::to_string(i * 10);  // includes >100 to verify clamping
  }
  return "{\"current\":{\"temperature_2m\":47.6,\"weather_code\":2},"
         "\"daily\":{\"time\":[" +
         times + "],\"weather_code\":[" + codes + "],\"temperature_2m_max\":[" + highs +
         "],\"temperature_2m_min\":[" + lows + "],\"precipitation_probability_max\":[" + precips + "]}}";
}

// ============================================================================
// WeatherStore Tests
// ============================================================================

TEST_F(WeatherAnkiStoreTest, Parses14DayOpenMeteoAndClampsPrecip) {
  weather::WeatherData data;
  std::strcpy(data.location, "New York");
  data.lat = 40.71;
  data.lon = -74.01;
  data.hasCoords = true;
  data.useCelsius = false;

  const std::string json = buildOpenMeteoPayload(7);
  ASSERT_TRUE(weather::parseOpenMeteoJson(json.c_str(), json.size(), "2026-12-07", 1796655600, data));
  EXPECT_EQ(data.dayCount, 14);
  EXPECT_TRUE(data.hasCurrent);
  EXPECT_EQ(data.currentTemp, 48);  // rounded 47.6 -> 48
  EXPECT_EQ(data.currentCode, 2);
  EXPECT_STREQ(data.fetchedDay, "2026-12-07");
  EXPECT_EQ(data.days[0].tempHi, 50);
  EXPECT_EQ(data.days[0].tempLo, 35);
  EXPECT_EQ(data.days[13].precipPct, 100);  // clamped from 130 -> 100
  EXPECT_STREQ(data.location, "New York");  // preserved
}

TEST_F(WeatherAnkiStoreTest, ResolvesLiveTodayOfflineCachedDaysAndExpiredPrompt) {
  weather::WeatherData data;
  std::strcpy(data.location, "Boston");
  data.lat = 42.36;
  data.lon = -71.06;
  data.hasCoords = true;
  const std::string json = buildOpenMeteoPayload(7);
  ASSERT_TRUE(weather::parseOpenMeteoJson(json.c_str(), json.size(), "2026-12-07", 1796655600, data));
  ASSERT_TRUE(weather::save(data));

  // Day 0 (fetched today) -> LiveToday + 3-day outlook
  halClock.day = 7;
  auto r0 = weather::resolveNow();
  EXPECT_EQ(r0.freshness, weather::Freshness::LiveToday);
  EXPECT_EQ(r0.displayTemp, 48);
  EXPECT_EQ(r0.tempHi, 50);
  EXPECT_EQ(r0.cacheAgeDays, 0);
  EXPECT_EQ(r0.outlookCount, 3);
  EXPECT_STREQ(r0.outlook[0].date, "2026-12-08");
  EXPECT_FALSE(weather::shouldAutoFetchToday(data));  // Max 1x/day guard!

  // Day 5 offline -> CachedDay (advances automatically to Dec 12!)
  halClock.day = 12;
  auto r5 = weather::resolveNow();
  EXPECT_EQ(r5.freshness, weather::Freshness::CachedDay);
  EXPECT_EQ(r5.displayTemp, 45);  // 50 - 5
  EXPECT_EQ(r5.tempLo, 30);       // 35 - 5
  EXPECT_EQ(r5.cacheAgeDays, 5);
  EXPECT_EQ(r5.outlookCount, 3);
  EXPECT_STREQ(r5.outlook[0].date, "2026-12-13");
  EXPECT_TRUE(weather::shouldAutoFetchToday(data));  // New calendar day allows 1 fetch

  // Day 15 (Dec 22, past Dec 20 end of 14-day table) -> Expired!
  halClock.day = 22;
  auto r15 = weather::resolveNow();
  EXPECT_EQ(r15.freshness, weather::Freshness::Expired);
}

TEST_F(WeatherAnkiStoreTest, LocalTimezoneRolloverAndWeekdayAndIcons) {
  // 2026-12-07 23:30 UTC + UTC+2 (offsetQ = 48 + 8 = 56) -> 2026-12-08 local!
  halClock.year = 2026;
  halClock.month = 12;
  halClock.day = 7;
  halClock.hour = 23;
  halClock.minute = 30;
  SETTINGS.clockUtcOffsetQ = 56;
  char ymd[11] = {0};
  ASSERT_TRUE(weather::currentLocalDateYmd(ymd));
  EXPECT_STREQ(ymd, "2026-12-08");

  // 2026-12-07 is Monday
  EXPECT_STREQ(weather::shortWeekdayFromYmd("2026-12-07"), "Mon");
  EXPECT_STREQ(weather::shortWeekdayFromYmd("2026-12-08"), "Tue");
  // Leap year check: 2024-02-29 is valid and 1 day after 2024-02-28
  EXPECT_EQ(weather::parseYmdToEpochDay("2024-02-29") - weather::parseYmdToEpochDay("2024-02-28"), 1);

  // Every weather icon category renders cleanly without crashing
  GfxRenderer renderer;
  for (uint8_t code : {uint8_t{0}, uint8_t{2}, uint8_t{3}, uint8_t{45}, uint8_t{61}, uint8_t{71}, uint8_t{95}}) {
    const int before = renderer.drawOps;
    weather::drawIcon(renderer, 10, 10, 44, code, false);
    EXPECT_GT(renderer.drawOps, before);
  }
}

TEST_F(WeatherAnkiStoreTest, ParsesIpGeolocationAndBootstrapsMissingCoords) {
  weather::WeatherData empty;
  EXPECT_TRUE(weather::shouldAutoFetchToday(empty));

  // Primary ip-api.com format (city + lat/lon + UTC offset seconds)
  const char* ipApiJson =
      "{\"status\":\"success\",\"regionName\":\"Virginia\",\"city\":\"Ashburn\",\"lat\":39.0438,\"lon\":-77.4874,"
      "\"offset\":-18000}";
  int32_t offsetSec = 0;
  ASSERT_TRUE(weather::parseIpGeoJson(ipApiJson, std::strlen(ipApiJson), empty, &offsetSec));
  EXPECT_TRUE(empty.hasCoords);
  EXPECT_STREQ(empty.location, "Ashburn");
  EXPECT_NEAR(empty.lat, 39.0438, 1e-4);
  EXPECT_NEAR(empty.lon, -77.4874, 1e-4);
  EXPECT_EQ(offsetSec, -18000);

  // Secondary geojs.io format (string latitude/longitude + region fallback)
  weather::WeatherData fallback;
  const char* geoJsJson = "{\"region\":\"Maryland\",\"latitude\":\"39.0840\",\"longitude\":\"-77.1528\"}";
  ASSERT_TRUE(weather::parseIpGeoJson(geoJsJson, std::strlen(geoJsJson), fallback));
  EXPECT_TRUE(fallback.hasCoords);
  EXPECT_STREQ(fallback.location, "Maryland");
  EXPECT_NEAR(fallback.lat, 39.0840, 1e-4);
  EXPECT_NEAR(fallback.lon, -77.1528, 1e-4);

  // Explicit error & invalid coordinate rejection
  weather::WeatherData bad;
  const char* failJson = "{\"status\":\"fail\",\"message\":\"reserved range\"}";
  EXPECT_FALSE(weather::parseIpGeoJson(failJson, std::strlen(failJson), bad));
  EXPECT_FALSE(bad.hasCoords);

  const char* zeroJson = "{\"status\":\"success\",\"city\":\"Null Island\",\"lat\":0,\"lon\":0}";
  EXPECT_FALSE(weather::parseIpGeoJson(zeroJson, std::strlen(zeroJson), bad));

  // Open-Meteo utc_offset_seconds extraction
  const std::string omJson =
      "{\"utc_offset_seconds\":-18000,\"current\":{\"temperature_2m\":52.4,\"weather_code\":1},"
      "\"daily\":{\"time\":[\"2026-12-07\"],\"weather_code\":[1],\"temperature_2m_max\":[55],"
      "\"temperature_2m_min\":[39],\"precipitation_probability_max\":[10]}}";
  int32_t omOffset = 0;
  ASSERT_TRUE(weather::parseOpenMeteoJson(omJson.c_str(), omJson.size(), "2026-12-07", 1796655600, fallback, &omOffset));
  EXPECT_EQ(omOffset, -18000);
}

// ============================================================================
// AnkiStore SM-2, Cloze & Disk Round-Trip Tests
// ============================================================================

TEST_F(WeatherAnkiStoreTest, SanitizesDeckIdsAndFormatsClozeCards) {
  EXPECT_EQ(anki::sanitizeDeckId("Spanish Core::Unit 1!"), "spanish_core_unit_1");
  EXPECT_EQ(anki::sanitizeDeckId("Japanese::Core 2k/6k!"), "japanese_core_2k_6k");
  EXPECT_EQ(anki::sanitizeDeckId("My-Deck"), "my-deck");
  EXPECT_EQ(anki::sanitizeDeckId("   "), "deck");

  EXPECT_EQ(anki::formatClozeText("Capital of Japan is {{c1::Tokyo}}.", false), "Capital of Japan is [...].");
  EXPECT_EQ(anki::formatClozeText("Capital of Japan is {{c1::Tokyo::city}}.", false),
            "Capital of Japan is [city].");
  EXPECT_EQ(anki::formatClozeText("Capital of Japan is {{c1::Tokyo::city}}.", true),
            "Capital of Japan is [Tokyo].");
}

TEST_F(WeatherAnkiStoreTest, Sm2SchedulingAndIntervalFormatting) {
  const int32_t today = 20794;
  anki::Card c;
  c.id = 1;
  c.ease = 250;

  // First Good -> 1d, Second Good -> 6d, Third Good -> 6 * 2.5 = 15d
  const anki::Card g1 = anki::computeNextSchedule(c, anki::Rating::Good, today);
  EXPECT_EQ(g1.interval, 1);
  EXPECT_EQ(g1.reps, 1);
  EXPECT_EQ(g1.dueDay, today + 1);

  const anki::Card g2 = anki::computeNextSchedule(g1, anki::Rating::Good, today + 1);
  EXPECT_EQ(g2.interval, 6);
  EXPECT_EQ(g2.reps, 2);

  const anki::Card g3 = anki::computeNextSchedule(g2, anki::Rating::Good, today + 7);
  EXPECT_EQ(g3.interval, 15);
  EXPECT_EQ(g3.reps, 3);

  // Easy on new card -> 4d and ease increases to 265
  const anki::Card e1 = anki::computeNextSchedule(c, anki::Rating::Easy, today);
  EXPECT_EQ(e1.interval, 4);
  EXPECT_EQ(e1.ease, 265);

  // Again resets reps=0, interval=0, increments lapses, drops ease by 20 (floored at 130)
  const anki::Card a1 = anki::computeNextSchedule(g3, anki::Rating::Again, today + 22);
  EXPECT_EQ(a1.reps, 0);
  EXPECT_EQ(a1.interval, 0);
  EXPECT_EQ(a1.lapses, 1);
  EXPECT_EQ(a1.ease, 230);

  // Interval formatting
  char buf[16];
  anki::formatInterval(0, buf, sizeof(buf));
  EXPECT_STREQ(buf, "10m");
  anki::formatInterval(6, buf, sizeof(buf));
  EXPECT_STREQ(buf, "6d");
  anki::formatInterval(14, buf, sizeof(buf));
  EXPECT_STREQ(buf, "2w");
  anki::formatInterval(90, buf, sizeof(buf));
  EXPECT_STREQ(buf, "3mo");
  anki::formatInterval(400, buf, sizeof(buf));
  EXPECT_STREQ(buf, "1.1y");
}

TEST_F(WeatherAnkiStoreTest, FullDeckUploadStudyReviewStreakAndCleanup) {
  const std::string jsonl =
      "{\"id\":1,\"cid\":55501,\"f\":\"Q1 {{c1::A1}}\",\"b\":\"Ans1\",\"due\":0,\"ivl\":0,\"ease\":250,\"reps\":0,\"lapses\":0}\n"
      "{\"id\":2,\"cid\":55502,\"f\":\"Q2\",\"b\":\"Ans2\",\"due\":0,\"ivl\":0,\"ease\":250,\"reps\":0,\"lapses\":0}\n";

  anki::DeckInfo info;
  ASSERT_TRUE(anki::saveUploadedDeck("spanish", "Spanish Basics", jsonl, &info));
  EXPECT_EQ(info.total, 2);
  EXPECT_EQ(info.newCount, 2);
  EXPECT_EQ(info.due, 0);

  std::vector<anki::Card> q;
  ASSERT_TRUE(anki::loadSessionQueue("spanish", q));
  ASSERT_EQ(q.size(), 2u);
  EXPECT_EQ(q[0].ankiCardId, 55501);

  // Study Card 1 -> Good (1 day) on Dec 7
  const int32_t day1 = anki::currentEpochDay();
  const anki::Card updated1 = anki::computeNextSchedule(q[0], anki::Rating::Good, day1);
  ASSERT_TRUE(anki::recordReview("spanish", "Spanish Basics", updated1, anki::Rating::Good));

  auto sum1 = anki::loadSummary();
  EXPECT_EQ(sum1.deckCount, 1);
  EXPECT_EQ(sum1.totalCards, 2);
  EXPECT_EQ(sum1.totalNew, 1);
  EXPECT_EQ(sum1.totalDue, 0);
  EXPECT_EQ(sum1.doneToday, 1);
  EXPECT_EQ(sum1.streakDays, 1);

  // Verify reviews.jsonl captured cid=55501 rating=3 for AnkiConnect sync
  std::string revLog;
  ASSERT_TRUE(Storage.readFileToString("TEST", anki::REVIEWS_LOG_FILE, 8192, revLog));
  EXPECT_NE(revLog.find("\"cid\":55501"), std::string::npos);
  EXPECT_NE(revLog.find("\"rating\":3"), std::string::npos);

  // Advance clock to next day (Dec 8): Card 1 is now due, studying Card 2 increments streak to 2!
  halClock.day = 8;
  ASSERT_TRUE(anki::recountDeck("spanish", "Spanish Basics", &info));
  EXPECT_EQ(info.due, 1);
  EXPECT_EQ(info.newCount, 1);

  const anki::Card updated2 = anki::computeNextSchedule(q[1], anki::Rating::Easy, anki::currentEpochDay());
  ASSERT_TRUE(anki::recordReview("spanish", "Spanish Basics", updated2, anki::Rating::Easy));
  auto sum2 = anki::loadSummary();
  EXPECT_EQ(sum2.doneToday, 1);   // rolled over for new day!
  EXPECT_EQ(sum2.streakDays, 2);  // consecutive-day streak incremented!

  // Clear review log + delete deck
  EXPECT_TRUE(anki::clearReviewsLog());
  EXPECT_FALSE(Storage.exists(anki::REVIEWS_LOG_FILE));
  EXPECT_TRUE(anki::deleteDeck("spanish"));
  EXPECT_EQ(anki::loadSummary().deckCount, 0);
}

TEST_F(WeatherAnkiStoreTest, ParsesTsvCsvAndTxtFlashcardRows) {
  std::string f, b;
  // 3-column TSV joins extra columns onto back + unescapes \n
  ASSERT_TRUE(anki::parseFlashcardRow("你好\tnǐ hǎo\tHello\\nLiterally: you good", false, f, b));
  EXPECT_EQ(f, "你好");
  EXPECT_EQ(b, "nǐ hǎo\nHello\nLiterally: you good");

  // CSV with quoted commas and escaped quotes
  ASSERT_TRUE(anki::parseFlashcardRow("\"Hello, world\",\"Hola, \"\"mundo\"\"\"", true, f, b));
  EXPECT_EQ(f, "Hello, world");
  EXPECT_EQ(b, "Hola, \"mundo\"");

  // Plain .txt fallback delimiters and comment skipping
  EXPECT_FALSE(anki::parseFlashcardRow("# comment line", false, f, b));
  ASSERT_TRUE(anki::parseFlashcardRow("E-Ink :: Electrophoretic display", false, f, b));
  EXPECT_EQ(f, "E-Ink");
  EXPECT_EQ(b, "Electrophoretic display");
  ASSERT_TRUE(anki::parseFlashcardRow("H2O | Water", false, f, b));
  EXPECT_EQ(f, "H2O");
  EXPECT_EQ(b, "Water");
}

TEST_F(WeatherAnkiStoreTest, SeedsDefaultBeginnerChineseAndSyncsSdFlashcardsFolder) {
  // First sync seeds /flashcards/Beginner Chinese.tsv and imports it into decks.json
  ASSERT_TRUE(anki::syncFlashcardsFolder());
  EXPECT_TRUE(Storage.exists("/flashcards/Beginner Chinese.tsv"));

  std::vector<anki::DeckInfo> decks;
  ASSERT_TRUE(anki::loadDecks(decks));
  ASSERT_EQ(decks.size(), 1u);
  EXPECT_EQ(decks[0].id, "beginner_chinese");
  EXPECT_EQ(decks[0].name, "Beginner Chinese");
  EXPECT_EQ(decks[0].total, 35);

  // Every single Hanzi in the starter Chinese deck MUST exist in BeginnerHanziBitmaps.h (zero tofu boxes!)
  std::vector<anki::Card> cards;
  ASSERT_TRUE(anki::loadSessionQueue("beginner_chinese", cards, 64, 64));
  ASSERT_EQ(cards.size(), 35u);
  for (const auto& c : cards) {
    size_t pos = 0;
    while (pos < c.front.size()) {
      const unsigned char c0 = static_cast<unsigned char>(c.front[pos]);
      uint32_t cp = 0;
      if (c0 < 0x80) {
        cp = c0;
        pos += 1;
      } else if ((c0 & 0xF0) == 0xE0 && pos + 2 < c.front.size()) {
        cp = ((c0 & 0x0Fu) << 12) | ((static_cast<unsigned char>(c.front[pos + 1]) & 0x3Fu) << 6) |
             (static_cast<unsigned char>(c.front[pos + 2]) & 0x3Fu);
        pos += 3;
      } else {
        pos += 1;
        continue;
      }
      if (cp >= 0x4E00 && cp <= 0x9FFF) {
        EXPECT_NE(anki::findBeginnerHanziBitmap(cp), nullptr)
            << "Missing built-in Hanzi bitmap for codepoint U+" << std::hex << cp;
      }
    }
  }

  // Second sync with no changes is a fast no-op
  EXPECT_FALSE(anki::syncFlashcardsFolder());

  // Review card 1 ("一"), then edit /flashcards/Beginner Chinese.tsv -> progress must be preserved!
  const anki::Card reviewed = anki::computeNextSchedule(cards[0], anki::Rating::Good, anki::currentEpochDay());
  ASSERT_TRUE(anki::recordReview("beginner_chinese", "Beginner Chinese", reviewed, anki::Rating::Good));

  std::string tsv;
  ASSERT_TRUE(Storage.readFileToString("TEST", "/flashcards/Beginner Chinese.tsv", 65536, tsv));
  tsv += "Bonus\tExtra card added by user\n";
  ASSERT_TRUE(Storage.writeFile("/flashcards/Beginner Chinese.tsv", String(tsv.c_str())));
  ASSERT_TRUE(anki::syncFlashcardsFolder());

  ASSERT_TRUE(anki::loadDecks(decks));
  EXPECT_EQ(decks[0].total, 36);
  EXPECT_EQ(decks[0].newCount, 35);  // Card 1 kept its reviewed SM-2 schedule!

  // Drop a custom CSV file into /flashcards/ -> auto-imported!
  ASSERT_TRUE(Storage.writeFile("/flashcards/Custom Vocab.csv",
                                String("Front,Back\n\"Bonjour, ami\",\"Hello, friend\"\nMerci,Thank you\n")));
  ASSERT_TRUE(anki::syncFlashcardsFolder());
  ASSERT_TRUE(anki::loadDecks(decks));
  ASSERT_EQ(decks.size(), 2u);
  const auto it = std::find_if(decks.begin(), decks.end(), [](const anki::DeckInfo& d) { return d.id == "custom_vocab"; });
  ASSERT_NE(it, decks.end());
  EXPECT_EQ(it->name, "Custom Vocab");
  EXPECT_EQ(it->total, 2);

  // Deleting an imported deck stays deleted until the SD file is edited
  ASSERT_TRUE(anki::deleteDeck("custom_vocab"));
  EXPECT_FALSE(anki::syncFlashcardsFolder());
  ASSERT_TRUE(anki::loadDecks(decks));
  EXPECT_EQ(decks.size(), 1u);
}

TEST_F(WeatherAnkiStoreTest, AutoFetchRespectsOptInSetting) {
  EXPECT_FALSE(weather::hasCachedFileOnDisk());
  weather::WeatherData empty;
  SETTINGS.weatherEnabled = 0;
  EXPECT_FALSE(weather::shouldAutoFetchToday(empty));

  weather::WeatherData stale;
  std::strcpy(stale.location, "Boston");
  stale.lat = 42.36;
  stale.lon = -71.06;
  stale.hasCoords = true;
  const std::string json = buildOpenMeteoPayload(7);
  ASSERT_TRUE(weather::parseOpenMeteoJson(json.c_str(), json.size(), "2026-12-07", 1796655600, stale));
  ASSERT_TRUE(weather::save(stale));
  EXPECT_TRUE(weather::hasCachedFileOnDisk());
  halClock.day = 12;  // Next calendar day
  EXPECT_FALSE(weather::shouldAutoFetchToday(stale));

  SETTINGS.weatherEnabled = 1;
  EXPECT_TRUE(weather::shouldAutoFetchToday(empty));
  EXPECT_TRUE(weather::shouldAutoFetchToday(stale));
}

TEST_F(WeatherAnkiStoreTest, ParsesWeatherAqiUvAndPollen) {
  weather::WeatherData data;
  data.hasCoords = true;
  const std::string forecastJson =
      "{\"current\":{\"temperature_2m\":68.0,\"weather_code\":1},"
      "\"daily\":{\"time\":[\"2026-12-07\",\"2026-12-08\"],\"weather_code\":[1,2],"
      "\"temperature_2m_max\":[72,69],\"temperature_2m_min\":[52,50],"
      "\"precipitation_probability_max\":[10,20],\"uv_index_max\":[6.4,4.2]}}";
  ASSERT_TRUE(weather::parseOpenMeteoJson(forecastJson.c_str(), forecastJson.size(), "2026-12-07", 1796655600, data));
  EXPECT_EQ(data.uvMax, 6);
  EXPECT_EQ(data.days[0].uvMax, 6);
  EXPECT_EQ(data.days[1].uvMax, 4);

  const std::string aqJson =
      "{\"current\":{\"us_aqi\":42,\"uv_index\":5.8,\"grass_pollen\":38.5,\"birch_pollen\":null,\"ragweed_pollen\":4.0}}";
  ASSERT_TRUE(weather::parseOpenMeteoAirQualityJson(aqJson.c_str(), aqJson.size(), data));
  EXPECT_EQ(data.aqi, 42);
  EXPECT_STREQ(weather::aqiCategoryLabel(data.aqi), "Good");
  EXPECT_EQ(data.pollenLevel, 2);  // 38.5 grains/m^3 -> Moderate
  EXPECT_STREQ(weather::pollenLevelLabel(data.pollenLevel), "Mod");

  // Save/load round-trip preserves AQI, UV, Pollen
  ASSERT_TRUE(weather::save(data));
  weather::WeatherData loaded;
  ASSERT_TRUE(weather::load(loaded));
  EXPECT_EQ(loaded.aqi, 42);
  EXPECT_EQ(loaded.uvMax, 6);
  EXPECT_EQ(loaded.pollenLevel, 2);
  const auto r = weather::resolveForData(loaded);
  EXPECT_EQ(r.freshness, weather::Freshness::LiveToday);
  EXPECT_EQ(r.aqi, 42);
  EXPECT_EQ(r.uvMax, 6);
  EXPECT_EQ(r.pollenLevel, 2);
}

TEST_F(WeatherAnkiStoreTest, DailyQuotesMultiFileSelectionAndCadence) {
  std::vector<daily::QuoteSourceFile> files;
  ASSERT_TRUE(daily::listSourceFiles(files));
  ASSERT_EQ(files.size(), 3u);  // English Words.tsv, Medical Terms.tsv, Quotes.txt
  EXPECT_TRUE(Storage.exists("/quotes/Quotes.txt"));
  EXPECT_TRUE(Storage.exists("/quotes/English Words.tsv"));
  EXPECT_TRUE(Storage.exists("/quotes/Medical Terms.tsv"));

  // Restrict to ONLY Medical Terms.tsv and set EverySleep cadence
  daily::DailyConfig cfg;
  cfg.cadence = daily::RotationCadence::EverySleep;
  cfg.hasExplicitFileSelection = true;
  cfg.enabledFiles = {"Medical Terms.tsv"};
  ASSERT_TRUE(daily::saveConfig(cfg));

  daily::DailySnippet s1, s2;
  ASSERT_TRUE(daily::resolveCurrentSnippet(true, s1));
  ASSERT_TRUE(daily::resolveCurrentSnippet(true, s2));
  EXPECT_EQ(s1.sourceFile, "Medical Terms.tsv");
  EXPECT_EQ(s2.sourceFile, "Medical Terms.tsv");
  EXPECT_FALSE(s1.title.empty());
  EXPECT_NE(s1.title, s2.title);  // EverySleep rotates on every sleep trigger!

  // Custom user CSV dropped into /quotes/ is discovered automatically
  ASSERT_TRUE(Storage.writeFile("/quotes/Custom Sayings.csv",
                                String("Title,Body\n\"Focus\",\"Ship small, iterate fast.\"\n")));
  ASSERT_TRUE(daily::listSourceFiles(files));
  EXPECT_EQ(files.size(), 4u);
}

TEST_F(WeatherAnkiStoreTest, DailyQuotesBufferedReadCachedCountsAndSizeCap) {
  std::vector<daily::QuoteSourceFile> files;
  fake_storage::resetReadCounters();

  // First scan uses buffered block reads (never single-byte file.read()) and caches counts in daily_quotes.json.
  ASSERT_TRUE(daily::listSourceFiles(files));
  ASSERT_EQ(files.size(), 3u);
  EXPECT_EQ(fake_storage::singleByteReadCalls, 0u);
  EXPECT_GT(fake_storage::blockReadCalls, 0u);
  EXPECT_EQ(fake_storage::openReadCalls, 3u);

  daily::DailyConfig loadedCfg;
  ASSERT_TRUE(daily::loadConfig(loadedCfg));
  ASSERT_EQ(loadedCfg.fileCounts.size(), 3u);

  // Second listSourceFiles() hits cached counts -> ZERO quote file opens/reads!
  fake_storage::resetReadCounters();
  ASSERT_TRUE(daily::listSourceFiles(files));
  ASSERT_EQ(files.size(), 3u);
  EXPECT_EQ(fake_storage::openReadCalls, 0u);
  EXPECT_EQ(fake_storage::blockReadCalls, 0u);
  EXPECT_EQ(fake_storage::singleByteReadCalls, 0u);

  // resolveCurrentSnippet() only opens the ONE selected file (not all 3) to read the chosen entry.
  fake_storage::resetReadCounters();
  daily::DailySnippet sn;
  ASSERT_TRUE(daily::resolveCurrentSnippet(true, sn));
  EXPECT_TRUE(sn.valid);
  EXPECT_EQ(fake_storage::openReadCalls, 1u);
  EXPECT_EQ(fake_storage::singleByteReadCalls, 0u);

  // Updating a file's mtime (same size) invalidates ONLY that file's cached count.
  fake_storage::mtimes["/quotes/Quotes.txt"] = 0x5A001234u;
  fake_storage::resetReadCounters();
  ASSERT_TRUE(daily::listSourceFiles(files));
  EXPECT_EQ(fake_storage::openReadCalls, 1u);

  // Updating a file's size invalidates ONLY that file and updates its entry count.
  const uint32_t oldQuotesCount = [&]() {
    for (const auto& f : files)
      if (f.fileName == "Quotes.txt") return f.entryCount;
    return 0u;
  }();
  fake_storage::files["/quotes/Quotes.txt"] += "Stay curious. -- CrossDeck\n";
  fake_storage::resetReadCounters();
  ASSERT_TRUE(daily::listSourceFiles(files));
  EXPECT_EQ(fake_storage::openReadCalls, 1u);
  uint32_t newQuotesCount = 0;
  for (const auto& f : files)
    if (f.fileName == "Quotes.txt") newQuotesCount = f.entryCount;
  EXPECT_EQ(newQuotesCount, oldQuotesCount + 1u);

  // Oversized file (> MAX_QUOTE_FILE_BYTES) is skipped without reading its contents.
  fake_storage::files["/quotes/Huge.txt"] = std::string(daily::MAX_QUOTE_FILE_BYTES + 128, 'A');
  fake_storage::resetReadCounters();
  ASSERT_TRUE(daily::listSourceFiles(files));
  EXPECT_EQ(files.size(), 3u);
  EXPECT_EQ(fake_storage::openReadCalls, 0u);
  EXPECT_EQ(fake_storage::blockReadCalls, 0u);
}

TEST_F(WeatherAnkiStoreTest, QrWalletAndTodoSyncMerge) {
  // QR Wallet Wi-Fi formatting & pin ordering
  EXPECT_EQ(qrwallet::formatWifiQrPayload("My;Net", "p:ss\\1", "WPA"), "WIFI:T:WPA;S:My\\;Net;P:p\\:ss\\\\1;;");
  qrwallet::QrItem q1{"", "Docs", "link", "https://example.com", false};
  qrwallet::QrItem q2{"", "Guest Wi-Fi", "wifi", qrwallet::formatWifiQrPayload("Guest", "12345678"), false};
  ASSERT_TRUE(qrwallet::upsertItem(q1));
  ASSERT_TRUE(qrwallet::upsertItem(q2));
  ASSERT_TRUE(qrwallet::togglePin("guest_wi-fi"));

  std::vector<qrwallet::QrItem> qlist;
  ASSERT_TRUE(qrwallet::loadItems(qlist));
  ASSERT_EQ(qlist.size(), 2u);
  EXPECT_EQ(qlist[0].id, "guest_wi-fi");
  EXPECT_TRUE(qlist[0].pinned);
  ASSERT_TRUE(qrwallet::deleteItem("docs"));

  // To-Do List priority sorting + conflict merge by updatedAt + QR export
  todo::TodoList local;
  local.updatedAt = 100;
  local.items = {
      {"t1", "Buy milk", false, 0, 100},
      {"t2", "Ship Phase 2", false, 1, 100},
  };
  ASSERT_TRUE(todo::syncList(local, true));

  // Incoming remote marks t1 done at newer ts=200 and adds t3, while sending stale t2 at ts=50
  todo::TodoList remote;
  remote.updatedAt = 200;
  remote.items = {
      {"t1", "Buy milk", true, 0, 200},
      {"t2", "Stale overwrite", false, 0, 50},
      {"t3", "Pack charger", false, 0, 200},
  };
  todo::TodoList merged;
  ASSERT_TRUE(todo::syncList(remote, false, &merged));
  ASSERT_EQ(merged.items.size(), 3u);
  EXPECT_EQ(merged.items[0].id, "t2");  // Starred open sorts first and kept newer local text!
  EXPECT_EQ(merged.items[0].text, "Ship Phase 2");
  EXPECT_EQ(merged.items[1].id, "t3");  // Normal open second
  EXPECT_EQ(merged.items[2].id, "t1");  // Done sinks last
  EXPECT_TRUE(merged.items[2].done);

  const std::string qrText = todo::formatOpenTasksForQr(merged);
  EXPECT_NE(qrText.find("[!] Ship Phase 2"), std::string::npos);
  EXPECT_EQ(qrText.find("Buy milk"), std::string::npos);
  EXPECT_EQ(todo::clearCompleted(), 1u);
}

TEST_F(WeatherAnkiStoreTest, StatusJsonCopiesScopedWeatherAndParsesBackCleanly) {
  JsonDocument statusDoc;
  statusDoc["version"] = "2.1.0";
  statusDoc["ip"] = "192.168.4.1";
  statusDoc["mode"] = "AP";
  {
    const anki::Summary summary = {2, 10, 3, 4, 1, 20, 5, "Beginner Chinese"};
    statusjson::appendAnki(statusDoc, summary);

    weather::ResolvedWeather rw;
    std::snprintf(rw.location, sizeof(rw.location), "%s", "Boston, MA");
    rw.freshness = weather::Freshness::LiveToday;
    const weather::ResolvedWeather constRw = rw;
    statusjson::appendWeather(statusDoc, constRw);
  }
  // Overwrite stack memory before serializing to expose any dangling pointers.
  volatile char stackClobber[256];
  std::memset(const_cast<char*>(stackClobber), '\x01', sizeof(stackClobber));
  (void)stackClobber[0];

  std::string serialized;
  serializeJson(statusDoc, serialized);

  JsonDocument parsed;
  ASSERT_EQ(deserializeJson(parsed, serialized), DeserializationError::Ok) << "Corrupt /api/status JSON: " << serialized;
  EXPECT_STREQ(parsed["weatherLocation"] | "", "Boston, MA");
  EXPECT_EQ(parsed["weatherFreshness"] | 0, static_cast<int>(weather::Freshness::LiveToday));
  EXPECT_EQ(parsed["ankiDecks"] | 0, 2);
  EXPECT_EQ(parsed["ankiStreak"] | 0, 5);
}

TEST_F(WeatherAnkiStoreTest, WeatherToJsonCopiesScopedConstWeatherData) {
  JsonDocument weatherDoc;
  {
    weather::WeatherData data;
    std::snprintf(data.location, sizeof(data.location), "%s", "Tokyo");
    std::snprintf(data.fetchedDay, sizeof(data.fetchedDay), "%s", "2026-12-13");
    data.dayCount = 1;
    std::snprintf(data.days[0].date, sizeof(data.days[0].date), "%s", "2026-12-13");
    data.days[0].tempHi = 54;
    data.days[0].tempLo = 41;
    const weather::WeatherData constData = data;
    weather::toJson(constData, weatherDoc);
  }
  volatile char stackClobber[256];
  std::memset(const_cast<char*>(stackClobber), '\x02', sizeof(stackClobber));
  (void)stackClobber[0];

  std::string serialized;
  serializeJson(weatherDoc, serialized);

  JsonDocument parsed;
  ASSERT_EQ(deserializeJson(parsed, serialized), DeserializationError::Ok) << "Corrupt weather JSON: " << serialized;
  EXPECT_STREQ(parsed["location"] | "", "Tokyo");
  EXPECT_STREQ(parsed["fetchedDay"] | "", "2026-12-13");
  EXPECT_STREQ(parsed["days"][0]["d"] | "", "2026-12-13");
}

TEST_F(WeatherAnkiStoreTest, LongCardLinesAndUnparsableLinesSurviveReview) {
  // Build a ~3 KB UTF-8 CJK card (over the old 1536-byte cap, within the new 4096-byte cap)
  std::string longCjk;
  for (int i = 0; i < 480; ++i) longCjk += "漢";  // 1440 UTF-8 bytes
  std::string longBack;
  for (int i = 0; i < 480; ++i) longBack += "字";  // 1440 UTF-8 bytes

  const std::string card1 =
      "{\"id\":1,\"cid\":77001,\"f\":\"Short Q\",\"b\":\"Short A\",\"due\":0,\"ivl\":0,\"ease\":250,\"reps\":0,\"lapses\":0}\n";
  const std::string card2 =
      "{\"id\":2,\"cid\":77002,\"f\":\"" + longCjk + "\",\"b\":\"" + longBack +
      "\",\"due\":0,\"ivl\":0,\"ease\":250,\"reps\":0,\"lapses\":0}\n";
  ASSERT_GT(card2.size(), 2900u);
  ASSERT_LT(card2.size(), anki::MAX_CARD_LINE_BYTES);

  // Also include a >4.5 KB raw line and an unparsable raw line directly in the deck file
  const std::string hugeRaw = "{\"id\":3,\"f\":\"" + std::string(4600, 'x') + "\",\"b\":\"y\"}\n";
  const std::string badRaw = "{corrupt json line that must not be deleted\n";

  Storage.ensureDirectoryExists("/.crossink");
  Storage.ensureDirectoryExists(anki::ANKI_DIR);
  const std::string deckPath = anki::deckFilePath("long_cjk");
  ASSERT_TRUE(Storage.writeFile(deckPath.c_str(), String((card1 + card2 + hugeRaw + badRaw).c_str())));

  anki::DeckInfo info;
  size_t skipped = 0;
  ASSERT_TRUE(anki::recountDeck("long_cjk", "Long CJK", &info, &skipped));
  EXPECT_EQ(info.total, 2);    // card1 + 3 KB card2 both parse cleanly!
  EXPECT_EQ(skipped, 2u);      // hugeRaw + badRaw reported as skipped

  std::vector<anki::Card> q;
  ASSERT_TRUE(anki::loadSessionQueue("long_cjk", q));
  ASSERT_EQ(q.size(), 2u);
  EXPECT_EQ(q[1].front, longCjk);

  // Batch-review card 1 twice (Again then Good) in a single atomic rewrite
  const int32_t today = anki::currentEpochDay();
  const anki::Card againCard = anki::computeNextSchedule(q[0], anki::Rating::Again, today);
  const anki::Card goodCard = anki::computeNextSchedule(againCard, anki::Rating::Good, today);
  std::vector<anki::ReviewUpdate> batch = {
      anki::ReviewUpdate{againCard, anki::Rating::Again},
      anki::ReviewUpdate{goodCard, anki::Rating::Good},
  };
  ASSERT_TRUE(anki::recordReviews("long_cjk", "Long CJK", batch));

  // Verify the 3 KB card, the >4.5 KB line, AND the unparsable line all survived intact!
  std::string rawAfter;
  ASSERT_TRUE(Storage.readFileToString("TEST", deckPath.c_str(), 16384, rawAfter));
  EXPECT_NE(rawAfter.find(longCjk), std::string::npos);
  EXPECT_NE(rawAfter.find(longBack), std::string::npos);
  EXPECT_NE(rawAfter.find(std::string(4600, 'x')), std::string::npos);
  EXPECT_NE(rawAfter.find("{corrupt json line that must not be deleted"), std::string::npos);

  // Verify card 2 is still counted & loadable, and stats recorded both reviews
  ASSERT_TRUE(anki::recountDeck("long_cjk", "Long CJK", &info, &skipped));
  EXPECT_EQ(info.total, 2);
  EXPECT_EQ(info.newCount, 1);  // card 1 scheduled for tomorrow, card 2 still new
  EXPECT_EQ(skipped, 2u);

  anki::Stats st;
  ASSERT_TRUE(anki::loadStats(st));
  EXPECT_EQ(st.doneToday, 2);
  EXPECT_EQ(st.totalReviews, 2u);
}

TEST_F(WeatherAnkiStoreTest, ChunkedUploadIsAtomicAndEnforcesLimits) {
  const std::string v1 =
      "{\"id\":1,\"f\":\"Old Q1\",\"b\":\"Old A1\",\"due\":0,\"ivl\":0,\"ease\":250,\"reps\":0,\"lapses\":0}\n"
      "{\"id\":2,\"f\":\"Old Q2\",\"b\":\"Old A2\",\"due\":0,\"ivl\":0,\"ease\":250,\"reps\":0,\"lapses\":0}\n";
  anki::DeckInfo info;
  ASSERT_EQ(anki::uploadDeckChunk("atomic_deck", "Atomic Deck", v1, false, true, &info),
            anki::ChunkUploadResult::Ok);
  EXPECT_EQ(info.total, 2);

  // Start a multi-chunk replacement; second chunk never arrives!
  const std::string v2Chunk0 =
      "{\"id\":1,\"f\":\"New Q1\",\"b\":\"New A1\",\"due\":0,\"ivl\":0,\"ease\":250,\"reps\":0,\"lapses\":0}\n";
  ASSERT_EQ(anki::uploadDeckChunk("atomic_deck", "Atomic Deck", v2Chunk0, false, false, nullptr),
            anki::ChunkUploadResult::Ok);

  // Live deck MUST still contain v1 untouched!
  std::vector<anki::Card> q;
  ASSERT_TRUE(anki::loadSessionQueue("atomic_deck", q));
  ASSERT_EQ(q.size(), 2u);
  EXPECT_EQ(q[0].front, "Old Q1");
  EXPECT_EQ(q[1].front, "Old Q2");

  // Over-long card line is rejected and leaves v1 untouched
  const std::string tooLongLine = "{\"id\":1,\"f\":\"" + std::string(anki::MAX_CARD_LINE_BYTES + 16, 'a') + "\",\"b\":\"b\"}\n";
  EXPECT_EQ(anki::uploadDeckChunk("atomic_deck", "Atomic Deck", tooLongLine, true, true, nullptr),
            anki::ChunkUploadResult::LineTooLong);
  EXPECT_FALSE(Storage.exists(anki::deckPartFilePath("atomic_deck").c_str()));

  // Overflowing 512 KB on a later chunk returns DeckTooLarge, removes .part, and leaves v1 untouched
  std::string bigChunk(60000, ' ');
  bigChunk.clear();
  while (bigChunk.size() < 55000) {
    bigChunk += "{\"id\":9,\"f\":\"pad\",\"b\":\"0123456789abcdef0123456789abcdef\"}\n";
  }
  ASSERT_EQ(anki::uploadDeckChunk("atomic_deck", "Atomic Deck", bigChunk, false, false, nullptr),
            anki::ChunkUploadResult::Ok);
  anki::ChunkUploadResult overflowRes = anki::ChunkUploadResult::Ok;
  for (int i = 0; i < 12 && overflowRes == anki::ChunkUploadResult::Ok; ++i) {
    overflowRes = anki::uploadDeckChunk("atomic_deck", "Atomic Deck", bigChunk, true, false, nullptr);
  }
  EXPECT_EQ(overflowRes, anki::ChunkUploadResult::DeckTooLarge);
  EXPECT_FALSE(Storage.exists(anki::deckPartFilePath("atomic_deck").c_str()));

  q.clear();
  ASSERT_TRUE(anki::loadSessionQueue("atomic_deck", q));
  ASSERT_EQ(q.size(), 2u);
  EXPECT_EQ(q[0].front, "Old Q1");

  // Valid 2-chunk upload atomically replaces v1 on finalize=true
  const std::string v2Chunk1 =
      "{\"id\":2,\"f\":\"New Q2\",\"b\":\"New A2\",\"due\":0,\"ivl\":0,\"ease\":250,\"reps\":0,\"lapses\":0}\n"
      "{\"id\":3,\"f\":\"New Q3\",\"b\":\"New A3\",\"due\":0,\"ivl\":0,\"ease\":250,\"reps\":0,\"lapses\":0}\n";
  ASSERT_EQ(anki::uploadDeckChunk("atomic_deck", "Atomic Deck", v2Chunk0, false, false, nullptr),
            anki::ChunkUploadResult::Ok);
  ASSERT_EQ(anki::uploadDeckChunk("atomic_deck", "Atomic Deck", v2Chunk1, true, true, &info),
            anki::ChunkUploadResult::Ok);
  EXPECT_EQ(info.total, 3);
  EXPECT_FALSE(Storage.exists(anki::deckPartFilePath("atomic_deck").c_str()));

  q.clear();
  ASSERT_TRUE(anki::loadSessionQueue("atomic_deck", q));
  ASSERT_EQ(q.size(), 3u);
  EXPECT_EQ(q[0].front, "New Q1");
  EXPECT_EQ(q[2].front, "New Q3");
}

TEST_F(WeatherAnkiStoreTest, NonLatinAndLongDeckIdsAreUniqueAndIdempotent) {
  const std::string jp = anki::sanitizeDeckId("日本語::語彙");
  const std::string ru = anki::sanitizeDeckId("Русский язык");
  const std::string long1 = anki::sanitizeDeckId("Medical_Terminology_Chapter_01_Anatomy");
  const std::string long2 = anki::sanitizeDeckId("Medical_Terminology_Chapter_01_Physiology");

  EXPECT_NE(jp, "deck");
  EXPECT_NE(ru, "deck");
  EXPECT_NE(jp, ru);
  EXPECT_NE(long1, long2);
  EXPECT_LE(jp.size(), 32u);
  EXPECT_LE(ru.size(), 32u);
  EXPECT_LE(long1.size(), 32u);
  EXPECT_LE(long2.size(), 32u);

  // Exact bit-for-bit parity with companion-app/anki-tools.js sanitizeDeckId()
  EXPECT_EQ(jp, "deck_9fa0329e");
  EXPECT_EQ(ru, "deck_a7aacf5b");
  EXPECT_EQ(anki::sanitizeDeckId("JLPT::日本語::N5"), "jlpt_n5_ffaacda8");
  EXPECT_EQ(long1, "medical_terminology_cha_141843da");

  // Re-sanitizing an already generated ID must be 100% idempotent
  EXPECT_EQ(anki::sanitizeDeckId(jp), jp);
  EXPECT_EQ(anki::sanitizeDeckId(ru), ru);
  EXPECT_EQ(anki::sanitizeDeckId(long1), long1);
  EXPECT_EQ(anki::sanitizeDeckId(long2), long2);
}

}  // namespace
