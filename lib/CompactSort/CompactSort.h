#pragma once

#include <cstddef>
#include <cstdint>
#include <utility>

// Compact, zero-allocation, non-recursive sorting helpers for ESP32-C3 flash
// headroom. Replacing std::stable_sort (merge-sort machinery + heap buffer)
// and std::sort (introsort + heapsort + insertion sort) on UI, index, and
// parser arrays saves ~1-4 KB of flash per element type with zero heap churn.
namespace compact {

// Move-aware stable insertion sort. Preserves relative order of equal elements
// with zero heap allocation; ideal for small lists (<= ~128 elements).
template <typename RandomIt, typename Less>
void stableSort(RandomIt first, RandomIt last, Less less) {
  const auto n = last - first;
  if (n < 2) return;
  for (auto i = first + 1; i != last; ++i) {
    auto value = std::move(*i);
    auto j = i;
    while (j != first && less(value, *(j - 1))) {
      *j = std::move(*(j - 1));
      --j;
    }
    *j = std::move(value);
  }
}

// Move-aware extended Ciura-gap shellsort. Non-recursive, zero heap allocation,
// ~O(n^1.2) practical performance across small to tens-of-thousands of items.
template <typename RandomIt, typename Less>
void sort(RandomIt first, RandomIt last, Less less) {
  const auto count = last - first;
  if (count < 2) return;
  const size_t n = static_cast<size_t>(count);
  static constexpr uint16_t kGaps[] = {7983, 3548, 1577, 701, 301, 132, 57, 23, 10, 4, 1};
  for (const size_t gap : kGaps) {
    if (gap >= n) continue;
    for (size_t i = gap; i < n; ++i) {
      auto value = std::move(first[i]);
      size_t j = i;
      while (j >= gap && less(value, first[j - gap])) {
        first[j] = std::move(first[j - gap]);
        j -= gap;
      }
      first[j] = std::move(value);
    }
  }
}

template <typename RandomIt>
void sort(RandomIt first, RandomIt last) {
  compact::sort(first, last, [](const auto& a, const auto& b) { return a < b; });
}

}  // namespace compact
