#include "LibrarySeriesHelper.h"

#include <FsHelpers.h>

#include <algorithm>
#include <cctype>
#include <cstdio>

namespace library {
namespace {

std::string formatOfflineChapterTitle(const std::string& filename) {
  std::string base = filename;
  if (base.size() > 4) {
    const std::string ext = base.substr(base.size() - 4);
    if ((ext[0] == '.') && (ext[1] == 'x' || ext[1] == 'X') && (ext[2] == 't' || ext[2] == 'T') &&
        (ext[3] == 'c' || ext[3] == 'C')) {
      base.resize(base.size() - 4);
    }
  }
  if (base.compare(0, 11, "Ch_Oneshot_") == 0 || base == "Ch_Oneshot") {
    return "Oneshot";
  }
  if (base.compare(0, 3, "Ch_") == 0 && base.size() > 3) {
    std::string num = base.substr(3);
    size_t nonZero = 0;
    while (nonZero + 1 < num.size() && num[nonZero] == '0' && num[nonZero + 1] != '.') {
      nonZero++;
    }
    num.erase(0, nonZero);
    return "Ch. " + num;
  }
  return base.empty() ? filename : base;
}

bool equalsIgnoreCaseAscii(const std::string_view a, const std::string_view b) {
  if (a.size() != b.size()) return false;
  for (size_t i = 0; i < a.size(); i++) {
    if (std::tolower(static_cast<unsigned char>(a[i])) != std::tolower(static_cast<unsigned char>(b[i]))) {
      return false;
    }
  }
  return true;
}

bool startsWithIgnoreCaseAscii(const std::string_view text, const std::string_view prefix) {
  return text.size() >= prefix.size() && equalsIgnoreCaseAscii(text.substr(0, prefix.size()), prefix);
}

std::string stripExtension(const std::string& name) {
  const size_t slash = name.find_last_of('/');
  const size_t baseStart = slash == std::string::npos ? 0 : slash + 1;
  const size_t dot = name.find_last_of('.');
  if (dot == std::string::npos || dot <= baseStart) return name;
  return name.substr(0, dot);
}

std::string compactChapterRef(const std::string& label) {
  if (label.rfind("Chapter ", 0) == 0 && label.size() > 8) {
    return "Ch. " + label.substr(8);
  }
  return label;
}

}  // namespace

bool isMangaSeriesFolderPath(std::string_view folderPath, std::string* outSeriesName) {
  while (!folderPath.empty() && folderPath.back() == '/') {
    folderPath.remove_suffix(1);
  }
  if (!startsWithIgnoreCaseAscii(folderPath, "/manga/")) {
    return false;
  }
  const std::string_view remainder = folderPath.substr(7);
  if (remainder.empty()) return false;

  if (outSeriesName) {
    const size_t lastSlash = remainder.find_last_of('/');
    const std::string_view leaf = lastSlash == std::string_view::npos ? remainder : remainder.substr(lastSlash + 1);
    outSeriesName->assign(leaf.data(), leaf.size());
  }
  return true;
}

std::string extractSeriesDisplayName(const std::string_view folderPath, const std::string_view sampleBookTitle) {
  if (!sampleBookTitle.empty()) {
    const size_t chSep = sampleBookTitle.find(" - Ch.");
    if (chSep != std::string_view::npos && chSep > 0) {
      return std::string(sampleBookTitle.substr(0, chSep));
    }
    const size_t oneSep = sampleBookTitle.find(" - Oneshot");
    if (oneSep != std::string_view::npos && oneSep > 0) {
      return std::string(sampleBookTitle.substr(0, oneSep));
    }
  }
  std::string leaf;
  if (isMangaSeriesFolderPath(folderPath, &leaf) && !leaf.empty()) {
    return leaf;
  }
  std::string_view trimmed = folderPath;
  while (!trimmed.empty() && trimmed.back() == '/') trimmed.remove_suffix(1);
  const size_t slash = trimmed.find_last_of('/');
  if (slash != std::string_view::npos && slash + 1 < trimmed.size()) {
    return std::string(trimmed.substr(slash + 1));
  }
  return std::string(trimmed);
}

bool chapterNameNaturalLess(const std::string& a, const std::string& b) {
  const std::string stemA = stripExtension(a);
  const std::string stemB = stripExtension(b);
  if (FsHelpers::naturalLess(stemA, stemB)) return true;
  if (FsHelpers::naturalLess(stemB, stemA)) return false;
  return FsHelpers::naturalLess(a, b);
}

std::string formatSeriesChapterLabel(const std::string& fileName, const std::string& bookTitle,
                                     const std::string& seriesName) {
  if (startsWithIgnoreCaseAscii(fileName, "ch_")) {
    const std::string formatted = formatOfflineChapterTitle(fileName);
    if (!formatted.empty()) return formatted;
  }
  if (!bookTitle.empty()) {
    if (!seriesName.empty() && bookTitle.size() > seriesName.size() + 3 &&
        startsWithIgnoreCaseAscii(bookTitle, seriesName) && bookTitle.compare(seriesName.size(), 3, " - ") == 0) {
      return bookTitle.substr(seriesName.size() + 3);
    }
    return bookTitle;
  }
  return stripExtension(fileName);
}

std::string formatBookProgressValue(const int progressPercent, const bool markedRead) {
  if (markedRead || progressPercent >= 100) return "100%";
  if (progressPercent <= 0) return "0%";
  char buf[16];
  snprintf(buf, sizeof(buf), "%d%%", progressPercent);
  return buf;
}

std::string formatSeriesProgressValue(const uint16_t readCount, const uint16_t chapterCount) {
  if (chapterCount == 0) return {};
  const uint16_t clamped = std::min(readCount, chapterCount);
  char buf[24];
  snprintf(buf, sizeof(buf), "%u/%u", static_cast<unsigned>(clamped), static_cast<unsigned>(chapterCount));
  return buf;
}

std::string formatSeriesSubtitle(const uint16_t chapterCount, const uint16_t readCount,
                                 const std::string& activeChapterLabel, const int activeChapterProgress) {
  char countBuf[32];
  snprintf(countBuf, sizeof(countBuf), "%u %s", static_cast<unsigned>(chapterCount),
           chapterCount == 1 ? "chapter" : "chapters");
  std::string out(countBuf);

  if (!activeChapterLabel.empty()) {
    const std::string ref = compactChapterRef(activeChapterLabel);
    if (activeChapterProgress >= 100) {
      out += " · Finished " + ref;
    } else if (activeChapterProgress >= 0) {
      char pctBuf[24];
      snprintf(pctBuf, sizeof(pctBuf), " (%d%%)", activeChapterProgress);
      out += " · " + ref + pctBuf;
    } else {
      out += " · " + ref;
    }
    return out;
  }

  if (readCount > 0) {
    if (readCount >= chapterCount) {
      out += " · All read";
    } else {
      char readBuf[24];
      snprintf(readBuf, sizeof(readBuf), " · %u read", static_cast<unsigned>(readCount));
      out += readBuf;
    }
  }
  return out;
}

int pickContinueChapterIndex(const std::vector<bool>& chapterRead, const int activeIndex, const int activeProgress) {
  const int count = static_cast<int>(chapterRead.size());
  if (count <= 0) return 0;

  if (activeIndex >= 0 && activeIndex < count) {
    const bool activeFinished = chapterRead[static_cast<size_t>(activeIndex)] || activeProgress >= 100;
    if (!activeFinished) {
      return activeIndex;
    }
    for (int i = activeIndex + 1; i < count; i++) {
      if (!chapterRead[static_cast<size_t>(i)]) return i;
    }
  }

  for (int i = 0; i < count; i++) {
    if (!chapterRead[static_cast<size_t>(i)]) return i;
  }

  return (activeIndex >= 0 && activeIndex < count) ? activeIndex : 0;
}

}  // namespace library
