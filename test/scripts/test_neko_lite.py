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
  (stub_dir / "FsHelpers.h").write_text("#pragma once\n", encoding="utf-8")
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
      '  static bool jpegFileTo1BitBmpStreamWithSize(HalFile&, Print& bmpOut, int maxW, int maxH, bool = true) {\n'
      '    int w = std::min(maxW, 400), h = std::min(maxH, 600);\n'
      '    BmpStreamWriter writer;\n'
      '    if (!writer.begin(bmpOut, w, h, true)) return false;\n'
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
      '  static bool pngFileTo1BitBmpStreamWithSize(HalFile&, Print& bmpOut, int maxW, int maxH, bool = true) {\n'
      '    int w = std::min(maxW, 300), h = std::min(maxH, 300);\n'
      '    BmpStreamWriter writer;\n'
      '    if (!writer.begin(bmpOut, w, h, true)) return false;\n'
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
#include <HalStorage.h>
#include <Xtc/XtcParser.h>

#include <cassert>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "util/MangaDexClient.h"
#include "util/MangaXtcBuilder.h"
#include "util/MangaZoom.h"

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

  const std::string searchUrl = neko::buildSearchUrl("Chainsaw Man", 8, 0);
  assert(searchUrl.find("https://api.mangadex.org/manga?") == 0);
  assert(searchUrl.find("title=Chainsaw%20Man") != std::string::npos);
  assert(searchUrl.find("hasAvailableChapters=true") != std::string::npos);
  assert(searchUrl.find('[') == std::string::npos && searchUrl.find(']') == std::string::npos);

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
  std::printf("PASS: validators, URL builders, and FAT32 path sanitization\n");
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
        "relationships": [{"id": "00000000-0000-0000-0000-000000000002", "type": "author"}]
      },
      {
        "id": "b2d8d928-5f60-54c8-a476-1a786b25ab70",
        "type": "manga",
        "attributes": {
          "title": {"ja-ro": "Sousou no Frieren"},
          "altTitles": [{"en": "Frieren: Beyond Journey's End"}],
          "status": "ongoing",
          "year": 2020
        }
      },
      {
        "id": "c3e9ea39-6071-65d9-b587-2b897c36bc81",
        "type": "manga",
        "attributes": {
          "title": {"ja": "漢字タイトル"},
          "altTitles": [{"en": "English Alt Title"}],
          "status": "completed",
          "year": 2015
        }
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
  assert(list[1].title == "Sousou no Frieren");
  assert(list[1].year == 2020);
  assert(list[2].title == "English Alt Title");
  assert(list[2].status == "completed");
  std::printf("PASS: MangaDex /manga SAX parser (%zu entries)\n", list.size());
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
  assert(info.useDataSaver());
  assert(info.preferredPages().size() == 2);  // "../evil.jpg" was stripped!
  assert(info.pageUrl(0) == "https://uploads.mangadex.org/data-saver/abc123def456/s1.webp");
  assert(info.pageUrl(1) == "https://uploads.mangadex.org/data-saver/abc123def456/s2.jpg");

  // Reject insecure http:// baseUrl
  const std::string badHttp = R"({"result":"ok","baseUrl":"http://evil.example","chapter":{"hash":"abc","dataSaver":["1.jpg"]}})";
  neko::AtHomeInfo badInfo;
  assert(!neko::parseAtHomeServerJson(badHttp, badInfo));
  std::printf("PASS: MangaDex at-home SAX parser (dataSaver priority + HTTPS/path guards)\n");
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
  std::printf("PASS: MangaXtcBuilder -> real XtcParser 3-page mixed WebP/PNG/JPEG round-trip\n");
}

static void testMangaZoomViewport() {
  // Verify 6 overlapping 2x RTL manga zones on X3 (528x792) and X4 (480x800)
  for (auto [w, h] : std::vector<std::pair<uint16_t, uint16_t>>{{528, 792}, {480, 800}, {137, 211}}) {
    uint8_t z = 0;
    for (int step = 0; step < 6; ++step) {
      const auto vp = neko::ZoomViewport::forZone(z, w, h);
      assert(vp.srcX + vp.srcW <= w);
      assert(vp.srcY + vp.srcH <= h);
      if (step == 0) assert(vp.col == 1 && vp.row == 0);  // Top-Right first (RTL manga)
      if (step == 1) assert(vp.col == 0 && vp.row == 0);  // Top-Left second
      if (step == 2) assert(vp.col == 1 && vp.row == 1);  // Mid-Right (50% vertical overlap)
      if (step == 5) assert(vp.col == 0 && vp.row == 2);  // Bottom-Left last
      const bool turned = neko::ZoomViewport::stepForward(z);
      assert(turned == (step == 5));
    }
    assert(z == 0);
    // Stepping backward from 0 requests previous page and lands on zone 5 (Bottom-Left)
    assert(neko::ZoomViewport::stepBack(z) == true);
    assert(z == 5);
    assert(neko::ZoomViewport::stepBack(z) == false);
    assert(z == 4);
  }
  std::printf("PASS: MangaZoom 6-zone RTL viewport bounds & stepping\n");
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

int main() {
  testValidatorsAndPaths();
  testMangaSearchSax();
  testLatestReadableAndProbeSax();
  testChapterFeedSax();
  testAtHomeSax();
  testXtcRoundTripWithRealParser();
  testMangaZoomViewport();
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
        f"-I{ROOT / 'freeink-sdk' / 'libs' / 'network' / 'JsonSax' / 'include'}",
        str(harness),
        str(ROOT / "src" / "util" / "MangaDexClient.cpp"),
        str(ROOT / "src" / "util" / "MangaXtcBuilder.cpp"),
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
