#!/usr/bin/env python3
"""Host ASan/UBSan test suite for Neko-Lite (MangaDexClient + MangaXtcBuilder + real XtcParser)."""

from __future__ import annotations

import base64
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]

# Same 64x64 cwebp VP8 fixture from test_webp_decoder.py
EMBEDDED_VP8_B64 = (
    "UklGRgYCAABXRUJQVlA4IPoBAACwEACdASpAAEAAPpFCm0olo6IhqAgAsBIJaQATjnwBqhHAP2jqAfYByg7wD+AfQBwhWAaIH4Pygd4N8A6CH9P/"
    "5f9i/rPoC7KPkA/xf9D/ADtAfoB/9/4B/APkA/QD9AP4B////+mbWXcKNW5ZB4ul+HYPSLYFOBF8KjDhS46r5NFshQ3jC6NIDTRUixyAAP7+q0L/"
    "/5eEO3+xMAAPL8KKH237Ak47Du8b1F1280Q2LIB6Mc8TRDsl0DH+Kn1zJ1fW0tQ4ms5ti1/uaugyJOgOvrg7eAoJUmrIsU+sDNP4PrFfPDLTfnVI"
    "4oTCI1bu2aTCWCCWgWOVwKVLR47UV+KWM6qxw6YsJ0rdzos9Vu3JIZzD8vY2CuHgNd+Kn1zJ1fW0tQ4ms5lxveD1QJFdtgxi1JXEZbRLRsLUq/sxi"
    "rsAvr47kJfed03V1KL72H0bHsH8ePrI4TiEKN51gta/LGsY3Rs7IP7v+Iq8xUYhNWOlD2ur2waMxCt8jhgsQo3nWC1r8saxjgMm3fNok59CuGhb1"
    "TAeWezAtjWJ+1ChhKH/XjAIvHaivxSxnBcESwy03qXs1ab8972NnzBvcLrySoy04pb4ko5cXK6fgSCAAagsyspIYo1YTCtWWvpJRnKAb+slt49Ai"
    "VJu8oLGyQjr7soVOtRSf+idDKAAAA=="
)


def write_stubs(stub_dir: Path, fs_root: Path) -> None:
  (stub_dir / "freertos").mkdir(parents=True, exist_ok=True)
  (stub_dir / "freertos" / "FreeRTOS.h").write_text("#pragma once\n", encoding="utf-8")
  (stub_dir / "freertos" / "task.h").write_text(
      "#pragma once\ninline void vTaskDelay(unsigned) {}\n", encoding="utf-8"
  )
  (stub_dir / "Logging.h").write_text(
      "#pragma once\n"
      "#define LOG_DBG(tag, fmt, ...) ((void)0)\n"
      "#define LOG_INF(tag, fmt, ...) ((void)0)\n"
      "#define LOG_WRN(tag, fmt, ...) ((void)0)\n"
      "#define LOG_ERR(tag, fmt, ...) ((void)0)\n",
      encoding="utf-8",
  )
  (stub_dir / "Print.h").write_text(
      "#pragma once\n"
      "#include <cstddef>\n"
      "#include <cstdint>\n"
      "class Print {\n"
      " public:\n"
      "  virtual ~Print() = default;\n"
      "  virtual size_t write(uint8_t b) = 0;\n"
      "  virtual size_t write(const uint8_t* buf, size_t size) {\n"
      "    size_t n = 0;\n"
      "    for (size_t i = 0; i < size; ++i) n += write(buf[i]);\n"
      "    return n;\n"
      "  }\n"
      "};\n",
      encoding="utf-8",
  )
  (stub_dir / "WString.h").write_text(
      "#pragma once\n"
      "#include <string>\n"
      "class String : public std::string {\n"
      " public:\n"
      "  using std::string::string;\n"
      "  String() = default;\n"
      "  String(const std::string& s) : std::string(s) {}\n"
      "};\n",
      encoding="utf-8",
  )
  (stub_dir / "HalDisplay.h").write_text(
      "#pragma once\n"
      "class HalDisplay {\n"
      " public:\n"
      "  int getDisplayWidth() const { return 792; }\n"
      "  int getDisplayHeight() const { return 528; }\n"
      "};\n"
      "inline HalDisplay display;\n",
      encoding="utf-8",
  )
  # POSIX-backed HalStorage + HalFile rooted at fs_root for real XtcParser round-trip
  (stub_dir / "HalStorage.h").write_text(
      f'#pragma once\n'
      '#include <Print.h>\n'
      '#include <cstdio>\n'
      '#include <cstdint>\n'
      '#include <cstring>\n'
      '#include <filesystem>\n'
      '#include <string>\n'
      'namespace fs = std::filesystem;\n'
      f'inline const std::string kHostFsRoot = "{fs_root.as_posix()}";\n'
      'inline std::string mapHostPath(const std::string& p) {\n'
      '  if (!p.empty() && p[0] == \'/\') return kHostFsRoot + p;\n'
      '  return kHostFsRoot + "/" + p;\n'
      '}\n'
      'class HalFile : public Print {\n'
      ' public:\n'
      '  FILE* fp = nullptr;\n'
      '  HalFile() = default;\n'
      '  ~HalFile() override { close(); }\n'
      '  HalFile(HalFile&& o) noexcept : fp(o.fp) { o.fp = nullptr; }\n'
      '  HalFile& operator=(HalFile&& o) noexcept {\n'
      '    if (this != &o) { close(); fp = o.fp; o.fp = nullptr; }\n'
      '    return *this;\n'
      '  }\n'
      '  bool isOpen() const { return fp != nullptr; }\n'
      '  operator bool() const { return fp != nullptr; }\n'
      '  bool close() { if (fp) { std::fclose(fp); fp = nullptr; } return true; }\n'
      '  void flush() { if (fp) std::fflush(fp); }\n'
      '  size_t position() const { return fp ? static_cast<size_t>(std::ftell(fp)) : 0; }\n'
      '  size_t size() const { return static_cast<size_t>(fileSize64()); }\n'
      '  uint64_t fileSize64() const {\n'
      '    if (!fp) return 0;\n'
      '    long cur = std::ftell(fp);\n'
      '    std::fseek(fp, 0, SEEK_END);\n'
      '    long end = std::ftell(fp);\n'
      '    std::fseek(fp, cur, SEEK_SET);\n'
      '    return end > 0 ? static_cast<uint64_t>(end) : 0;\n'
      '  }\n'
      '  bool seek(size_t pos) { return fp && std::fseek(fp, static_cast<long>(pos), SEEK_SET) == 0; }\n'
      '  bool seek64(uint64_t pos) { return seek(static_cast<size_t>(pos)); }\n'
      '  int read(void* buf, size_t count) {\n'
      '    if (!fp) return 0;\n'
      '    return static_cast<int>(std::fread(buf, 1, count, fp));\n'
      '  }\n'
      '  size_t write(uint8_t b) override { return fp ? std::fwrite(&b, 1, 1, fp) : 0; }\n'
      '  size_t write(const uint8_t* buf, size_t count) override { return fp ? std::fwrite(buf, 1, count, fp) : 0; }\n'
      '};\n'
      'class HalStorage {\n'
      ' public:\n'
      '  bool ensureDirectoryExists(const char* path) {\n'
      '    std::error_code ec;\n'
      '    fs::create_directories(mapHostPath(path), ec);\n'
      '    return !ec;\n'
      '  }\n'
      '  bool exists(const char* path) { return fs::exists(mapHostPath(path)); }\n'
      '  bool remove(const char* path) { std::error_code ec; return fs::remove(mapHostPath(path), ec); }\n'
      '  bool replaceFile(const char* tmpPath, const char* dstPath) {\n'
      '    std::error_code ec;\n'
      '    fs::rename(mapHostPath(tmpPath), mapHostPath(dstPath), ec);\n'
      '    return !ec;\n'
      '  }\n'
      '  bool openFileForRead(const char*, const char* path, HalFile& f) {\n'
      '    f.close();\n'
      '    f.fp = std::fopen(mapHostPath(path).c_str(), "rb");\n'
      '    return f.fp != nullptr;\n'
      '  }\n'
      '  bool openFileForRead(const char* m, const std::string& p, HalFile& f) { return openFileForRead(m, p.c_str(), f); }\n'
      '  bool openFileForWrite(const char*, const char* path, HalFile& f) {\n'
      '    f.close();\n'
      '    f.fp = std::fopen(mapHostPath(path).c_str(), "wb+");\n'
      '    return f.fp != nullptr;\n'
      '  }\n'
      '  bool openFileForWrite(const char* m, const std::string& p, HalFile& f) { return openFileForWrite(m, p.c_str(), f); }\n'
      '  static HalStorage& getInstance() { static HalStorage inst; return inst; }\n'
      '};\n'
      '#define Storage HalStorage::getInstance()\n',
      encoding="utf-8",
  )
  # Lightweight JPEG/PNG converter stubs that emit real 1-bit BMPs via BmpStreamWriter for format dispatch tests
  # (WebpToBmpConverter uses the 100% REAL streaming VP8 decoder!)
  (stub_dir / "JpegToBmpConverter.h").write_text(
      '#pragma once\n'
      '#include <HalStorage.h>\n'
      '#include <BmpStreamWriter.h>\n'
      '#include <vector>\n'
      'class JpegToBmpConverter {\n'
      ' public:\n'
      '  static bool jpegFileTo1BitBmpStreamWithSize(HalFile&, Print& bmpOut, int maxW, int maxH, bool = true, bool mangaMode = false, bool (*shouldCancel)(void*) = nullptr, void* cancelCtx = nullptr) {\n'
      '    if (shouldCancel && shouldCancel(cancelCtx)) return false;\n'
      '    int w = std::min(maxW, 400), h = std::min(maxH, 600);\n'
      '    BmpStreamWriter writer;\n'
      '    if (!writer.begin(bmpOut, w, h, true, false, mangaMode ? BmpProcessMode::MangaSharp : BmpProcessMode::Standard)) return false;\n'
      '    std::vector<uint8_t> row(w, 255);\n'
      '    for (int y = 0; y < h; ++y) {\n'
      '      std::fill(row.begin(), row.end(), (y < 40 || y >= h - 40) ? 0 : 255);\n'
      '      if (!writer.writeRow(row.data(), y)) return false;\n'
      '    }\n'
      '    return true;\n'
      '  }\n'
      '};\n',
      encoding="utf-8",
  )
  (stub_dir / "PngToBmpConverter.h").write_text(
      '#pragma once\n'
      '#include <HalStorage.h>\n'
      '#include <BmpStreamWriter.h>\n'
      '#include <vector>\n'
      'class PngToBmpConverter {\n'
      ' public:\n'
      '  static bool pngFileTo1BitBmpStreamWithSize(HalFile&, Print& bmpOut, int maxW, int maxH, bool = true, bool mangaMode = false, bool (*shouldCancel)(void*) = nullptr, void* cancelCtx = nullptr) {\n'
      '    if (shouldCancel && shouldCancel(cancelCtx)) return false;\n'
      '    int w = std::min(maxW, 300), h = std::min(maxH, 300);\n'
      '    BmpStreamWriter writer;\n'
      '    if (!writer.begin(bmpOut, w, h, true, false, mangaMode ? BmpProcessMode::MangaSharp : BmpProcessMode::Standard)) return false;\n'
      '    std::vector<uint8_t> row(w, 0);\n'
      '    for (int y = 0; y < h; ++y) {\n'
      '      if (!writer.writeRow(row.data(), y)) return false;\n'
      '    }\n'
      '    return true;\n'
      '  }\n'
      '};\n',
      encoding="utf-8",
  )


HARNESS_CPP = r"""
#include <BmpStreamWriter.h>
#include <HalStorage.h>
#include <Xtc/XtcParser.h>

#include <algorithm>
#include <cassert>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "util/LibrarySeriesHelper.h"
#include "util/MangaDexClient.h"
#include "util/MangaLabelMode.h"
#include "util/MangaXtcBuilder.h"
#include "util/MangaZoom.h"
#include "util/NekoReadStore.h"

static void testValidatorsAndPaths() {
  assert(neko::isValidUuid("a1c7c817-4e59-43b7-9365-09675a149a6f"));
  assert(!neko::isValidUuid("a1c7c817-4e59-43b7-9365-09675a149a6"));
  assert(!neko::isValidUuid("a1c7c817-4e59-43b7-9365-09675a149a6g"));
  assert(!neko::isValidUuid("../etc/passwd"));

  assert(neko::isSafeHttpsBaseUrl("https://uploads.mangadex.org"));
  assert(neko::isSafeHttpsBaseUrl("https://cmdxd98sb0x3yprd.mangadex.network:443"));
  assert(!neko::isSafeHttpsBaseUrl("http://uploads.mangadex.org"));
  assert(!neko::isSafeHttpsBaseUrl("https://localhost"));
  assert(!neko::isSafeHttpsBaseUrl("https://user@uploads.mangadex.org"));
  assert(!neko::isSafeHttpsBaseUrl("https://uploads.mangadex.org?a=1"));

  assert(neko::isSafeHash("e199c7d73af0123456789abcdef"));
  assert(!neko::isSafeHash(""));
  assert(!neko::isSafeHash("../evil"));

  assert(neko::isSafePageFilename("x1-abc123.jpg"));
  assert(neko::isSafePageFilename("001.webp"));
  assert(!neko::isSafePageFilename(""));
  assert(!neko::isSafePageFilename(".hidden.jpg"));
  assert(!neko::isSafePageFilename("../secret.jpg"));
  assert(!neko::isSafePageFilename("sub/page.png"));
  assert(!neko::isSafePageFilename("page.jpg?token=1"));

  assert(neko::urlEncode("One Piece: Vol 1!") == "One%20Piece%3A%20Vol%201%21");
  assert(neko::sanitizePathComponent("Berserk: Vol. 1 / Arc?") == "Berserk Vol. 1 Arc");
  assert(neko::sanitizePathComponent("..hidden/..\\path") == "hidden _ path");
  assert(neko::sanitizePathComponent("...") == "Untitled");

  assert(neko::formatChapterFilename("1", "11111111-1111-1111-1111-111111111111") == "Ch_0001.xtc");
  assert(neko::formatChapterFilename("12.5", "11111111-1111-1111-1111-111111111111") == "Ch_0012.5.xtc");
  assert(neko::formatChapterFilename("", "abcdef12-3456-7890-abcd-ef1234567890") == "Ch_Oneshot_abcdef12.xtc");
  assert(neko::buildChapterXtcPath("One Piece", "42", "11111111-1111-1111-1111-111111111111") ==
         "/Manga/One Piece/Ch_0042.xtc");
  assert(neko::buildSeriesCoverPath("One Piece") == "/Manga/One Piece/.cover.jpg");
  assert(neko::buildSeriesCoverPath("Berserk: Vol. 1 / Arc?") == "/Manga/Berserk Vol. 1 Arc/.cover.jpg");

  const std::string searchUrl = neko::buildSearchUrl("Chainsaw Man", 8, 0);
  assert(searchUrl.find("https://api.mangadex.org/manga?") == 0);
  assert(searchUrl.find("title=Chainsaw%20Man") != std::string::npos);
  assert(searchUrl.find("hasAvailableChapters=true") != std::string::npos);
  assert(searchUrl.find("includes%5B%5D=cover_art") != std::string::npos);
  assert(searchUrl.find('[') == std::string::npos && searchUrl.find(']') == std::string::npos);

  const std::string detailUrl = neko::buildMangaDetailUrl("a1c7c817-4e59-43b7-9365-09675a149a6f");
  assert(detailUrl == "https://api.mangadex.org/manga/a1c7c817-4e59-43b7-9365-09675a149a6f?includes%5B%5D=cover_art");
  assert(neko::buildMangaDetailUrl("not-a-uuid").empty());

  assert(neko::buildCoverImageUrl("a1c7c817-4e59-43b7-9365-09675a149a6f", "abc-123.png", 512) ==
         "https://uploads.mangadex.org/covers/a1c7c817-4e59-43b7-9365-09675a149a6f/abc-123.png.512.jpg");
  assert(neko::buildCoverImageUrl("a1c7c817-4e59-43b7-9365-09675a149a6f", "abc-123.jpg", 256) ==
         "https://uploads.mangadex.org/covers/a1c7c817-4e59-43b7-9365-09675a149a6f/abc-123.jpg.256.jpg");
  assert(neko::buildCoverImageUrl("a1c7c817-4e59-43b7-9365-09675a149a6f", "abc-123.jpg", 0) ==
         "https://uploads.mangadex.org/covers/a1c7c817-4e59-43b7-9365-09675a149a6f/abc-123.jpg");
  assert(neko::buildCoverImageUrl("not-a-uuid", "abc.jpg", 512).empty());
  assert(neko::buildCoverImageUrl("a1c7c817-4e59-43b7-9365-09675a149a6f", "../evil.jpg", 512).empty());

  const std::string latestUrl = neko::buildLatestReadableUrl(14, 0);
  assert(latestUrl.find("https://api.mangadex.org/chapter?") == 0);
  assert(latestUrl.find("includeExternalUrl=0") != std::string::npos);
  assert(latestUrl.find("includes%5B%5D=manga") != std::string::npos);
  assert(latestUrl.find('[') == std::string::npos && latestUrl.find(']') == std::string::npos);

  const std::string feedUrl = neko::buildChapterFeedUrl("a1c7c817-4e59-43b7-9365-09675a149a6f", 20, 0);
  assert(feedUrl.find("translatedLanguage%5B%5D=en") != std::string::npos);
  assert(feedUrl.find('[') == std::string::npos && feedUrl.find(']') == std::string::npos);

  const std::string probeEn = neko::buildChapterProbeUrl("a1c7c817-4e59-43b7-9365-09675a149a6f", true);
  assert(probeEn.find("translatedLanguage%5B%5D=en&limit=1") != std::string::npos);
  assert(probeEn.find("includeExternalUrl") == std::string::npos);

  assert(neko::buildChapterFeedUrl("not-a-uuid").empty());
  assert(neko::buildChapterProbeUrl("not-a-uuid").empty());
  assert(neko::buildAtHomeUrl("not-a-uuid").empty());

  // Origin extraction for keep-alive PageSession reuse checks
  assert(neko::extractUrlOrigin("https://cmdxd98sb0x3yprd.mangadex.network/data/hash/1.png") ==
         "https://cmdxd98sb0x3yprd.mangadex.network");
  assert(neko::extractUrlOrigin("https://uploads.mangadex.org:443/data/h/p.jpg") ==
         "https://uploads.mangadex.org:443");
  assert(neko::extractUrlOrigin("https://uploads.mangadex.org") == "https://uploads.mangadex.org");
  assert(neko::extractUrlOrigin("not-a-url").empty());

  // Chapter download completeness threshold (reject broken 1-page partial chapters)
  assert(!neko::chapterDownloadMeetsCompleteness(0, 28));
  assert(!neko::chapterDownloadMeetsCompleteness(1, 28));
  assert(!neko::chapterDownloadMeetsCompleteness(22, 28));
  assert(neko::chapterDownloadMeetsCompleteness(23, 28));
  assert(neko::chapterDownloadMeetsCompleteness(28, 28));
  assert(!neko::chapterDownloadMeetsCompleteness(1, 2));
  assert(neko::chapterDownloadMeetsCompleteness(2, 2));
  assert(neko::chapterDownloadMeetsCompleteness(1, 1));
  std::printf("PASS: validators, URL builders, origin/completeness helpers, and FAT32 path sanitization\n");
}

static void testMangaSearchSax() {
  const std::string json = R"({
    "result": "ok",
    "response": "collection",
    "total": 42,
    "data": [
      {
        "id": "a1c7c817-4e59-43b7-9365-09675a149a6f",
        "type": "manga",
        "attributes": {
          "title": {"en": "One Piece"},
          "altTitles": [{"ja": "ワンピース"}],
          "status": "ongoing",
          "year": 1997,
          "tags": [{"id": "00000000-0000-0000-0000-000000000001", "type": "tag", "attributes": {"name": {"en": "Action"}}}]
        },
        "relationships": [
          {"id": "00000000-0000-0000-0000-000000000002", "type": "author"},
          {"id": "00000000-0000-0000-0000-000000000003", "type": "cover_art", "attributes": {"fileName": "cover-onepiece.jpg"}}
        ]
      },
      {
        "id": "b2d8d928-5f60-54c8-a476-1a786b25ab70",
        "type": "manga",
        "attributes": {
          "title": {"ja-ro": "Sousou no Frieren"},
          "altTitles": [{"en": "Frieren: Beyond Journey's End"}],
          "status": "ongoing",
          "year": 2020
        },
        "relationships": [
          {"attributes": {"fileName": "frieren-vol1.png"}, "type": "cover_art", "id": "00000000-0000-0000-0000-000000000004"}
        ]
      },
      {
        "id": "c3e9ea39-6071-65d9-b587-2b897c36bc81",
        "type": "manga",
        "attributes": {
          "title": {"ja": "漢字タイトル"},
          "altTitles": [{"en": "English Alt Title"}],
          "status": "completed",
          "year": 2015
        },
        "relationships": [
          {"id": "00000000-0000-0000-0000-000000000005", "type": "cover_art", "attributes": {"fileName": "../traversal.jpg"}}
        ]
      },
      {
        "id": "bad-id-ignored",
        "type": "manga",
        "attributes": {"title": {"en": "Should Skip"}}
      }
    ]
  })";

  std::vector<neko::MangaSummary> list;
  int total = 0;
  assert(neko::parseMangaSearchJson(json, list, total));
  assert(total == 42);
  assert(list.size() == 3);
  assert(list[0].id == "a1c7c817-4e59-43b7-9365-09675a149a6f");
  assert(list[0].title == "One Piece");
  assert(list[0].status == "ongoing");
  assert(list[0].year == 1997);
  assert(list[0].coverFile == "cover-onepiece.jpg");
  assert(list[1].title == "Sousou no Frieren");
  assert(list[1].year == 2020);
  assert(list[1].coverFile == "frieren-vol1.png");
  assert(list[2].title == "English Alt Title");
  assert(list[2].status == "completed");
  assert(list[2].coverFile.empty());

  const std::string detailJson = R"({
    "result": "ok",
    "response": "entity",
    "data": {
      "id": "a1c7c817-4e59-43b7-9365-09675a149a6f",
      "type": "manga",
      "relationships": [
        {"id": "00000000-0000-0000-0000-000000000002", "type": "author"},
        {"id": "00000000-0000-0000-0000-000000000003", "type": "cover_art", "attributes": {"volume": "1", "fileName": "dorohedoro-v1.jpg"}}
      ]
    }
  })";
  std::string coverFile;
  assert(neko::parseMangaDetailCoverJson(detailJson, coverFile));
  assert(coverFile == "dorohedoro-v1.jpg");
  std::printf("PASS: MangaDex /manga + detail cover_art SAX parsers (%zu entries)\n", list.size());
}

static void testChapterFeedSax() {
  const std::string json = R"({
    "result": "ok",
    "total": 4,
    "data": [
      {
        "id": "11111111-2222-3333-4444-555555555555",
        "type": "chapter",
        "attributes": {"volume": "1", "chapter": "1", "title": "Romance Dawn", "pages": 54, "externalUrl": null}
      },
      {
        "id": "22222222-2222-3333-4444-555555555555",
        "type": "chapter",
        "attributes": {"volume": "1", "chapter": "2", "title": "External Only", "pages": 20, "externalUrl": "https://mangaplus.shueisha.co.jp/viewer/1"}
      },
      {
        "id": "33333333-2222-3333-4444-555555555555",
        "type": "chapter",
        "attributes": {"volume": "1", "chapter": "3", "title": "Empty", "pages": 0, "externalUrl": null}
      },
      {
        "id": "44444444-2222-3333-4444-555555555555",
        "type": "chapter",
        "attributes": {"volume": null, "chapter": "2.5", "title": "Bonus", "pages": 12, "externalUrl": null}
      }
    ]
  })";

  std::vector<neko::MangaChapter> chapters;
  int total = 0;
  assert(neko::parseChapterFeedJson(json, chapters, total));
  assert(total == 4);
  assert(chapters.size() == 2);
  assert(chapters[0].chapter == "1" && chapters[0].title == "Romance Dawn" && chapters[0].pages == 54);
  assert(chapters[1].chapter == "2.5" && chapters[1].title == "Bonus" && chapters[1].pages == 12);
  std::printf("PASS: MangaDex chapter feed SAX parser (filtered external & empty chapters)\n");
}

static void testAtHomeSax() {
  const std::string json = R"({
    "result": "ok",
    "baseUrl": "https://uploads.mangadex.org/",
    "chapter": {
      "hash": "abc123def456",
      "data": ["full1.png", "full2.png"],
      "dataSaver": ["s1.webp", "../evil.jpg", "s2.jpg"]
    }
  })";

  neko::AtHomeInfo info;
  assert(neko::parseAtHomeServerJson(json, info));
  assert(info.baseUrl == "https://uploads.mangadex.org");
  assert(info.hasFullQuality());
  assert(!info.useDataSaver());
  assert(info.preferredPages().size() == 2);
  assert(info.dataSaverPages.size() == 2);  // "../evil.jpg" was stripped!
  assert(info.pageUrl(0) == "https://uploads.mangadex.org/data/abc123def456/full1.png");
  assert(info.pageUrl(1) == "https://uploads.mangadex.org/data/abc123def456/full2.png");
  assert(info.fallbackPageUrl(0) == "https://uploads.mangadex.org/data-saver/abc123def456/s1.webp");
  assert(info.fallbackPageUrl(1) == "https://uploads.mangadex.org/data-saver/abc123def456/s2.jpg");

  // When only dataSaver is present, pageUrl falls back seamlessly to /data-saver/
  const std::string dsOnly = R"({"result":"ok","baseUrl":"https://uploads.mangadex.org","chapter":{"hash":"abc123","dataSaver":["s1.jpg"]}})";
  neko::AtHomeInfo dsInfo;
  assert(neko::parseAtHomeServerJson(dsOnly, dsInfo));
  assert(dsInfo.useDataSaver());
  assert(dsInfo.pageUrl(0) == "https://uploads.mangadex.org/data-saver/abc123/s1.jpg");
  assert(dsInfo.fallbackPageUrl(0).empty());

  // Reject insecure http:// baseUrl
  const std::string badHttp = R"({"result":"ok","baseUrl":"http://evil.example","chapter":{"hash":"abc","dataSaver":["1.jpg"]}})";
  neko::AtHomeInfo badInfo;
  assert(!neko::parseAtHomeServerJson(badHttp, badInfo));
  std::printf("PASS: MangaDex at-home SAX parser (full-quality priority + dataSaver fallback + HTTPS/path guards)\n");
}

static void testMangaSharpThinLinePreservationAndProbe() {
  // 1. Verify probeImageFile distinguishes baseline vs progressive JPEG, valid vs oversized PNG, and VP8 WebP
  {
    const auto webpProbe = neko::probeImageFile("/tmp/p0.webp");
    assert(webpProbe.format == neko::MangaImageFormat::WEBP);
    assert(webpProbe.width == 64 && webpProbe.height == 64);
    assert(webpProbe.fullResDecodable && webpProbe.decodable);
  }
  {
    const auto baseJpg = neko::probeImageFile("/tmp/base.jpg");
    assert(baseJpg.format == neko::MangaImageFormat::JPEG);
    assert(baseJpg.width == 1200 && baseJpg.height == 1800);
    assert(!baseJpg.progressiveJpeg && baseJpg.fullResDecodable && baseJpg.decodable);
  }
  {
    const auto progJpg = neko::probeImageFile("/tmp/prog.jpg");
    assert(progJpg.format == neko::MangaImageFormat::JPEG);
    assert(progJpg.width == 1200 && progJpg.height == 1800);
    assert(progJpg.progressiveJpeg && progJpg.fullResDecodable && progJpg.decodable);
  }
  {
    const auto wideProgJpg = neko::probeImageFile("/tmp/wide_prog.jpg");
    assert(wideProgJpg.format == neko::MangaImageFormat::JPEG);
    assert(wideProgJpg.width == 2800 && wideProgJpg.height == 1240);
    assert(wideProgJpg.progressiveJpeg && wideProgJpg.fullResDecodable && wideProgJpg.decodable);
  }
  {
    const auto rgbProgJpg = neko::probeImageFile("/tmp/rgb_prog.jpg");
    assert(rgbProgJpg.format == neko::MangaImageFormat::JPEG);
    assert(rgbProgJpg.width == 1200 && rgbProgJpg.height == 1800);
    assert(rgbProgJpg.progressiveJpeg && !rgbProgJpg.fullResDecodable && rgbProgJpg.decodable);
  }
  {
    const auto okPng = neko::probeImageFile("/tmp/valid.png");
    assert(okPng.format == neko::MangaImageFormat::PNG);
    assert(okPng.width == 1200 && okPng.height == 1800);
    assert(okPng.fullResDecodable && okPng.decodable);
  }
  {
    // Standard B4/A4 manga PNG (e.g. Blue Lock Legions Ch 0.1-63 at 2150x3035) decodes losslessly
    const auto b4Png = neko::probeImageFile("/tmp/b4_manga.png");
    assert(b4Png.format == neko::MangaImageFormat::PNG);
    assert(b4Png.width == 2150 && b4Png.height == 3035);
    assert(b4Png.headerComplete && b4Png.fullResDecodable && !b4Png.oversizedForFastDownload && b4Png.decodable);
    assert(!neko::shouldEarlyRejectPrimary(b4Png));
  }
  {
    // Print-master mega PNG (4299x6071 gray, rawRowBytes=4299 <= 16384): factually full-res
    // decodable, flagged oversizedForFastDownload so it early-aborts in favor of fast full-res
    // /data-saver/ when available while remaining decodable if no fallback exists.
    const auto megaPng = neko::probeImageFile("/tmp/mega.png");
    assert(megaPng.format == neko::MangaImageFormat::PNG);
    assert(megaPng.width == 4299 && megaPng.height == 6071);
    assert(megaPng.headerComplete && megaPng.fullResDecodable && megaPng.oversizedForFastDownload && megaPng.decodable);
    assert(neko::shouldEarlyRejectPrimary(megaPng));
  }
  {
    // Oversized RGB spread PNG (8598x6071, rawRowBytes=25794 > 16384): rejected immediately
    const auto hugePng = neko::probeImageFile("/tmp/huge.png");
    assert(hugePng.format == neko::MangaImageFormat::PNG);
    assert(hugePng.headerComplete && !hugePng.fullResDecodable && !hugePng.decodable);
    assert(neko::shouldEarlyRejectPrimary(hugePng));
  }
  {
    // Fallback preference policy (regression tests for HTTP 200 undecodable fallback & mega-PNG retry)
    const auto megaPng = neko::probeImageFile("/tmp/mega.png");
    const auto progSaver = neko::probeImageFile("/tmp/prog.jpg");
    const auto rgbProg = neko::probeImageFile("/tmp/rgb_prog.jpg");
    const auto hugePng = neko::probeImageFile("/tmp/huge.png");
    const neko::MangaImageProbe undecodable{};
    // Never accept an undecodable fallback (e.g. HTTP 200 HTML error page), even if primary was empty/rejected
    assert(!neko::shouldPreferFallback(undecodable, undecodable));
    assert(!neko::shouldPreferFallback(megaPng, undecodable));
    assert(!neko::shouldPreferFallback(hugePng, undecodable));
    // Prefer fast full-res /data-saver/ progressive JPEG over 26MP mega PNG or literal-RGB progressive JPEG
    assert(neko::shouldPreferFallback(megaPng, progSaver));
    assert(neko::shouldPreferFallback(rgbProg, progSaver));
    assert(neko::shouldPreferFallback(hugePng, progSaver));
    // Reject inferior 1/8-only fallback when primary mega-PNG is full-res decodable
    assert(!neko::shouldPreferFallback(megaPng, rgbProg));
    // Keep fast full-res B4 PNG when fallback is smaller or equal
    const auto b4Png = neko::probeImageFile("/tmp/b4_manga.png");
    assert(!neko::shouldPreferFallback(b4Png, progSaver));
  }
  {
    // In-memory prefix probe rejects VP8L lossless WebP from first 20 bytes
    const uint8_t vp8lPrefix[20] = {'R','I','F','F', 0x20,0,0,0, 'W','E','B','P', 'V','P','8','L', 0x08,0,0,0};
    const auto vp8lProbe = neko::probeImageHeaderBytes(vp8lPrefix, sizeof(vp8lPrefix));
    assert(vp8lProbe.format == neko::MangaImageFormat::WEBP);
    assert(vp8lProbe.headerComplete && !vp8lProbe.fullResDecodable && !vp8lProbe.decodable);
  }

  // 2. Verify MangaSharp preserves 1px thin black lines under 3x downscaling (where Standard box+Atkinson loses them!)
  struct VecPrint final : public Print {
    std::vector<uint8_t> bytes;
    size_t write(uint8_t b) override { bytes.push_back(b); return 1; }
  };

  auto renderSyntheticThinLines = [](BmpProcessMode mode, std::vector<uint8_t>& outBytes) {
    VecPrint vp;
    BmpStreamWriter writer;
    assert(writer.begin(vp, 100, 100, true, false, mode));
    GrayRowScaler scaler;
    assert(scaler.begin(300, 300, writer, mode));
    std::vector<uint8_t> row(300, 255);
    for (int y = 0; y < 300; ++y) {
      std::fill(row.begin(), row.end(), (y == 150) ? 0 : 255);  // 1px horizontal black line at y=150
      row[150] = 0;                                             // 1px vertical black line at x=150
      assert(scaler.writeRow(row.data(), y));
    }
    outBytes = std::move(vp.bytes);
  };

  std::vector<uint8_t> stdBmp, sharpBmp;
  renderSyntheticThinLines(BmpProcessMode::Standard, stdBmp);
  renderSyntheticThinLines(BmpProcessMode::MangaSharp, sharpBmp);

  const size_t bmpOff = 62;
  const size_t rowBytes = ((100 + 31) / 32) * 4;
  auto countBlackOnLine = [&](const std::vector<uint8_t>& bmp, bool vertical) {
    int blacks = 0;
    for (int i = 10; i < 90; ++i) {
      const int x = vertical ? 50 : i;
      const int y = vertical ? i : 50;
      const uint8_t bit = (bmp[bmpOff + y * rowBytes + (x >> 3)] >> (7 - (x & 7))) & 1U;
      if (bit == 0) blacks++;
    }
    return blacks;
  };
  const int stdVert = countBlackOnLine(stdBmp, true);
  const int stdHoriz = countBlackOnLine(stdBmp, false);
  const int sharpVert = countBlackOnLine(sharpBmp, true);
  const int sharpHoriz = countBlackOnLine(sharpBmp, false);
  assert(sharpVert >= 75 && sharpHoriz >= 75);
  assert(sharpVert > stdVert && sharpHoriz > stdHoriz);

  // 3. Verify smooth bilinear upscale in MangaSharp mode (64x64 -> 128x128)
  {
    VecPrint vp;
    BmpStreamWriter writer;
    assert(writer.begin(vp, 128, 128, true, false, BmpProcessMode::MangaSharp));
    GrayRowScaler scaler;
    assert(scaler.begin(64, 64, writer, BmpProcessMode::MangaSharp));
    std::vector<uint8_t> row(64, 255);
    for (int y = 0; y < 64; ++y) {
      std::fill(row.begin(), row.end(), y < 32 ? 0 : 255);
      assert(scaler.writeRow(row.data(), y));
    }
    assert(vp.bytes.size() == 62 + (((128 + 31) / 32) * 4) * 128);
  }
  std::printf("PASS: MangaSharp 1px thin-line preservation (vert %d vs %d, horiz %d vs %d) & header probe\n",
              sharpVert, stdVert, sharpHoriz, stdHoriz);
}

static void testXtcRoundTripWithRealParser() {
  // Verify format detection on WebP, PNG, JPEG, and bad file
  {
    HalFile f;
    assert(Storage.openFileForRead("T", "/tmp/p0.webp", f));
    assert(neko::detectImageFormat(f) == neko::MangaImageFormat::WEBP);
  }
  {
    HalFile f;
    assert(Storage.openFileForRead("T", "/tmp/p1.png", f));
    assert(neko::detectImageFormat(f) == neko::MangaImageFormat::PNG);
  }
  {
    HalFile f;
    assert(Storage.openFileForRead("T", "/tmp/p2.jpg", f));
    assert(neko::detectImageFormat(f) == neko::MangaImageFormat::JPEG);
  }
  {
    HalFile f;
    assert(Storage.openFileForRead("T", "/tmp/p3.bad", f));
    assert(neko::detectImageFormat(f) == neko::MangaImageFormat::UNKNOWN);
  }

  const std::vector<std::string> inputs = {"/tmp/p0.webp", "/tmp/p1.png", "/tmp/p2.jpg", "/tmp/p3.bad"};
  const std::string outXtc = "/Manga/One Piece/Ch_0001.xtc";
  size_t packedCount = 0;
  int progressCalls = 0;

  assert(neko::buildChapterXtc(
      inputs, "/.crossink/neko/tmp/page.bmp", outXtc, "One Piece - Ch. 1", "MangaDex / Neko-Lite", 528, 792,
      [&](size_t, size_t) { progressCalls++; }, nullptr, &packedCount));
  assert(packedCount == 3);
  assert(progressCalls >= 4);
  assert(!Storage.exists("/Manga/One Piece/Ch_0001.xtc.tmp"));
  assert(!Storage.exists("/.crossink/neko/tmp/page.bmp"));

  // Parse the generated .xtc using the REAL production XtcParser!
  xtc::XtcParser parser;
  assert(parser.open(outXtc.c_str()) == xtc::XtcError::OK);
  assert(parser.getPageCount() == 3);
  assert(parser.getWidth() == 528);
  assert(parser.getHeight() == 792);
  assert(parser.getBitDepth() == 1);
  assert(parser.getTitle() == "One Piece - Ch. 1");
  assert(parser.getAuthor() == "MangaDex / Neko-Lite");

  const size_t pageBytes = ((528 + 7) / 8) * 792;  // 66 * 792 = 52272 bytes
  std::vector<uint8_t> buf(pageBytes);

  // Page 0: real VP8 64x64 WebP fitted inside 528x792 (scales to 528x528, centered vertically: y = 132..660!)
  assert(parser.loadPage(0, buf.data(), buf.size()) == pageBytes);
  // Top white margin row (y=10) must be all 0xFF (white)
  for (size_t x = 0; x < 66; ++x) assert(buf[10 * 66 + x] == 0xFF);
  // Bottom white margin row (y=780) must be all 0xFF (white)
  for (size_t x = 0; x < 66; ++x) assert(buf[780 * 66 + x] == 0xFF);
  // Inside centered image: top-right quadrant (y=200, x=380) must be white (1), bottom-left (y=560, x=120) black (0)
  auto pxAt = [&](int x, int y) { return (buf[y * 66 + (x >> 3)] >> (7 - (x & 7))) & 1; };
  assert(pxAt(380, 200) == 1);
  assert(pxAt(120, 560) == 0);

  // Page 1 (PNG stub: solid black 300x300 centered at x=114..414, y=246..546)
  assert(parser.loadPage(1, buf.data(), buf.size()) == pageBytes);
  assert(pxAt(10, 400) == 1);   // left white margin
  assert(pxAt(264, 400) == 0);  // centered black square
  assert(pxAt(510, 400) == 1);  // right white margin

  // Page 2 (JPEG stub: 400x600 white center, black top/bottom bars)
  assert(parser.loadPage(2, buf.data(), buf.size()) == pageBytes);
  assert(pxAt(264, 10) == 1);   // top page margin
  assert(pxAt(264, 110) == 0);  // top black bar of JPEG
  assert(pxAt(264, 400) == 1);  // white center of JPEG

  parser.close();

  // Verify fast 56-byte header + final page entry completeness probe (catches partial & truncated XTCs)
  {
    assert(neko::readXtcPageCount("/Manga/One Piece/Ch_0001.xtc") == 3);
    assert(neko::isOfflineChapterComplete("/Manga/One Piece/Ch_0001.xtc", 3));
    assert(neko::isOfflineChapterComplete("/Manga/One Piece/Ch_0001.xtc", 0));
    assert(!neko::isOfflineChapterComplete("/Manga/One Piece/Ch_0001.xtc", 4));
    assert(!neko::isOfflineChapterComplete("/Manga/One Piece/Ch_0001.xtc", 28));
    assert(neko::readXtcPageCount("/Manga/One Piece/Ch_9999.xtc") == 0);
    assert(!neko::isOfflineChapterComplete("/Manga/One Piece/Ch_9999.xtc", 1));
    assert(neko::readXtcPageCount("/tmp/p3.bad") == 0);
    assert(!neko::isOfflineChapterComplete("/tmp/p3.bad", 0));

    // Create a truncated copy of the valid 3-page XTC (valid header, cut off mid-body)
    HalFile src, trunc;
    assert(Storage.openFileForRead("TEST", "/Manga/One Piece/Ch_0001.xtc", src));
    assert(Storage.openFileForWrite("TEST", "/Manga/One Piece/Ch_Trunc.xtc", trunc));
    std::vector<uint8_t> partial(1024);
    const int n = src.read(partial.data(), partial.size());
    assert(n == 1024);
    assert(trunc.write(partial.data(), static_cast<size_t>(n)) == 1024);
    src.close();
    trunc.close();
    assert(neko::readXtcPageCount("/Manga/One Piece/Ch_Trunc.xtc") == 0);
    assert(!neko::isOfflineChapterComplete("/Manga/One Piece/Ch_Trunc.xtc", 3));
    assert(!neko::isOfflineChapterComplete("/Manga/One Piece/Ch_Trunc.xtc", 0));
    Storage.remove("/Manga/One Piece/Ch_Trunc.xtc");

    // Verify mid-decode cancel callback aborts real WebP packing immediately and leaves no partial/tmp files
    int pollCalls = 0;
    auto abortMidDecode = [](void* raw) -> bool { return ++(*static_cast<int*>(raw)) >= 3; };
    size_t cancelPacked = 99;
    const std::string cancelXtc = "/Manga/One Piece/Ch_Cancel.xtc";
    assert(!neko::buildChapterXtc({"/tmp/p0.webp", "/tmp/p1.png"}, "/.crossink/neko/tmp/page.bmp", cancelXtc,
                                  "Cancel Test", "MangaDex / Neko-Lite", 528, 792, nullptr, nullptr, &cancelPacked,
                                  abortMidDecode, &pollCalls));
    assert(pollCalls >= 3);
    assert(cancelPacked == 0);
    assert(!Storage.exists(cancelXtc.c_str()));
    assert(!Storage.exists((cancelXtc + ".tmp").c_str()));
  }

  // Verify streaming 2x high-res XTC round-trip (1056x1584 -> openPageStream + 1:1 native zoom + 4-level gray map)
  {
    const std::string hdXtc = "/Manga/One Piece/Ch_0002.xtc";
    size_t hdPacked = 0;
    assert(neko::buildChapterXtc({"/tmp/p0.webp"}, "/.crossink/neko/tmp/page.bmp", hdXtc, "One Piece - Ch. 2",
                                 "MangaDex / Neko-Lite", 1056, 1584, nullptr, nullptr, &hdPacked));
    assert(hdPacked == 1);
    xtc::XtcParser hdParser;
    assert(hdParser.open(hdXtc.c_str()) == xtc::XtcError::OK);
    assert(hdParser.getWidth() == 1056 && hdParser.getHeight() == 1584 && hdParser.getBitDepth() == 1);
    uint64_t dataOff = 0;
    uint16_t sw = 0, sh = 0;
    assert(hdParser.openPageStream(0, dataOff, sw, sh));
    assert(sw == 1056 && sh == 1584);
    const size_t rowBytes = (sw + 7) / 8;  // 132 bytes
    std::vector<uint8_t> row(rowBytes);
    // Top white margin (y=10) must be all 0xFF
    assert(hdParser.readPageStreamAt(dataOff + 10 * rowBytes, row.data(), rowBytes) == rowBytes);
    for (uint8_t b : row) assert(b == 0xFF);
    // Bottom-left quadrant of centered 1056x1056 WebP (y = 264 + 750 = 1014, x = 200) must be black (0)
    assert(hdParser.readPageStreamAt(dataOff + 1014 * rowBytes, row.data(), rowBytes) == rowBytes);
    assert(((row[200 >> 3] >> (7 - (200 & 7))) & 1U) == 0);
    // Top-right quadrant (y = 264 + 200 = 464, x = 800) must be white (1)
    assert(hdParser.readPageStreamAt(dataOff + 464 * rowBytes, row.data(), rowBytes) == rowBytes);
    assert(((row[800 >> 3] >> (7 - (800 & 7))) & 1U) == 1);
    hdParser.closePageStream();
    hdParser.close();

    // Verify readXtcPageCount width/height extraction & minWidth HD completeness check
    {
      uint16_t rw = 0, rh = 0;
      assert(neko::readXtcPageCount(hdXtc, &rw, &rh) == 1);
      assert(rw == 1056 && rh == 1584);
      assert(neko::isOfflineChapterComplete(hdXtc, 1, 1056));
      assert(!neko::isOfflineChapterComplete(hdXtc, 1, 1200));

      const std::string sdResXtc = "/Manga/One Piece/Ch_0001_sd.xtc";
      size_t sdPacked = 0;
      assert(neko::buildChapterXtc({"/tmp/p0.webp"}, "/.crossink/neko/tmp/page.bmp", sdResXtc, "One Piece - Ch. 1",
                                   "MangaDex / Neko-Lite", 528, 792, nullptr, nullptr, &sdPacked));
      uint16_t sw1 = 0, sh1 = 0;
      assert(neko::readXtcPageCount(sdResXtc, &sw1, &sh1) == 1);
      assert(sw1 == 528 && sh1 == 792);
      assert(neko::isOfflineChapterComplete(sdResXtc, 1, 0));       // Legacy no-minWidth check passes
      assert(!neko::isOfflineChapterComplete(sdResXtc, 1, 1056));   // 2x HD check flags 1x file for upgrade
      Storage.remove(sdResXtc.c_str());
    }

    // Verify 2x->1x 4-level grayscale density mapping
    assert(neko::mapBlackCoverageToGrayLevel(0, 4) == 3);
    assert(neko::mapBlackCoverageToGrayLevel(1, 4) == 2);
    assert(neko::mapBlackCoverageToGrayLevel(2, 4) == 1);
    assert(neko::mapBlackCoverageToGrayLevel(3, 4) == 0);
    assert(neko::mapBlackCoverageToGrayLevel(4, 4) == 0);

    // Verify native 1:1 2x zoom viewport on 1056x1584 is exact 528x792 with 50% H & V overlap
    const auto vp0 = neko::ZoomViewport::forZone(0, 1056, 1584);
    assert(vp0.srcW == 528 && vp0.srcH == 792 && vp0.srcX == 528 && vp0.srcY == 0);
    const auto vp1 = neko::ZoomViewport::forZone(1, 1056, 1584);
    assert(vp1.srcW == 528 && vp1.srcH == 792 && vp1.srcX == 264 && vp1.srcY == 0);
    const auto vp2 = neko::ZoomViewport::forZone(2, 1056, 1584);
    assert(vp2.srcW == 528 && vp2.srcH == 792 && vp2.srcX == 0 && vp2.srcY == 0);
    // Horizontal overlap between Right<->Center and Center<->Left is 264 px (50% of viewport)
    assert(vp1.srcX + vp1.srcW > vp0.srcX && vp2.srcX + vp2.srcW > vp1.srcX);
    const auto vp8 = neko::ZoomViewport::forZone(8, 1056, 1584);
    assert(vp8.srcW == 528 && vp8.srcH == 792 && vp8.srcX == 0 && vp8.srcY == 792);
  }
  std::printf("PASS: 2x HD XTC (1056x1584) streaming + native 1:1 3x3 zoom viewport + 4-level gray mapping\n");
}

static void testMangaZoomViewport() {
  // Verify 9 overlapping 2x RTL manga zones (3 cols x 3 rows) on X3 (528x792), X4 (480x800), and odd dims
  for (auto [w, h] : std::vector<std::pair<uint16_t, uint16_t>>{{1056, 1584}, {528, 792}, {480, 800}, {137, 211}}) {
    uint8_t z = 0;
    for (int step = 0; step < 9; ++step) {
      const auto vp = neko::ZoomViewport::forZone(z, w, h);
      assert(vp.srcX + vp.srcW <= w);
      assert(vp.srcY + vp.srcH <= h);
      if (step == 0) assert(vp.col == 2 && vp.row == 0);  // Top-Right first (RTL manga)
      if (step == 1) assert(vp.col == 1 && vp.row == 0);  // Top-Center (50% horizontal overlap)
      if (step == 2) assert(vp.col == 0 && vp.row == 0);  // Top-Left
      if (step == 3) assert(vp.col == 2 && vp.row == 1);  // Mid-Right (50% vertical overlap)
      if (step == 4) assert(vp.col == 1 && vp.row == 1);  // Mid-Center (50% H & V overlap)
      if (step == 8) assert(vp.col == 0 && vp.row == 2);  // Bottom-Left last
      const bool turned = neko::ZoomViewport::stepForward(z);
      assert(turned == (step == 8));
    }
    assert(z == 0);
    // Stepping backward from 0 requests previous page and lands on zone 8 (Bottom-Left)
    assert(neko::ZoomViewport::stepBack(z) == true);
    assert(z == 8);
    assert(neko::ZoomViewport::stepBack(z) == false);
    assert(z == 7);
  }
  std::printf("PASS: MangaZoom 9-zone (3x3) RTL viewport bounds, H+V overlap & stepping\n");
}

static void testLatestReadableAndProbeSax() {
  // Include a 2600-char description (> TOKEN_BUF_SIZE=2048) to ensure onStringPrefix safely clears pendingKey
  std::string longDesc(2600, 'A');
  const std::string json = std::string(R"({
    "result": "ok",
    "total": 999,
    "data": [
      {
        "id": "11111111-1111-1111-1111-111111111111",
        "type": "chapter",
        "attributes": {"chapter": "12", "pages": 18},
        "relationships": [
          {"id": "00000000-0000-0000-0000-000000000099", "type": "scanlation_group"},
          {
            "id": "a1c7c817-4e59-43b7-9365-09675a149a6f",
            "type": "manga",
            "attributes": {
              "description": {"en": ")") + longDesc + R"("},
              "title": {"en": "The Ancient Magus' Bride"},
              "status": "ongoing",
              "year": 2013
            }
          }
        ]
      },
      {
        "id": "22222222-2222-2222-2222-222222222222",
        "type": "chapter",
        "relationships": [
          {
            "id": "a1c7c817-4e59-43b7-9365-09675a149a6f",
            "type": "manga",
            "attributes": {"title": {"en": "The Ancient Magus' Bride"}, "status": "ongoing", "year": 2013}
          }
        ]
      },
      {
        "id": "33333333-3333-3333-3333-333333333333",
        "type": "chapter",
        "relationships": [
          {
            "id": "b2d8d928-5f60-54c8-a476-1a786b25ab70",
            "type": "manga",
            "attributes": {"title": {"ja": "日本語"}, "altTitles": [{"en": "Fool for the City"}], "status": "completed", "year": 2024}
          }
        ]
      }
    ]
  })";

  std::vector<neko::MangaSummary> list;
  int total = 0;
  assert(neko::parseLatestReadableJson(json, list, total));
  assert(total == 999);
  assert(list.size() == 2);  // Deduplicated second chapter of same manga
  assert(list[0].title == "The Ancient Magus' Bride" && list[0].year == 2013);
  assert(list[1].title == "Fool for the City" && list[1].status == "completed");

  int probeTotal = 0;
  assert(neko::parseTotalOnlyJson(R"({"result":"ok","data":[{"id":"1"}],"total":24})", probeTotal));
  assert(probeTotal == 24);
  std::printf("PASS: Latest readable dedup SAX & external-chapter probe SAX\n");
}

static void testReadStoreAndStorageEstimator() {
  // 1. Key extraction and path validation
  assert(neko::extractMangaKey("/Manga/One Piece/Ch_0001.xtc") == "One Piece/Ch_0001.xtc");
  assert(neko::extractMangaKey("/Manga/Berserk/Ch_0012.5.xtc") == "Berserk/Ch_0012.5.xtc");
  assert(neko::extractMangaKey("/Books/Dune.xtc").empty());
  assert(neko::extractMangaKey("/Manga/NoSubdir.xtc").empty());
  assert(neko::extractMangaKey("/Manga/../evil/Ch_0001.xtc").empty());
  assert(neko::extractMangaKey("/Manga/Series/Sub/Ch_0001.xtc").empty());
  assert(neko::makeMangaKey("One Piece", "Ch_0042.xtc") == "One Piece/Ch_0042.xtc");
  assert(neko::makeMangaKey("../bad", "Ch_0001.xtc").empty());

  // 2. Offline chapter display formatting
  assert(neko::formatOfflineChapterTitle("Ch_0001.xtc") == "Ch. 1");
  assert(neko::formatOfflineChapterTitle("Ch_0012.5.xtc") == "Ch. 12.5");
  assert(neko::formatOfflineChapterTitle("Ch_0000.xtc") == "Ch. 0");
  assert(neko::formatOfflineChapterTitle("Ch_Oneshot_abcdef12.xtc") == "Oneshot");
  assert(neko::formatOfflineChapterTitle("CustomBonus.XTC") == "CustomBonus");

  // 3. Human-readable byte size formatting
  assert(neko::formatByteSize(512) == "512 B");
  assert(neko::formatByteSize(2048) == "2 KB");
  assert(neko::formatByteSize(5ULL * 1024ULL * 1024ULL) == "5.0 MB");
  assert(neko::formatByteSize(128ULL * 1024ULL * 1024ULL) == "128 MB");
  assert(neko::formatByteSize(2ULL * 1024ULL * 1024ULL * 1024ULL) == "2.0 GB");

  // 3b. Transfer speed & ETA formatting / estimation
  assert(neko::formatTransferSpeed(0) == "--");
  assert(neko::formatTransferSpeed(512) == "< 1 KB/s");
  assert(neko::formatTransferSpeed(84 * 1024) == "84 KB/s");
  assert(neko::formatTransferSpeed(1536 * 1024) == "1.5 MB/s");
  assert(neko::formatEtaDuration(0) == "< 5s");
  assert(neko::formatEtaDuration(4) == "< 5s");
  assert(neko::formatEtaDuration(42) == "42s");
  assert(neko::formatEtaDuration(125) == "2m 05s");
  assert(neko::formatEtaDuration(720) == "12m");
  assert(neko::formatEtaDuration(3665) == "1h 01m");
  assert(neko::estimateRemainingSeconds(0, 5, 10) == 0);
  assert(neko::estimateRemainingSeconds(10000, 0, 10) == 0);
  assert(neko::estimateRemainingSeconds(10000, 5, 0) == 0);
  assert(neko::estimateRemainingSeconds(10000, 2, 6) == 30);
  assert(neko::estimateRemainingSeconds(500, 2, 1) == 1);

  // 4. Series storage estimator (2x HD X3 = 1056x1584 -> ~209 KB/page -> ~4.2 MB per 20-page ch)
  {
    // Plenty of space (2 GB free) -> fits 50 chapters
    const auto fitPlan = neko::estimateSeriesStorage(1056, 1584, 20, 50, true, 2ULL * 1024ULL * 1024ULL * 1024ULL);
    assert(fitPlan.spaceKnown);
    assert(fitPlan.fitsEntireSeries);
    assert(fitPlan.maxChaptersThatFit == 50);
    assert(fitPlan.bytesPerChapter > 4000000ULL && fitPlan.bytesPerChapter < 4400000ULL);

    // Limited space (100 MB free - 64 MB reserve = 36 MB usable -> ~8 chapters fit out of 100)
    const auto tightPlan = neko::estimateSeriesStorage(1056, 1584, 20, 100, true, 100ULL * 1024ULL * 1024ULL);
    assert(tightPlan.spaceKnown);
    assert(!tightPlan.fitsEntireSeries);
    assert(tightPlan.usableBytes == 36ULL * 1024ULL * 1024ULL);
    assert(tightPlan.maxChaptersThatFit >= 8 && tightPlan.maxChaptersThatFit <= 9);

    // Below 64 MB safety reserve -> 0 chapters fit
    const auto fullPlan = neko::estimateSeriesStorage(1056, 1584, 20, 10, true, 40ULL * 1024ULL * 1024ULL);
    assert(!fullPlan.fitsEntireSeries);
    assert(fullPlan.usableBytes == 0);
    assert(fullPlan.maxChaptersThatFit == 0);

    // Unknown SD free space -> allows downloading without blocking
    const auto unkPlan = neko::estimateSeriesStorage(1056, 1584, 20, 25, false, 0);
    assert(!unkPlan.spaceKnown);
    assert(unkPlan.fitsEntireSeries);
    assert(unkPlan.maxChaptersThatFit == 25);
  }

  // 5. NekoReadStore SD persistence, toggle, markReadAndSave, and .bak recovery
  {
    Storage.remove(neko::NekoReadStore::kFilePath);
    Storage.remove(neko::NekoReadStore::kBakPath);

    neko::NekoReadStore store;
    assert(!store.load());
    assert(store.size() == 0);

    assert(store.setReadPath("/Manga/One Piece/Ch_0001.xtc", true));
    assert(!store.setReadPath("/Manga/One Piece/Ch_0001.xtc", true));  // Idempotent
    assert(store.setReadPath("/Manga/One Piece/Ch_0002.xtc", true));
    assert(!store.setReadPath("/Books/Novel.xtc", true));              // Rejects non-/Manga/
    assert(store.isReadPath("/Manga/One Piece/Ch_0001.xtc"));
    assert(!store.isReadPath("/Manga/One Piece/Ch_0003.xtc"));
    assert(store.save());

    // Reload from SD
    neko::NekoReadStore reloaded;
    assert(reloaded.load());
    assert(reloaded.size() == 2);
    assert(reloaded.isReadKey("One Piece/Ch_0001.xtc"));
    assert(reloaded.isReadKey("One Piece/Ch_0002.xtc"));

    // Toggle off -> save -> reload
    assert(!reloaded.toggleReadKey("One Piece/Ch_0001.xtc"));
    assert(reloaded.save());
    neko::NekoReadStore afterToggle;
    assert(afterToggle.load());
    assert(afterToggle.size() == 1);
    assert(!afterToggle.isReadKey("One Piece/Ch_0001.xtc"));
    assert(afterToggle.isReadKey("One Piece/Ch_0002.xtc"));

    // Convenience helper markReadAndSave()
    assert(!neko::NekoReadStore::markReadAndSave("/Books/SomeBook.xtc"));
    assert(neko::NekoReadStore::markReadAndSave("/Manga/Berserk/Ch_0001.xtc"));
    assert(neko::NekoReadStore::markReadAndSave("/Manga/Berserk/Ch_0001.xtc"));  // Already read -> fast true
    neko::NekoReadStore afterMark;
    assert(afterMark.load());
    assert(afterMark.isReadKey("Berserk/Ch_0001.xtc"));
    assert(afterMark.isReadKey("One Piece/Ch_0002.xtc"));

    // .bak recovery when primary read_state.txt is missing
    assert(Storage.replaceFile(neko::NekoReadStore::kFilePath, neko::NekoReadStore::kBakPath));
    assert(!Storage.exists(neko::NekoReadStore::kFilePath));
    neko::NekoReadStore recovered;
    assert(recovered.load());
    assert(recovered.size() == 2);
    assert(recovered.isReadKey("Berserk/Ch_0001.xtc"));

    // Per-series read count & clearSeries() (used when resetting a series)
    assert(recovered.setReadPath("/Manga/Berserk/Ch_0002.xtc", true));
    assert(recovered.countReadInSeries("Berserk") == 2);
    assert(recovered.countReadInSeries("One Piece") == 1);
    assert(recovered.clearSeries("Berserk") == 2);
    assert(recovered.countReadInSeries("Berserk") == 0);
    assert(recovered.countReadInSeries("One Piece") == 1);
    assert(recovered.isReadKey("One Piece/Ch_0002.xtc"));
    assert(recovered.save());
    neko::NekoReadStore afterClear;
    assert(afterClear.load());
    assert(afterClear.size() == 1);
    assert(afterClear.countReadInSeries("Berserk") == 0);
    assert(afterClear.isReadKey("One Piece/Ch_0002.xtc"));
  }
  std::printf("PASS: NekoReadStore SD persistence (.bak recovery) & SD series storage estimator\n");
}

static void testGuidedOneButtonZoomFlow() {
  using S = neko::GuidedZoomState;
  using R = S::StepResult;
  S st{};
  assert(!st.zoomed && !st.autoZoomOnNext && !st.rtlControlsActive());

  // Normal 1x reading: Forward turns pages directly without zooming
  assert(st.stepForward() == R::NextPage);
  assert(!st.zoomed && !st.autoZoomOnNext && !st.rtlControlsActive());
  assert(st.stepBack() == R::PrevPage);
  assert(!st.zoomed && !st.autoZoomOnNext);

  // Enter zoom -> Top-Right (zone 0), RTL controls active
  st.enterZoom();
  assert(st.zoomed && st.autoZoomOnNext && st.zone == 0 && st.rtlControlsActive());

  // One-button Forward cycle through all 9 RTL zones (0..8: Right -> Center -> Left per row)
  for (uint8_t expected = 1; expected < neko::ZoomViewport::kZoneCount; ++expected) {
    assert(st.stepForward() == R::RedrawSamePage);
    assert(st.zoomed && st.autoZoomOnNext && st.zone == expected);
  }

  // Forward from Bottom-Left (zone 8) -> Next Page showing FULL 1x overview with autoZoomOnNext armed!
  assert(st.stepForward() == R::NextPage);
  assert(!st.zoomed && st.autoZoomOnNext && st.zone == 0 && st.rtlControlsActive());

  // Next click of the SAME Forward button zooms right into Top-Right (zone 0) of the new page!
  assert(st.stepForward() == R::RedrawSamePage);
  assert(st.zoomed && st.autoZoomOnNext && st.zone == 0);

  // Symmetric Back from Top-Right (zone 0) -> back to full 1x overview of the same page
  assert(st.stepBack() == R::RedrawSamePage);
  assert(!st.zoomed && st.autoZoomOnNext && st.zone == 0);

  // Back from full 1x overview -> Previous page Bottom-Left (zone 8)
  assert(st.stepBack() == R::PrevPage);
  assert(st.zoomed && st.autoZoomOnNext && st.zone == 8);

  // Blocked Back at page 0 restores clean overview state
  st.onPrevPageBlocked();
  assert(!st.zoomed && st.autoZoomOnNext && st.zone == 0);

  // Explicit exitZoom restores normal 1x reading
  st.enterZoom();
  st.exitZoom();
  assert(!st.zoomed && !st.autoZoomOnNext && st.zone == 0 && !st.rtlControlsActive());
  std::printf("PASS: 1-button guided RTL manga zoom flow\n");
}

static void testLibrarySeriesAndProgressHelpers() {
  // 1. Manga series folder classification
  std::string seriesName;
  assert(library::isMangaSeriesFolderPath("/Manga/Dorohedoro", &seriesName));
  assert(seriesName == "Dorohedoro");
  assert(library::isMangaSeriesFolderPath("/manga/Berserk/", &seriesName));
  assert(seriesName == "Berserk");
  assert(!library::isMangaSeriesFolderPath("/Manga"));
  assert(!library::isMangaSeriesFolderPath("/Manga/"));
  assert(!library::isMangaSeriesFolderPath("/Books/SciFi"));
  assert(!library::isMangaSeriesFolderPath("/"));

  // 2. Series display name extraction (recovers full title when FAT folder was truncated at 44 chars)
  assert(library::extractSeriesDisplayName("/Manga/Dorohedoro", "Dorohedoro - Ch. 1") == "Dorohedoro");
  assert(library::extractSeriesDisplayName("/Manga/Dorohedoro All Star Directory Complete Editi",
                                           "Dorohedoro All Star Directory Complete Edition - Oneshot") ==
         "Dorohedoro All Star Directory Complete Edition");
  assert(library::extractSeriesDisplayName("/Manga/Berserk", "Volume 01") == "Berserk");
  assert(library::extractSeriesDisplayName("/Manga/Berserk", "") == "Berserk");

  // 3. Natural chapter ordering (especially decimal chapters like Ch_0010 vs Ch_0010.5!)
  std::vector<std::string> files = {
      "Ch_0100.xtc", "Ch_Oneshot_4b612b06.xtc", "Ch_0010.5.xtc", "Ch_0002.xtc",
      "Ch_0010.xtc", "Ch_0001.5.xtc",           "Ch_0001.xtc",   "Ch_0011.xtc",
      "Ch_0009.xtc",
  };
  std::sort(files.begin(), files.end(), library::chapterNameNaturalLess);
  const std::vector<std::string> expected = {
      "Ch_0001.xtc", "Ch_0001.5.xtc", "Ch_0002.xtc", "Ch_0009.xtc", "Ch_0010.xtc",
      "Ch_0010.5.xtc", "Ch_0011.xtc", "Ch_0100.xtc", "Ch_Oneshot_4b612b06.xtc",
  };
  assert(files == expected);

  // Unpadded names also sort numerically
  std::vector<std::string> unpadded = {"Ch_10.5.xtc", "Ch_2.xtc", "Ch_10.xtc", "Ch_1.xtc"};
  std::sort(unpadded.begin(), unpadded.end(), library::chapterNameNaturalLess);
  assert((unpadded == std::vector<std::string>{"Ch_1.xtc", "Ch_2.xtc", "Ch_10.xtc", "Ch_10.5.xtc"}));

  // 4. Concise chapter labels inside a series folder
  assert(library::formatSeriesChapterLabel("Ch_0001.xtc", "Dorohedoro - Ch. 1", "Dorohedoro") == "Ch. 1");
  assert(library::formatSeriesChapterLabel("Ch_0010.5.xtc", "", "Dorohedoro") == "Ch. 10.5");
  assert(library::formatSeriesChapterLabel("Ch_Oneshot_4b612b06.xtc", "", "Dorohedoro") == "Oneshot");
  assert(library::formatSeriesChapterLabel("vol1.xtc", "Berserk - Vol 1", "Berserk") == "Vol 1");
  assert(library::formatSeriesChapterLabel("Extra.xtc", "", "Berserk") == "Extra");

  // 5. Book & series progress badges + subtitles
  assert(library::formatBookProgressValue(-1, false) == "0%");
  assert(library::formatBookProgressValue(0, false) == "0%");
  assert(library::formatBookProgressValue(47, false) == "47%");
  assert(library::formatBookProgressValue(100, false) == "100%");
  assert(library::formatBookProgressValue(-1, true) == "100%");
  assert(library::formatSeriesProgressValue(0, 9) == "0/9");
  assert(library::formatSeriesProgressValue(3, 9) == "3/9");
  assert(library::formatSeriesProgressValue(12, 9) == "9/9");
  assert(library::formatSeriesSubtitle(9, 0, "", -1) == "9 chapters");
  assert(library::formatSeriesSubtitle(9, 3, "", -1) == "9 chapters · 3 read");
  assert(library::formatSeriesSubtitle(9, 9, "", -1) == "9 chapters · All read");
  assert(library::formatSeriesSubtitle(9, 2, "Ch. 3", 47) == "9 chapters · Ch. 3 (47%)");
  assert(library::formatSeriesSubtitle(9, 3, "Ch. 3", 100) == "9 chapters · Finished Ch. 3");

  // 6. Auto-continue chapter selection
  // In-progress active chapter stays selected
  assert(library::pickContinueChapterIndex({true, true, false, false}, 2, 47) == 2);
  // Finished active chapter advances straight to the next unread chapter
  assert(library::pickContinueChapterIndex({true, true, true, false, false}, 2, 100) == 3);
  // Active chapter at 100% progress (even before read flag synced) still advances
  assert(library::pickContinueChapterIndex({true, false, false}, 1, 100) == 2);
  // No active chapter picks first unread chapter
  assert(library::pickContinueChapterIndex({true, true, false, false}, -1, -1) == 2);
  // All chapters read falls back cleanly to active or 0
  assert(library::pickContinueChapterIndex({true, true, true}, 1, 100) == 1);
  assert(library::pickContinueChapterIndex({true, true, true}, -1, -1) == 0);
  std::printf("PASS: Library series grouping, natural chapter order, progress badges & auto-continue\n");
}

static void testMangaLabelModes() {
  using neko::MangaConfirmIcon;
  using neko::MangaLabelMode;

  // Legacy migration defaults
  assert(neko::legacyDefaultMangaLabelMode(0) == MangaLabelMode::OFF);
  assert(neko::legacyDefaultMangaLabelMode(1) == MangaLabelMode::FULL_LABELS);

  // Cycling forward & backward across all 4 modes
  assert(neko::cycleMangaLabelMode(MangaLabelMode::OFF, 1) == MangaLabelMode::COMPACT);
  assert(neko::cycleMangaLabelMode(MangaLabelMode::COMPACT, 1) == MangaLabelMode::BOTTOM_ROW);
  assert(neko::cycleMangaLabelMode(MangaLabelMode::BOTTOM_ROW, 1) == MangaLabelMode::FULL_LABELS);
  assert(neko::cycleMangaLabelMode(MangaLabelMode::FULL_LABELS, 1) == MangaLabelMode::OFF);
  assert(neko::cycleMangaLabelMode(MangaLabelMode::OFF, -1) == MangaLabelMode::FULL_LABELS);
  assert(neko::cycleMangaLabelMode(MangaLabelMode::BOTTOM_ROW, -1) == MangaLabelMode::COMPACT);

  // Names, subtitles, lift heights
  assert(std::string(neko::mangaLabelModeName(MangaLabelMode::OFF)) == "Off");
  assert(std::string(neko::mangaLabelModeName(MangaLabelMode::COMPACT)) == "Compact");
  assert(std::string(neko::mangaLabelModeName(MangaLabelMode::BOTTOM_ROW)) == "Bottom Row");
  assert(std::string(neko::mangaLabelModeName(MangaLabelMode::FULL_LABELS)) == "Full");
  assert(neko::mangaLabelLiftPx(MangaLabelMode::OFF, 36) == 0);
  assert(neko::mangaLabelLiftPx(MangaLabelMode::COMPACT, 36) == 22);
  assert(neko::mangaLabelLiftPx(MangaLabelMode::BOTTOM_ROW, 36) == statusBarHints::kAlignedRowHeight + 4);
  assert(neko::mangaLabelLiftPx(MangaLabelMode::FULL_LABELS, 36) == 40);

  // JSON round-trip and malformed input rejection
  for (uint8_t m = 0; m < static_cast<uint8_t>(MangaLabelMode::COUNT); ++m) {
    const auto mode = static_cast<MangaLabelMode>(m);
    MangaLabelMode parsed = MangaLabelMode::OFF;
    assert(neko::parseMangaLabelModeJson(neko::serializeMangaLabelModeJson(mode), parsed));
    assert(parsed == mode);
  }
  {
    MangaLabelMode parsed = MangaLabelMode::COMPACT;
    assert(!neko::parseMangaLabelModeJson("{\"mode\":99}", parsed));
    assert(!neko::parseMangaLabelModeJson("{\"other\":1}", parsed));
    assert(!neko::parseMangaLabelModeJson("{}", parsed));
    assert(parsed == MangaLabelMode::COMPACT);  // unchanged on parse failure
  }

  // Icon sprite selection (Prev/Next/Back/Menu/ZoomIn/ZoomOut)
  assert(neko::mangaButtonIconRows(statusBarHints::ReaderButtonRole::Prev, MangaConfirmIcon::ZOOM_IN) ==
         statusBarHints::kIconRows[0]);
  assert(neko::mangaButtonIconRows(statusBarHints::ReaderButtonRole::Next, MangaConfirmIcon::ZOOM_IN) ==
         statusBarHints::kIconRows[1]);
  assert(neko::mangaButtonIconRows(statusBarHints::ReaderButtonRole::Back, MangaConfirmIcon::ZOOM_IN) ==
         statusBarHints::kIconRows[3]);
  assert(neko::mangaButtonIconRows(statusBarHints::ReaderButtonRole::Menu, MangaConfirmIcon::MENU) ==
         statusBarHints::kIconRows[2]);
  assert(neko::mangaButtonIconRows(statusBarHints::ReaderButtonRole::Menu, MangaConfirmIcon::ZOOM_IN) ==
         neko::kMangaZoomInIcon);
  assert(neko::mangaButtonIconRows(statusBarHints::ReaderButtonRole::Menu, MangaConfirmIcon::ZOOM_OUT) ==
         neko::kMangaZoomOutIcon);
  assert(neko::mangaButtonIconRows(statusBarHints::ReaderButtonRole::None, MangaConfirmIcon::MENU) == nullptr);

  std::printf("PASS: MangaLabelMode (Off/Compact/Bottom Row/Full), JSON persistence & icon sprites\n");
}

int main() {
  testValidatorsAndPaths();
  testMangaSearchSax();
  testLatestReadableAndProbeSax();
  testChapterFeedSax();
  testAtHomeSax();
  testMangaSharpThinLinePreservationAndProbe();
  testXtcRoundTripWithRealParser();
  testMangaZoomViewport();
  testReadStoreAndStorageEstimator();
  testGuidedOneButtonZoomFlow();
  testLibrarySeriesAndProgressHelpers();
  testMangaLabelModes();
  std::printf("ALL NEKO-LITE TESTS PASSED\n");
  return 0;
}
"""


def main() -> int:
  cxx = shutil.which("c++") or shutil.which("clang++") or shutil.which("g++")
  if not cxx:
    print("FAIL: no C++ compiler found", file=sys.stderr)
    return 1

  with tempfile.TemporaryDirectory(prefix="crossdeck_neko_test_") as tmp:
    tmp_dir = Path(tmp)
    stub_dir = tmp_dir / "stubs"
    fs_root = tmp_dir / "sd"
    (fs_root / "tmp").mkdir(parents=True, exist_ok=True)
    (fs_root / ".crossink" / "neko" / "tmp").mkdir(parents=True, exist_ok=True)

    # Seed mixed test inputs on the mock SD card
    (fs_root / "tmp" / "p0.webp").write_bytes(base64.b64decode(EMBEDDED_VP8_B64))
    (fs_root / "tmp" / "p1.png").write_bytes(b"\x89PNG\r\n\x1a\n" + b"\x00" * 16)
    (fs_root / "tmp" / "p2.jpg").write_bytes(b"\xff\xd8\xff\xe0" + b"\x00" * 16)
    (fs_root / "tmp" / "p3.bad").write_bytes(b"NOT_AN_IMAGE_FILE")
    # Minimal baseline SOF0 JPEG (1200x1800) and progressive SOF2 JPEG (1200x1800) for header probe tests
    (fs_root / "tmp" / "base.jpg").write_bytes(
        b"\xff\xd8\xff\xe0\x00\x04\x00\x00\xff\xc0\x00\x0b\x08\x07\x08\x04\xb0\x01\x01\x11\x00"
    )
    (fs_root / "tmp" / "prog.jpg").write_bytes(
        b"\xff\xd8\xff\xe0\x00\x04\x00\x00\xff\xc2\x00\x0b\x08\x07\x08\x04\xb0\x01\x01\x11\x00"
    )
    # Wide double-page progressive SOF2 JPEG spread (2800x1240 -> 1/2-scale 4x4 full-res decode)
    (fs_root / "tmp" / "wide_prog.jpg").write_bytes(
        b"\xff\xd8\xff\xe0\x00\x04\x00\x00\xff\xc2\x00\x0b\x08\x04\xd8\x0a\xf0\x01\x01\x11\x00"
    )
    # Non-YCbCr literal RGB progressive SOF2 JPEG ('R','G','B' component IDs -> fallback only)
    (fs_root / "tmp" / "rgb_prog.jpg").write_bytes(
        b"\xff\xd8\xff\xc2\x00\x11\x08\x07\x08\x04\xb0\x03R\x11\x00G\x11\x00B\x11\x00"
    )
    # Valid 1200x1800, B4 manga 2150x3035, 26MP mega 4299x6071 gray, and oversized 8598x6071 RGB PNGs
    (fs_root / "tmp" / "valid.png").write_bytes(
        b"\x89PNG\r\n\x1a\n\x00\x00\x00\x0dIHDR\x00\x00\x04\xb0\x00\x00\x07\x08\x08\x00\x00\x00\x00"
    )
    (fs_root / "tmp" / "b4_manga.png").write_bytes(
        b"\x89PNG\r\n\x1a\n\x00\x00\x00\x0dIHDR\x00\x00\x08\x66\x00\x00\x0b\xdb\x08\x02\x00\x00\x00"
    )
    (fs_root / "tmp" / "mega.png").write_bytes(
        b"\x89PNG\r\n\x1a\n\x00\x00\x00\x0dIHDR\x00\x00\x10\xcb\x00\x00\x17\xb7\x08\x00\x00\x00\x00"
    )
    (fs_root / "tmp" / "huge.png").write_bytes(
        b"\x89PNG\r\n\x1a\n\x00\x00\x00\x0dIHDR\x00\x00\x21\x96\x00\x00\x17\xb7\x08\x02\x00\x00\x00"
    )

    write_stubs(stub_dir, fs_root)
    harness = tmp_dir / "harness.cpp"
    harness.write_text(HARNESS_CPP, encoding="utf-8")
    exe = tmp_dir / "neko_test"

    cmd = [
        cxx,
        "-std=c++20",
        "-O1",
        "-g",
        "-Wall",
        "-Wextra",
        "-Wno-parentheses",
        "-Werror",
        "-DNEKO_HOST_TEST",
        "-fsanitize=address,undefined",
        f"-I{stub_dir}",
        f"-I{ROOT / 'src'}",
        f"-I{ROOT / 'lib' / 'WebpToBmpConverter'}",
        f"-I{ROOT / 'lib' / 'GfxRenderer'}",
        f"-I{ROOT / 'lib' / 'Memory'}",
        f"-I{ROOT / 'lib' / 'Xtc'}",
        f"-I{ROOT / 'lib' / 'FsHelpers'}",
        f"-I{ROOT / 'lib' / 'Utf8'}",
        f"-I{ROOT / 'freeink-sdk' / 'libs' / 'network' / 'JsonSax' / 'include'}",
        str(harness),
        str(ROOT / "src" / "util" / "LibrarySeriesHelper.cpp"),
        str(ROOT / "src" / "util" / "MangaDexClient.cpp"),
        str(ROOT / "src" / "util" / "MangaXtcBuilder.cpp"),
        str(ROOT / "src" / "util" / "NekoReadStore.cpp"),
        str(ROOT / "lib" / "FsHelpers" / "FsHelpers.cpp"),
        str(ROOT / "lib" / "Utf8" / "Utf8.cpp"),
        str(ROOT / "lib" / "WebpToBmpConverter" / "WebpToBmpConverter.cpp"),
        str(ROOT / "lib" / "GfxRenderer" / "BmpStreamWriter.cpp"),
        str(ROOT / "lib" / "GfxRenderer" / "BitmapHelpers.cpp"),
        str(ROOT / "lib" / "Xtc" / "Xtc" / "XtcParser.cpp"),
        str(ROOT / "freeink-sdk" / "libs" / "network" / "JsonSax" / "src" / "StreamingJsonParser.cpp"),
        "-o",
        str(exe),
    ]
    subprocess.check_call(cmd)
    subprocess.check_call([str(exe)])

  return 0


if __name__ == "__main__":
  raise SystemExit(main())
