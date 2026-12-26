#!/usr/bin/env python3
"""Host ASan/UBSan test suite for FreeBooks (FreeBooksClient SAX parsers, validators, ZIP EOCD, resume metadata)."""

from __future__ import annotations

import shutil
import subprocess
import sys
import tempfile
import zipfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]


def write_stubs(stub_dir: Path, fs_root: Path) -> None:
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
  (stub_dir / "HalStorage.h").write_text(
      "#pragma once\n"
      "#include <Print.h>\n"
      "#include <fcntl.h>\n"
      "#include <unistd.h>\n"
      "#include <cstdio>\n"
      "#include <cstdint>\n"
      "#include <cstring>\n"
      "#include <filesystem>\n"
      "#include <string>\n"
      "namespace fs = std::filesystem;\n"
      "using oflag_t = int;\n"
      f'inline const std::string kHostFsRoot = "{fs_root.as_posix()}";\n'
      "inline std::string mapHostPath(const std::string& p) {\n"
      "  if (!p.empty() && p[0] == '/') return kHostFsRoot + p;\n"
      '  return kHostFsRoot + "/" + p;\n'
      "}\n"
      "// Fault/capacity knobs for download tests: capacity 0 means unknown (like a card\n"
      "// that cannot report usage); a write budget >= 0 makes writes past it fail (SD full).\n"
      "namespace fakesd {\n"
      "inline uint64_t totalBytes = 0;\n"
      "inline uint64_t usedBytes = 0;\n"
      "inline int64_t writeBudget = -1;\n"
      "inline size_t consumeBudget(size_t want) {\n"
      "  if (writeBudget < 0) return want;\n"
      "  const size_t ok = static_cast<size_t>(writeBudget) < want ? static_cast<size_t>(writeBudget) : want;\n"
      "  writeBudget -= static_cast<int64_t>(ok);\n"
      "  return ok;\n"
      "}\n"
      "}  // namespace fakesd\n"
      "class HalFile : public Print {\n"
      " public:\n"
      "  FILE* fp = nullptr;\n"
      "  HalFile() = default;\n"
      "  ~HalFile() override { close(); }\n"
      "  HalFile(HalFile&& o) noexcept : fp(o.fp) { o.fp = nullptr; }\n"
      "  HalFile& operator=(HalFile&& o) noexcept {\n"
      "    if (this != &o) { close(); fp = o.fp; o.fp = nullptr; }\n"
      "    return *this;\n"
      "  }\n"
      "  bool isOpen() const { return fp != nullptr; }\n"
      "  operator bool() const { return fp != nullptr; }\n"
      "  bool close() { if (fp) { std::fclose(fp); fp = nullptr; } return true; }\n"
      "  void flush() { if (fp) std::fflush(fp); }\n"
      "  uint64_t fileSize64() const {\n"
      "    if (!fp) return 0;\n"
      "    long cur = std::ftell(fp);\n"
      "    std::fseek(fp, 0, SEEK_END);\n"
      "    long end = std::ftell(fp);\n"
      "    std::fseek(fp, cur, SEEK_SET);\n"
      "    return end > 0 ? static_cast<uint64_t>(end) : 0;\n"
      "  }\n"
      "  bool seek64(uint64_t pos) { return fp && std::fseek(fp, static_cast<long>(pos), SEEK_SET) == 0; }\n"
      "  int read(void* buf, size_t count) { return fp ? static_cast<int>(std::fread(buf, 1, count, fp)) : 0; }\n"
      "  size_t write(uint8_t b) override { return write(&b, 1); }\n"
      "  size_t write(const uint8_t* buf, size_t count) override {\n"
      "    return fp ? std::fwrite(buf, 1, fakesd::consumeBudget(count), fp) : 0;\n"
      "  }\n"
      "  bool truncate(uint64_t length) {\n"
      "    if (!fp) return false;\n"
      "    std::fflush(fp);\n"
      "    return ::ftruncate(fileno(fp), static_cast<off_t>(length)) == 0;\n"
      "  }\n"
      "};\n"
      "class HalStorage {\n"
      " public:\n"
      "  bool ensureDirectoryExists(const char* path) {\n"
      "    std::error_code ec;\n"
      "    fs::create_directories(mapHostPath(path), ec);\n"
      "    return !ec;\n"
      "  }\n"
      "  bool exists(const char* path) { return fs::exists(mapHostPath(path)); }\n"
      "  bool remove(const char* path) { std::error_code ec; return fs::remove(mapHostPath(path), ec); }\n"
      "  bool replaceFile(const char* tmpPath, const char* dstPath) {\n"
      "    std::error_code ec;\n"
      "    fs::rename(mapHostPath(tmpPath), mapHostPath(dstPath), ec);\n"
      "    return !ec;\n"
      "  }\n"
      "  bool openFileForRead(const char*, const char* path, HalFile& f) {\n"
      "    f.close();\n"
      '    f.fp = std::fopen(mapHostPath(path).c_str(), "rb");\n'
      "    return f.fp != nullptr;\n"
      "  }\n"
      "  HalFile open(const char* path, const oflag_t oflag = O_RDONLY) {\n"
      "    HalFile f;\n"
      "    const std::string host = mapHostPath(path);\n"
      "    if ((oflag & O_ACCMODE) == O_RDONLY) {\n"
      '      f.fp = std::fopen(host.c_str(), "rb");\n'
      "      return f;\n"
      "    }\n"
      '    f.fp = std::fopen(host.c_str(), "r+b");\n'
      '    if (!f.fp && (oflag & O_CREAT)) f.fp = std::fopen(host.c_str(), "w+b");\n'
      "    return f;\n"
      "  }\n"
      "  uint64_t sdTotalBytes() { return fakesd::totalBytes; }\n"
      "  bool sdUsedBytes(uint64_t& used) {\n"
      "    used = fakesd::usedBytes;\n"
      "    return fakesd::totalBytes > 0;\n"
      "  }\n"
      "  bool openFileForWrite(const char*, const char* path, HalFile& f) {\n"
      "    f.close();\n"
      "    auto p = fs::path(mapHostPath(path));\n"
      "    std::error_code ec;\n"
      "    fs::create_directories(p.parent_path(), ec);\n"
      '    f.fp = std::fopen(p.c_str(), "wb+");\n'
      "    return f.fp != nullptr;\n"
      "  }\n"
      "  bool readFileToString(const char*, const std::string& path, size_t cap, std::string& out) {\n"
      "    out.clear();\n"
      "    HalFile f;\n"
      '    if (!openFileForRead("", path.c_str(), f)) return false;\n'
      "    const uint64_t sz = f.fileSize64();\n"
      "    if (sz == 0 || sz > cap) return false;\n"
      "    out.resize(static_cast<size_t>(sz));\n"
      "    return f.read(out.data(), out.size()) == static_cast<int>(out.size());\n"
      "  }\n"
      "  static HalStorage& getInstance() { static HalStorage inst; return inst; }\n"
      "};\n"
      "#define Storage HalStorage::getInstance()\n",
      encoding="utf-8",
  )


def write_epub_fixtures(fs_root: Path) -> None:
  books_dir = fs_root / "Books" / "FreeBooks"
  books_dir.mkdir(parents=True, exist_ok=True)

  # 1. Valid multi-entry EPUB fixture
  valid_epub = books_dir / "valid.epub"
  with zipfile.ZipFile(valid_epub, "w", compression=zipfile.ZIP_DEFLATED) as zf:
    zf.writestr("mimetype", "application/epub+zip", compress_type=zipfile.ZIP_STORED)
    zf.writestr(
        "META-INF/container.xml",
        '<?xml version="1.0"?><container version="1.0">'
        '<rootfiles><rootfile full-path="content.opf" media-type="application/oebps-package+xml"/></rootfiles>'
        "</container>",
    )
    zf.writestr("content.opf", "<package><metadata><dc:title>Frankenstein</dc:title></metadata></package>")
    zf.writestr("chapter1.xhtml", "<html><body><p>" + ("It was on a dreary night of November. " * 25) + "</p></body></html>")

  # 2. Valid EPUB with a 1500-byte ZIP comment (forces EOCD scan across 1 KB chunk boundary!)
  commented_epub = books_dir / "commented.epub"
  shutil.copyfile(valid_epub, commented_epub)
  with zipfile.ZipFile(commented_epub, "a") as zf:
    zf.comment = b"CrossDeck Public Domain Test Comment " * 42

  raw = valid_epub.read_bytes()

  # 3. Truncated mid-body (simulates interrupted chunked transfer / sudden power loss)
  (books_dir / "truncated_half.epub").write_bytes(raw[: len(raw) // 2])

  # 4. Truncated by 1 byte at EOF (EOCD comment/record mismatch)
  (books_dir / "truncated_tail1.epub").write_bytes(raw[:-1])

  # 5. Corrupted Central Directory signature (PK\x01\x02 -> XX\x01\x02)
  corrupted = bytearray(raw)
  cd_idx = corrupted.find(b"PK\x01\x02")
  assert cd_idx > 0
  corrupted[cd_idx] = ord("X")
  (books_dir / "corrupt_cd.epub").write_bytes(bytes(corrupted))

  # 6. HTML error page returned with HTTP 200
  (books_dir / "html_error.epub").write_bytes(
      b"<!DOCTYPE html><html><head><title>429 Too Many Requests</title></head>"
      b"<body><h1>Rate Limited</h1>" + (b"<p>Please try again later.</p>" * 12) + b"</body></html>"
  )

  # 7. Single-entry ZIP (invalid EPUB — real EPUBs always have >= 2 entries)
  single_entry = books_dir / "single_entry.epub"
  with zipfile.ZipFile(single_entry, "w") as zf:
    zf.writestr("only_one_file.txt", "A" * 400)


HARNESS_CPP = r"""
#include <HalStorage.h>

#include <cassert>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "util/FreeBooksClient.h"

static void testValidatorsAndUrls() {
  using namespace freebooks;

  // HTTPS safety & SSRF/injection guards
  assert(isSafeHttpsUrl("https://gutendex.com/books/?page=1"));
  assert(isSafeHttpsUrl("https://www.gutenberg.org/ebooks/1342.epub3.images"));
  assert(isSafeHttpsUrl("https://archive.org/download/frankenstein/frankenstein.epub"));
  assert(!isSafeHttpsUrl("http://gutendex.com/books/"));
  assert(!isSafeHttpsUrl("https://localhost/book.epub"));
  assert(!isSafeHttpsUrl("https://user@archive.org/book.epub"));
  assert(!isSafeHttpsUrl("https://archive.org/book.epub\r\nX-Injected: 1"));
  assert(!isSafeHttpsUrl("https://archive.org/a b.epub"));
  assert(!isSafeHttpsUrl("https://.evil.com/a.epub"));

  // Only Gutenberg HTTP links get upgraded to HTTPS
  assert(upgradeGutenbergHttpToHttps("http://www.gutenberg.org/ebooks/84.epub3.images") ==
         "https://www.gutenberg.org/ebooks/84.epub3.images");
  assert(upgradeGutenbergHttpToHttps("http://gutenberg.org/ebooks/84.epub.noimages") ==
         "https://www.gutenberg.org/ebooks/84.epub.noimages");
  assert(upgradeGutenbergHttpToHttps("http://evil.example/book.epub") == "http://evil.example/book.epub");

  // Header injection guard for ETag / Last-Modified If-Range validators
  assert(isSafeHttpHeaderValue("\"65f8a1-42c0\""));
  assert(isSafeHttpHeaderValue("Wed, 21 Oct 2015 07:28:00 GMT"));
  assert(!isSafeHttpHeaderValue(""));
  assert(!isSafeHttpHeaderValue("etag\r\nX-Evil: 1"));
  assert(!isSafeHttpHeaderValue("etag\nX-Evil: 1"));

  // ID & path sanitizers
  assert(isSafeGutenbergId("1342"));
  assert(!isSafeGutenbergId(""));
  assert(!isSafeGutenbergId("1342/evil"));
  assert(isSafeArchiveIdentifier("frankenstein_1818-ed.1"));
  assert(!isSafeArchiveIdentifier("../etc"));
  assert(!isSafeArchiveIdentifier(".hidden"));
  assert(isSafeArchiveFilename("sub/book name.epub"));
  assert(!isSafeArchiveFilename("../evil.epub"));
  assert(!isSafeArchiveFilename("/abs.epub"));
  assert(!isSafeArchiveFilename("book.epub?token=1"));

  assert(normalizeAuthorName("Austen, Jane") == "Jane Austen");
  assert(normalizeAuthorName("Shelley, Mary Wollstonecraft, 1797-1851") == "Mary Wollstonecraft Shelley");
  assert(normalizeAuthorName("H. G. Wells") == "H. G. Wells");
  assert(normalizeAuthorName("  Plato  ") == "Plato");

  assert(stripHtmlTags("<span class=\"searchmatch\">Frankenstein</span> &amp; &quot;Modern&quot; &#039;Prometheus&#039;") ==
         "Frankenstein & \"Modern\" 'Prometheus'");

  assert(escapeLuceneQuery("Dr. Jekyll: (C++ / \"Mr. Hyde\")?") == "Dr. Jekyll C Mr. Hyde");

  assert(buildBookEpubPath("Jane Austen", "Pride & Prejudice: Vol. 1?") ==
         "/Books/FreeBooks/Jane Austen - Pride & Prejudice Vol. 1.epub");
  assert(buildBookEpubPath("Jane Austen", "Pride and Prejudice", true) ==
         "/Books/FreeBooks/Jane Austen - Pride and Prejudice (Text).epub");
  assert(buildBookEpubPath("", ".../hidden") == "/Books/FreeBooks/hidden.epub");

  // URL builders
  const std::string gutUrl = buildGutendexSearchUrl("Jane Austen", 2, "en");
  assert(gutUrl == "https://gutendex.com/books/?mime_type=application%2Fepub%2Bzip&page=2&languages=en&search=Jane%20Austen");
  assert(buildGutenbergNoImagesUrl("84") == "https://www.gutenberg.org/ebooks/84.epub.noimages");
  assert(buildGutenbergNoImagesUrl("bad").empty());

  const std::string arcUrl = buildArchiveSearchUrl("Moby Dick", 8, 1);
  assert(arcUrl.find("https://archive.org/advancedsearch.php?q=") == 0);
  assert(arcUrl.find("access-restricted-item") != std::string::npos);
  assert(arcUrl.find("inlibrary") != std::string::npos);
  assert(arcUrl.find("printdisabled") != std::string::npos);
  assert(arcUrl.find("lending") != std::string::npos);
  assert(arcUrl.find('[') == std::string::npos && arcUrl.find(']') == std::string::npos);

  assert(buildArchiveDownloadUrl("moby_dick", "sub/Moby Dick.epub") ==
         "https://archive.org/download/moby_dick/sub/Moby%20Dick.epub");
  assert(buildWikisourceEpubUrl("The Time Machine", "en") ==
         "https://ws-export.wmcloud.org/?format=epub&lang=en&page=The_Time_Machine");
  assert(buildStandardEbooksSearchUrl("pride prejudice") ==
         "https://standardebooks.org/feeds/opds/all?query=pride%20prejudice");

  // Source cycling & serialization
  assert(parseSourceKey(sourceKey(Source::ARCHIVE)) == Source::ARCHIVE);
  assert(parseSourceKey(sourceKey(Source::STANDARD_EBOOKS)) == Source::STANDARD_EBOOKS);
  assert(cycleSource(Source::ALL, -1) == Source::STANDARD_EBOOKS);
  assert(cycleSource(Source::STANDARD_EBOOKS, 1) == Source::ALL);

  // Popular charts & expanded categories catalog
  assert(buildGutendexRecentUrl(1, "en").find("sort=descending") != std::string::npos);
  assert(buildArchiveRecentUrl(10, 1).find("publicdate+desc") != std::string::npos);
  assert(buildWikisourceFeaturedUrl(10, true).find("cmsort=timestamp&cmdir=desc") != std::string::npos);
  assert(std::string(popularChartTitle(PopularChart::MOST_POPULAR)) == "Most Popular Classics");
  assert(std::string(popularChartTitle(PopularChart::RECENTLY_ADDED)) == "Recently Added");
  assert(std::string(categoryGroupName(CategoryGroup::FICTION)) == "Fiction");
  assert(std::string(categoryGroupName(CategoryGroup::NON_FICTION)) == "Non-Fic");
  assert(std::string(categoryGroupName(CategoryGroup::CURATED)) == "Curated");

  size_t topicCount = 0;
  const TopicSpec* topics = curatedTopics(topicCount);
  assert(topicCount == 20);
  size_t ficCount = 0, nfCount = 0, curCount = 0;
  for (size_t i = 0; i < topicCount; ++i) {
    assert(topics[i].label && topics[i].label[0] != '\0');
    assert(topics[i].subtitle && topics[i].subtitle[0] != '\0');
    assert(topics[i].gutendexTopic && topics[i].gutendexTopic[0] != '\0');
    assert(topics[i].archiveSubject && topics[i].archiveSubject[0] != '\0');
    if (topics[i].group == CategoryGroup::FICTION) ficCount++;
    if (topics[i].group == CategoryGroup::NON_FICTION) nfCount++;
    if (topics[i].group == CategoryGroup::CURATED) curCount++;
  }
  assert(ficCount >= 8 && nfCount >= 6 && curCount >= 4);

  std::printf("PASS: validators, SSRF/header guards, author/HTML/Lucene sanitizers & URL builders\n");
}

static void testSaxParsersAndMerger() {
  using namespace freebooks;

  // 1. Gutendex SAX (with >2048-char summary string to verify onStringPrefix safety + copyright filter)
  std::string longSummary(2600, 'S');
  const std::string gutJson = std::string(R"({
    "count": 2,
    "next": "https://gutendex.com/books/?page=2",
    "previous": null,
    "results": [
      {
        "id": 1342,
        "title": "Pride and Prejudice",
        "authors": [{"name": "Austen, Jane", "birth_year": 1775, "death_year": 1817}],
        "summaries": [")") + longSummary + R"("],
        "subjects": ["Courtship -- Fiction"],
        "bookshelves": ["Browsing: Literature"],
        "languages": ["en"],
        "copyright": false,
        "download_count": 55120,
        "formats": {
          "application/epub+zip": "http://www.gutenberg.org/ebooks/1342.epub3.images"
        }
      },
      {
        "id": 99999,
        "title": "Copyrighted Work Must Be Skipped",
        "authors": [{"name": "Modern, Author"}],
        "languages": ["en"],
        "copyright": true,
        "formats": {
          "application/epub+zip": "https://www.gutenberg.org/ebooks/99999.epub3.images"
        }
      }
    ]
  })";

  SearchResponse gutRes;
  assert(parseGutendexJson(gutJson, gutRes, 10));
  assert(gutRes.totalEstimate == 2);
  assert(gutRes.hasNextPage);
  assert(gutRes.books.size() == 1);
  assert(gutRes.books[0].id == "1342");
  assert(gutRes.books[0].title == "Pride and Prejudice");
  assert(gutRes.books[0].author == "Jane Austen");
  assert(gutRes.books[0].downloads == 55120);
  assert(gutRes.books[0].epubUrl == "https://www.gutenberg.org/ebooks/1342.epub3.images");
  assert(gutRes.books[0].epubNoImagesUrl == "https://www.gutenberg.org/ebooks/1342.epub.noimages");

  // 2. Internet Archive search SAX (handles string & array creator/title/subject + string & numeric year)
  const std::string arcJson = R"({
    "response": {
      "numFound": 120,
      "start": 0,
      "docs": [
        {
          "identifier": "frankenstein_1818",
          "title": "Frankenstein",
          "creator": ["Shelley, Mary, 1797-1851", "Another"],
          "year": "1818",
          "downloads": 84200,
          "subject": ["Gothic fiction", "Science fiction"]
        },
        {
          "identifier": "time_machine_1895",
          "title": ["The Time Machine"],
          "creator": "Wells, H. G.",
          "year": 1895,
          "downloads": 19300
        },
        {
          "identifier": "../bad-id",
          "title": "Should Skip"
        }
      ]
    }
  })";
  SearchResponse arcRes;
  assert(parseArchiveSearchJson(arcJson, arcRes, 10));
  assert(arcRes.totalEstimate == 120);
  assert(arcRes.hasNextPage);
  assert(arcRes.books.size() == 2);
  assert(arcRes.books[0].id == "frankenstein_1818");
  assert(arcRes.books[0].author == "Mary Shelley");
  assert(arcRes.books[0].year == 1818);
  assert(arcRes.books[1].title == "The Time Machine");
  assert(arcRes.books[1].author == "H. G. Wells");
  assert(arcRes.books[1].year == 1895);

  // 3. Internet Archive /metadata/<id>/files SAX (skips private & encrypted, prefers exact <id>.epub)
  const std::string filesJson = R"({
    "result": [
      {"name": "frankenstein_1818_encrypted.epub", "format": "Encrypted EPUB", "size": "500000"},
      {"name": "frankenstein_1818_private.epub", "format": "EPUB", "size": "400000", "private": "true"},
      {"name": "frankenstein_1818_images.epub", "format": "EPUB", "size": "900000"},
      {"name": "frankenstein_1818.epub", "format": "EPUB", "size": "412345"},
      {"name": "../escape.epub", "format": "EPUB", "size": 1234}
    ]
  })";
  std::string resolvedUrl;
  uint64_t resolvedSize = 0;
  assert(parseArchiveFilesJson(filesJson, "frankenstein_1818", resolvedUrl, resolvedSize));
  assert(resolvedUrl == "https://archive.org/download/frankenstein_1818/frankenstein_1818.epub");
  assert(resolvedSize == 412345ULL);

  // 4. Wikisource MediaWiki SAX (sorts root pages ahead of subpages & filters meta namespaces)
  const std::string wikiJson = R"({
    "continue": {"sroffset": 8},
    "query": {
      "searchinfo": {"totalhits": 42},
      "search": [
        {"ns": 0, "title": "Frankenstein/Chapter 1", "pageid": 101, "snippet": "Chapter one"},
        {"ns": 0, "title": "Author:Mary Shelley", "pageid": 102, "snippet": "Meta page"},
        {"ns": 0, "title": "Frankenstein", "pageid": 100, "snippet": "<span class=\"searchmatch\">Frankenstein</span>; or, the Modern Prometheus"}
      ]
    }
  })";
  SearchResponse wikiRes;
  assert(parseWikisourceJson(wikiJson, wikiRes, 8));
  assert(wikiRes.totalEstimate == 42);
  assert(wikiRes.hasNextPage);
  assert(wikiRes.books.size() == 2);
  assert(wikiRes.books[0].title == "Frankenstein");  // Root work prioritized before /Chapter 1!
  assert(wikiRes.books[0].subject == "Frankenstein; or, the Modern Prometheus");
  assert(wikiRes.books[0].epubUrl == "https://ws-export.wmcloud.org/?format=epub&lang=en&page=Frankenstein");
  assert(wikiRes.books[1].title == "Frankenstein/Chapter 1");

  // 5. Round-robin multi-source merger
  std::vector<BookSummary> merged;
  mergeMultiSourceResults({}, gutRes.books, arcRes.books, wikiRes.books, merged, 10);
  assert(merged.size() == 5);
  assert(merged[0].source == Source::GUTENBERG);
  assert(merged[1].source == Source::ARCHIVE);
  assert(merged[2].source == Source::WIKISOURCE);
  assert(merged[3].source == Source::ARCHIVE);
  assert(merged[4].source == Source::WIKISOURCE);

  std::printf("PASS: Gutendex, Internet Archive (search + files), Wikisource SAX parsers & multi-source merger\n");
}

static void testInterruptResumeAndZipValidation() {
  using namespace freebooks;

  // 1. Strict HTTP Content-Range parser
  uint64_t f = 0, l = 0, t = 0;
  assert(parseContentRangeHeader("bytes 0-99/100", f, l, t) && f == 0 && l == 99 && t == 100);
  assert(parseContentRangeHeader("BYTES 4096-8191/16384 ", f, l, t) && f == 4096 && l == 8191 && t == 16384);
  assert(!parseContentRangeHeader("bytes */100", f, l, t));
  assert(!parseContentRangeHeader("bytes 50-40/100", f, l, t));
  assert(!parseContentRangeHeader("bytes 0-100/100", f, l, t));
  assert(!parseContentRangeHeader("bytes 0-99/*", f, l, t));
  assert(!parseContentRangeHeader("items 0-9/10", f, l, t));
  assert(!parseContentRangeHeader("bytes 0-99/100 extra", f, l, t));

  // 2. Resumable .part.meta sidecar serialization & validation
  PartialMeta meta{"https://www.gutenberg.org/ebooks/84.epub3.images", 412000ULL, "\"etag-84\""};
  const std::string ser = serializePartialMeta(meta);
  PartialMeta parsed;
  assert(parsePartialMeta(ser, parsed));
  assert(parsed.url == meta.url);
  assert(parsed.totalBytes == 412000ULL);
  assert(parsed.validator == "\"etag-84\"");

  // Reject tampered / non-HTTPS / missing-version metadata
  assert(!parsePartialMeta("url=https://a.b/x.epub\ntotal=100\n", parsed));
  assert(!parsePartialMeta("v=1\nurl=http://a.b/x.epub\ntotal=100\n", parsed));
  PartialMeta badVal;
  assert(parsePartialMeta("v=1\nurl=https://a.b/x.epub\ntotal=999999999999\nvalidator=ok\r\nevil\n", badVal));
  assert(badVal.totalBytes == 0);   // Oversized total ignored safely
  assert(badVal.validator == "ok"); // Trailing CR stripped, second line ignored

  // 3. Full ZIP/EPUB structural integrity validation (local header + EOCD + central directory magic)
  assert(validateEpubFile("/Books/FreeBooks/valid.epub"));
  assert(validateEpubFile("/Books/FreeBooks/commented.epub"));  // 1500B comment across 1KB chunk boundary!
  assert(!validateEpubFile("/Books/FreeBooks/truncated_half.epub"));
  assert(!validateEpubFile("/Books/FreeBooks/truncated_tail1.epub"));
  assert(!validateEpubFile("/Books/FreeBooks/corrupt_cd.epub"));
  assert(!validateEpubFile("/Books/FreeBooks/html_error.epub"));
  assert(!validateEpubFile("/Books/FreeBooks/single_entry.epub"));
  assert(!validateEpubFile("/Books/FreeBooks/does_not_exist.epub"));

  // 4. Partial download inspection, persistence, and corrupt-partial auto-cleanup
  const std::string target = "/Books/FreeBooks/Mary Shelley - Frankenstein.epub";
  const std::string partPath = buildPartPath(target);
  {
    // Copy truncated_half.epub -> target.part to simulate a power cut at 50%
    HalFile src, dst;
    assert(Storage.openFileForRead("T", "/Books/FreeBooks/truncated_half.epub", src));
    assert(Storage.openFileForWrite("T", partPath.c_str(), dst));
    const uint64_t halfSz = src.fileSize64();
    std::vector<uint8_t> buf(static_cast<size_t>(halfSz));
    assert(src.read(buf.data(), buf.size()) == static_cast<int>(buf.size()));
    assert(dst.write(buf.data(), buf.size()) == buf.size());
    src.close();
    dst.close();

    assert(savePartialMeta(target, PartialMeta{"https://www.gutenberg.org/ebooks/84.epub3.images", halfSz * 2, "\"v1\""}));
    PartialInfo info;
    assert(inspectPartialDownload(target, info));
    assert(info.exists);
    assert(info.downloadedBytes == halfSz);
    assert(info.totalBytes == halfSz * 2);
    assert(info.url == "https://www.gutenberg.org/ebooks/84.epub3.images");
    assert(info.validator == "\"v1\"");
    assert(!validateEpubFile(partPath));  // Incomplete partial is NOT falsely considered complete!

    removePartialDownload(target);
    assert(!Storage.exists(partPath.c_str()));
    assert(!Storage.exists(buildPartMetaPath(target).c_str()));
  }

  {
    // HTML error page accidentally sitting in .part MUST be rejected and auto-cleaned
    HalFile src, dst;
    assert(Storage.openFileForRead("T", "/Books/FreeBooks/html_error.epub", src));
    assert(Storage.openFileForWrite("T", partPath.c_str(), dst));
    std::vector<uint8_t> buf(static_cast<size_t>(src.fileSize64()));
    assert(src.read(buf.data(), buf.size()) == static_cast<int>(buf.size()));
    assert(dst.write(buf.data(), buf.size()) == buf.size());
    src.close();
    dst.close();

    PartialInfo info;
    assert(!inspectPartialDownload(target, info));
    assert(!info.exists);
    assert(!Storage.exists(partPath.c_str()));
  }

  std::printf("PASS: HTTP Content-Range, .part.meta sidecar, ZIP EOCD/CD validation & corrupt partial cleanup\n");
}

int main() {
  testValidatorsAndUrls();
  testSaxParsersAndMerger();
  testInterruptResumeAndZipValidation();
  std::printf("ALL FREEBOOKS TESTS PASSED\n");
  return 0;
}
"""


def main() -> int:
  cxx = shutil.which("c++") or shutil.which("clang++") or shutil.which("g++")
  if not cxx:
    print("ERROR: no C++ compiler found", file=sys.stderr)
    return 1

  with tempfile.TemporaryDirectory(prefix="crossdeck_freebooks_test_") as tmp:
    tmp_path = Path(tmp)
    stub_dir = tmp_path / "stubs"
    fs_root = tmp_path / "sd"
    stub_dir.mkdir(parents=True, exist_ok=True)
    fs_root.mkdir(parents=True, exist_ok=True)

    write_stubs(stub_dir, fs_root)
    write_epub_fixtures(fs_root)

    harness = tmp_path / "harness.cpp"
    harness.write_text(HARNESS_CPP, encoding="utf-8")
    exe = tmp_path / "freebooks_test"

    cmd = [
        cxx,
        "-std=c++20",
        "-O1",
        "-g",
        "-Wall",
        "-Wextra",
        "-Werror",
        "-DFREEBOOKS_HOST_TEST",
        "-fsanitize=address,undefined",
        f"-I{stub_dir}",
        f"-I{ROOT / 'src'}",
        f"-I{ROOT / 'freeink-sdk/libs/network/JsonSax/include'}",
        str(harness),
        str(ROOT / "src/util/FreeBooksClient.cpp"),
        str(ROOT / "freeink-sdk/libs/network/JsonSax/src/StreamingJsonParser.cpp"),
        "-o",
        str(exe),
    ]
    subprocess.check_call(cmd)
    subprocess.check_call([str(exe)])
  return 0


if __name__ == "__main__":
  raise SystemExit(main())
