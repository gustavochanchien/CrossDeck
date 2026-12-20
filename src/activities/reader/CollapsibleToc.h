#pragma once

#include <cstdint>
#include <vector>

namespace epubtoc {

// Cap tree metadata at 2048 entries (~2 KB levels + 256 B bitset + <=4 KB visible map);
// larger TOCs fall back cleanly to flat mode without risking ESP32-C3 OOM.
static constexpr int MAX_TREE_ITEMS = 2048;

class CollapsibleToc {
 public:
  void clear() {
    totalCount_ = 0;
    nested_ = false;
    levels_.clear();
    levels_.shrink_to_fit();
    collapsedBits_.clear();
    collapsedBits_.shrink_to_fit();
    visible_.clear();
    visible_.shrink_to_fit();
  }

  template <typename GetLevelFn>
  int init(const int totalCount, GetLevelFn&& getLevel, const int currentTocIndex) {
    clear();
    if (totalCount <= 0) return 0;
    totalCount_ = totalCount;
    if (totalCount > MAX_TREE_ITEMS) {
      return clampRaw(currentTocIndex);
    }

    levels_.resize(static_cast<size_t>(totalCount));
    bool hasAnyNesting = false;
    for (int i = 0; i < totalCount; ++i) {
      const uint8_t lvl = static_cast<uint8_t>(getLevel(i));
      levels_[static_cast<size_t>(i)] = lvl;
      if (i > 0 && lvl > levels_[static_cast<size_t>(i - 1)]) {
        hasAnyNesting = true;
      }
    }

    if (!hasAnyNesting) {
      // Flat single-level TOC: keep zero memory overhead and identical rendering.
      levels_.clear();
      levels_.shrink_to_fit();
      return clampRaw(currentTocIndex);
    }

    nested_ = true;
    collapsedBits_.assign(static_cast<size_t>((totalCount + 7) / 8), 0);
    // Start with every parent collapsed so large omnibuses open compactly.
    for (int i = 0; i < totalCount; ++i) {
      if (hasChildren(i)) {
        setCollapsedBit(i, true);
      }
    }

    // Auto-expand the ancestor chain of currentTocIndex (and itself if it's a parent)
    // so the reader's current chapter is immediately visible and highlighted.
    const int cur = clampRaw(currentTocIndex);
    if (hasChildren(cur)) {
      setCollapsedBit(cur, false);
    }
    int anc = parentOf(cur);
    while (anc >= 0) {
      setCollapsedBit(anc, false);
      anc = parentOf(anc);
    }

    rebuildVisible();
    return visibleIndexOf(cur);
  }

  bool isNested() const { return nested_; }
  int totalCount() const { return totalCount_; }
  int visibleCount() const { return nested_ ? static_cast<int>(visible_.size()) : totalCount_; }

  int rawIndex(const int visibleIdx) const {
    if (!nested_) return visibleIdx;
    if (visibleIdx < 0 || visibleIdx >= static_cast<int>(visible_.size())) return -1;
    return static_cast<int>(visible_[static_cast<size_t>(visibleIdx)]);
  }

  int visibleIndexOf(const int rawIdx) const {
    if (!nested_) return clampRaw(rawIdx);
    for (size_t i = 0; i < visible_.size(); ++i) {
      if (static_cast<int>(visible_[i]) == rawIdx) return static_cast<int>(i);
    }
    return 0;
  }

  bool hasChildren(const int rawIdx) const {
    if (!nested_ || rawIdx < 0 || rawIdx + 1 >= totalCount_) return false;
    return levels_[static_cast<size_t>(rawIdx + 1)] > levels_[static_cast<size_t>(rawIdx)];
  }

  bool isCollapsed(const int rawIdx) const {
    if (!hasChildren(rawIdx)) return false;
    return (collapsedBits_[static_cast<size_t>(rawIdx) >> 3] & (1u << (rawIdx & 7))) != 0;
  }

  int parentOf(const int rawIdx) const {
    if (!nested_ || rawIdx <= 0 || rawIdx >= totalCount_) return -1;
    const uint8_t targetLevel = levels_[static_cast<size_t>(rawIdx)];
    for (int i = rawIdx - 1; i >= 0; --i) {
      if (levels_[static_cast<size_t>(i)] < targetLevel) {
        return i;
      }
    }
    return -1;
  }

  // Toggle collapse/expand on a parent row. Returns true if visibility changed.
  bool toggle(const int rawIdx) {
    if (!hasChildren(rawIdx)) return false;
    setCollapsedBit(rawIdx, !isCollapsed(rawIdx));
    rebuildVisible();
    return true;
  }

  // Expand a collapsed parent. Returns true if state changed.
  bool expand(const int rawIdx) {
    if (!hasChildren(rawIdx) || !isCollapsed(rawIdx)) return false;
    setCollapsedBit(rawIdx, false);
    rebuildVisible();
    return true;
  }

  // Collapse an expanded parent. Returns true if state changed.
  bool collapse(const int rawIdx) {
    if (!hasChildren(rawIdx) || isCollapsed(rawIdx)) return false;
    setCollapsedBit(rawIdx, true);
    rebuildVisible();
    return true;
  }

  // Prefix indicator for nested TOC rows (empty for flat TOCs).
  const char* indicatorFor(const int rawIdx) const {
    if (!nested_) return "";
    if (!hasChildren(rawIdx)) return "  ";
    return isCollapsed(rawIdx) ? "> " : "v ";
  }

 private:
  int totalCount_ = 0;
  bool nested_ = false;
  std::vector<uint8_t> levels_;
  std::vector<uint8_t> collapsedBits_;
  std::vector<uint16_t> visible_;

  int clampRaw(const int idx) const {
    if (totalCount_ <= 0) return 0;
    if (idx < 0) return 0;
    if (idx >= totalCount_) return totalCount_ - 1;
    return idx;
  }

  void setCollapsedBit(const int rawIdx, const bool collapsed) {
    const size_t byteIdx = static_cast<size_t>(rawIdx) >> 3;
    const uint8_t mask = static_cast<uint8_t>(1u << (rawIdx & 7));
    if (collapsed) {
      collapsedBits_[byteIdx] |= mask;
    } else {
      collapsedBits_[byteIdx] &= static_cast<uint8_t>(~mask);
    }
  }

  void rebuildVisible() {
    visible_.clear();
    if (!nested_) return;
    visible_.reserve(static_cast<size_t>(totalCount_));
    uint8_t hiddenAboveLevel = 0xFF;
    for (int i = 0; i < totalCount_; ++i) {
      const uint8_t lvl = levels_[static_cast<size_t>(i)];
      if (hiddenAboveLevel != 0xFF) {
        if (lvl > hiddenAboveLevel) {
          continue;
        }
        hiddenAboveLevel = 0xFF;
      }
      visible_.push_back(static_cast<uint16_t>(i));
      if (isCollapsed(i)) {
        hiddenAboveLevel = lvl;
      }
    }
  }
};

}  // namespace epubtoc
