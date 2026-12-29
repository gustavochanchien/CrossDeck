#include <gtest/gtest.h>

#include <cstring>
#include <map>
#include <string>
#include <vector>

#include "ProgressPersistence.h"
#include "ReaderSession.h"

namespace {

TEST(ReaderSession, UsesOnlyBoundedScalarState) { EXPECT_LE(sizeof(ReaderSession), 48u); }

void anchor(ReaderSession& session, uint32_t ms, int64_t epoch, int progress, bool fromChip = false) {
  session.onRenderComplete(ms, epoch, fromChip, progress);
}

void turnAndRender(ReaderSession& session, bool forward, bool succeeded, uint32_t ms, int64_t epoch, int progress) {
  session.noteTurn(forward, succeeded);
  session.onRenderComplete(ms, epoch, false, progress);
}

TEST(ReaderSession, IgnoresDwellsUnderTwoSeconds) {
  ReaderSession session;
  anchor(session, 1000, 100, 1000);
  turnAndRender(session, true, true, 2999, 102, 1100);

  EXPECT_EQ(session.durationSeconds(), 0u);
  EXPECT_FALSE(session.isEmitWorthy());
}

TEST(ReaderSession, AccumulatesSuccessfulForwardDwellsAndCompactsEndTime) {
  ReaderSession session;
  anchor(session, 1000, 100, 1000);
  turnAndRender(session, true, true, 6000, 105, 1100);
  turnAndRender(session, true, true, 13000, 112, 1200);

  EXPECT_EQ(session.startTime(), 100);
  EXPECT_EQ(session.durationSeconds(), 12u);
  EXPECT_EQ(session.endTime(), 112);
  EXPECT_EQ(session.endTime(), session.startTime() + session.durationSeconds());
  EXPECT_EQ(session.startProgressBp(), 1000);
  EXPECT_EQ(session.endProgressBp(), 1200);
  EXPECT_TRUE(session.isEmitWorthy());
}

TEST(ReaderSession, ExcludesBackwardSkipAndFailedTurns) {
  ReaderSession session;
  anchor(session, 1000, 100, 1000);
  turnAndRender(session, false, true, 11000, 110, 900);
  turnAndRender(session, true, false, 21000, 120, 1100);
  session.noteTurn(false, false);  // owner uses this signal for skips
  session.onRenderComplete(31000, 130, false, 2000);

  EXPECT_EQ(session.durationSeconds(), 0u);
}

TEST(ReaderSession, CapsOneDwellAtThirtyMinutes) {
  ReaderSession session;
  anchor(session, 1000, 100, 1000);
  turnAndRender(session, true, true, 3601000, 3700, 2000);

  EXPECT_EQ(session.durationSeconds(), 1800u);
  EXPECT_EQ(session.endTime(), 1900);
}

TEST(ReaderSession, KeepsFirstEpochAndProgressAcrossContributions) {
  ReaderSession session;
  anchor(session, 1000, 1000, 3000);
  turnAndRender(session, true, true, 5000, 1004, 3100);
  turnAndRender(session, true, true, 11000, 1010, 3300);

  EXPECT_EQ(session.startTime(), 1000);
  EXPECT_EQ(session.startProgressBp(), 3000);
  EXPECT_EQ(session.endProgressBp(), 3300);
  EXPECT_EQ(session.durationSeconds(), 10u);
}

TEST(ReaderSession, KeepsTheClockSourceOfTheStart) {
  ReaderSession session;
  anchor(session, 1000, 1000, 3000, true);
  turnAndRender(session, true, true, 5000, 1004, 3100);
  turnAndRender(session, true, true, 11000, 1010, 3300);
  EXPECT_EQ(session.startTime(), 1000);
  EXPECT_TRUE(session.startFromChip());

  session.reset();
  EXPECT_FALSE(session.startFromChip());
  anchor(session, 1000, 1000, 3000);
  turnAndRender(session, true, true, 5000, 1004, 3100);
  EXPECT_FALSE(session.startFromChip());
}

TEST(ReaderSession, ClampsProgressRangeAndMonotonicEnd) {
  ReaderSession session;
  anchor(session, 1000, 100, -50);
  turnAndRender(session, true, true, 7000, 106, 12000);
  turnAndRender(session, true, true, 13000, 112, 5000);

  EXPECT_EQ(session.startProgressBp(), 0);
  EXPECT_EQ(session.endProgressBp(), 10000);
}

TEST(ReaderSession, RequiresTenSecondsAndTrustedStart) {
  ReaderSession session;
  anchor(session, 1000, 0, 1000);
  turnAndRender(session, true, true, 11000, 10, 1100);
  EXPECT_EQ(session.durationSeconds(), 0u);

  turnAndRender(session, true, true, 20000, 19, 1200);
  EXPECT_EQ(session.durationSeconds(), 9u);
  EXPECT_FALSE(session.isEmitWorthy());

  turnAndRender(session, true, true, 22000, 21, 1300);
  EXPECT_EQ(session.durationSeconds(), 11u);
  EXPECT_TRUE(session.isEmitWorthy());
  EXPECT_GT(session.endTime(), session.startTime());
}

TEST(ReaderSession, ResetClearsSummaryAnchorAndPendingTurn) {
  ReaderSession session;
  anchor(session, 1000, 100, 1000);
  session.noteTurn(true, true);
  session.reset();
  session.onRenderComplete(12000, 111, false, 2000);

  EXPECT_EQ(session.startTime(), 0);
  EXPECT_EQ(session.durationSeconds(), 0u);
  EXPECT_EQ(session.startProgressBp(), 0);
  EXPECT_EQ(session.endProgressBp(), 0);
  EXPECT_FALSE(session.isEmitWorthy());
}

TEST(ReaderSession, MonotonicElapsedHandlesMillisWrap) {
  ReaderSession session;
  anchor(session, 0xfffffc18u, 100, 1000);
  turnAndRender(session, true, true, 4000u, 105, 1100);

  EXPECT_EQ(session.durationSeconds(), 5u);
}

TEST(ReaderSession, CountsOnlyPagesWhoseDwellCounted) {
  ReaderSession session;
  anchor(session, 1000, 100, 1000);
  turnAndRender(session, true, true, 6000, 105, 1100);   // read
  turnAndRender(session, true, true, 7000, 106, 1200);   // flipped past
  turnAndRender(session, false, true, 20000, 119, 1100);  // back
  turnAndRender(session, true, true, 30000, 129, 1200);  // read
  EXPECT_EQ(session.pagesRead(), 2u);

  session.reset();
  EXPECT_EQ(session.pagesRead(), 0u);
}

TEST(ReaderSession, CountsWordsOnlyForCountedForwardPages) {
  ReaderSession session;
  // Page 1 has 240 words; user reads it for 60 s and turns forward to page 2 (180 words).
  session.onRenderComplete(1000, 100, false, 1000, 240);
  session.noteTurn(true, true);
  session.onRenderComplete(61000, 160, false, 1100, 180);
  EXPECT_EQ(session.pagesRead(), 1u);
  EXPECT_EQ(session.wordsRead(), 240u);

  // Fast skip (<2s) off page 2 (180 words) onto page 3 (310 words) should NOT count page 2's words.
  session.noteTurn(true, true);
  session.onRenderComplete(62000, 161, false, 1200, 310);
  EXPECT_EQ(session.pagesRead(), 1u);
  EXPECT_EQ(session.wordsRead(), 240u);

  // Backward turn from page 3 (310 words) back to page 2 (180 words) should NOT count page 3's words.
  session.noteTurn(false, true);
  session.onRenderComplete(92000, 191, false, 1100, 180);
  EXPECT_EQ(session.pagesRead(), 1u);
  EXPECT_EQ(session.wordsRead(), 240u);

  // Reading page 2 (180 words) for 30 s and turning forward DOES count 180 words.
  session.noteTurn(true, true);
  session.onRenderComplete(122000, 221, false, 1200, 310);
  EXPECT_EQ(session.pagesRead(), 2u);
  EXPECT_EQ(session.wordsRead(), 420u);

  session.reset();
  EXPECT_EQ(session.wordsRead(), 0u);
}

struct FakeProgressFs {
  std::map<std::string, std::vector<uint8_t>> files;

  int readFile(const std::string& path, uint8_t* buf, size_t cap) const {
    auto it = files.find(path);
    if (it == files.end() || it->second.empty() || it->second.size() > cap) return 0;
    std::memcpy(buf, it->second.data(), it->second.size());
    return static_cast<int>(it->second.size());
  }
  bool exists(const std::string& path) const { return files.find(path) != files.end(); }
  bool rename(const std::string& from, const std::string& to) {
    auto it = files.find(from);
    if (it == files.end() || exists(to)) return false;
    files[to] = std::move(it->second);
    files.erase(it);
    return true;
  }
  bool remove(const std::string& path) { return files.erase(path) > 0; }
};

TEST(ProgressPersistence, DebouncesTwentyRapidPageTurns) {
  readerprogress::ProgressDebouncer debouncer;
  debouncer.seedSaved(0, 0, 50, 1000);

  int writes = 0;
  for (int page = 1; page <= 20; ++page) {
    const uint32_t now = 1000u + static_cast<uint32_t>(page) * 1000u;
    if (debouncer.shouldSave(0, page, 50, now)) {
      ++writes;
      debouncer.markSaved(0, page, 50, now);
    }
  }
  EXPECT_EQ(writes, 2);
  EXPECT_FALSE(debouncer.isDirty());
}

TEST(ProgressPersistence, SavesImmediatelyOnChapterChangeAndTimeInterval) {
  readerprogress::ProgressDebouncer debouncer(10, 30000);
  debouncer.seedSaved(1, 3, 20, 1000);

  // One page turn inside same chapter does not save immediately.
  EXPECT_FALSE(debouncer.shouldSave(1, 4, 20, 5000));
  EXPECT_TRUE(debouncer.isDirty());

  // Crossing the 30 s time interval saves even with < 10 turns.
  EXPECT_TRUE(debouncer.shouldSave(1, 5, 20, 31000));
  debouncer.markSaved(1, 5, 20, 31000);

  // Chapter change saves immediately on the next tick.
  EXPECT_TRUE(debouncer.shouldSave(2, 0, 15, 32000));
  debouncer.markSaved(2, 0, 15, 32000);

  // Flush detects unsaved intermediate page on exit/sleep.
  EXPECT_FALSE(debouncer.shouldSave(2, 1, 15, 33000));
  EXPECT_TRUE(debouncer.needsFlush(2, 1, 15));
}

TEST(ProgressPersistence, RecoveryPrefersCompleteTmpWhenFinalMissing) {
  FakeProgressFs fs;
  const std::string dir = "/cache/book";
  // Simulated power cut after rename(progress.bin -> .bak) and before rename(.tmp -> progress.bin).
  fs.files[dir + "/progress.bin.bak"] = {1, 0, 2, 0, 10, 0};  // older: spine 1, page 2
  fs.files[dir + "/progress.bin.tmp"] = {1, 0, 7, 0, 10, 0};  // newer: spine 1, page 7

  uint8_t out[10] = {};
  const int n = readerprogress::readWithRecovery(
      fs, dir, out, sizeof(out), [](size_t len) { return len == 4 || len == 6 || len == 10; });
  ASSERT_EQ(n, 6);
  EXPECT_EQ(out[2], 7);
  EXPECT_TRUE(fs.exists(dir + "/progress.bin"));
  EXPECT_FALSE(fs.exists(dir + "/progress.bin.tmp"));
  EXPECT_FALSE(fs.exists(dir + "/progress.bin.bak"));
}

TEST(ProgressPersistence, RecoveryFallsBackToBakWhenTmpTruncated) {
  FakeProgressFs fs;
  const std::string dir = "/cache/book";
  fs.files[dir + "/progress.bin.bak"] = {2, 0, 4, 0};  // valid 4-byte backup
  fs.files[dir + "/progress.bin.tmp"] = {2, 0};        // truncated temp

  uint8_t out[10] = {};
  const int n = readerprogress::readWithRecovery(
      fs, dir, out, sizeof(out), [](size_t len) { return len == 4 || len == 6 || len == 10; });
  ASSERT_EQ(n, 4);
  EXPECT_EQ(out[0], 2);
  EXPECT_EQ(out[2], 4);
  EXPECT_TRUE(fs.exists(dir + "/progress.bin"));
  EXPECT_FALSE(fs.exists(dir + "/progress.bin.bak"));
  EXPECT_FALSE(fs.exists(dir + "/progress.bin.tmp"));
}

TEST(ProgressPersistence, RecoveryCleansLeftoverBakWhenFinalValid) {
  FakeProgressFs fs;
  const std::string dir = "/cache/book";
  fs.files[dir + "/progress.bin"] = {3, 0, 9, 0};
  fs.files[dir + "/progress.bin.bak"] = {3, 0, 1, 0};

  uint8_t out[10] = {};
  const int n = readerprogress::readWithRecovery(
      fs, dir, out, sizeof(out), [](size_t len) { return len == 4; });
  ASSERT_EQ(n, 4);
  EXPECT_EQ(out[2], 9);
  EXPECT_FALSE(fs.exists(dir + "/progress.bin.bak"));
}

}  // namespace
