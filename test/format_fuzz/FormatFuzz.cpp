// Structure-aware mutation fuzzer for the parsers that read untrusted book
// files from the SD card: ZipFile (the EPUB container: end-of-central-directory
// record, central directory, local headers, stored/deflated members) and
// XtcParser (XTC/XTCH header, page table, XTG/XTH page headers, chapters).
//
// The unit tests feed these parsers well-formed files. Real books are not:
// lengths and offsets come straight out of the file and decide how much the
// parser allocates, seeks and reads. This harness builds valid seeds, mutates
// those fields with boundary values (0, 1, 0xFFFF, 0x7FFFFFFF, 0xFFFFFFFF, file
// size +/- n, ...), flips bits, truncates, splices, inserts and deletes blocks,
// injects SD read failures, and drives every public parser entry point.
//
// Oracles: AddressSanitizer and UndefinedBehaviorSanitizer (the CMake target
// builds with -fsanitize=address,undefined), an I/O operation budget that
// turns a parser loop that stops making progress into a failure, and a few
// output contracts (a stream sink never receives more than one chunk per
// write, chapter ranges stay inside the book, ...). On failure the offending
// input is written to --artifact-dir with a replay command.
//
// Runs are deterministic: a fixed seed, a bounded iteration count and a
// self-contained PRNG (std::uniform_int_distribution differs between libc++
// and libstdc++, so it would give macOS and CI different cases).
//
// Adapted from InkPointX test/format_fuzz/FormatFuzzHarness.cpp
// (https://github.com/yokki-vans/InkPointX, branch dev) under the MIT License,
// Copyright (c) 2025 Dave Allie. See licenses/borrowed-code.txt.
//
// Usage: FormatFuzz [--iterations N] [--seed S] [--corpus-dir DIR]...
//                   [--max-seed-bytes N] [--artifact-dir DIR]
//                   [--operation-budget N] [--no-regressions]
//        FormatFuzz --replay FILE [--fail-read N [--persistent]]

#include <HalStorage.h>
#include <XtcParser.h>
#include <ZipFile.h>

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cinttypes>
#include <csignal>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <string_view>
#include <vector>

#if defined(__unix__) || defined(__APPLE__)
#include <unistd.h>
#define FORMAT_FUZZ_HAS_ALARM 1
#endif

#if FORMAT_FUZZ_SANITIZED
#include <sanitizer/common_interface_defs.h>

// Device heaps are a few hundred KB (8 MB of PSRAM at most). A header that
// claims a 2 GB member must fail the allocation the way it would there, not
// quietly succeed on a 64-bit host and hide what the parser does next.
extern "C" const char* __asan_default_options() {
  return "allocator_may_return_null=1:max_allocation_size_mb=64:quarantine_size_mb=64";
}
extern "C" const char* __ubsan_default_options() { return "print_stacktrace=1:halt_on_error=1"; }
#endif

namespace {

// ---------------------------------------------------------------------------
// Deterministic PRNG (splitmix64)
// ---------------------------------------------------------------------------

class Rng {
 public:
  explicit Rng(uint64_t seed) : state(seed) {}
  uint64_t next() {
    uint64_t z = (state += 0x9E3779B97F4A7C15ull);
    z = (z ^ (z >> 30)) * 0xBF58476D1CE4E5B9ull;
    z = (z ^ (z >> 27)) * 0x94D049BB133111EBull;
    return z ^ (z >> 31);
  }
  size_t below(size_t bound) { return bound == 0 ? 0 : static_cast<size_t>(next() % bound); }
  bool percent(unsigned chance) { return below(100) < chance; }

 private:
  uint64_t state;
};

enum class Format { Zip, Xtc };

const char* formatName(Format format) { return format == Format::Zip ? "zip" : "xtc"; }

struct Seed {
  std::string name;
  Format format;
  std::vector<uint8_t> bytes;
};

// ---------------------------------------------------------------------------
// Failure reporting
// ---------------------------------------------------------------------------

struct CaseContext {
  const char* phase = "startup";
  std::string label;
  Format format = Format::Zip;
  long iteration = -1;
  uint64_t seed = 0;
  std::filesystem::path artifactDir;
  std::string self;
};
CaseContext g_case;

const std::string kZipPath = "/books/fuzz.epub";
const std::string kXtcPath = "/books/fuzz.xtc";

void writeReproducer(const char* reason) {
  const fuzzio::IoState& io = fuzzio::io();
  std::fprintf(stderr, "\n=== format fuzz failure: %s\n", reason);
  std::fprintf(stderr, "phase=%s input=%s format=%s iteration=%ld seed=%" PRIu64 " failReadAt=%" PRIu64 "%s\n",
               g_case.phase, g_case.label.c_str(), formatName(g_case.format), g_case.iteration, g_case.seed,
               io.failReadAt, io.failPersistently ? " (persistent)" : "");
  if (g_case.artifactDir.empty()) return;
  std::error_code ec;
  std::filesystem::create_directories(g_case.artifactDir, ec);
  const auto path = g_case.artifactDir / (std::string("crash-") + formatName(g_case.format) +
                                          (g_case.format == Format::Zip ? ".epub" : ".xtc"));
  std::ofstream out(path, std::ios::binary | std::ios::trunc);
  const auto& bytes = Storage.currentFile();
  out.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
  out.close();
  std::fprintf(stderr, "input saved to %s (%zu bytes)\nreplay: %s --replay %s", path.string().c_str(), bytes.size(),
               g_case.self.c_str(), path.string().c_str());
  if (io.failReadAt != 0) {
    std::fprintf(stderr, " --fail-read %" PRIu64 "%s", io.failReadAt, io.failPersistently ? " --persistent" : "");
  }
  std::fprintf(stderr, "\n");
}

[[noreturn]] void fail(const char* format, ...) {
  char reason[512];
  va_list args;
  va_start(args, format);
  std::vsnprintf(reason, sizeof(reason), format, args);
  va_end(args);
#if FORMAT_FUZZ_SANITIZED
  __sanitizer_print_stack_trace();
#endif
  writeReproducer(reason);
  std::fflush(stdout);
  std::fflush(stderr);
  std::_Exit(1);
}

#if FORMAT_FUZZ_SANITIZED
void onSanitizerDeath() { writeReproducer("sanitizer report above"); }
#endif

#if FORMAT_FUZZ_HAS_ALARM
constexpr unsigned kCaseTimeoutSeconds = 10;
void onCaseTimeout(int) { fail("case exceeded %u s (CPU-bound loop that performs no I/O?)", kCaseTimeoutSeconds); }
#endif

// Touch every byte so ASan reports an undersized buffer at the access.
uint32_t touch(const uint8_t* data, size_t size) {
  uint32_t sum = 0;
  for (size_t i = 0; i < size; ++i) sum += data[i];
  return sum;
}

volatile uint32_t g_sink = 0;

}  // namespace

namespace fuzzio {
void operationBudgetExceeded() {
  fail("I/O operation budget (%" PRIu64 ") exceeded: a parser loop is not making progress", io().operationBudget);
}
}  // namespace fuzzio

namespace {

// ---------------------------------------------------------------------------
// Little-endian helpers
// ---------------------------------------------------------------------------

void putLe(std::vector<uint8_t>& out, uint64_t value, int width) {
  for (int i = 0; i < width; ++i) out.push_back(static_cast<uint8_t>(value >> (8 * i)));
}

void setLe(std::vector<uint8_t>& data, size_t offset, uint64_t value, int width) {
  for (int i = 0; i < width && offset + i < data.size(); ++i) data[offset + i] = static_cast<uint8_t>(value >> (8 * i));
}

uint64_t getLe(const std::vector<uint8_t>& data, size_t offset, int width) {
  uint64_t value = 0;
  for (int i = 0; i < width && offset + i < data.size(); ++i)
    value |= static_cast<uint64_t>(data[offset + i]) << (8 * i);
  return value;
}

void putString(std::vector<uint8_t>& out, std::string_view text) { out.insert(out.end(), text.begin(), text.end()); }

// ---------------------------------------------------------------------------
// Raw deflate encoders for generated seeds (miniz is built inflate-only)
// ---------------------------------------------------------------------------

class BitWriter {
 public:
  void bits(uint32_t value, int count) {  // LSB first: header fields and extra bits
    for (int i = 0; i < count; ++i) {
      if (bitPos == 0) out.push_back(0);
      out.back() |= static_cast<uint8_t>(((value >> i) & 1U) << bitPos);
      bitPos = (bitPos + 1) & 7;
    }
  }
  void code(uint32_t value, int length) {  // Huffman codes go MSB first
    for (int i = length - 1; i >= 0; --i) bits((value >> i) & 1U, 1);
  }
  std::vector<uint8_t> out;

 private:
  int bitPos = 0;
};

void fixedLiteralLength(BitWriter& w, int symbol) {
  if (symbol < 144) {
    w.code(0x30 + symbol, 8);
  } else if (symbol < 256) {
    w.code(0x190 + symbol - 144, 9);
  } else if (symbol < 280) {
    w.code(symbol - 256, 7);
  } else {
    w.code(0xC0 + symbol - 280, 8);
  }
}

// One fixed-Huffman block with greedy LZ77 matches: exercises tinfl's
// length/distance paths so mutations can produce bad distances and codes.
std::vector<uint8_t> deflateFixed(std::string_view text) {
  static constexpr uint16_t kLengthBase[29] = {3,  4,  5,  6,  7,  8,  9,  10, 11,  13,  15,  17,  19,  23, 27,
                                               31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258};
  static constexpr uint8_t kLengthExtra[29] = {0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2,
                                               2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0};
  static constexpr uint16_t kDistBase[30] = {1,    2,    3,    4,    5,    7,    9,    13,    17,    25,
                                             33,   49,   65,   97,   129,  193,  257,  385,   513,   769,
                                             1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577};
  static constexpr uint8_t kDistExtra[30] = {0, 0, 0, 0, 1, 1, 2, 2,  3,  3,  4,  4,  5,  5,  6,
                                             6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13};
  BitWriter w;
  w.bits(1, 1);  // BFINAL
  w.bits(1, 2);  // BTYPE = fixed Huffman
  size_t i = 0;
  while (i < text.size()) {
    size_t bestLength = 0;
    size_t bestDistance = 0;
    for (size_t distance = 1; distance <= std::min<size_t>(i, 1024); ++distance) {
      size_t length = 0;
      while (length < 258 && i + length < text.size() && text[i + length] == text[i + length - distance]) ++length;
      if (length > bestLength) {
        bestLength = length;
        bestDistance = distance;
      }
    }
    if (bestLength < 3) {
      fixedLiteralLength(w, static_cast<uint8_t>(text[i]));
      ++i;
      continue;
    }
    int lengthCode = 28;
    while (kLengthBase[lengthCode] > bestLength) --lengthCode;
    fixedLiteralLength(w, 257 + lengthCode);
    w.bits(static_cast<uint32_t>(bestLength - kLengthBase[lengthCode]), kLengthExtra[lengthCode]);
    int distCode = 29;
    while (kDistBase[distCode] > bestDistance) --distCode;
    w.code(static_cast<uint32_t>(distCode), 5);
    w.bits(static_cast<uint32_t>(bestDistance - kDistBase[distCode]), kDistExtra[distCode]);
    i += bestLength;
  }
  fixedLiteralLength(w, 256);  // end of block
  return std::move(w.out);
}

// Stored (BTYPE=00) deflate blocks: method 8 framing around raw bytes.
std::vector<uint8_t> deflateStoredBlocks(std::string_view text, size_t blockSize) {
  std::vector<uint8_t> out;
  size_t offset = 0;
  do {
    const size_t length = std::min(blockSize, text.size() - offset);
    const bool last = offset + length == text.size();
    out.push_back(last ? 1 : 0);
    putLe(out, length, 2);
    putLe(out, static_cast<uint16_t>(~length), 2);
    putString(out, text.substr(offset, length));
    offset += length;
  } while (offset < text.size());
  return out;
}

// ---------------------------------------------------------------------------
// Seed builders
// ---------------------------------------------------------------------------

constexpr uint16_t kStored = 0;
constexpr uint16_t kDeflated = 8;

struct ZipMember {
  std::string name;
  std::string content;  // uncompressed
  std::vector<uint8_t> data;
  uint16_t method = kStored;
  std::string extra;
  std::string comment;
};

ZipMember stored(std::string name, std::string content) {
  ZipMember member{std::move(name), std::move(content), {}, kStored, "", ""};
  member.data.assign(member.content.begin(), member.content.end());
  return member;
}

ZipMember deflated(std::string name, std::string content) {
  ZipMember member{std::move(name), std::move(content), {}, kDeflated, "", ""};
  member.data = deflateFixed(member.content);
  return member;
}

ZipMember deflatedStoredBlocks(std::string name, std::string content, size_t blockSize) {
  ZipMember member{std::move(name), std::move(content), {}, kDeflated, "", ""};
  member.data = deflateStoredBlocks(member.content, blockSize);
  return member;
}

std::vector<uint8_t> buildZip(const std::vector<ZipMember>& members, std::string_view archiveComment = "") {
  std::vector<uint8_t> out;
  std::vector<uint32_t> localOffsets;
  for (const auto& m : members) {
    localOffsets.push_back(static_cast<uint32_t>(out.size()));
    putLe(out, 0x04034b50, 4);
    putLe(out, 20, 2);  // version needed
    putLe(out, 0, 2);   // flags
    putLe(out, m.method, 2);
    putLe(out, 0, 4);  // time + date
    putLe(out, 0, 4);  // crc32: not verified by ZipFile
    putLe(out, m.data.size(), 4);
    putLe(out, m.content.size(), 4);
    putLe(out, m.name.size(), 2);
    putLe(out, m.extra.size(), 2);
    putString(out, m.name);
    putString(out, m.extra);
    out.insert(out.end(), m.data.begin(), m.data.end());
  }
  const uint32_t centralDirOffset = static_cast<uint32_t>(out.size());
  for (size_t i = 0; i < members.size(); ++i) {
    const auto& m = members[i];
    putLe(out, 0x02014b50, 4);
    putLe(out, 20, 2);  // version made by
    putLe(out, 20, 2);  // version needed
    putLe(out, 0, 2);   // flags
    putLe(out, m.method, 2);
    putLe(out, 0, 4);  // time + date
    putLe(out, 0, 4);  // crc32
    putLe(out, m.data.size(), 4);
    putLe(out, m.content.size(), 4);
    putLe(out, m.name.size(), 2);
    putLe(out, m.extra.size(), 2);
    putLe(out, m.comment.size(), 2);
    putLe(out, 0, 2);  // disk number start
    putLe(out, 0, 2);  // internal attributes
    putLe(out, 0, 4);  // external attributes
    putLe(out, localOffsets[i], 4);
    putString(out, m.name);
    putString(out, m.extra);
    putString(out, m.comment);
  }
  const uint32_t centralDirSize = static_cast<uint32_t>(out.size()) - centralDirOffset;
  putLe(out, 0x06054b50, 4);
  putLe(out, 0, 2);  // this disk
  putLe(out, 0, 2);  // central directory disk
  putLe(out, members.size(), 2);
  putLe(out, members.size(), 2);
  putLe(out, centralDirSize, 4);
  putLe(out, centralDirOffset, 4);
  putLe(out, archiveComment.size(), 2);
  putString(out, archiveComment);
  return out;
}

std::string repeatText(std::string_view unit, size_t times) {
  std::string text;
  for (size_t i = 0; i < times; ++i) text += unit;
  return text;
}

struct ZipSeed {
  std::string name;
  std::vector<ZipMember> members;
  std::string comment;
};

std::vector<ZipSeed> zipSeeds() {
  std::vector<ZipSeed> seeds;

  ZipSeed epub{"generated-epub", {}, "CrossDeck format fuzz seed"};
  epub.members.push_back(stored("mimetype", "application/epub+zip"));
  epub.members.push_back(deflated("META-INF/container.xml",
                                  "<?xml version=\"1.0\"?><container version=\"1.0\" "
                                  "xmlns=\"urn:oasis:names:tc:opendocument:xmlns:container\"><rootfiles>"
                                  "<rootfile full-path=\"OEBPS/content.opf\" "
                                  "media-type=\"application/oebps-package+xml\"/></rootfiles></container>"));
  epub.members.push_back(
      deflated("OEBPS/content.opf",
               "<?xml version=\"1.0\"?><package version=\"2.0\" xmlns=\"http://www.idpf.org/2007/opf\"><metadata>"
               "<dc:title>Fuzz</dc:title></metadata><manifest><item id=\"c1\" href=\"text/chapter1.xhtml\" "
               "media-type=\"application/xhtml+xml\"/><item id=\"c2\" href=\"text/chapter2.xhtml\" "
               "media-type=\"application/xhtml+xml\"/></manifest><spine><itemref idref=\"c1\"/><itemref idref=\"c2\"/>"
               "</spine></package>"));
  epub.members.push_back(
      deflatedStoredBlocks("OEBPS/toc.ncx", repeatText("<navPoint><text>Part</text></navPoint>", 12), 128));
  epub.members.push_back(deflated(
      "OEBPS/text/chapter1.xhtml",
      "<html><body>" + repeatText("<p>It was a bright cold day in April, and the clocks were striking.</p>", 40) +
          "</body></html>"));
  ZipMember chapter2 = stored("OEBPS/text/chapter2.xhtml", "<html><body><p>Stored chapter.</p></body></html>");
  chapter2.extra = std::string("\x55\x54\x05\x00\x01\x00\x00\x00\x00", 9);
  chapter2.comment = "chapter two";
  epub.members.push_back(chapter2);
  epub.members.push_back(stored("OEBPS/styles/empty.css", ""));
  epub.members.push_back(stored("OEBPS/images/" + std::string(300, 'x') + ".png", "long name"));
  epub.members.push_back(deflated("OEBPS/text/chapter3.xhtml", ""));
  seeds.push_back(std::move(epub));

  ZipSeed many{"generated-many-members", {}, ""};
  for (int i = 0; i < 40; ++i) {
    char name[40];
    std::snprintf(name, sizeof(name), "OEBPS/text/s%02d.xhtml", i);
    const std::string body = "<p>section " + std::to_string(i) + "</p>" + repeatText("ab", static_cast<size_t>(i));
    many.members.push_back(i % 2 ? deflated(name, body) : stored(name, body));
  }
  seeds.push_back(std::move(many));

  seeds.push_back({"generated-tiny", {stored("a", "x")}, ""});
  return seeds;
}

struct XtcPage {
  uint16_t width;
  uint16_t height;
  bool twoBit;
};

struct XtcChapter {
  std::string name;
  uint16_t startPage;  // 1-based, as stored in the file
  uint16_t endPage;
};

struct XtcSpec {
  std::string name;
  bool containerTwoBit = false;
  bool legacyHeader = false;  // page table at 0x30, before chapterOffset existed
  std::string title;
  std::string author;
  std::vector<XtcChapter> chapters;
  std::vector<XtcPage> pages;
};

size_t pageBitmapBytes(uint16_t width, uint16_t height, bool twoBit) {
  return twoBit ? static_cast<size_t>(width) * ((static_cast<size_t>(height) + 7) / 8) * 2
                : static_cast<size_t>((width + 7) / 8) * height;
}

std::vector<uint8_t> buildXtc(const XtcSpec& spec) {
  constexpr size_t kHeaderSize = 56;
  constexpr size_t kTitleOffset = 0x38;
  constexpr size_t kAuthorOffset = 0xB8;
  constexpr size_t kChapterOffset = 0x100;
  constexpr size_t kChapterSize = 96;
  const bool metadata = !spec.title.empty() || !spec.author.empty();

  size_t cursor = spec.legacyHeader ? 0x30 : kHeaderSize;
  if (metadata) cursor = kAuthorOffset + 64;
  size_t chapterOffset = 0;
  if (!spec.chapters.empty()) {
    chapterOffset = kChapterOffset;
    cursor = kChapterOffset + spec.chapters.size() * kChapterSize;
  }
  const size_t pageTableOffset = cursor;
  const size_t dataOffset = pageTableOffset + spec.pages.size() * 16;

  std::vector<uint8_t> out(dataOffset, 0);
  setLe(out, 0, spec.containerTwoBit ? xtc::XTCH_MAGIC : xtc::XTC_MAGIC, 4);
  out[4] = 1;  // version 1.0
  out[5] = 0;
  setLe(out, 6, spec.pages.size(), 2);
  out[9] = metadata ? 1 : 0;
  out[0x0B] = spec.chapters.empty() ? 0 : 1;
  setLe(out, 0x0C, 1, 4);  // current page
  setLe(out, 0x10, metadata ? kTitleOffset : 0, 8);
  setLe(out, 0x18, pageTableOffset, 8);
  setLe(out, 0x20, dataOffset, 8);
  if (!spec.legacyHeader) setLe(out, 0x30, chapterOffset, 4);
  if (metadata) {
    std::memcpy(out.data() + kTitleOffset, spec.title.data(), std::min<size_t>(spec.title.size(), 127));
    std::memcpy(out.data() + kAuthorOffset, spec.author.data(), std::min<size_t>(spec.author.size(), 63));
  }
  for (size_t c = 0; c < spec.chapters.size(); ++c) {
    const size_t record = kChapterOffset + c * kChapterSize;
    std::memcpy(out.data() + record, spec.chapters[c].name.data(), std::min<size_t>(spec.chapters[c].name.size(), 79));
    setLe(out, record + 0x50, spec.chapters[c].startPage, 2);
    setLe(out, record + 0x52, spec.chapters[c].endPage, 2);
  }
  for (size_t p = 0; p < spec.pages.size(); ++p) {
    const XtcPage& page = spec.pages[p];
    const size_t bitmapBytes = pageBitmapBytes(page.width, page.height, page.twoBit);
    const size_t entry = pageTableOffset + p * 16;
    setLe(out, entry, out.size(), 8);
    setLe(out, entry + 8, 22 + bitmapBytes, 4);
    setLe(out, entry + 12, page.width, 2);
    setLe(out, entry + 14, page.height, 2);
    putLe(out, page.twoBit ? xtc::XTH_MAGIC : xtc::XTG_MAGIC, 4);
    putLe(out, page.width, 2);
    putLe(out, page.height, 2);
    out.push_back(0);  // color mode
    out.push_back(0);  // compression
    putLe(out, bitmapBytes, 4);
    putLe(out, 0, 8);  // md5 prefix
    for (size_t i = 0; i < bitmapBytes; ++i) out.push_back(static_cast<uint8_t>((i * 37 + p) ^ 0x5A));
  }
  return out;
}

std::vector<XtcSpec> xtcSeeds() {
  std::vector<XtcSpec> seeds;
  seeds.push_back({"generated-xtc-1bit",
                   false,
                   false,
                   "A Fuzzed Title",
                   "An Author",
                   {{"Chapter One", 1, 2}, {"Chapter Two", 3, 3}},
                   {{24, 16, false}, {24, 16, false}, {17, 9, false}}});
  seeds.push_back({"generated-xtch-2bit", true, false, "Gray", "", {{"Only", 1, 2}}, {{16, 12, true}, {9, 5, true}}});
  seeds.push_back({"generated-xtc-legacy", false, true, "", "", {}, {{8, 8, false}, {16, 4, false}}});
  // XTC container around 2-bit pages: the parser follows the pages' depth.
  seeds.push_back({"generated-xtc-mixed-depth", false, false, "", "", {}, {{12, 10, true}, {12, 10, true}}});
  // Wide 1-bit page for the row-streaming path the reader uses for 2x manga.
  seeds.push_back({"generated-xtc-wide", false, false, "Wide", "", {}, {{1056, 24, false}}});
  return seeds;
}

// ---------------------------------------------------------------------------
// Structure-aware mutation
// ---------------------------------------------------------------------------

struct Field {
  size_t offset;
  int width;  // bytes
};

struct FieldSpec {
  size_t offset;
  int width;
};

// Offsets are relative to the record signature / start.
constexpr FieldSpec kZipCentralFields[] = {{8, 2}, {10, 2}, {20, 4}, {24, 4}, {28, 2}, {30, 2}, {32, 2}, {42, 4}};
constexpr FieldSpec kZipLocalFields[] = {{8, 2}, {18, 4}, {22, 4}, {26, 2}, {28, 2}};
constexpr FieldSpec kZipEndFields[] = {{8, 2}, {10, 2}, {12, 4}, {16, 4}, {20, 2}};
constexpr FieldSpec kXtcHeaderFields[] = {{4, 1},    {5, 1},    {6, 2},    {9, 1},    {0x0B, 1}, {0x10, 8},
                                          {0x18, 8}, {0x20, 8}, {0x28, 8}, {0x30, 4}, {0x34, 4}};
constexpr FieldSpec kXtcPageTableFields[] = {{0, 8}, {8, 4}, {12, 2}, {14, 2}};
constexpr FieldSpec kXtgHeaderFields[] = {{0, 4}, {4, 2}, {6, 2}, {8, 1}, {9, 1}, {10, 4}};
constexpr FieldSpec kXtcChapterFields[] = {{0, 1}, {79, 1}, {0x50, 2}, {0x52, 2}};

template <size_t N>
void addFields(std::vector<Field>& fields, const std::vector<uint8_t>& data, size_t base, const FieldSpec (&specs)[N]) {
  for (const FieldSpec& spec : specs) {
    if (base + spec.offset + static_cast<size_t>(spec.width) <= data.size()) {
      fields.push_back({base + spec.offset, spec.width});
    }
  }
}

// Length/offset/count fields of every ZIP record found by signature, so
// mutations keep hitting them after earlier rounds have shifted the layout.
std::vector<Field> zipFields(const std::vector<uint8_t>& data) {
  std::vector<Field> fields;
  for (size_t i = 0; i + 4 <= data.size(); ++i) {
    if (data[i] != 'P' || data[i + 1] != 'K') continue;
    const uint8_t a = data[i + 2];
    const uint8_t b = data[i + 3];
    if (a == 1 && b == 2) {
      addFields(fields, data, i, kZipCentralFields);
    } else if (a == 3 && b == 4) {
      addFields(fields, data, i, kZipLocalFields);
    } else if (a == 5 && b == 6) {
      addFields(fields, data, i, kZipEndFields);
    }
  }
  return fields;
}

std::vector<Field> xtcFields(const std::vector<uint8_t>& data) {
  std::vector<Field> fields;
  addFields(fields, data, 0, kXtcHeaderFields);
  const uint64_t pageCount = getLe(data, 6, 2);
  const uint64_t pageTable = getLe(data, 0x18, 8);
  for (uint64_t p = 0; p < std::min<uint64_t>(pageCount, 32); ++p) {
    const uint64_t entry = pageTable + p * 16;
    if (pageTable > data.size() || entry + 16 > data.size()) break;
    addFields(fields, data, static_cast<size_t>(entry), kXtcPageTableFields);
    const uint64_t page = getLe(data, static_cast<size_t>(entry), 8);
    if (page < data.size()) addFields(fields, data, static_cast<size_t>(page), kXtgHeaderFields);
  }
  const uint64_t chapters = getLe(data, 0x30, 4);
  for (uint64_t c = 0; c < 8 && chapters >= 56; ++c) {
    const uint64_t record = chapters + c * 96;
    if (record + 96 > data.size()) break;
    addFields(fields, data, static_cast<size_t>(record), kXtcChapterFields);
  }
  return fields;
}

uint64_t boundaryValue(Rng& rng, int width, uint64_t current, size_t fileSize) {
  // clang-format off
  static constexpr uint64_t kInteresting[] = {
      0, 1, 2, 7, 8, 0x7F, 0x80, 0xFF, 0x100, 0x7FFF, 0x8000, 0xFFFF, 0x10000,
      0x7FFFFFFF, 0x80000000, 0xFFFFFFFE, 0xFFFFFFFF, 0x100000000, 0x7FFFFFFFFFFFFFFF, ~0ull};
  // clang-format on
  uint64_t value;
  switch (rng.below(5)) {
    case 0:
    case 1:
      value = kInteresting[rng.below(std::size(kInteresting))];
      break;
    case 2:  // just inside / just outside the file
      value = fileSize + rng.below(65) - 32;
      break;
    case 3:  // off-by-a-little from the real value
      value = current + rng.below(17) - 8;
      break;
    default: {  // all ones or the signed maximum for this field's width
      const uint64_t allOnes = width >= 8 ? ~0ull : (1ull << (8 * width)) - 1;
      value = rng.percent(50) ? allOnes : allOnes >> 1;
      break;
    }
  }
  return width >= 8 ? value : value & ((1ull << (8 * width)) - 1);
}

void mutate(std::vector<uint8_t>& data, Format format, Rng& rng, const std::vector<uint8_t>& donor) {
  const size_t roll = rng.below(100);

  if (roll < 38) {  // boundary value into a structural length/offset/count field
    const std::vector<Field> fields = format == Format::Zip ? zipFields(data) : xtcFields(data);
    if (!fields.empty()) {
      const Field field = fields[rng.below(fields.size())];
      const uint64_t current = getLe(data, field.offset, field.width);
      setLe(data, field.offset, boundaryValue(rng, field.width, current, data.size()), field.width);
      return;
    }
  }
  if (data.empty()) {
    data.push_back(static_cast<uint8_t>(rng.next()));
    return;
  }
  if (roll < 53) {  // bit flips
    const size_t flips = 1 + rng.below(8);
    for (size_t i = 0; i < flips; ++i) data[rng.below(data.size())] ^= static_cast<uint8_t>(1U << rng.below(8));
    return;
  }
  if (roll < 61) {  // raw 32-bit boundary value anywhere
    static constexpr uint32_t kRaw[] = {0, 1, 0xFFFF, 0x10000, 0x7FFFFFFF, 0x80000000, 0xFFFFFFFE, 0xFFFFFFFF};
    if (data.size() >= 4) setLe(data, rng.below(data.size() - 3), kRaw[rng.below(std::size(kRaw))], 4);
    return;
  }
  if (roll < 71) {  // truncation: often just the tail, where the EOCD lives
    data.resize(rng.percent(50) ? data.size() - std::min(data.size(), 1 + rng.below(32)) : rng.below(data.size()));
    return;
  }
  const std::vector<uint8_t>& source = (!donor.empty() && rng.percent(40)) ? donor : data;
  const size_t from = rng.below(source.size());
  const size_t length = std::min(source.size() - from, 1 + rng.below(rng.percent(70) ? 64 : 512));
  const std::vector<uint8_t> block(source.begin() + static_cast<long>(from),
                                   source.begin() + static_cast<long>(from + length));
  if (roll < 86) {  // splice a block over existing bytes (duplicate/overlapping records)
    const size_t to = rng.below(data.size());
    std::copy_n(block.begin(), std::min(block.size(), data.size() - to), data.begin() + static_cast<long>(to));
  } else if (roll < 93) {  // insert a block: every later offset is now wrong
    data.insert(data.begin() + static_cast<long>(rng.below(data.size() + 1)), block.begin(), block.end());
  } else {  // delete a block
    const size_t at = rng.below(data.size());
    const size_t count = std::min(data.size() - at, 1 + rng.below(64));
    data.erase(data.begin() + static_cast<long>(at), data.begin() + static_cast<long>(at + count));
  }
}

// ---------------------------------------------------------------------------
// Parser drivers
// ---------------------------------------------------------------------------

struct Stats {
  uint64_t zipCases = 0;
  uint64_t zipWithMembers = 0;
  uint64_t zipExtracted = 0;
  uint64_t xtcCases = 0;
  uint64_t xtcOpened = 0;
  uint64_t xtcPagesLoaded = 0;
  uint64_t faultCases = 0;
};
Stats g_stats;

constexpr size_t kMaxMembers = 48;

class CheckedSink : public Print {
 public:
  CheckedSink(size_t chunkLimit, bool stopAfterFirstWrite) : chunkLimit(chunkLimit), stopEarly(stopAfterFirstWrite) {}
  size_t write(uint8_t byte) override { return write(&byte, 1); }
  size_t write(const uint8_t* data, size_t size) override {
    if (size > chunkLimit) fail("readFileToStream wrote %zu bytes in one call; chunk size is %zu", size, chunkLimit);
    g_sink = g_sink + touch(data, size);
    total += size;
    return stopEarly ? 0 : size;
  }
  size_t total = 0;

 private:
  size_t chunkLimit;
  bool stopEarly;
};

void checkExtraction(uint8_t* bytes, size_t size, bool trailingNul) {
  if (!bytes) return;
  g_sink = g_sink + touch(bytes, size);
  if (trailingNul && bytes[size] != '\0') fail("readFileToMemory did not NUL-terminate %zu bytes", size);
  ++g_stats.zipExtracted;
  free(bytes);
}

void driveZip(const std::string& path, size_t chunk) {
  std::vector<std::string> names;
  {
    ZipFile zip(path);
    zip.enumerateFileEntries([&names](std::string_view name, uint32_t, uint32_t) {
      if (names.size() < kMaxMembers) names.emplace_back(name);
    });
  }
  if (!names.empty()) ++g_stats.zipWithMembers;
  names.emplace_back("META-INF/container.xml");
  names.emplace_back("OEBPS/missing.xhtml");

  {  // Archive closed between calls: every lookup opens, scans and closes.
    ZipFile zip(path);
    for (const auto& name : names) {
      size_t declared = 0;
      const bool known = zip.getInflatedFileSize(name.c_str(), &declared);
      size_t size = 0;
      uint8_t* bytes = zip.readFileToMemory(name.c_str(), &size, true);
      checkExtraction(bytes, size, true);
      CheckedSink sink(chunk, false);
      if (zip.readFileToStream(name.c_str(), sink, chunk) && known && sink.total != declared) {
        fail("readFileToStream reported success after %zu of %zu bytes", sink.total, declared);
      }
      CheckedSink early(chunk, true);
      zip.readFileToStream(name.c_str(), early, chunk, true);
    }
  }

  {  // Archive held open: sequential directory cursor and the lookup cache.
    ZipFile zip(path);
    if (zip.open()) {
      for (const auto& name : names) {
        size_t size = 0;
        zip.getInflatedFileSize(name.c_str(), &size);
        uint8_t* bytes = zip.readFileToMemory(name.c_str(), &size, false);
        checkExtraction(bytes, size, false);
      }
      zip.restartMemberSearch();
      if (zip.loadAllFileStatSlims()) {
        std::vector<std::string> cached;
        zip.enumerateFilePaths([&cached](std::string_view name) {
          if (cached.size() < kMaxMembers) cached.emplace_back(name);
        });
        std::sort(cached.begin(), cached.end());  // unordered_map order differs between standard libraries
        for (const auto& name : cached) {
          size_t size = 0;
          zip.getInflatedFileSize(name.c_str(), &size);
          uint8_t* bytes = zip.readFileToMemory(name.c_str(), &size, true);
          checkExtraction(bytes, size, true);
        }
      }
      zip.close();
    }
  }

  {  // Batch size lookup, the way BookMetadataCache sizes the spine.
    std::deque<ZipFile::SizeTarget> targets;
    for (size_t i = 0; i < names.size(); ++i) {
      targets.push_back({ZipFile::fnvHash64(names[i].data(), names[i].size()), static_cast<uint16_t>(names[i].size()),
                         static_cast<uint16_t>(i)});
    }
    std::sort(targets.begin(), targets.end(), [](const ZipFile::SizeTarget& a, const ZipFile::SizeTarget& b) {
      return a.hash < b.hash || (a.hash == b.hash && a.len < b.len);
    });
    std::deque<uint32_t> sizes(names.size(), 0);
    ZipFile zip(path);
    g_sink = g_sink + static_cast<uint32_t>(zip.fillUncompressedSizes(targets, sizes));
  }
}

void driveXtc(const std::string& path) {
  constexpr size_t kStreamChunk = 64;
  xtc::XtcParser parser;
  if (parser.open(path.c_str()) != xtc::XtcError::OK) return;
  ++g_stats.xtcOpened;
  g_sink = g_sink + touch(reinterpret_cast<const uint8_t*>(parser.getTitle().data()), parser.getTitle().size());
  g_sink = g_sink + touch(reinterpret_cast<const uint8_t*>(parser.getAuthor().data()), parser.getAuthor().size());

  const uint32_t pageCount = parser.getPageCount();
  for (const auto& chapter : parser.getChapters()) {
    if (chapter.startPage > chapter.endPage || chapter.endPage >= pageCount) {
      fail("chapter range %u-%u outside a %u-page book", chapter.startPage, chapter.endPage, pageCount);
    }
    g_sink = g_sink + touch(reinterpret_cast<const uint8_t*>(chapter.name.data()), chapter.name.size());
  }

  std::vector<uint32_t> pages = {0, 1, 2, pageCount - 1, pageCount};
  std::sort(pages.begin(), pages.end());
  pages.erase(std::unique(pages.begin(), pages.end()), pages.end());
  for (const uint32_t index : pages) {
    xtc::PageInfo info{};
    const bool haveInfo = parser.getPageInfo(index, info);
    // Size the buffer from the page table, as Xtc::generateCoverBmp does, and
    // give it exactly that size so ASan sees any write past it. Pages above
    // 1 MB could never be allocated on the device either.
    size_t bufferSize = haveInfo ? pageBitmapBytes(info.width, info.height, parser.getBitDepth() == 2) : 64;
    bufferSize = std::min<size_t>(bufferSize, 1 << 20);
    std::vector<uint8_t> buffer(bufferSize);
    const size_t loaded = parser.loadPage(index, buffer.data(), buffer.size());
    if (loaded > buffer.size()) fail("loadPage returned %zu bytes into a %zu-byte buffer", loaded, buffer.size());
    if (loaded > 0) ++g_stats.xtcPagesLoaded;

    size_t expectedOffset = 0;
    parser.loadPageStreaming(
        index,
        [&expectedOffset](const uint8_t* data, size_t size, size_t offset) {
          if (size > kStreamChunk || offset != expectedOffset) {
            fail("loadPageStreaming chunk of %zu bytes at offset %zu (expected <= %zu at %zu)", size, offset,
                 kStreamChunk, expectedOffset);
          }
          g_sink = g_sink + touch(data, size);
          expectedOffset += size;
        },
        kStreamChunk);

    uint64_t pixelOffset = 0;
    uint16_t width = 0;
    uint16_t height = 0;
    if (parser.openPageStream(index, pixelOffset, width, height)) {
      std::vector<uint8_t> row((width + 7) / 8);
      for (const uint16_t y : {uint16_t{0}, static_cast<uint16_t>(height / 2), static_cast<uint16_t>(height - 1)}) {
        const size_t got =
            parser.readPageStreamAt(pixelOffset + static_cast<uint64_t>(y) * row.size(), row.data(), row.size());
        if (got > row.size()) fail("readPageStreamAt returned %zu for a %zu-byte read", got, row.size());
      }
      parser.closePageStream();
    }
  }
  parser.close();
}

void runCase(Format format, size_t chunk) {
  if (format == Format::Zip) {
    ++g_stats.zipCases;
    driveZip(kZipPath, chunk);
  } else {
    ++g_stats.xtcCases;
    driveXtc(kXtcPath);
  }
}

void install(Format format, std::vector<uint8_t> bytes) {
  Storage.setFile(format == Format::Zip ? kZipPath : kXtcPath, std::move(bytes));
}

void resetIo(uint64_t failReadAt, bool persistent, uint64_t budget) {
  fuzzio::IoState& io = fuzzio::io();
  io.failReadAt = failReadAt;
  io.failPersistently = persistent;
  io.reads = 0;
  io.operations = 0;
  io.operationBudget = budget;
}

// ---------------------------------------------------------------------------
// Sanity and regression inputs
// ---------------------------------------------------------------------------

// A fuzzer whose seeds no longer parse reports "no findings" for the wrong
// reason, so every seed must parse (and generated ones round-trip) first.
void checkZipSeed(const Seed& seed, const ZipSeed* generated) {
  install(Format::Zip, seed.bytes);
  ZipFile zip(kZipPath);
  std::vector<std::string> names;
  zip.enumerateFileEntries([&names](std::string_view name, uint32_t, uint32_t) { names.emplace_back(name); });
  if (names.empty()) fail("seed %s: no members found", seed.name.c_str());
  for (const auto& name : names) {
    if (name.size() >= 256) continue;  // ZipFile skips names it cannot buffer
    size_t size = 0;
    uint8_t* bytes = zip.readFileToMemory(name.c_str(), &size, true);
    if (!bytes) fail("seed %s: cannot extract %s", seed.name.c_str(), name.c_str());
    if (generated) {
      const auto member = std::find_if(generated->members.begin(), generated->members.end(),
                                       [&name](const ZipMember& m) { return m.name == name; });
      if (member == generated->members.end() || std::string(reinterpret_cast<char*>(bytes), size) != member->content) {
        fail("seed %s: %s does not round-trip", seed.name.c_str(), name.c_str());
      }
    }
    free(bytes);
  }
}

void checkXtcSeed(const Seed& seed, const XtcSpec* generated) {
  install(Format::Xtc, seed.bytes);
  xtc::XtcParser parser;
  if (parser.open(kXtcPath.c_str()) != xtc::XtcError::OK) fail("seed %s: open failed", seed.name.c_str());
  if (!generated) return;
  const XtcSpec& spec = *generated;
  if (parser.getPageCount() != spec.pages.size()) fail("seed %s: wrong page count", seed.name.c_str());
  if (parser.getChapters().size() != spec.chapters.size()) fail("seed %s: wrong chapter count", seed.name.c_str());
  for (uint32_t p = 0; p < parser.getPageCount(); ++p) {
    const auto& page = spec.pages[p];
    std::vector<uint8_t> buffer(pageBitmapBytes(page.width, page.height, page.twoBit));
    if (parser.loadPage(p, buffer.data(), buffer.size()) != buffer.size()) {
      fail("seed %s: page %u does not load", seed.name.c_str(), p);
    }
  }
}

// Inputs for bugs this fuzzer found, replayed every run under the sanitizers.
std::vector<Seed> regressionInputs() {
  std::vector<Seed> inputs;
  {
    // A stored member whose directory entry claims 0xFFFFFFFF bytes: adding
    // the trailing NUL wrapped the 32-bit allocation size to 0, and the read
    // then wrote the rest of the archive into a zero-byte buffer.
    std::vector<uint8_t> zip = buildZip({stored("OEBPS/a.xhtml", "<p>overflow</p>")});
    const size_t central = static_cast<size_t>(getLe(zip, zip.size() - 6, 4));
    setLe(zip, central + 24, 0xFFFFFFFFu, 4);
    inputs.push_back({"regression-uncompressed-size-max", Format::Zip, std::move(zip)});
  }
  {
    // End-of-central-directory record at an odd offset: the EOCD scan used to
    // load its fields through misaligned uint32_t/uint16_t pointers.
    inputs.push_back({"regression-unaligned-eocd", Format::Zip, buildZip({stored("a", "x")}, "!")});
  }
  return inputs;
}

// Fail every read the drivers make, one at a time, both once and from then on
// (a card pulled mid-parse). A parser that ignores a read error anywhere on
// these paths is caught on every run, not only when the random phase gets there.
uint64_t faultSweep(Format format, const std::vector<uint8_t>& bytes, uint64_t budget) {
  install(format, bytes);
  resetIo(0, false, budget);
  runCase(format, 512);
  const uint64_t reads = fuzzio::io().reads;
  for (uint64_t at = 1; at <= reads; ++at) {
    for (const bool persistent : {false, true}) {
      resetIo(at, persistent, budget);
      runCase(format, 512);
    }
  }
  return reads;
}

std::vector<uint8_t> readFile(const std::filesystem::path& path) {
  std::ifstream in(path, std::ios::binary);
  return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}

Format formatForExtension(const std::filesystem::path& path, bool& known) {
  std::string ext = path.extension().string();
  std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) { return std::tolower(c); });
  known = ext == ".epub" || ext == ".zip" || ext == ".xtc" || ext == ".xtch";
  return ext == ".xtc" || ext == ".xtch" ? Format::Xtc : Format::Zip;
}

struct Options {
  long iterations = 20000;
  uint64_t seed = 0xC0FFEE;
  std::vector<std::filesystem::path> corpusDirs;
  size_t maxSeedBytes = 16 * 1024;
  std::filesystem::path artifactDir;
  std::filesystem::path replay;
  uint64_t failReadAt = 0;
  bool persistent = false;
  uint64_t operationBudget = 2'000'000;
  bool regressions = true;
};

bool parseOptions(int argc, char** argv, Options& options) {
  for (int i = 1; i < argc; ++i) {
    const std::string arg = argv[i];
    const auto value = [&]() -> const char* {
      if (i + 1 >= argc) {
        std::fprintf(stderr, "%s needs a value\n", arg.c_str());
        std::exit(2);
      }
      return argv[++i];
    };
    if (arg == "--iterations") {
      options.iterations = std::strtol(value(), nullptr, 10);
    } else if (arg == "--seed") {
      options.seed = std::strtoull(value(), nullptr, 0);
    } else if (arg == "--corpus-dir") {
      options.corpusDirs.emplace_back(value());
    } else if (arg == "--max-seed-bytes") {
      options.maxSeedBytes = std::strtoull(value(), nullptr, 10);
    } else if (arg == "--artifact-dir") {
      options.artifactDir = value();
    } else if (arg == "--replay") {
      options.replay = value();
    } else if (arg == "--fail-read") {
      options.failReadAt = std::strtoull(value(), nullptr, 10);
    } else if (arg == "--persistent") {
      options.persistent = true;
    } else if (arg == "--no-regressions") {  // measure what random mutation finds on its own
      options.regressions = false;
    } else if (arg == "--operation-budget") {
      options.operationBudget = std::strtoull(value(), nullptr, 10);
    } else {
      std::fprintf(stderr,
                   "usage: %s [--iterations N] [--seed S] [--corpus-dir DIR]... [--max-seed-bytes N]\n"
                   "          [--artifact-dir DIR] [--operation-budget N] [--no-regressions]\n"
                   "       %s --replay FILE [--fail-read N [--persistent]]\n",
                   argv[0], argv[0]);
      return false;
    }
  }
  return true;
}

constexpr size_t kChunkSizes[] = {16, 512, 4096};

}  // namespace

int main(int argc, char** argv) {
  Options options;
  if (!parseOptions(argc, argv, options)) return 2;
  g_case.self = argv[0];
  g_case.artifactDir = options.artifactDir;
  g_case.seed = options.seed;
#if FORMAT_FUZZ_SANITIZED
  __sanitizer_set_death_callback(onSanitizerDeath);
#endif
#if FORMAT_FUZZ_HAS_ALARM
  std::signal(SIGALRM, onCaseTimeout);
#endif

  if (!options.replay.empty()) {
    bool known = false;
    const Format format = formatForExtension(options.replay, known);
    g_case.phase = "replay";
    g_case.label = options.replay.string();
    g_case.format = format;
    g_case.artifactDir.clear();
    install(format, readFile(options.replay));
    for (const size_t chunk : kChunkSizes) {
      resetIo(options.failReadAt, options.persistent, options.operationBudget);
      runCase(format, chunk);
    }
    std::printf("replay of %s finished without a finding\n", options.replay.string().c_str());
    return 0;
  }

  const auto started = std::chrono::steady_clock::now();
  std::vector<Seed> seeds;
  const std::vector<ZipSeed> zipSpecs = zipSeeds();
  const std::vector<XtcSpec> xtcSpecs = xtcSeeds();
  for (const auto& spec : zipSpecs) seeds.push_back({spec.name, Format::Zip, buildZip(spec.members, spec.comment)});
  for (const auto& spec : xtcSpecs) seeds.push_back({spec.name, Format::Xtc, buildXtc(spec)});
  const size_t generatedCount = seeds.size();

  for (const auto& dir : options.corpusDirs) {
    std::vector<std::filesystem::path> files;
    for (const auto& entry : std::filesystem::directory_iterator(dir)) {
      if (entry.is_regular_file()) files.push_back(entry.path());
    }
    std::sort(files.begin(), files.end());  // directory order is not stable across filesystems
    for (const auto& file : files) {
      bool known = false;
      const Format format = formatForExtension(file, known);
      if (!known || std::filesystem::file_size(file) > options.maxSeedBytes) continue;
      seeds.push_back({file.filename().string(), format, readFile(file)});
    }
  }

  resetIo(0, false, 0);
  g_case.phase = "sanity";
  for (size_t i = 0; i < seeds.size(); ++i) {
    g_case.label = seeds[i].name;
    g_case.format = seeds[i].format;
    if (seeds[i].format == Format::Zip) {
      checkZipSeed(seeds[i], i < zipSpecs.size() ? &zipSpecs[i] : nullptr);
    } else {
      checkXtcSeed(seeds[i], i < generatedCount ? &xtcSpecs[i - zipSpecs.size()] : nullptr);
    }
  }
  std::printf("format fuzz: %zu seeds (%zu generated, %zu from corpus dirs) parse cleanly\n", seeds.size(),
              generatedCount, seeds.size() - generatedCount);

  g_case.phase = "regression";
  for (const auto& input : options.regressions ? regressionInputs() : std::vector<Seed>{}) {
    g_case.label = input.name;
    g_case.format = input.format;
    install(input.format, input.bytes);
    for (const size_t chunk : kChunkSizes) {
      resetIo(0, false, options.operationBudget);
      runCase(input.format, chunk);
    }
  }

  g_case.phase = "fault sweep";
  if (options.regressions) {
    g_case.label = "small-zip";
    g_case.format = Format::Zip;
    const uint64_t zipReads = faultSweep(
        Format::Zip,
        buildZip({stored("a.txt", "A"), deflated("OEBPS/b.xhtml", repeatText("<p>b</p>", 8)), stored("c", "C")}),
        options.operationBudget);
    g_case.label = xtcSpecs.front().name;
    g_case.format = Format::Xtc;
    const uint64_t xtcReads = faultSweep(Format::Xtc, buildXtc(xtcSpecs.front()), options.operationBudget);
    std::printf("format fuzz: fault sweep failed each of %" PRIu64 " ZIP and %" PRIu64
                " XTC reads (once and persistently)\n",
                zipReads, xtcReads);
  }

  std::vector<std::vector<size_t>> byFormat(2);
  for (size_t i = 0; i < seeds.size(); ++i) byFormat[seeds[i].format == Format::Zip ? 0 : 1].push_back(i);

  Rng rng(options.seed);
  g_case.phase = "fuzz";
  for (long iteration = 0; iteration < options.iterations; ++iteration) {
    const Seed& chosen = seeds[rng.below(seeds.size())];
    const auto& sameFormat = byFormat[chosen.format == Format::Zip ? 0 : 1];
    const Seed& donor = seeds[sameFormat[rng.below(sameFormat.size())]];
    std::vector<uint8_t> data = chosen.bytes;
    const size_t rounds = 1 + rng.below(4);
    for (size_t r = 0; r < rounds; ++r) mutate(data, chosen.format, rng, donor.bytes);
    const size_t chunk = kChunkSizes[rng.below(std::size(kChunkSizes))];
    const bool injectFault = rng.percent(12);
    const bool persistent = rng.percent(50);

    g_case.iteration = iteration;
    g_case.label = chosen.name;
    g_case.format = chosen.format;
    install(chosen.format, std::move(data));
#if FORMAT_FUZZ_HAS_ALARM
    alarm(kCaseTimeoutSeconds);
#endif
    resetIo(0, false, options.operationBudget);
    runCase(chosen.format, chunk);
    if (injectFault) {
      // Fail one read (or every read from there on, like a card pulled
      // mid-parse) at a point the clean run actually reached.
      ++g_stats.faultCases;
      const uint64_t reads = fuzzio::io().reads;
      resetIo(1 + rng.below(reads == 0 ? 1 : reads), persistent, options.operationBudget);
      runCase(chosen.format, chunk);
    }
    if ((iteration + 1) % 5000 == 0) std::printf("  %ld/%ld\n", iteration + 1, options.iterations);
  }
#if FORMAT_FUZZ_HAS_ALARM
  alarm(0);
#endif

  const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - started).count();
  std::printf("format fuzz: %ld iterations (seed %" PRIu64
              ") in %.1f s, no findings\n"
              "  zip: %" PRIu64 " cases, %" PRIu64 " with readable members, %" PRIu64
              " extractions\n"
              "  xtc: %" PRIu64 " cases, %" PRIu64 " opened, %" PRIu64
              " pages loaded\n"
              "  injected read faults: %" PRIu64 " cases\n",
              options.iterations, options.seed, seconds, g_stats.zipCases, g_stats.zipWithMembers, g_stats.zipExtracted,
              g_stats.xtcCases, g_stats.xtcOpened, g_stats.xtcPagesLoaded, g_stats.faultCases);
  return 0;
}
