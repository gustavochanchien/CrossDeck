#include <gtest/gtest.h>

#include <cstring>
#include <string>
#include <vector>

#include "ArchivedBookStats.h"
#include "ReadingStats.h"

namespace {

using archivedstats::ArchivedBookRecord;
using archivedstats::buildRecord;
using archivedstats::extractFormat;
using archivedstats::fallbackTitleFromPath;
using archivedstats::parseJson;
using archivedstats::serializeJson;
using archivedstats::upsertRecord;

TEST(ArchivedBookStats, ExtractsFormatsAndFallbackTitles) {
  EXPECT_EQ(extractFormat("/Books/Dune.epub"), "epub");
  EXPECT_EQ(extractFormat("/Books/Dune.EPUB"), "epub");
  EXPECT_EQ(extractFormat("/Manga/One/Ch_01.xtc"), "xtc");
  EXPECT_EQ(extractFormat("/Manga/One/Ch_02.XTCH"), "xtc");
  EXPECT_EQ(extractFormat("/Notes/readme.TXT"), "txt");
  EXPECT_EQ(extractFormat("/Books/classic.fb2"), "fb2");
  EXPECT_EQ(extractFormat("/Books/noext"), "");
  EXPECT_EQ(extractFormat("/Dir.with.dot/noext"), "");

  EXPECT_EQ(fallbackTitleFromPath("/Books/Piranesi.epub"), "Piranesi");
  EXPECT_EQ(fallbackTitleFromPath("  My Novel.fb2"), "My Novel");
  EXPECT_EQ(fallbackTitleFromPath("/Books/PlainName"), "PlainName");
}

TEST(ArchivedBookStats, BuildRecordEnrichesFromReadingStatsSummary) {
  readingstats::Summary summary;
  std::snprintf(summary.current.title, sizeof(summary.current.title), "Dune");
  summary.current.seconds = 7200;
  summary.current.pages = 180;
  summary.current.words = 36000;
  summary.current.avgWpm = 300;
  summary.current.progressBp = 8450;

  summary.topCount = 1;
  std::snprintf(summary.top[0].title, sizeof(summary.top[0].title), "Piranesi");
  summary.top[0].seconds = 5400;
  summary.top[0].pages = 140;
  summary.top[0].words = 25000;
  summary.top[0].avgWpm = 278;
  summary.top[0].progressBp = 10000;

  const ArchivedBookRecord dune = buildRecord("/Books/dune.epub", "dune", "Frank Herbert", 40, &summary, 1796886000);
  EXPECT_EQ(dune.title, "dune");
  EXPECT_EQ(dune.author, "Frank Herbert");
  EXPECT_EQ(dune.format, "epub");
  EXPECT_EQ(dune.percent, 85);  // 8450 bp rounds to 85% > passed 40%
  EXPECT_EQ(dune.totalSeconds, 7200u);
  EXPECT_EQ(dune.pagesRead, 180u);
  EXPECT_EQ(dune.wordsRead, 36000u);
  EXPECT_EQ(dune.avgWpm, 300u);
  EXPECT_EQ(dune.sessions, 1u);
  EXPECT_EQ(dune.archivedEpoch, 1796886000);

  const ArchivedBookRecord piranesi =
      buildRecord("/Books/Piranesi.fb2", "", "Susanna Clarke", 120, &summary, 1796886100);
  EXPECT_EQ(piranesi.title, "Piranesi");
  EXPECT_EQ(piranesi.format, "fb2");
  EXPECT_EQ(piranesi.percent, 100);
  EXPECT_EQ(piranesi.totalSeconds, 5400u);
  EXPECT_EQ(piranesi.avgWpm, 278u);

  const ArchivedBookRecord unmatched = buildRecord("/Books/Other.txt", "Other Book", "", 25, &summary, 0);
  EXPECT_EQ(unmatched.format, "txt");
  EXPECT_EQ(unmatched.percent, 25);
  EXPECT_EQ(unmatched.totalSeconds, 0u);
  EXPECT_EQ(unmatched.sessions, 0u);
}

TEST(ArchivedBookStats, UpsertDeduplicatesByTitleAndAuthorAndPreservesNewestFirst) {
  std::vector<ArchivedBookRecord> records;

  ArchivedBookRecord a;
  a.title = "Dune";
  a.author = "Frank Herbert";
  a.format = "epub";
  a.percent = 45;
  a.totalSeconds = 3600;
  a.pagesRead = 90;
  a.wordsRead = 18000;
  a.avgWpm = 300;
  a.sessions = 3;
  a.archivedEpoch = 1000;
  upsertRecord(records, a);

  ArchivedBookRecord b;
  b.title = "Dune";
  b.author = "Other Author";
  b.format = "txt";
  b.percent = 10;
  upsertRecord(records, b);

  ASSERT_EQ(records.size(), 2u);
  EXPECT_EQ(records[0].author, "Other Author");
  EXPECT_EQ(records[1].author, "Frank Herbert");

  // Re-archiving same title+author (different case) merges stats and moves to front.
  ArchivedBookRecord a2;
  a2.title = "  dune  ";
  a2.author = "frank herbert";
  a2.percent = 100;
  a2.totalSeconds = 7200;
  a2.pagesRead = 200;
  a2.wordsRead = 12000;  // lower than existing: keep max
  a2.sessions = 6;
  a2.archivedEpoch = 2000;
  upsertRecord(records, a2);

  ASSERT_EQ(records.size(), 2u);
  EXPECT_EQ(records[0].title, "dune");
  EXPECT_EQ(records[0].author, "frank herbert");
  EXPECT_EQ(records[0].format, "epub");  // kept from existing when incoming empty
  EXPECT_EQ(records[0].percent, 100);
  EXPECT_EQ(records[0].totalSeconds, 7200u);
  EXPECT_EQ(records[0].pagesRead, 200u);
  EXPECT_EQ(records[0].wordsRead, 18000u);
  EXPECT_EQ(records[0].avgWpm, 300u);  // kept from existing when incoming 0
  EXPECT_EQ(records[0].sessions, 6u);
  EXPECT_EQ(records[0].archivedEpoch, 2000);
}

TEST(ArchivedBookStats, UpsertEnforcesMaxCap) {
  std::vector<ArchivedBookRecord> records;
  constexpr size_t kCap = 5;
  for (int i = 0; i < 12; ++i) {
    ArchivedBookRecord rec;
    rec.title = "Book " + std::to_string(i);
    rec.percent = static_cast<uint8_t>(i * 5);
    upsertRecord(records, rec, kCap);
  }
  ASSERT_EQ(records.size(), kCap);
  EXPECT_EQ(records[0].title, "Book 11");
  EXPECT_EQ(records[4].title, "Book 7");
}

TEST(ArchivedBookStats, JsonRoundTripAndValidation) {
  std::vector<ArchivedBookRecord> src;
  ArchivedBookRecord r1;
  r1.title = "The Left Hand of Darkness";
  r1.author = "Ursula K. Le Guin";
  r1.format = "epub";
  r1.percent = 100;
  r1.totalSeconds = 14400;
  r1.pagesRead = 310;
  r1.wordsRead = 62000;
  r1.avgWpm = 258;
  r1.sessions = 12;
  r1.archivedEpoch = 1796886000;
  src.push_back(r1);

  ArchivedBookRecord r2;
  r2.title = "Quick Note";
  r2.format = "txt";
  r2.percent = 50;
  src.push_back(r2);

  std::string json;
  ASSERT_TRUE(serializeJson(src, json));
  // Compact output omits empty author and zero optional fields for r2.
  EXPECT_NE(json.find("\"Quick Note\""), std::string::npos);

  std::vector<ArchivedBookRecord> parsed;
  ASSERT_TRUE(parseJson(json.data(), json.size(), parsed));
  ASSERT_EQ(parsed.size(), 2u);

  EXPECT_EQ(parsed[0].title, r1.title);
  EXPECT_EQ(parsed[0].author, r1.author);
  EXPECT_EQ(parsed[0].format, "epub");
  EXPECT_EQ(parsed[0].percent, 100);
  EXPECT_EQ(parsed[0].totalSeconds, 14400u);
  EXPECT_EQ(parsed[0].pagesRead, 310u);
  EXPECT_EQ(parsed[0].wordsRead, 62000u);
  EXPECT_EQ(parsed[0].avgWpm, 258u);
  EXPECT_EQ(parsed[0].sessions, 12u);
  EXPECT_EQ(parsed[0].archivedEpoch, 1796886000);

  EXPECT_EQ(parsed[1].title, "Quick Note");
  EXPECT_TRUE(parsed[1].author.empty());
  EXPECT_EQ(parsed[1].format, "txt");
  EXPECT_EQ(parsed[1].percent, 50);
  EXPECT_EQ(parsed[1].totalSeconds, 0u);

  // Malformed or non-array JSON fails cleanly without crashing.
  EXPECT_FALSE(parseJson("{not json", 9, parsed));
  EXPECT_FALSE(parseJson("{\"title\":\"obj\"}", 15, parsed));

  // Skips missing/empty title entries and clamps out-of-range values.
  const char* dirty = R"([{"title":""},{"title":"Clamped","pct":250,"wpm":9999,"epoch":-42}])";
  ASSERT_TRUE(parseJson(dirty, std::strlen(dirty), parsed));
  ASSERT_EQ(parsed.size(), 1u);
  EXPECT_EQ(parsed[0].title, "Clamped");
  EXPECT_EQ(parsed[0].percent, 100);
  EXPECT_EQ(parsed[0].avgWpm, 2000u);
  EXPECT_EQ(parsed[0].archivedEpoch, 0);
}

TEST(ArchivedBookStats, ClampsUtf8WithoutSplittingSequences) {
  // 79 ASCII bytes + 3-byte em-dash (straddles MAX_TITLE_BYTES = 80).
  const std::string longTitle = std::string(79, 'a') + "\xE2\x80\x94" + "tail";
  const ArchivedBookRecord rec = buildRecord("/Books/x.epub", longTitle, "", 10, nullptr, 0);
  EXPECT_EQ(rec.title.size(), 79u);
}

}  // namespace
