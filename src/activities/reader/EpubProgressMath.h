#pragma once

// Adapted from InkPointX src/activities/reader/EpubProgressMath.h
// (https://github.com/yokki-vans/InkPointX, branch dev) under the MIT License;
// see licenses/borrowed-code.txt. CrossDeck keeps the two rules that fix
// InkPointX v2.2.23 and v2.2.28: the page on screen counts as read, and the
// remaining time covers the whole remaining book.

#include <algorithm>
#include <cstdint>

// Pure whole-book progress rules: no Epub, file or clock access, so the host
// tests cover them directly.
namespace EpubProgressMath {

// Fraction of a chapter read once the page at pageIndex (0-based) is on screen.
// The visible page counts as read, so a chapter's last page reads 1.0; measuring
// from the page's start offset instead left a finished book one page short.
// 0 while the page count is unknown.
constexpr float visibleChapterFraction(const int pageIndex, const int pageCount) {
  if (pageCount <= 0) return 0.0f;
  return std::clamp(static_cast<float>(pageIndex + 1) / static_cast<float>(pageCount), 0.0f, 1.0f);
}

// The book's last page: its last spine item with that item's last page on screen.
constexpr bool isFinalPage(const int spineIndex, const int spineCount, const int pageIndex, const int pageCount) {
  return spineCount > 0 && spineIndex >= spineCount - 1 && pageCount > 0 && pageIndex + 1 >= pageCount;
}

// Whole-book percent for display: exactly 100 on the final page, and rounding
// never shows 100 before it (a long book's second-to-last page reads 99).
constexpr int displayPercent(const float bookFraction, const bool finalPage) {
  if (finalPage) return 100;
  return std::clamp(static_cast<int>(bookFraction * 100.0f + 0.5f), 0, 99);
}

// The same rule for a continuous 0..100 value, so a status bar's progress bar
// keeps moving every page while its "%.0f" label obeys displayPercent().
constexpr float displayProgress(const float bookFraction, const bool finalPage) {
  if (finalPage) return 100.0f;
  return std::clamp(bookFraction * 100.0f, 0.0f, 99.4f);
}

// Too little reading to extrapolate a whole book from.
constexpr uint32_t MIN_PACE_SECONDS = 5 * 60;
constexpr uint32_t MIN_PACE_BASIS_POINTS = 50;  // 0.5 % of the book
constexpr uint32_t MAX_ESTIMATE_SECONDS = 999u * 3600u;

// Seconds left in a book at the reader's measured pace. readSeconds is the
// active time spent in the book and gainedBasisPoints the whole-book progress
// that time covered; currentBasisPoints is where the reader is now (0..10000).
// The pace is applied to everything still unread. Scaling only the pages turned
// in recent sittings by (100 - p) / p instead treated a book resumed half-way
// as if those few pages had covered the first half (InkPointX v2.2.28).
// Returns 0 when the book is finished or the estimate would not be honest.
constexpr uint32_t estimateSecondsLeft(const uint32_t readSeconds, const uint32_t gainedBasisPoints,
                                       const uint32_t currentBasisPoints) {
  if (currentBasisPoints >= 10000 || readSeconds < MIN_PACE_SECONDS || gainedBasisPoints < MIN_PACE_BASIS_POINTS) {
    return 0;
  }
  const uint64_t remaining = 10000u - currentBasisPoints;
  const uint64_t seconds = (static_cast<uint64_t>(readSeconds) * remaining + gainedBasisPoints - 1) / gainedBasisPoints;
  return seconds > MAX_ESTIMATE_SECONDS ? 0 : static_cast<uint32_t>(seconds);
}

}  // namespace EpubProgressMath
