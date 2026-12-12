#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace library {

// Returns true when `folderPath` is a series subfolder inside /Manga (e.g.
// "/Manga/Dorohedoro"), excluding the "/Manga" root itself and non-manga
// directories. When `outSeriesName` is provided, receives the folder basename.
bool isMangaSeriesFolderPath(std::string_view folderPath, std::string* outSeriesName = nullptr);

// Picks the cleanest display name for a manga series folder. Prefers the full
// series title prefix before " - Ch." / " - Oneshot" in `sampleBookTitle` when
// available (avoiding 44-char FAT folder truncation), otherwise falls back to
// the folder basename.
std::string extractSeriesDisplayName(std::string_view folderPath, std::string_view sampleBookTitle = {});

// Natural reading order comparator for chapter/book filenames. Compares stems
// (extension stripped) first via FsHelpers::naturalLess so decimal chapters
// like "Ch_0010.xtc" sort BEFORE "Ch_0010.5.xtc" (instead of comparing 'x' vs
// '5'), and breaks ties by full filename.
bool chapterNameNaturalLess(const std::string& a, const std::string& b);

// Formats a concise chapter label inside a series folder (e.g. "Chapter 1",
// "Chapter 10.5", "Oneshot", or title with redundant "<Series> - " stripped).
std::string formatSeriesChapterLabel(const std::string& fileName, const std::string& bookTitle,
                                     const std::string& seriesName);

// Formats a compact per-book progress string for the Library row value slot
// ("0%", "47%", "100%").
std::string formatBookProgressValue(int progressPercent, bool markedRead = false);

// Formats a series folder's progress badge ("0/9", "3/9", "9/9").
std::string formatSeriesProgressValue(uint16_t readCount, uint16_t chapterCount);

// Formats the subtitle under a series folder row in Library
// (e.g. "9 chapters · Ch. 3 (47%)", "9 chapters · 2 read", "9 chapters").
std::string formatSeriesSubtitle(uint16_t chapterCount, uint16_t readCount, const std::string& activeChapterLabel,
                                 int activeChapterProgress);

// Picks which chapter row to highlight automatically when entering a series
// folder so the reader can immediately keep reading in order:
//   1. If the most-recently-opened chapter is still in progress, select it.
//   2. If it is finished, select the next unread chapter after it.
//   3. Otherwise select the first unread chapter in reading order.
//   4. If all chapters are read, select the active chapter (or index 0).
int pickContinueChapterIndex(const std::vector<bool>& chapterRead, int activeIndex, int activeProgress);

}  // namespace library
