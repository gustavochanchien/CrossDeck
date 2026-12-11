#!/usr/bin/env python3
"""Regression guard & host unit tests for deadline-driven idle wait policy and
digital-button dynamic light-sleep gating."""

from __future__ import annotations

import subprocess
import tempfile
from pathlib import Path

REPO = Path(__file__).resolve().parents[2]

TEST_CPP = r"""
#include <util/IdleWaitPolicy.h>
#include <cassert>
#include <cstdio>

int main() {
  using idlepolicy::computeIdleWaitMs;
  using idlepolicy::IdleWaitInput;

  // 1. Early idle (< 2500 ms) caps at 250 ms so idle panel POF / settle runs promptly.
  {
    IdleWaitInput in;
    in.idleElapsedMs = 1100;
    in.sleepTimeoutMs = 600000;
    assert(computeIdleWaitMs(in) == 250);
  }

  // 2. Steady idle (>= 2500 ms) relaxes to 500 ms backstop (10x fewer wakeups than 50 ms).
  {
    IdleWaitInput in;
    in.idleElapsedMs = 5000;
    in.sleepTimeoutMs = 600000;
    assert(computeIdleWaitMs(in) == 500);
  }

  // 3. Approaching auto-sleep deadline clamps wait to exact remaining time.
  {
    IdleWaitInput in;
    in.idleElapsedMs = 599880;
    in.sleepTimeoutMs = 600000;
    assert(computeIdleWaitMs(in) == 120);
  }

  // 4. Past auto-sleep deadline clamps safely to floorMs (minPollDelayMs).
  {
    IdleWaitInput in;
    in.idleElapsedMs = 605000;
    in.sleepTimeoutMs = 600000;
    in.minPollDelayMs = 10;
    assert(computeIdleWaitMs(in) == 10);
  }

  // 5. Auto-sleep disabled (sleepTimeoutMs == 0) uses steady 500 ms backstop.
  {
    IdleWaitInput in;
    in.idleElapsedMs = 10000;
    in.sleepTimeoutMs = 0;
    assert(computeIdleWaitMs(in) == 500);
  }

  // 6. Polled capacitive touch builds preserve the conservative 50 ms cap.
  {
    IdleWaitInput in;
    in.idleElapsedMs = 10000;
    in.sleepTimeoutMs = 600000;
    in.hasPolledTouch = true;
    assert(computeIdleWaitMs(in) == 50);
  }

  std::puts("IdleWaitPolicy host C++ tests PASSED");
  return 0;
}
"""


def main() -> int:
    with tempfile.TemporaryDirectory() as td:
        src = Path(td) / "test_idle_wait.cpp"
        exe = Path(td) / "test_idle_wait"
        src.write_text(TEST_CPP, encoding="utf-8")
        subprocess.run(
            [
                "c++",
                "-std=c++17",
                "-Wall",
                "-Wextra",
                "-Werror",
                f"-I{REPO / 'src'}",
                str(src),
                "-o",
                str(exe),
            ],
            check=True,
        )
        subprocess.run([str(exe)], check=True)

    main_cpp = (REPO / "src" / "main.cpp").read_text(encoding="utf-8")
    assert "idlepolicy::computeIdleWaitMs(" in main_cpp, "main.cpp must use idlepolicy::computeIdleWaitMs()"
    assert "waitForInput(50);" not in main_cpp, "main.cpp must not hardcode waitForInput(50)"

    print("IdleWaitDeadlineRegression PASSED")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
