// Cases adapted from InkPointX test/epub_progress_math (MIT); see licenses/borrowed-code.txt.
#include <gtest/gtest.h>

#include "EpubProgressMath.h"

namespace {

// Epub::calculateProgress: bytes before the chapter plus the read share of the chapter.
float bookFraction(const float previousBytes, const float chapterBytes, const float bookBytes,
                   const float chapterFraction) {
  return (previousBytes + chapterFraction * chapterBytes) / bookBytes;
}

TEST(EpubProgressMath, CountsTheVisiblePageAsRead) {
  EXPECT_FLOAT_EQ(EpubProgressMath::visibleChapterFraction(0, 10), 0.1f);
  EXPECT_FLOAT_EQ(EpubProgressMath::visibleChapterFraction(4, 10), 0.5f);
  EXPECT_FLOAT_EQ(EpubProgressMath::visibleChapterFraction(9, 10), 1.0f);
}

TEST(EpubProgressMath, UnknownOrOverrunPageCountsStayInRange) {
  EXPECT_FLOAT_EQ(EpubProgressMath::visibleChapterFraction(3, 0), 0.0f);
  // A chapter still being laid out can report a page past its estimated total.
  EXPECT_FLOAT_EQ(EpubProgressMath::visibleChapterFraction(12, 10), 1.0f);
}

TEST(EpubProgressMath, FinishedShortBookIsNotStuckOnePageShort) {
  // A 300 KB book ending in a one-page, 3 KB spine item. Measured from the
  // page's start offset, its last page read 99 % on Home while the status bar
  // already showed 100 %.
  const float startOffset = bookFraction(297000, 3000, 300000, 0.0f);
  EXPECT_EQ(static_cast<int>(startOffset * 100.0f + 0.5f), 99);

  const float visible = bookFraction(297000, 3000, 300000, EpubProgressMath::visibleChapterFraction(0, 1));
  EXPECT_TRUE(EpubProgressMath::isFinalPage(41, 42, 0, 1));
  EXPECT_EQ(EpubProgressMath::displayPercent(visible, EpubProgressMath::isFinalPage(41, 42, 0, 1)), 100);
}

TEST(EpubProgressMath, LongBookNeverReadsOneHundredBeforeItsFinalPage) {
  // Second-to-last page of a 2 MB book is 99.9 % through it.
  const float fraction = bookFraction(1990000, 10000, 2000000, EpubProgressMath::visibleChapterFraction(3, 5));
  const bool finalPage = EpubProgressMath::isFinalPage(80, 81, 3, 5);
  EXPECT_FALSE(finalPage);
  EXPECT_EQ(EpubProgressMath::displayPercent(fraction, finalPage), 99);
  EXPECT_LT(EpubProgressMath::displayProgress(fraction, finalPage), 99.5f);
  EXPECT_EQ(EpubProgressMath::displayProgress(1.0f, true), 100.0f);
}

TEST(EpubProgressMath, FinalPageNeedsTheLastSpineItem) {
  EXPECT_FALSE(EpubProgressMath::isFinalPage(3, 10, 9, 10));
  EXPECT_FALSE(EpubProgressMath::isFinalPage(9, 10, 8, 10));
  EXPECT_FALSE(EpubProgressMath::isFinalPage(9, 10, 0, 0));
  EXPECT_TRUE(EpubProgressMath::isFinalPage(9, 10, 9, 10));
}

TEST(EpubProgressMath, DisplayPercentRoundsAndClamps) {
  EXPECT_EQ(EpubProgressMath::displayPercent(0.0f, false), 0);
  EXPECT_EQ(EpubProgressMath::displayPercent(0.424f, false), 42);
  EXPECT_EQ(EpubProgressMath::displayPercent(0.425f, false), 43);
  EXPECT_EQ(EpubProgressMath::displayPercent(-0.2f, false), 0);
  EXPECT_EQ(EpubProgressMath::displayPercent(1.3f, false), 99);
}

TEST(EpubProgressMath, ResumedBookExtrapolatesTheWholeRemainder) {
  // Opened at 50 %, then 10 minutes of reading moved it to 53 %.
  const uint32_t readSeconds = 600;
  const uint32_t gained = 300;
  const uint32_t current = 5300;
  const uint32_t left = EpubProgressMath::estimateSecondsLeft(readSeconds, gained, current);
  // 47 % left at 3 % per 10 minutes.
  EXPECT_EQ(left, 9400u);

  // The old rule scaled the ~10 pages of this sitting by (100 - p) / p, as if
  // they had covered the first 53 %: under 10 minutes for half a book.
  const float pagesTurned = 10.0f;
  const float oldRemainingPages = pagesTurned * (100.0f - 53.0f) / 53.0f;
  EXPECT_LT(oldRemainingPages * 60.0f, 600.0f);
  EXPECT_GT(left, 2u * 3600u);
}

TEST(EpubProgressMath, NoEstimateWithoutEnoughReadingOrAfterTheEnd) {
  EXPECT_EQ(EpubProgressMath::estimateSecondsLeft(299, 1000, 2000), 0u);
  EXPECT_EQ(EpubProgressMath::estimateSecondsLeft(3600, 49, 2000), 0u);
  EXPECT_EQ(EpubProgressMath::estimateSecondsLeft(3600, 1000, 10000), 0u);
  EXPECT_EQ(EpubProgressMath::estimateSecondsLeft(3600, 1000, 12000), 0u);
  // Hours of reading for barely any progress: no honest estimate.
  EXPECT_EQ(EpubProgressMath::estimateSecondsLeft(400u * 3600u, 50, 100), 0u);
}

TEST(EpubProgressMath, AlmostFinishedBookRoundsUpToAWholeSecond) {
  EXPECT_EQ(EpubProgressMath::estimateSecondsLeft(300, 9999, 9999), 1u);
}

TEST(EpubProgressMath, GoToPercentMatchesHeaderVisiblePagePercent) {
  // Single-chapter 10-page book on page 1 (index 0): header and Go-to-% both count the visible page as read (10%),
  // rather than the 0% page-start offset.
  const float visibleFraction = bookFraction(0, 10000, 10000, EpubProgressMath::visibleChapterFraction(0, 10));
  const bool finalPage = EpubProgressMath::isFinalPage(0, 1, 0, 10);
  EXPECT_EQ(EpubProgressMath::displayPercent(visibleFraction, finalPage), 10);
}

TEST(EpubProgressMath, EndOfBookPastLastSpineClampsToOneHundred) {
  EXPECT_EQ(EpubProgressMath::displayPercent(1.0f, true), 100);
  EXPECT_EQ(EpubProgressMath::displayPercent(1.0f, false), 99);
}

}  // namespace
