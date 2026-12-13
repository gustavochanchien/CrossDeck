#pragma once

#include <algorithm>

namespace apps {

struct ListScrollMetrics {
  int totalItems = 0;
  int perPage = 1;
  int startIdx = 0;      // First visible item index
  int visibleCount = 0;  // Number of items currently shown
  int hiddenAbove = 0;   // Items strictly above the viewport
  int hiddenBelow = 0;   // Items strictly below the viewport
  int curPage = 1;       // 1-based page number
  int numPages = 1;      // Total page count
  bool overflows = false;
  int thumbY = 0;        // Scrollbar thumb top in pixels
  int thumbH = 0;        // Scrollbar thumb height in pixels
};

inline void computeScrollbarThumb(ListScrollMetrics& m, const int trackTop, const int trackHeight) {
  if (!m.overflows || trackHeight <= 0 || m.totalItems <= 0) {
    m.thumbY = trackTop;
    m.thumbH = 0;
    return;
  }

  const int minThumb = std::min(trackHeight, 18);
  m.thumbH = std::clamp((trackHeight * m.visibleCount) / m.totalItems, minThumb, trackHeight);

  if (m.hiddenBelow == 0) {
    m.thumbY = trackTop + trackHeight - m.thumbH;
  } else if (m.hiddenAbove == 0) {
    m.thumbY = trackTop;
  } else {
    const int proportionalY = trackTop + (m.startIdx * trackHeight) / m.totalItems;
    m.thumbY = std::clamp(proportionalY, trackTop, trackTop + trackHeight - m.thumbH);
  }
}

inline ListScrollMetrics computePagedScrollMetrics(const int totalItems, const int selectedIdx, const int perPage,
                                                   const int trackTop, const int trackHeight) {
  ListScrollMetrics m;
  m.totalItems = std::max(0, totalItems);
  m.perPage = std::max(1, perPage);
  if (m.totalItems == 0) return m;

  const int clampedSel = std::clamp(selectedIdx, 0, m.totalItems - 1);
  m.startIdx = (clampedSel / m.perPage) * m.perPage;
  const int endIdx = std::min(m.totalItems, m.startIdx + m.perPage);
  m.visibleCount = std::max(0, endIdx - m.startIdx);
  m.hiddenAbove = m.startIdx;
  m.hiddenBelow = std::max(0, m.totalItems - endIdx);
  m.curPage = clampedSel / m.perPage + 1;
  m.numPages = (m.totalItems + m.perPage - 1) / m.perPage;
  m.overflows = (m.totalItems > m.perPage);
  computeScrollbarThumb(m, trackTop, trackHeight);
  return m;
}

inline ListScrollMetrics computeRollingScrollMetrics(const int totalItems, const int selectedIdx, const int maxVisible,
                                                     const int trackTop, const int trackHeight) {
  ListScrollMetrics m;
  m.totalItems = std::max(0, totalItems);
  m.perPage = std::max(1, maxVisible);
  if (m.totalItems == 0) return m;

  const int clampedSel = std::clamp(selectedIdx, 0, m.totalItems - 1);
  const int maxStart = std::max(0, m.totalItems - m.perPage);
  m.startIdx = std::clamp(clampedSel - m.perPage + 1, 0, maxStart);
  const int endIdx = std::min(m.totalItems, m.startIdx + m.perPage);
  m.visibleCount = std::max(0, endIdx - m.startIdx);
  m.hiddenAbove = m.startIdx;
  m.hiddenBelow = std::max(0, m.totalItems - endIdx);
  m.curPage = clampedSel / m.perPage + 1;
  m.numPages = (m.totalItems + m.perPage - 1) / m.perPage;
  m.overflows = (m.totalItems > m.perPage);
  computeScrollbarThumb(m, trackTop, trackHeight);
  return m;
}

}  // namespace apps
