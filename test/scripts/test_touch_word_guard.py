#!/usr/bin/env python3
"""Host ASan/UBSan tests for #64 Touch Word-Selection Guard & Bezel Palm Rejection."""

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

#include "activities/reader/TouchWordGuard.h"

int main() {
  // 1. Palm margin pixel mapping & boundary checks (portrait 480x800 and landscape 800x480)
  assert(touchword::palmMarginPixels(0) == 0);
  assert(touchword::palmMarginPixels(1) == 12);
  assert(touchword::palmMarginPixels(2) == 24);
  assert(touchword::palmMarginPixels(99) == 0);

  assert(!touchword::isInPalmMargin(0, 0, 480, 800, 0));
  assert(touchword::isInPalmMargin(11, 400, 480, 800, 12));
  assert(!touchword::isInPalmMargin(12, 400, 480, 800, 12));
  assert(touchword::isInPalmMargin(468, 400, 480, 800, 12));
  assert(!touchword::isInPalmMargin(467, 400, 480, 800, 12));
  assert(touchword::isInPalmMargin(240, 23, 480, 800, 24));
  assert(!touchword::isInPalmMargin(240, 24, 480, 800, 24));
  assert(touchword::isInPalmMargin(240, 776, 480, 800, 24));
  assert(!touchword::isInPalmMargin(240, 775, 480, 800, 24));
  // Landscape check
  assert(touchword::isInPalmMargin(788, 240, 800, 480, 12));
  assert(!touchword::isInPalmMargin(787, 240, 800, 480, 12));

  // 2. Mode::Off blocks all standard long-press triggers; Mode::Standard respects palm margin
  assert(!touchword::allowStandardLongPress(0, 240, 400, 480, 800, 0));
  assert(!touchword::allowStandardLongPress(1, 240, 400, 480, 800, 0));
  assert(touchword::allowStandardLongPress(2, 240, 400, 480, 800, 0));
  assert(touchword::allowStandardLongPress(2, 5, 400, 480, 800, 0));
  assert(!touchword::allowStandardLongPress(2, 5, 400, 480, 800, 1));
  assert(!touchword::allowStandardLongPress(2, 20, 400, 480, 800, 2));
  assert(touchword::allowStandardLongPress(2, 30, 400, 480, 800, 2));

  // 3. DeliberateHoldGuard: requires >= 600 ms stationary hold (< 12 px drift), fires once per contact
  {
    touchword::DeliberateHoldGuard guard;
    int ox = -1, oy = -1;
    assert(!guard.update(true, 200, 300, 1000, 480, 800, 1, ox, oy));
    assert(!guard.update(true, 205, 304, 1599, 480, 800, 1, ox, oy));  // 599 ms, drift ~6.4 px
    assert(guard.update(true, 205, 304, 1600, 480, 800, 1, ox, oy));   // 600 ms -> fires at anchor
    assert(ox == 200 && oy == 300);
    // Does not re-fire while same contact stays down
    assert(!guard.update(true, 205, 304, 2500, 480, 800, 1, ox, oy));
    // Resets on lift
    assert(!guard.update(false, 0, 0, 2550, 480, 800, 1, ox, oy));
    assert(!guard.update(true, 180, 260, 2600, 480, 800, 1, ox, oy));
    assert(guard.update(true, 180, 260, 3200, 480, 800, 1, ox, oy));
    assert(ox == 180 && oy == 260);
  }

  // 4. Drift >= 12 px suppresses contact even if finger returns to anchor
  {
    touchword::DeliberateHoldGuard guard;
    int ox = -1, oy = -1;
    assert(!guard.update(true, 200, 300, 1000, 480, 800, 0, ox, oy));
    assert(!guard.update(true, 212, 300, 1200, 480, 800, 0, ox, oy));  // 12 px drift -> suppressed
    assert(!guard.update(true, 200, 300, 1700, 480, 800, 0, ox, oy));  // back at anchor, still suppressed
  }

  // 5. Bezel touch-down suppressed even if finger slides inward
  {
    touchword::DeliberateHoldGuard guard;
    int ox = -1, oy = -1;
    assert(!guard.update(true, 8, 300, 1000, 480, 800, 1, ox, oy));    // inside 12 px bezel
    assert(!guard.update(true, 10, 300, 1700, 480, 800, 1, ox, oy));
  }

  // 6. Unsigned millis() wrap-around safety
  {
    touchword::DeliberateHoldGuard guard;
    int ox = -1, oy = -1;
    const unsigned long start = static_cast<unsigned long>(-200UL);
    assert(!guard.update(true, 200, 300, start, 480, 800, 0, ox, oy));
    assert(!guard.update(true, 200, 300, start + 599UL, 480, 800, 0, ox, oy));
    assert(guard.update(true, 200, 300, start + 600UL, 480, 800, 0, ox, oy));
  }

  std::printf("TouchWordGuard C++ test PASSED (6/6 suites under ASan/UBSan)\n");
  return 0;
}
"""
    with tempfile.TemporaryDirectory() as tmp:
        src = Path(tmp) / "test_touch_word_guard.cpp"
        exe = Path(tmp) / "test_touch_word_guard"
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
    settings_list = (ROOT / "src/SettingsList.cpp").read_text(encoding="utf-8")
    touch_idx = settings_list.find("if (BoardConfig::hasTouch())")
    assert touch_idx != -1
    touch_block = settings_list[touch_idx : touch_idx + 900]
    assert '"touchWordSelection"' in touch_block, "touchWordSelection must be gated by BoardConfig::hasTouch()"
    assert '"touchPalmMargin"' in touch_block, "touchPalmMargin must be gated by BoardConfig::hasTouch()"

    reader_cpp = (ROOT / "src/activities/reader/EpubReaderActivity.cpp").read_text(encoding="utf-8")
    assert "SETTINGS.touchWordSelection == CrossPointSettings::TOUCH_WORD_STANDARD" in reader_cpp
    assert "SETTINGS.touchWordSelection == CrossPointSettings::TOUCH_WORD_LONG_PRESS" in reader_cpp
    assert "touchword::allowStandardLongPress(" in reader_cpp
    assert "touchWordGuard.update(" in reader_cpp
    print("Source invariants for #64 PASSED")


if __name__ == "__main__":
    run_cpp_harness()
    run_source_invariants()
