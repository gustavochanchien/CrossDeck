#!/usr/bin/env python3
"""Host ASan/UBSan tests for BoundedFileList.h and image-viewer / watchdog invariants (#13)."""

from pathlib import Path
import re
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]

CPP_HARNESS = r"""
#include <algorithm>
#include <cassert>
#include <string>
#include <vector>

#include "util/BoundedFileList.h"

int main() {
  using namespace bounded_list;

  // 1. 5,000-photo folder stays strictly bounded to MAX_SIBLING_IMAGES and <= MAX_SIBLING_BYTES,
  //    while keeping the opened target photo even when it appears at index 4999.
  {
    std::vector<std::string> siblings;
    BoundedListCollector c{MAX_SIBLING_IMAGES, MAX_SIBLING_BYTES};
    for (int i = 0; i < 5000; ++i) {
      c.tryPush(siblings, "IMG_20260101_" + std::to_string(i) + ".jpg");
    }
    assert(c.truncated);
    assert(c.totalSeen == 5000);
    assert(siblings.size() <= MAX_SIBLING_IMAGES);
    assert(c.bytesUsed <= MAX_SIBLING_BYTES);

    const std::string target = "IMG_20260101_4999.jpg";
    c.ensureRequired(siblings, target);
    assert(siblings.size() <= MAX_SIBLING_IMAGES);
    assert(std::find(siblings.begin(), siblings.end(), target) != siblings.end());
  }

  // 2. Very long filenames are also bounded by total heap bytes (not just entry count).
  {
    std::vector<std::string> entries;
    BoundedListCollector c{MAX_BROWSER_ENTRIES, MAX_BROWSER_BYTES};
    for (int i = 0; i < 400; ++i) {
      c.tryPush(entries, std::string(200, 'x') + "_" + std::to_string(i) + ".epub");
    }
    assert(c.truncated);
    assert(c.totalSeen == 400);
    assert(c.bytesUsed <= MAX_BROWSER_BYTES);
    assert(entries.size() < 200);
  }

  return 0;
}
"""


def main() -> None:
    with tempfile.TemporaryDirectory() as tmp:
        src = Path(tmp) / "test_bounded_file_list.cpp"
        exe = Path(tmp) / "test_bounded_file_list"
        src.write_text(CPP_HARNESS, encoding="utf-8")
        subprocess.run(
            [
                "c++",
                "-std=c++17",
                "-O1",
                "-g",
                "-fsanitize=address,undefined",
                "-fno-omit-frame-pointer",
                f"-I{ROOT / 'src'}",
                str(src),
                "-o",
                str(exe),
            ],
            check=True,
        )
        subprocess.run([str(exe)], check=True)

    # Verify BmpViewerActivity draws in render() (not onEnter()) and coalesces navigation
    bmp_h = (ROOT / "src/activities/util/BmpViewerActivity.h").read_text(encoding="utf-8")
    bmp_cpp = (ROOT / "src/activities/util/BmpViewerActivity.cpp").read_text(encoding="utf-8")
    assert "void render(RenderLock&& lock) override;" in bmp_h
    assert "void BmpViewerActivity::render(RenderLock&&)" in bmp_cpp
    assert "applyPendingNavigation()" in bmp_cpp

    # Verify both main loop and render task subscribe to TWDT
    main_cpp = (ROOT / "src/main.cpp").read_text(encoding="utf-8")
    act_cpp = (ROOT / "src/activities/ActivityManager.cpp").read_text(encoding="utf-8")
    assert "configureTaskWatchdog(" in main_cpp and "subscribeCurrentTaskToWatchdog();" in main_cpp
    assert "subscribeCurrentTaskToWatchdog();" in act_cpp and "pdMS_TO_TICKS(5000)" in act_cpp

    # The render task subscribes as soon as setupDisplayAndFonts() creates it, and
    # setup() can wait on its first render (silent restart into the reader). The
    # 30 s budget must be configured before that, or the first render runs under
    # the 5 s sdkconfig default (X3 TASK_WDT opening an EPUB with a cover image).
    setup_start = main_cpp.index("\nvoid setup() {")
    setup_body = re.sub(r"//[^\n]*", "", main_cpp[setup_start : main_cpp.index("\n}\n", setup_start)])
    configure_at = setup_body.find("configureTaskWatchdog(30000);")
    assert configure_at != -1, "setup() must configure the 30 s task watchdog"
    for later in ("setupDisplayAndFonts(", "requestUpdateAndWait();", "subscribeCurrentTaskToWatchdog();"):
        assert later in setup_body, later
        assert configure_at < setup_body.index(later), f"configureTaskWatchdog must precede {later} in setup()"
    assert "activityManager.begin();" in main_cpp[: setup_start], "render task must start from setupDisplayAndFonts()"

    print("ALL bounded file list, image viewer, and watchdog tests PASSED.")


if __name__ == "__main__":
    main()
