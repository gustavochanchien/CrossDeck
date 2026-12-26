#!/usr/bin/env python3
"""Host C++ unit test + static regression guard for deadline-driven idle wait."""

from pathlib import Path
import os
import subprocess
import tempfile

REPO = Path(__file__).resolve().parents[2]

TEST_CPP = r"""
#include <cassert>
#include <cstdio>

#include "util/IdleWaitPolicy.h"

int main() {
  using namespace idlepolicy;

  // Early idle window (just entered idle, POF / turbo settle may fire soon)
  {
    IdleWaitInput in;
    in.idleElapsedMs = 3000;
    in.earlyIdleWindowMs = 5500;
    in.sleepTimeoutMs = 600000;
    assert(computeIdleWaitMs(in) == 250);
  }

  // Steady-state idle caps at 500 ms backstop
  {
    IdleWaitInput in;
    in.idleElapsedMs = 15000;
    in.sleepTimeoutMs = 600000;
    assert(computeIdleWaitMs(in) == 500);
  }

  // Auto-sleep deadline clamps wait tightly
  {
    IdleWaitInput in;
    in.idleElapsedMs = 599880;
    in.sleepTimeoutMs = 600000;
    assert(computeIdleWaitMs(in) == 120);
  }

  // Past auto-sleep deadline returns minPollDelayMs
  {
    IdleWaitInput in;
    in.idleElapsedMs = 600000;
    in.sleepTimeoutMs = 600000;
    in.minPollDelayMs = 10;
    assert(computeIdleWaitMs(in) == 10);
  }

  // Polled touch boards stay capped at 50 ms
  {
    IdleWaitInput in;
    in.idleElapsedMs = 15000;
    in.sleepTimeoutMs = 600000;
    in.hasPolledTouch = true;
    assert(computeIdleWaitMs(in) == 50);
  }

  // Active polled sensor (e.g. tilt page turn IMU) stays capped at 50 ms (20 Hz)
  {
    IdleWaitInput in;
    in.idleElapsedMs = 15000;
    in.sleepTimeoutMs = 600000;
    in.hasPolledSensor = true;
    assert(computeIdleWaitMs(in) == 50);
  }

  std::puts("IdleWaitPolicy host C++ tests PASSED");
  return 0;
}
"""


def main() -> int:
    cxx = os.environ.get("CXX", "c++")
    with tempfile.TemporaryDirectory() as td:
        src = Path(td) / "test_idle_wait.cpp"
        exe = Path(td) / "test_idle_wait"
        src.write_text(TEST_CPP, encoding="utf-8")
        subprocess.run(
            [
                cxx,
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
    assert "while (millis() - idleStart < 50)" not in main_cpp, "main.cpp must not hardcode 50 ms idle loop"

    print("IdleWaitDeadlineRegression PASSED")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
