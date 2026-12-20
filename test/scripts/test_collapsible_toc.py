#!/usr/bin/env python3
"""Host ASan/UBSan tests for #101 Collapsible Nested EPUB Table of Contents."""

import os
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]


def run_cpp_harness() -> None:
    harness = r"""
#include <cassert>
#include <cstdio>
#include <cstring>
#include <vector>

#include "activities/reader/CollapsibleToc.h"

int main() {
  using epubtoc::CollapsibleToc;

  // 1. Flat single-level TOC stays non-nested with no chevron indicators
  {
    const std::vector<uint8_t> levels = {1, 1, 1, 1};
    CollapsibleToc toc;
    const int vis = toc.init(static_cast<int>(levels.size()), [&](int i) { return levels[i]; }, 2);
    assert(!toc.isNested());
    assert(toc.visibleCount() == 4);
    assert(vis == 2);
    assert(std::strcmp(toc.indicatorFor(0), "") == 0);
    assert(toc.rawIndex(2) == 2);
  }

  // 2. 3-level nested omnibus: only ancestor chain of currentTocIndex auto-expands
  // 0: Book 1 (L1)
  //   1: Part 1 (L2)
  //     2: Ch 1 (L3)
  //     3: Ch 2 (L3)
  //   4: Part 2 (L2)
  //     5: Ch 3 (L3) <-- currentTocIndex
  // 6: Book 2 (L1)
  //   7: Ch 4 (L2)
  {
    const std::vector<uint8_t> levels = {1, 2, 3, 3, 2, 3, 1, 2};
    CollapsibleToc toc;
    const int vis = toc.init(static_cast<int>(levels.size()), [&](int i) { return levels[i]; }, 5);
    assert(toc.isNested());
    // Visible should be: Book 1 (0, expanded), Part 1 (1, collapsed), Part 2 (4, expanded), Ch 3 (5), Book 2 (6, collapsed)
    const std::vector<int> expectedInit = {0, 1, 4, 5, 6};
    assert(toc.visibleCount() == static_cast<int>(expectedInit.size()));
    for (size_t i = 0; i < expectedInit.size(); ++i) {
      assert(toc.rawIndex(static_cast<int>(i)) == expectedInit[i]);
    }
    assert(vis == 3);  // Ch 3 is at visible row 3
    assert(std::strcmp(toc.indicatorFor(0), "v ") == 0);
    assert(std::strcmp(toc.indicatorFor(1), "> ") == 0);
    assert(std::strcmp(toc.indicatorFor(4), "v ") == 0);
    assert(std::strcmp(toc.indicatorFor(5), "  ") == 0);
    assert(std::strcmp(toc.indicatorFor(6), "> ") == 0);
    assert(toc.parentOf(5) == 4);
    assert(toc.parentOf(4) == 0);
    assert(toc.parentOf(0) == -1);

    // Expand Part 1 (raw 1) -> reveals Ch 1 (2) and Ch 2 (3)
    assert(toc.expand(1));
    assert(toc.visibleCount() == 7);
    assert(toc.rawIndex(2) == 2 && toc.rawIndex(3) == 3);

    // Collapse Book 1 (raw 0) -> hides all descendants (1..5), leaves [0, 6]
    assert(toc.collapse(0));
    assert(toc.visibleCount() == 2);
    assert(toc.rawIndex(0) == 0 && toc.rawIndex(1) == 6);

    // Toggle Book 1 back open -> remembers Part 1 & Part 2 expanded state
    assert(toc.toggle(0));
    assert(toc.visibleCount() == 7);

    // Toggling a leaf (Ch 3 = raw 5) is a no-op
    assert(!toc.toggle(5));
  }

  // 3. Oversized TOC (> MAX_TREE_ITEMS) gracefully falls back to flat mode
  {
    CollapsibleToc toc;
    const int big = epubtoc::MAX_TREE_ITEMS + 10;
    const int vis = toc.init(big, [](int i) { return static_cast<uint8_t>((i % 2) + 1); }, 100);
    assert(!toc.isNested());
    assert(toc.visibleCount() == big);
    assert(vis == 100);
  }

  std::printf("CollapsibleToc C++ test PASSED (3/3 suites under ASan/UBSan)\n");
  return 0;
}
"""
    with tempfile.TemporaryDirectory() as tmp:
        src = Path(tmp) / "test_collapsible_toc.cpp"
        exe = Path(tmp) / "test_collapsible_toc"
        src.write_text(harness, encoding="utf-8")
        cmd = [
            os.environ.get("CXX", "c++"),
            "-std=c++20",
            "-Wall",
            "-Wextra",
            "-Werror",
            "-fsanitize=address,undefined",
            "-fno-omit-frame-pointer",
            f"-I{ROOT / 'src'}",
            str(src),
            "-o",
            str(exe),
        ]
        build = subprocess.run(cmd, capture_output=True, text=True, check=False)
        if build.returncode != 0:
            sys.stderr.write(build.stdout + build.stderr)
            sys.exit(build.returncode)
        run = subprocess.run([str(exe)], capture_output=True, text=True, check=False)
        if run.returncode != 0:
            sys.stderr.write(run.stdout + run.stderr)
            sys.exit(run.returncode)
        print(run.stdout.strip())


def run_source_invariants() -> None:
    cpp = (ROOT / "src/activities/reader/EpubReaderChapterSelectionActivity.cpp").read_text(encoding="utf-8")
    assert "if (tocItem.spineIndex == -1)" in cpp and "if (tocTree.toggle(rawIdx))" in cpp, (
        "Container-only TOC parent (spineIndex == -1) must toggle expand/collapse instead of cancelling"
    )
    assert "tocTree.expand(rawIdx)" in cpp and "tocTree.collapse(rawIdx)" in cpp
    assert "tocTree.clear();" in cpp
    print("Source invariants for #101 PASSED")


if __name__ == "__main__":
    run_cpp_harness()
    run_source_invariants()
