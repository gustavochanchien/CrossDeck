#!/usr/bin/env python3
"""Host ASan/UBSan regression tests for FileBrowserSafety.h and FileBrowserActivity invariants."""

from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]

CPP_HARNESS = r"""
#include <cassert>
#include <string>

#include "util/FileBrowserSafety.h"

int main() {
  using namespace file_browser_safety;

  // FAT32 max UTF-8 LFN buffer (255 UTF-16 units = 765 UTF-8 bytes + NUL)
  static_assert(MAX_FAT_UTF8_NAME_BUF >= 766, "Must fit longest FAT32 UTF-8 filename");

  // Empty/blank/special names must never be treated as valid directory entries
  assert(!isValidDirEntryName(nullptr));
  assert(!isValidDirEntryName(""));
  assert(!isValidDirEntryName("."));
  assert(!isValidDirEntryName(".."));
  assert(!isValidDirEntryName("foo/bar"));
  assert(!isValidDirEntryName("foo\\bar"));
  assert(isValidDirEntryName("Normal Book.epub"));
  assert(isValidDirEntryName("日本語の本.epub"));

  // Blank-named folder entry ("/") must be rejected so Delete never wipes current folder (L-31 / ACT-01)
  std::string target;
  assert(!resolveDeleteTarget("/Books", "", target));
  assert(!resolveDeleteTarget("/Books", "/", target));
  assert(!resolveDeleteTarget("/Books", ".", target));
  assert(!resolveDeleteTarget("/Books", "./", target));
  assert(!resolveDeleteTarget("/Books", "..", target));
  assert(!resolveDeleteTarget("/Books", "../", target));
  assert(!resolveDeleteTarget("/", "/", target));

  // Firmware-owned / system folders must be protected from on-device delete (ACT-02)
  assert(isProtectedFirmwarePath("/"));
  assert(isProtectedFirmwarePath("/.crosspoint"));
  assert(isProtectedFirmwarePath("/.CROSSPOINT/settings.json"));
  assert(isProtectedFirmwarePath("/.crossink"));
  assert(isProtectedFirmwarePath("/.CrossInk/anki/decks.json"));
  assert(isProtectedFirmwarePath("/System Volume Information"));
  assert(!isProtectedFirmwarePath("/Books"));
  assert(!isProtectedFirmwarePath("/Books/novel.epub"));

  assert(!resolveDeleteTarget("/", ".crosspoint/", target));
  assert(!resolveDeleteTarget("/", ".crossink/", target));
  assert(!resolveDeleteTarget("/.crosspoint", "settings.json", target));
  assert(!resolveDeleteTarget("/.crossink/apps", "demo/", target));

  // Legitimate user files & folders resolve cleanly
  assert(resolveDeleteTarget("/Books", "SciFi/", target));
  assert(target == "/Books/SciFi");
  assert(resolveDeleteTarget("/", "novel.epub", target));
  assert(target == "/novel.epub");

  // Folder delete subtitle reports item counts and hidden items clearly
  assert(formatFolderDeleteSubtitle("SciFi/", 0, 0, false) == "SciFi/ (empty)");
  assert(formatFolderDeleteSubtitle("SciFi/", 1, 0, false) == "SciFi/ (1 item)");
  assert(formatFolderDeleteSubtitle("SciFi/", 12, 3, false) == "SciFi/ (12 items, 3 hidden)");
  assert(formatFolderDeleteSubtitle("SciFi/", 500, 2, true) == "SciFi/ (500+ items, 2 hidden)");

  return 0;
}
"""


def main() -> None:
    with tempfile.TemporaryDirectory() as tmp:
        src = Path(tmp) / "test_file_browser_safety.cpp"
        exe = Path(tmp) / "test_file_browser_safety"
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

    fb_cpp = (ROOT / "src/activities/home/FileBrowserActivity.cpp").read_text(encoding="utf-8")
    assert "isValidDirEntryName(fileNameBuffer.get())" in fb_cpp
    assert "resolveDeleteTarget(basepath, entry, fullPath)" in fb_cpp
    assert "isProtectedFirmwarePath(normTarget)" in fb_cpp
    assert "props.partialTrailingRow = false;" in fb_cpp
    assert "countFolderEntries(" in fb_cpp
    print("ALL file browser delete-safety tests PASSED.")


if __name__ == "__main__":
    main()
