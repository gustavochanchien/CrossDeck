#!/usr/bin/env python3
"""Regression tests for WebDAV MOVE/COPY FAT32 path safety (L-29, NET-05, NET-06)."""

from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]

CPP_HARNESS = r"""
#include <cassert>
#include <cstdio>
#include <map>
#include <string>

#include "network/WebDavPathUtils.h"

// Minimal case-insensitive, trailing-dot-trimming fake FAT32 volume mirroring SdFat.
struct FakeFatVolume {
  // key: lowercased canonical path -> {displayPath, contents}
  std::map<std::string, std::pair<std::string, std::string>> files;

  bool exists(const std::string& p) const {
    return files.count(webdav::canonicalizeFatPath(p.c_str(), true)) > 0;
  }

  void create(const std::string& p, const std::string& data) {
    const std::string key = webdav::canonicalizeFatPath(p.c_str(), true);
    const std::string disp = webdav::canonicalizeFatPath(p.c_str(), false);
    files[key] = {disp, data};
  }

  bool remove(const std::string& p) {
    return files.erase(webdav::canonicalizeFatPath(p.c_str(), true)) > 0;
  }

  bool rename(const std::string& from, const std::string& to) {
    const std::string kFrom = webdav::canonicalizeFatPath(from.c_str(), true);
    const std::string kTo = webdav::canonicalizeFatPath(to.c_str(), true);
    auto it = files.find(kFrom);
    if (it == files.end()) return false;
    if (kFrom != kTo && files.count(kTo)) return false;
    auto entry = it->second;
    entry.first = webdav::canonicalizeFatPath(to.c_str(), false);
    files.erase(it);
    files[kTo] = entry;
    return true;
  }
};

// Mirrors WebDAVHandler::handleMove decision logic over the fake FAT volume.
static int simulateMove(FakeFatVolume& vol, const std::string& src, const std::string& dst, bool overwrite = true) {
  if (webdav::isSubtreePath(src.c_str(), dst.c_str())) return 403;
  if (!vol.exists(src)) return 404;
  if (webdav::isSameFatPath(src.c_str(), dst.c_str())) {
    if (webdav::isSameTrimmedCaseSensitive(src.c_str(), dst.c_str())) return 204;
    const std::string trimmedDst = webdav::canonicalizeFatPath(dst.c_str(), false);
    const std::string tmp = src + ".davren";
    if (!vol.rename(src, tmp)) return 500;
    if (!vol.rename(tmp, trimmedDst)) {
      vol.rename(tmp, src);
      return 500;
    }
    return 204;
  }
  const bool dstExists = vol.exists(dst);
  if (dstExists && !overwrite) return 412;
  if (dstExists) vol.remove(dst);
  return vol.rename(src, dst) ? (dstExists ? 204 : 201) : 500;
}

static int simulateCopy(FakeFatVolume& vol, const std::string& src, const std::string& dst, bool overwrite = true) {
  if (!vol.exists(src)) return 404;
  if (webdav::isSameFatPath(src.c_str(), dst.c_str())) return 204;
  const bool dstExists = vol.exists(dst);
  if (dstExists && !overwrite) return 412;
  const std::string data = vol.files.at(webdav::canonicalizeFatPath(src.c_str(), true)).second;
  vol.create(dst, data);
  return dstExists ? 204 : 201;
}

int main() {
  // Unit assertions on canonicalization & subtree checks
  assert(webdav::isSameFatPath("/Books/book.epub", "/Books/Book.epub"));
  assert(webdav::isSameFatPath("/Books/book.epub", "/Books/book.epub."));
  assert(webdav::isSameFatPath("/Books/book.epub", "/BOOKS/ book.epub . "));
  assert(!webdav::isSameTrimmedCaseSensitive("/Books/book.epub", "/Books/Book.epub"));
  assert(webdav::isSameTrimmedCaseSensitive("/Books/book.epub", "/Books/book.epub."));
  assert(webdav::isSubtreePath("/Books", "/Books/sub/Books"));
  assert(webdav::isSubtreePath("/Books", "/BOOKS/nested"));
  assert(webdav::isSubtreePath("/Books", "/Books./sub"));
  assert(!webdav::isSubtreePath("/Books", "/Books2/file.epub"));
  assert(!webdav::isSubtreePath("/", "/Books"));

  // Fake FAT volume end-to-end MOVE/COPY safety
  FakeFatVolume vol;
  vol.create("/Books/book.epub", "EPUB-DATA-123");

  // 1. Case-only MOVE must preserve the file and update its case (L-29)
  assert(simulateMove(vol, "/Books/book.epub", "/Books/Book.epub") == 204);
  assert(vol.files.size() == 1);
  assert(vol.files.at("/books/book.epub").first == "/Books/Book.epub");
  assert(vol.files.at("/books/book.epub").second == "EPUB-DATA-123");

  // 2. Trailing-dot MOVE must be a safe no-op and preserve data (NET-05)
  assert(simulateMove(vol, "/Books/Book.epub", "/Books/Book.epub.") == 204);
  assert(vol.files.size() == 1);
  assert(vol.files.at("/books/book.epub").second == "EPUB-DATA-123");

  // 3. COPY onto a case/trailing-dot spelling of itself must NOT delete the file (NET-05)
  assert(simulateCopy(vol, "/Books/Book.epub", "/Books/book.epub") == 204);
  assert(simulateCopy(vol, "/Books/Book.epub", "/Books/Book.epub...") == 204);
  assert(vol.files.size() == 1);
  assert(vol.files.at("/books/book.epub").second == "EPUB-DATA-123");

  // 4. MOVE of a folder into its own subtree must be refused with 403 (NET-06)
  vol.create("/Books", "<dir>");
  assert(simulateMove(vol, "/Books", "/Books/Sub/Books") == 403);
  assert(simulateMove(vol, "/Books", "/BOOKS/Sub/Books") == 403);

  std::puts("WebDAV MOVE/COPY FAT32 safety tests (ASan/UBSan) passed.");
  return 0;
}
"""


def main() -> None:
    with tempfile.TemporaryDirectory(prefix="crossdeck-dav-") as tmp:
        src = Path(tmp) / "dav_test.cpp"
        exe = Path(tmp) / "dav_test"
        src.write_text(CPP_HARNESS, encoding="utf-8")
        subprocess.run(
            [
                "c++",
                "-std=c++17",
                "-Wall",
                "-Wextra",
                "-Werror",
                "-fsanitize=address,undefined",
                "-I" + str(ROOT / "src"),
                str(src),
                "-o",
                str(exe),
            ],
            check=True,
        )
        subprocess.run([str(exe)], check=True)

    dav_cpp = (ROOT / "src/network/WebDAVHandler.cpp").read_text(encoding="utf-8")
    assert "webdav::isSameFatPath(" in dav_cpp, "WebDAVHandler must check webdav::isSameFatPath."
    assert "webdav::isSubtreePath(" in dav_cpp, "WebDAVHandler must block subtree MOVEs."
    clip_cpp = (ROOT / "src/ClippingStore.cpp").read_text(encoding="utf-8")
    assert "webdav::isSubtreePath(" in clip_cpp, "ClippingStore::moveBook must block subtree moves."
    print("ALL WebDAV MOVE/COPY safety checks PASSED.")


if __name__ == "__main__":
    main()
