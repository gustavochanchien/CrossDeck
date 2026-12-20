#!/usr/bin/env python3
"""Host ASan/UBSan tests for #99 Separate Horizontal & Vertical Reader Margins."""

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

#include "util/MarginMigration.h"

int main() {
  // 1. Fresh install (no keys) -> defaults to 5/5, not migrated
  {
    const auto r = margins::resolveMargins(false, 0, false, 0, false, 0);
    assert(r.horizontal == 5 && r.vertical == 5 && !r.migrated);
  }

  // 2. Legacy settings.json with only screenMargin=20 -> migrates both H and V to 20
  {
    const auto r = margins::resolveMargins(true, 20, false, 0, false, 0);
    assert(r.horizontal == 20 && r.vertical == 20 && r.migrated);
  }

  // 3. Explicit H/V margins override legacy screenMargin without flagging migration
  {
    const auto r = margins::resolveMargins(true, 20, true, 10, true, 30);
    assert(r.horizontal == 10 && r.vertical == 30 && !r.migrated);
  }

  // 4. Partial migration (only horizontal set, legacy present) -> fills vertical from legacy
  {
    const auto r = margins::resolveMargins(true, 15, true, 10, false, 0);
    assert(r.horizontal == 10 && r.vertical == 15 && r.migrated);
  }

  // 5. Out-of-range values clamp safely to 5..40
  {
    const auto r = margins::resolveMargins(true, 99, true, 1, true, 120);
    assert(r.horizontal == 5 && r.vertical == 40);
    const auto rLeg = margins::resolveMargins(true, 200, false, 0, false, 0);
    assert(rLeg.horizontal == 40 && rLeg.vertical == 40 && rLeg.migrated);
  }

  std::printf("SeparateMargins C++ test PASSED (5/5 suites under ASan/UBSan)\n");
  return 0;
}
"""
    with tempfile.TemporaryDirectory() as tmp:
        src = Path(tmp) / "test_separate_margins.cpp"
        exe = Path(tmp) / "test_separate_margins"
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
    reader_cpp = (ROOT / "src/activities/reader/EpubReaderActivity.cpp").read_text(encoding="utf-8")
    assert "SETTINGS.screenMargin;" not in reader_cpp and "SETTINGS.screenMargin," not in reader_cpp, (
        "EpubReaderActivity must use screenMarginHorizontal/screenMarginVertical everywhere, not legacy screenMargin"
    )
    assert "SETTINGS.screenMarginHorizontal" in reader_cpp
    assert "SETTINGS.screenMarginVertical" in reader_cpp

    preview_cpp = (ROOT / "src/activities/settings/TextSettingsPreview.cpp").read_text(encoding="utf-8")
    assert "SETTINGS.screenMarginHorizontal" in preview_cpp
    assert "SETTINGS.screenMarginVertical" in preview_cpp

    settings_list = (ROOT / "src/SettingsList.cpp").read_text(encoding="utf-8")
    assert '"screenMarginHorizontal"' in settings_list
    assert '"screenMarginVertical"' in settings_list
    print("Source invariants for #99 PASSED")


if __name__ == "__main__":
    run_cpp_harness()
    run_source_invariants()
