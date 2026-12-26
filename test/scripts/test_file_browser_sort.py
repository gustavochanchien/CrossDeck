#!/usr/bin/env python3
"""Host ASan/UBSan tests for #100 File Browser Sorting."""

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
#include <string>
#include <vector>

#include "util/FileBrowserSort.h"

int main() {
  using file_sort::FileMeta;
  using file_sort::SortField;
  using file_sort::SortSpec;

  const std::vector<std::string> baseNames = {
      "ch10.epub",
      "FolderB/",
      "ch2.epub",
      "manga.xtc",
      "FolderA/",
      "notes.txt",
      "alpha.epub",
  };
  const std::vector<FileMeta> baseMetas = {
      {5000, 200},  // ch10.epub
      {0, 100},     // FolderB/
      {12000, 500}, // ch2.epub
      {90000, 300}, // manga.xtc
      {0, 400},     // FolderA/
      {1000, 0},    // notes.txt (unset mtime)
      {5000, 0},    // alpha.epub (same size as ch10, unset mtime)
  };

  // 1. Name Ascending (default): folders first, natural numeric order (ch2 < ch10)
  {
    auto names = baseNames;
    file_sort::sortInPlace(names, baseMetas, SortSpec{SortField::Name, false});
    const std::vector<std::string> expected = {
        "FolderA/", "FolderB/", "alpha.epub", "ch2.epub", "ch10.epub", "manga.xtc", "notes.txt",
    };
    assert(names == expected);
  }

  // 2. Name Descending: folders still first, reversed within groups
  {
    auto names = baseNames;
    file_sort::sortInPlace(names, baseMetas, SortSpec{SortField::Name, true});
    const std::vector<std::string> expected = {
        "FolderB/", "FolderA/", "notes.txt", "manga.xtc", "ch10.epub", "ch2.epub", "alpha.epub",
    };
    assert(names == expected);
  }

  // 3. Modified Date Descending (Newest first): folders first by mtime, unset mtime ties break by natural Name
  {
    auto names = baseNames;
    file_sort::sortInPlace(names, baseMetas, SortSpec{SortField::Modified, true});
    const std::vector<std::string> expected = {
        "FolderA/", "FolderB/", "ch2.epub", "manga.xtc", "ch10.epub", "alpha.epub", "notes.txt",
    };
    assert(names == expected);
  }

  // 4. Modified Date Ascending (Oldest first)
  {
    auto names = baseNames;
    file_sort::sortInPlace(names, baseMetas, SortSpec{SortField::Modified, false});
    const std::vector<std::string> expected = {
        "FolderB/", "FolderA/", "alpha.epub", "notes.txt", "ch10.epub", "manga.xtc", "ch2.epub",
    };
    assert(names == expected);
  }

  // 5. Size Descending (Largest first): equal sizes (5000) tie-break by Name (alpha < ch10)
  {
    auto names = baseNames;
    file_sort::sortInPlace(names, baseMetas, SortSpec{SortField::Size, true});
    const std::vector<std::string> expected = {
        "FolderA/", "FolderB/", "manga.xtc", "ch2.epub", "alpha.epub", "ch10.epub", "notes.txt",
    };
    assert(names == expected);
  }

  // 6. Size Ascending (Smallest first)
  {
    auto names = baseNames;
    file_sort::sortInPlace(names, baseMetas, SortSpec{SortField::Size, false});
    const std::vector<std::string> expected = {
        "FolderA/", "FolderB/", "notes.txt", "alpha.epub", "ch10.epub", "ch2.epub", "manga.xtc",
    };
    assert(names == expected);
  }

  // 7. Type Ascending (grouped by extension: epub -> txt -> xtc, then Name)
  {
    auto names = baseNames;
    file_sort::sortInPlace(names, baseMetas, SortSpec{SortField::Type, false});
    const std::vector<std::string> expected = {
        "FolderA/", "FolderB/", "alpha.epub", "ch2.epub", "ch10.epub", "notes.txt", "manga.xtc",
    };
    assert(names == expected);
  }

  // 8. Type Descending (xtc -> txt -> epub) + applySelection direction toggling
  {
    auto names = baseNames;
    file_sort::sortInPlace(names, baseMetas, SortSpec{SortField::Type, true});
    const std::vector<std::string> expected = {
        "FolderA/", "FolderB/", "manga.xtc", "notes.txt", "alpha.epub", "ch2.epub", "ch10.epub",
    };
    assert(names == expected);

    const auto s1 = file_sort::applySelection(SortSpec{SortField::Name, false}, SortField::Modified);
    assert(s1.field == SortField::Modified && s1.descending);
    const auto s2 = file_sort::applySelection(s1, SortField::Modified);
    assert(s2.field == SortField::Modified && !s2.descending);
    assert(file_sort::clampSortField(99) == SortField::Name);
  }

  std::printf("FileBrowserSort C++ test PASSED (8/8 suites under ASan/UBSan)\n");
  return 0;
}
"""
    with tempfile.TemporaryDirectory() as tmp:
        src = Path(tmp) / "test_file_browser_sort.cpp"
        exe = Path(tmp) / "test_file_browser_sort"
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
    state_cpp = (ROOT / "src/CrossPointState.cpp").read_text(encoding="utf-8")
    assert '"fileBrowserSortField"' in state_cpp and '"fileBrowserSortDesc"' in state_cpp
    fb_cpp = (ROOT / "src/activities/home/FileBrowserActivity.cpp").read_text(encoding="utf-8")
    assert "file_sort::sortInPlace(files, metas, sortSpec)" in fb_cpp
    assert "file.modificationTime()" in fb_cpp
    assert "file.fileSize()" in fb_cpp
    print("Source invariants for #100 PASSED")


if __name__ == "__main__":
    run_cpp_harness()
    run_source_invariants()
