#!/usr/bin/env python3
"""Host regression tests for GitHub Issue #87 (reader audit fixes).

Covers:
  - RDR-05: Linear-time htmlToPlainText on 50 KB of unterminated '<', '<!--', unclosed quotes, and '&'
  - RDR-08/09/L-32: Bookmark filename hashing (Dune.epub != Dune.txt), transparent legacy migration,
    orphan cleanup via BookmarkFile::remove(), and MAX_BOOKMARKS cap enforcement
  - L-12: TXT UTF-16 LE/BE BOM conversion (including surrogate pairs across read boundaries),
    Windows-1252 fallback, and empty-file handling
"""

from pathlib import Path
import os
import subprocess
import sys
import tempfile

REPO = Path(__file__).resolve().parents[2]


def find_arduino_json() -> Path | None:
    env_dir = os.environ.get("ARDUINOJSON_DIR")
    if env_dir and Path(env_dir).is_dir():
        return Path(env_dir)
    for candidate in sorted(REPO.glob(".pio/libdeps/*/ArduinoJson/src")):
        if candidate.is_dir():
            return candidate
    return None


ARDUINO_JSON = find_arduino_json()

BOOKMARK_HARNESS = r"""
#include <ArduinoJson.h>
#include <HalStorage.h>

#include <cassert>
#include <cstdio>
#include <string>
#include <vector>

#include "util/BookmarkFile.h"
#include "util/BookmarkUtil.h"

namespace {
BookmarkEntry makeEntry(const std::string& xpath, const std::string& summary = "sum") {
  BookmarkEntry entry;
  entry.xpath = xpath;
  entry.percentage = 0.5f;
  entry.summary = summary;
  return entry;
}
}  // namespace

int main() {
  fake::reset();

  // 1. Path hash includes extension so Dune.epub and Dune.txt never collide.
  const std::string epubPath = BookmarkUtil::getBookmarkPath("/Dune.epub");
  const std::string txtPath = BookmarkUtil::getBookmarkPath("/Dune.txt");
  assert(epubPath != txtPath);
  assert(epubPath.rfind(BookmarkUtil::getBookmarksDir(), 0) == 0);
  assert(txtPath.rfind(BookmarkUtil::getBookmarksDir(), 0) == 0);
  assert(epubPath.ends_with(".json"));
  assert(txtPath.ends_with(".json"));
  assert(BookmarkUtil::getLegacyBookmarkPath("/Dune.epub") == BookmarkUtil::getLegacyBookmarkPath("/Dune.txt"));

  // 2. Transparent fallback & migration from legacy flattened filename on read.
  const std::string legacyPath = BookmarkUtil::getLegacyBookmarkPath("/Dune.epub");
  fake::add(legacyPath,
            "{\"bookmarks\":[{\"xpath\":\"/body/p[1]\",\"percentage\":0.25,\"summary\":\"Arrakis\",\"si\":1,\"pc\":10,"
            "\"pp\":2}]}");
  std::vector<BookmarkEntry> loaded;
  assert(BookmarkFile::load("/Dune.epub", loaded));
  assert(loaded.size() == 1 && loaded[0].xpath == "/body/p[1]" && loaded[0].summary == "Arrakis");
  assert(Storage.exists(epubPath.c_str()));
  assert(!Storage.exists(legacyPath.c_str()));

  // 3. Dune.txt stores independently in its own hashed file.
  assert(BookmarkFile::save("/Dune.txt", {makeEntry("/txt/1", "Sandworm")}));
  assert(Storage.exists(txtPath.c_str()));
  std::vector<BookmarkEntry> epubLoaded;
  std::vector<BookmarkEntry> txtLoaded;
  assert(BookmarkFile::load("/Dune.epub", epubLoaded) && epubLoaded.size() == 1 && epubLoaded[0].xpath == "/body/p[1]");
  assert(BookmarkFile::load("/Dune.txt", txtLoaded) && txtLoaded.size() == 1 && txtLoaded[0].xpath == "/txt/1");

  // 4. Deleting a book removes its bookmark file and sidecars without touching sibling books.
  fake::add(epubPath + ".bak", "{}");
  fake::add(epubPath + ".tmp", "{}");
  assert(BookmarkFile::remove("/Dune.epub"));
  assert(!Storage.exists(epubPath.c_str()));
  assert(!Storage.exists((epubPath + ".bak").c_str()));
  assert(!Storage.exists((epubPath + ".tmp").c_str()));
  assert(Storage.exists(txtPath.c_str()));

  // 5. Un-migrated legacy bookmark file is also cleaned up on removal.
  const std::string oldLegacy = BookmarkUtil::getLegacyBookmarkPath("/LegacyOnly.epub");
  fake::add(oldLegacy, "{\"bookmarks\":[]}");
  assert(BookmarkFile::remove("/LegacyOnly.epub"));
  assert(!Storage.exists(oldLegacy.c_str()));

  // 6. Cap enforcement: saving more than MAX_BOOKMARKS fails cleanly.
  std::vector<BookmarkEntry> capped;
  capped.reserve(BookmarkFile::MAX_BOOKMARKS + 1);
  for (size_t i = 0; i <= BookmarkFile::MAX_BOOKMARKS; ++i) {
    capped.push_back(makeEntry("/p/" + std::to_string(i)));
  }
  assert(!BookmarkFile::save("/Cap.epub", capped));
  capped.pop_back();
  assert(BookmarkFile::save("/Cap.epub", capped));
  std::vector<BookmarkEntry> capLoaded;
  assert(BookmarkFile::load("/Cap.epub", capLoaded) && capLoaded.size() == BookmarkFile::MAX_BOOKMARKS);

  puts("BookmarkUtil/BookmarkFile tests PASSED");
  return 0;
}
"""

HTML_TIMING_HARNESS = r"""
#include <cassert>
#include <chrono>
#include <cstdio>
#include <string>

#include "HtmlToPlainText.h"

int main() {
  constexpr size_t kTargetBytes = 50 * 1024;
  std::string tags;
  tags.reserve(kTargetBytes);
  while (tags.size() < kTargetBytes) tags += "<a";

  std::string comments;
  comments.reserve(kTargetBytes);
  while (comments.size() < kTargetBytes) comments += "<!--";

  std::string quoted = tags + " ' >";

  std::string entities;
  entities.reserve(kTargetBytes);
  while (entities.size() < kTargetBytes) entities += "&amp";

  const auto t0 = std::chrono::steady_clock::now();
  assert(htmlToPlainText(tags, '\x01') == tags);
  assert(htmlToPlainText(comments, '\x01') == comments);
  assert(htmlToPlainText(quoted, '\x01') == quoted);
  assert(htmlToPlainText(entities, '\x01') == entities);
  const auto elapsedMs =
      std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
  assert(elapsedMs < 500);

  // Sanity-check valid markup still behaves identically.
  assert(htmlToPlainText("<span title=\"a > b\">word</span> &amp; &#65;", '\x01') == "word & A");
  printf("HtmlToPlainText linear timing test PASSED (%lld ms for 4x50KB)\n", static_cast<long long>(elapsedMs));
  return 0;
}
"""

TXT_ENCODING_HARNESS = r"""
#include <cassert>
#include <cstdint>
#include <cstdio>
#include <initializer_list>
#include <string>
#include <string_view>

#include "Print.h"
#include "TxtToHtml.h"

namespace {
class StringPrint : public Print {
 public:
  std::string str;
  size_t write(uint8_t b) override {
    str.push_back(static_cast<char>(b));
    return 1;
  }
  size_t write(const uint8_t* buffer, size_t size) override {
    str.append(reinterpret_cast<const char*>(buffer), size);
    return size;
  }
};

const std::string kHeader =
    "<?xml version=\"1.0\" encoding=\"utf-8\"?>\n"
    "<!-- TXT_CACHE_VERSION: 2 -->\n"
    "<!DOCTYPE html>\n<html>\n<head><title>test</title></head>\n<body>\n";
const std::string kFooter = "\n</body>\n</html>\n";

std::string convert(std::string_view content) {
  StringPrint out;
  assert(TxtToHtml::stream("test.txt", content, out));
  return out.str;
}

std::string encodeUtf16(std::initializer_list<uint16_t> units, bool le) {
  std::string bytes;
  bytes.push_back(static_cast<char>(le ? 0xFF : 0xFE));
  bytes.push_back(static_cast<char>(le ? 0xFE : 0xFF));
  for (uint16_t u : units) {
    bytes.push_back(static_cast<char>(le ? (u & 0xFF) : (u >> 8)));
    bytes.push_back(static_cast<char>(le ? (u >> 8) : (u & 0xFF)));
  }
  return bytes;
}
}  // namespace

int main() {
  // Windows-1252 fallback (é, €, “, ”, —, undefined 0x81 -> U+FFFD).
  assert(convert("caf\xE9 \x80 \x93hi\x94 \x97 \x81") ==
         kHeader + "caf\xC3\xA9 \xE2\x82\xAC \xE2\x80\x9Chi\xE2\x80\x9D \xE2\x80\x94 \xEF\xBF\xBD" + kFooter);

  // Pure ASCII first 8 KB chunk followed by Windows-1252 in chunk 2.
  std::string lateWin(8200, 'a');
  lateWin += "caf\xE9";
  assert(convert(lateWin).find("acaf\xC3\xA9" + kFooter) != std::string::npos);

  // UTF-16 LE & BE BOM with accented, CJK, HTML escape, CRLF, and surrogate pair.
  const std::initializer_list<uint16_t> sample = {'c', 'a', 'f', 0x00E9, ' ', '<', 0x4E2D, '>', '\r', '\n', 0xD83D,
                                                  0xDE00};
  const std::string expected = kHeader + "caf\xC3\xA9 &lt;\xE4\xB8\xAD&gt;<br />\xF0\x9F\x98\x80" + kFooter;
  assert(convert(encodeUtf16(sample, true)) == expected);
  assert(convert(encodeUtf16(sample, false)) == expected);

  // Empty input produces clean empty HTML body.
  assert(convert("") == kHeader + kFooter);

  puts("TxtToHtml UTF-16 BOM / Windows-1252 tests PASSED");
  return 0;
}
"""


def run_cpp(build_dir: Path, name: str, source: str, extra_sources: list[Path], includes: list[Path],
            extra_flags: list[str] | None = None) -> None:
    cpp = build_dir / f"{name}.cpp"
    exe = build_dir / name
    cpp.write_text(source, encoding="utf-8")
    cmd = [
        "c++", "-std=c++20", "-O2", "-Wall", "-Wextra", "-Werror", "-Wno-unused-parameter",
        "-fsanitize=address,undefined",
    ]
    if extra_flags:
        cmd.extend(extra_flags)
    for inc in includes:
        flag = "-isystem" if "ArduinoJson" in str(inc) else "-I"
        cmd.extend([flag, str(inc)])
    cmd.append(str(cpp))
    cmd.extend(str(s) for s in extra_sources)
    cmd.extend(["-o", str(exe)])
    subprocess.run(cmd, check=True)
    subprocess.run([str(exe)], check=True)


def main() -> int:
    with tempfile.TemporaryDirectory() as tmp:
        build_dir = Path(tmp)
        run_cpp(
            build_dir,
            "html_timing",
            HTML_TIMING_HARNESS,
            [REPO / "src/util/HtmlToPlainText.cpp", REPO / "lib/Epub/Epub/htmlEntities.cpp"],
            [REPO / "src/util", REPO / "lib/Epub"],
        )
        run_cpp(
            build_dir,
            "txt_encoding",
            TXT_ENCODING_HARNESS,
            [REPO / "lib/Txt/TxtToHtml.cpp", REPO / "lib/FsHelpers/FsHelpers.cpp", REPO / "lib/Utf8/Utf8.cpp"],
            [
                REPO / "lib/Txt",
                REPO / "lib/FsHelpers",
                REPO / "lib/Utf8",
                REPO / "lib/Memory",
                REPO / "test/fs_helpers/stubs",
                REPO / "test/chapter_html_slim_parser/stubs",
            ],
        )
        if ARDUINO_JSON and ARDUINO_JSON.is_dir():
            run_cpp(
                build_dir,
                "bookmarks",
                BOOKMARK_HARNESS,
                [
                    REPO / "src/util/BookmarkFile.cpp",
                    REPO / "src/util/BookmarkUtil.cpp",
                    REPO / "lib/Utf8/Utf8.cpp",
                ],
                [
                    ARDUINO_JSON,
                    REPO / "test/sync_extensions/stubs",
                    REPO / "test/library_builder/stubs",
                    REPO / "src",
                    REPO / "lib/Serialization",
                    REPO / "lib/Utf8",
                ],
                extra_flags=["-Wno-maybe-uninitialized"],
            )
        else:
            print("ERROR: ArduinoJson headers not found (set ARDUINOJSON_DIR or run pio pkg install)", file=sys.stderr)
            return 1
    print("ReaderAudit87 host tests PASSED")
    return 0


if __name__ == "__main__":
    sys.exit(main())
