#pragma once

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace file_sort {

enum class SortField : uint8_t {
  Name = 0,
  Modified = 1,
  Size = 2,
  Type = 3,
  Count = 4,
};

struct SortSpec {
  SortField field = SortField::Name;
  bool descending = false;
};

struct FileMeta {
  uint32_t size = 0;
  uint32_t mtime = 0;  // Packed FAT date/time from HalFile::modificationTime()
};

inline bool defaultDescendingFor(const SortField field) {
  return field == SortField::Modified || field == SortField::Size;
}

inline SortField clampSortField(const uint8_t raw) {
  return raw < static_cast<uint8_t>(SortField::Count) ? static_cast<SortField>(raw) : SortField::Name;
}

// Toggle direction when selecting the active field; otherwise apply the field's natural default direction.
inline SortSpec applySelection(const SortSpec current, const SortField chosen) {
  if (chosen == current.field) {
    return SortSpec{chosen, !current.descending};
  }
  return SortSpec{chosen, defaultDescendingFor(chosen)};
}

// Natural case-insensitive ASCII comparison (e.g., "ch2.epub" < "ch10.epub").
inline int compareNaturalCi(const std::string_view a, const std::string_view b) {
  size_t ia = 0;
  size_t ib = 0;
  while (ia < a.size() && ib < b.size()) {
    const unsigned char ca = static_cast<unsigned char>(a[ia]);
    const unsigned char cb = static_cast<unsigned char>(b[ib]);
    if (std::isdigit(ca) && std::isdigit(cb)) {
      while (ia < a.size() && a[ia] == '0') ++ia;
      while (ib < b.size() && b[ib] == '0') ++ib;
      const size_t startA = ia;
      const size_t startB = ib;
      while (ia < a.size() && std::isdigit(static_cast<unsigned char>(a[ia]))) ++ia;
      while (ib < b.size() && std::isdigit(static_cast<unsigned char>(b[ib]))) ++ib;
      const size_t lenA = ia - startA;
      const size_t lenB = ib - startB;
      if (lenA != lenB) return lenA < lenB ? -1 : 1;
      for (size_t k = 0; k < lenA; ++k) {
        if (a[startA + k] != b[startB + k]) return a[startA + k] < b[startB + k] ? -1 : 1;
      }
      continue;
    }
    const int la = std::tolower(ca);
    const int lb = std::tolower(cb);
    if (la != lb) return la < lb ? -1 : 1;
    ++ia;
    ++ib;
  }
  if (a.size() != b.size()) return a.size() < b.size() ? -1 : 1;
  return 0;
}

inline std::string_view fileExtensionView(const std::string_view name) {
  if (name.empty() || name.back() == '/') return {};
  const size_t dot = name.rfind('.');
  if (dot == std::string_view::npos || dot == 0 || dot + 1 >= name.size()) return {};
  return name.substr(dot + 1);
}

inline int compareAsciiCi(const std::string_view a, const std::string_view b) {
  const size_t n = std::min(a.size(), b.size());
  for (size_t i = 0; i < n; ++i) {
    const int la = std::tolower(static_cast<unsigned char>(a[i]));
    const int lb = std::tolower(static_cast<unsigned char>(b[i]));
    if (la != lb) return la < lb ? -1 : 1;
  }
  if (a.size() != b.size()) return a.size() < b.size() ? -1 : 1;
  return 0;
}

// Sorts `names` in-place using matching `metas` (same length).
// Directories (trailing '/') always precede files in all sort modes.
// Uses a compact Ciura-gap shellsort instead of std::sort to avoid ~3 KB of
// introsort/heapsort template bloat on ESP32-C3 (n <= 500 sorts in < 0.2 ms).
inline void sortInPlace(std::vector<std::string>& names, const std::vector<FileMeta>& metas, const SortSpec spec) {
  const size_t n = names.size();
  if (n <= 1 || metas.size() != n) return;

  auto lessIdx = [&](const size_t lhsIdx, const size_t rhsIdx) -> bool {
    const std::string& a = names[lhsIdx];
    const std::string& b = names[rhsIdx];
    const bool aDir = !a.empty() && a.back() == '/';
    const bool bDir = !b.empty() && b.back() == '/';
    if (aDir != bDir) return aDir;

    const FileMeta& ma = metas[lhsIdx];
    const FileMeta& mb = metas[rhsIdx];

    if (aDir) {
      // Directories: sort by Modified when requested, otherwise by Name.
      if (spec.field == SortField::Modified && ma.mtime != mb.mtime) {
        return spec.descending ? (ma.mtime > mb.mtime) : (ma.mtime < mb.mtime);
      }
      const int cmp = compareNaturalCi(a, b);
      if (spec.field == SortField::Name && spec.descending) return cmp > 0;
      return cmp < 0;
    }

    switch (spec.field) {
      case SortField::Modified:
        if (ma.mtime != mb.mtime) {
          return spec.descending ? (ma.mtime > mb.mtime) : (ma.mtime < mb.mtime);
        }
        return compareNaturalCi(a, b) < 0;

      case SortField::Size:
        if (ma.size != mb.size) {
          return spec.descending ? (ma.size > mb.size) : (ma.size < mb.size);
        }
        return compareNaturalCi(a, b) < 0;

      case SortField::Type: {
        const int extCmp = compareAsciiCi(fileExtensionView(a), fileExtensionView(b));
        if (extCmp != 0) {
          return spec.descending ? (extCmp > 0) : (extCmp < 0);
        }
        return compareNaturalCi(a, b) < 0;
      }

      case SortField::Name:
      default: {
        const int cmp = compareNaturalCi(a, b);
        return spec.descending ? (cmp > 0) : (cmp < 0);
      }
    }
  };

  std::vector<uint16_t> order(n);
  for (size_t i = 0; i < n; ++i) order[i] = static_cast<uint16_t>(i);

  static constexpr size_t kGaps[] = {301, 132, 57, 23, 10, 4, 1};
  for (const size_t gap : kGaps) {
    for (size_t i = gap; i < n; ++i) {
      const uint16_t cur = order[i];
      size_t j = i;
      while (j >= gap && lessIdx(cur, order[j - gap])) {
        order[j] = order[j - gap];
        j -= gap;
      }
      order[j] = cur;
    }
  }

  std::vector<std::string> sorted;
  sorted.reserve(n);
  for (const uint16_t idx : order) {
    sorted.push_back(std::move(names[idx]));
  }
  names = std::move(sorted);
}

}  // namespace file_sort
