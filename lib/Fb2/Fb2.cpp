// Adapted from InkPointX lib/Fb2/Fb2.cpp
// (https://github.com/yokki-vans/InkPointX, branch dev) under the MIT License.
// See licenses/borrowed-code.txt.
//
// CrossDeck changes from the reference: the package lives inside the book's
// cache directory chosen by lib/Epub; output is buffered through a borrowed
// work area (lent framebuffer or one small heap block); link targets resolve
// through a sorted in-RAM table instead of re-reading a records file per link;
// the NCX is written during the scan pass; notes bodies are merged into
// size-bounded chapters; and both passes share one chapter state machine.
#include "Fb2.h"

#include <Arduino.h>
#include <BuildScratch.h>
#include <CacheIntegrity.h>
#include <CompactSort.h>
#include <Logging.h>
#include <Memory.h>

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstring>

#include "Fb2Encoding.h"

namespace {
// Read straight into Expat's own buffer (XML_GetBuffer) so the source is never
// copied twice. 2 KB keeps Expat's buffer small (XML_CONTEXT_BYTES=0).
constexpr size_t XML_CHUNK_SIZE = 2048;
// delay(1) every 64 KB of source lets the idle task and lower-priority tasks
// run during a multi-second conversion.
constexpr unsigned YIELD_EVERY_CHUNKS = 32;
// The reader lays out one spine item at a time. Some FB2 generators put a whole
// novel in one <section>; split such content at top-level paragraph boundaries.
constexpr size_t MAX_CHAPTER_TEXT_BYTES = 48 * 1024;
// Bump when the generated package changes, so existing packages are rebuilt.
constexpr uint8_t PACKAGE_VERSION = 1;
constexpr char STATE_MAGIC[4] = {'F', 'B', '2', 'P'};
// magic(4) version(1) sourceSize(8) fingerprint(8) chapters(2), little-endian.
constexpr size_t STATE_BYTES = 23;
constexpr char STATE_FILE[] = "/fb2_package.bin";
constexpr char ANCHOR_RECORDS_FILE[] = "/.fb2_anchors.bin";
// Work area: [output buffer | anchor record buffer | anchor table (scratch only)].
constexpr size_t OUT_BUFFER_BYTES = 2048;
constexpr size_t RECORD_BUFFER_BYTES = 512;
constexpr size_t WORK_HEADER_BYTES = OUT_BUFFER_BYTES + RECORD_BUFFER_BYTES;
// Heap fallback for the link-target table: at most 2048 x 12 B = 24 KB. A larger
// table, or a failed allocation, resolves links by scanning the records file.
constexpr size_t MAX_HEAP_ANCHORS = 2048;
constexpr size_t ANCHOR_RECORD_BYTES = 10;  // hash u64 + chapter u16
constexpr size_t MAX_TOC_TITLE_BYTES = 256;
constexpr size_t MAX_METADATA_BYTES = 512;
constexpr int MAX_HEADING_LEVEL = 6;

const char* localName(const char* name) {
  const char* colon = name ? strrchr(name, ':') : nullptr;
  return colon ? colon + 1 : (name ? name : "");
}

const char* getAttribute(const XML_Char** atts, const char* expected) {
  if (!atts) return nullptr;
  for (int i = 0; atts[i]; i += 2) {
    if (strcmp(localName(atts[i]), expected) == 0) return atts[i + 1];
  }
  return nullptr;
}

bool isTag(const char* tag, const char* expected) { return strcmp(tag, expected) == 0; }

void normalizeText(std::string& value) {
  std::string normalized;
  normalized.reserve(value.size());
  bool pendingSpace = false;
  for (const unsigned char c : value) {
    if (std::isspace(c)) {
      pendingSpace = !normalized.empty();
      continue;
    }
    if (pendingSpace) normalized.push_back(' ');
    normalized.push_back(static_cast<char>(c));
    pendingSpace = false;
  }
  value.swap(normalized);
}

// Append so the total stays within `cap` bytes, cutting on a UTF-8 boundary.
void appendCapped(std::string& target, const char* text, size_t length, const size_t cap) {
  if (target.size() >= cap) return;
  size_t take = std::min(length, cap - target.size());
  if (take < length) {
    while (take > 0 && (static_cast<uint8_t>(text[take]) & 0xC0) == 0x80) --take;
  }
  target.append(text, take);
}

bool containsNonWhitespace(const char* text, size_t length) {
  for (size_t i = 0; i < length; ++i) {
    if (!std::isspace(static_cast<unsigned char>(text[i]))) return true;
  }
  return false;
}

uint64_t hashId(const char* id) { return cache_integrity::stablePathHash(id ? id : ""); }

uint64_t automaticAnchor(const char* type, int serial) {
  char value[32];
  const int length = snprintf(value, sizeof(value), "%s:%d", type, serial);
  return cache_integrity::stablePathHash(std::string_view(value, length > 0 ? static_cast<size_t>(length) : 0));
}

// "fb2-" + 16 hex digits + NUL.
void formatAnchor(uint64_t hash, char (&out)[21]) {
  constexpr char HEX_DIGITS[] = "0123456789abcdef";
  memcpy(out, "fb2-", 4);
  for (int i = 0; i < 16; ++i) out[4 + i] = HEX_DIGITS[(hash >> ((15 - i) * 4)) & 0x0f];
  out[20] = '\0';
}

const char* imageExtension(uint8_t type) {
  if (type == 1) return "png";
  if (type == 2) return "gif";
  return "jpg";
}

const char* imageMediaType(uint8_t type) {
  if (type == 1) return "image/png";
  if (type == 2) return "image/gif";
  return "image/jpeg";
}

// 0 jpeg, 1 png, 2 gif; -1 for a format the reader cannot draw.
int classifyImage(const char* contentType) {
  if (!contentType) return -1;
  char lower[16];
  size_t i = 0;
  for (; contentType[i] && i + 1 < sizeof(lower); ++i) {
    lower[i] = static_cast<char>(std::tolower(static_cast<unsigned char>(contentType[i])));
  }
  lower[i] = '\0';
  if (contentType[i]) return -1;
  if (strcmp(lower, "image/jpeg") == 0 || strcmp(lower, "image/jpg") == 0 || strcmp(lower, "image/pjpeg") == 0) {
    return 0;
  }
  if (strcmp(lower, "image/png") == 0 || strcmp(lower, "image/x-png") == 0) return 1;
  if (strcmp(lower, "image/gif") == 0) return 2;
  return -1;
}

int base64Value(unsigned char value) {
  if (value >= 'A' && value <= 'Z') return value - 'A';
  if (value >= 'a' && value <= 'z') return value - 'a' + 26;
  if (value >= '0' && value <= '9') return value - '0' + 52;
  if (value == '+') return 62;
  if (value == '/') return 63;
  if (value == '=') return 64;
  return -1;
}

void putLe(uint8_t* out, uint64_t value, size_t bytes) {
  for (size_t i = 0; i < bytes; ++i) out[i] = static_cast<uint8_t>(value >> (8 * i));
}

uint64_t getLe(const uint8_t* in, size_t bytes) {
  uint64_t value = 0;
  for (size_t i = 0; i < bytes; ++i) value |= static_cast<uint64_t>(in[i]) << (8 * i);
  return value;
}

bool writeStaticFile(const std::string& path, const char* contents) {
  HalFile file;
  if (!Storage.openFileForWrite("FB2", path, file)) {
    LOG_ERR("FB2", "Could not create %s", path.c_str());
    return false;
  }
  const size_t length = strlen(contents);
  const bool written = file.write(contents, length) == length;
  return file.close() && written;
}
}  // namespace

// --- Output ------------------------------------------------------------------

bool Fb2::Output::begin(const std::string& path, uint8_t* buffer, const size_t capacity) {
  buf = buffer;
  cap = capacity;
  fill = 0;
  ok = true;
  isOpen = Storage.openFileForWrite("FB2", path, file);
  if (!isOpen) LOG_ERR("FB2", "Could not create %s", path.c_str());
  return isOpen;
}

void Fb2::Output::write(const void* data, const size_t length) {
  if (!isOpen || length == 0) return;
  const auto* bytes = static_cast<const uint8_t*>(data);
  if (fill + length > cap) {
    if (fill > 0) {
      ok &= file.write(buf, fill) == fill;
      fill = 0;
    }
    if (length >= cap) {
      ok &= file.write(bytes, length) == length;
      return;
    }
  }
  memcpy(buf + fill, bytes, length);
  fill += length;
}

void Fb2::Output::write(const char* text) { write(text, strlen(text)); }

bool Fb2::Output::finish() {
  if (!isOpen) return ok;
  if (fill > 0) ok &= file.write(buf, fill) == fill;
  fill = 0;
  ok &= file.close();
  isOpen = false;
  return ok;
}

void Fb2::writeEscapedTo(Output& out, const char* text, const size_t length, const bool attribute) {
  size_t start = 0;
  for (size_t i = 0; i < length; ++i) {
    const char* replacement = nullptr;
    switch (text[i]) {
      case '&':
        replacement = "&amp;";
        break;
      case '<':
        replacement = "&lt;";
        break;
      case '>':
        replacement = "&gt;";
        break;
      case '"':
        if (attribute) replacement = "&quot;";
        break;
      default:
        break;
    }
    if (!replacement) continue;
    out.write(text + start, i - start);
    out.write(replacement);
    start = i + 1;
  }
  out.write(text + start, length - start);
}

// --- Lifetime, cache state ---------------------------------------------------

Fb2::Fb2(std::string sourcePath, std::string cachePath)
    : filepath(std::move(sourcePath)), cachePath(std::move(cachePath)) {
  packagePath = packagePathFor(this->cachePath);
}

Fb2::~Fb2() {
  if (parser) XML_ParserFree(parser);
  releaseWorkArea();
}

std::string Fb2::packagePathFor(const std::string& cachePath) { return cachePath + "/package"; }

bool Fb2::isPackageCurrent(const std::string& sourcePath, const std::string& cachePath) {
  uint8_t state[STATE_BYTES];
  // Storage.open, unlike openFileForRead, stays quiet when the book was never converted.
  HalFile file = Storage.open((cachePath + STATE_FILE).c_str());
  if (!file) return false;
  const int bytesRead = file.read(state, sizeof(state));
  file.close();
  if (bytesRead != static_cast<int>(STATE_BYTES) || memcmp(state, STATE_MAGIC, sizeof(STATE_MAGIC)) != 0 ||
      state[4] != PACKAGE_VERSION || getLe(state + 21, 2) == 0) {
    return false;
  }
  const std::string package = packagePathFor(cachePath);
  if (!Storage.exists((package + "/OEBPS/content.opf").c_str())) return false;

  cache_integrity::SourceFingerprint fingerprint;
  if (!cache_integrity::fingerprintFile(sourcePath, fingerprint)) {
    LOG_ERR("FB2", "Could not fingerprint %s", sourcePath.c_str());
    return false;
  }
  return getLe(state + 5, 8) == fingerprint.size && getLe(state + 13, 8) == fingerprint.sampleHash;
}

bool Fb2::writeStateFile() const {
  uint8_t state[STATE_BYTES];
  memcpy(state, STATE_MAGIC, sizeof(STATE_MAGIC));
  state[4] = PACKAGE_VERSION;
  putLe(state + 5, sourceSize, 8);
  putLe(state + 13, sourceFingerprint, 8);
  putLe(state + 21, static_cast<uint16_t>(chapterCount), 2);
  // Written last as the commit marker: a torn write fails the length/magic
  // check above, so the package is rebuilt rather than trusted.
  HalFile file;
  if (!Storage.openFileForWrite("FB2", cachePath + STATE_FILE, file)) {
    LOG_ERR("FB2", "Could not write package state");
    return false;
  }
  const bool written = file.write(state, sizeof(state)) == sizeof(state);
  return file.close() && written;
}

bool Fb2::acquireWorkArea() {
  size_t lent = 0;
  uint8_t* scratch = buildscratch::claim(WORK_HEADER_BYTES, &lent);
  if (scratch) {
    work = scratch;
    workLen = lent;
    workIsScratch = true;
    return true;
  }
  workHeap = makeUniqueNoThrow<uint8_t[]>(WORK_HEADER_BYTES);
  if (!workHeap) {
    LOG_ERR("FB2", "OOM: %u-byte conversion buffer", static_cast<unsigned>(WORK_HEADER_BYTES));
    return false;
  }
  work = workHeap.get();
  workLen = WORK_HEADER_BYTES;
  workIsScratch = false;
  return true;
}

void Fb2::releaseWorkArea() {
  if (workIsScratch && work) buildscratch::release(work);
  workHeap.reset();
  anchorHeap.reset();
  anchorTable = nullptr;
  work = nullptr;
  workLen = 0;
}

void Fb2::fail(const char* reason) {
  if (!failed) LOG_ERR("FB2", "Conversion stopped: %s", reason);
  failed = true;
  stopParser();
}

void Fb2::stopParser() {
  stopRequested = true;
  if (parser) XML_StopParser(parser, XML_FALSE);
}

// --- Public entry points -----------------------------------------------------

bool Fb2::readMetadata(const std::string& sourcePath, std::string& outTitle, std::string& outAuthor) {
  outTitle.clear();
  outAuthor.clear();
  // Parser state (strings, vectors, flags) exceeds the small-stack budget.
  auto fb2 = makeUniqueNoThrow<Fb2>(sourcePath, std::string());
  if (!fb2) {
    LOG_ERR("FB2", "OOM: metadata reader");
    return false;
  }
  if (!fb2->parseSource(ParsePass::Metadata)) return false;
  fb2->normalizeMetadata();
  outTitle = std::move(fb2->title);
  outAuthor = std::move(fb2->author);
  return true;
}

bool Fb2::buildPackage() {
  stage("convert start");
  cache_integrity::SourceFingerprint fingerprint;
  if (!cache_integrity::fingerprintFile(filepath, fingerprint)) {
    LOG_ERR("FB2", "Could not read %s", filepath.c_str());
    return false;
  }
  sourceSize = fingerprint.size;
  sourceFingerprint = fingerprint.sampleHash;
  LOG_INF("FB2", "Building package for %s (%lu bytes)", filepath.c_str(), static_cast<unsigned long>(sourceSize));

  // Layout, progress and thumbnails all derive from the old content.
  if (Storage.exists(cachePath.c_str())) Storage.removeDir(cachePath.c_str());
  Storage.mkdir(cachePath.c_str(), true);
  Storage.mkdir((packagePath + "/META-INF").c_str(), true);
  Storage.mkdir((packagePath + "/OEBPS/text").c_str(), true);
  Storage.mkdir((packagePath + "/OEBPS/images").c_str(), true);

  const auto abandon = [this]() {
    chapterOut.finish();
    recordOut.finish();
    binaryOut.finish();
    releaseWorkArea();
    if (Storage.exists(cachePath.c_str())) Storage.removeDir(cachePath.c_str());
    return false;
  };

  if (!acquireWorkArea()) return abandon();

  // Scan pass: the NCX goes through the output buffer, anchor records through
  // the record buffer.
  if (!chapterOut.begin(packagePath + "/OEBPS/toc.ncx", work, OUT_BUFFER_BYTES) ||
      !recordOut.begin(cachePath + ANCHOR_RECORDS_FILE, work + OUT_BUFFER_BYTES, RECORD_BUFFER_BYTES)) {
    return abandon();
  }
  if (!parseSource(ParsePass::Scan)) return abandon();
  if (!recordOut.finish()) {
    LOG_ERR("FB2", "Could not write link targets");
    return abandon();
  }
  applyTitleFallback();
  if (chapterCount <= 0 || chapterCount > UINT16_MAX) {
    LOG_ERR("FB2", "No readable chapters, or too many: %d", chapterCount);
    return abandon();
  }
  if (!finishNcx()) {
    LOG_ERR("FB2", "Could not write table of contents");
    return abandon();
  }
  if (!loadAnchorTable()) return abandon();

  if (!parseSource(ParsePass::Render)) return abandon();
  if (nextRenderChapter != chapterCount) {
    LOG_ERR("FB2", "Render produced %d of %d chapters", nextRenderChapter, chapterCount);
    return abandon();
  }

  if (!writeContainerFile() || !writeStyleFile() || !writeOpfFile()) return abandon();
  Storage.remove((cachePath + ANCHOR_RECORDS_FILE).c_str());
  releaseWorkArea();
  if (!writeStateFile()) return abandon();

  [[maybe_unused]] const auto written =
      std::count_if(images.begin(), images.end(), [](const ImageInfo& image) { return image.written; });
  LOG_INF("FB2", "Built package: %d chapters, %u/%u images, %u link targets%s", chapterCount,
          static_cast<unsigned>(written), static_cast<unsigned>(images.size()), static_cast<unsigned>(anchorCount),
          workIsScratch ? ", build scratch" : "");
  stage("convert done");
  return true;
}

// --- Parsing -----------------------------------------------------------------

void Fb2::resetParserState(const ParsePass parsePass) {
  pass = parsePass;
  stopRequested = false;
  failed = false;
  depth = 0;
  titleInfoDepth = INT_MAX;
  authorDepth = INT_MAX;
  descriptionDepth = INT_MAX;
  bodyDepth = INT_MAX;
  bodyCount = 0;
  notesBody = false;
  titleElementDepth = INT_MAX;
  titleHeading = 0;
  binaryDepth = INT_MAX;
  sectionSerial = 0;
  titleSerial = 0;
  currentChapter = -1;
  nextRenderChapter = 0;
  chapterTextBytes = 0;
  titleParagraphCount = 0;
  inBookTitle = inFirstName = inMiddleName = inLastName = inNickname = inLanguage = inCoverpage = false;
  binaryWriteOk = true;
  activeImage = -1;
  base64Count = 0;
  tocTitle.clear();
  tocCapture = false;
  sections.clear();

  if (parsePass != ParsePass::Render) {
    chapterCount = 0;
    anchorCount = 0;
    title.clear();
    author.clear();
    language = "und";
    coverImageId.clear();
    authorFirst.clear();
    authorMiddle.clear();
    authorLast.clear();
    authorNickname.clear();
    images.clear();
    ncxHeaderWritten = false;
    ncxOpenDepth = 0;
    ncxPlayOrder = 1;
  }
}

bool Fb2::parseSource(const ParsePass parsePass) {
  resetParserState(parsePass);
  HalFile source;
  if (!Storage.openFileForRead("FB2", filepath, source)) {
    LOG_ERR("FB2", "Could not open %s", filepath.c_str());
    return false;
  }

  parser = XML_ParserCreate(nullptr);
  if (!parser) {
    LOG_ERR("FB2", "OOM: XML parser");
    source.close();
    return false;
  }
  XML_SetUserData(parser, this);
  XML_SetElementHandler(parser, startElement, endElement);
  XML_SetCharacterDataHandler(parser, characterData);
  XML_SetUnknownEncodingHandler(parser, unknownEncoding, nullptr);

  bool success = true;
  unsigned chunks = 0;
  for (;;) {
    void* const buffer = XML_GetBuffer(parser, XML_CHUNK_SIZE);
    if (!buffer) {
      LOG_ERR("FB2", "OOM: XML buffer");
      success = false;
      break;
    }
    const int bytesRead = source.read(buffer, XML_CHUNK_SIZE);
    if (bytesRead < 0) {
      LOG_ERR("FB2", "Read failed: %s", filepath.c_str());
      success = false;
      break;
    }
    const bool isFinal = bytesRead == 0 || source.available() <= 0;
    if (XML_ParseBuffer(parser, bytesRead, isFinal) == XML_STATUS_ERROR) {
      // A requested stop (metadata complete) is not a parse error.
      if (!(stopRequested && !failed && XML_GetErrorCode(parser) == XML_ERROR_ABORTED)) {
        if (!failed) {
          LOG_ERR("FB2", "XML error at line %lu: %s", static_cast<unsigned long>(XML_GetCurrentLineNumber(parser)),
                  XML_ErrorString(XML_GetErrorCode(parser)));
        }
        success = false;
      }
      break;
    }
    if (chunks++ == 0 && parsePass != ParsePass::Metadata) {
      stage(parsePass == ParsePass::Scan ? "scan pass" : "render pass");
    }
    if (isFinal) break;
    if (chunks % YIELD_EVERY_CHUNKS == 0) delay(1);
  }

  source.close();
  XML_ParserFree(parser);
  parser = nullptr;
  if (pass == ParsePass::Render) {
    endChapter();
    if (activeImage >= 0) endBinary();
  }
  return success && !failed;
}

void XMLCALL Fb2::startElement(void* userData, const XML_Char* name, const XML_Char** atts) {
  auto* self = static_cast<Fb2*>(userData);
  if (self->stopRequested) return;
  constexpr int MAX_FB2_ELEMENT_DEPTH = 64;
  self->depth++;
  if (self->depth > MAX_FB2_ELEMENT_DEPTH) {
    self->fail("XML element nesting exceeds maximum depth");
    return;
  }
  const char* tag = localName(name);
  switch (self->pass) {
    case ParsePass::Metadata:
      if (isTag(tag, "body")) {
        self->stopParser();
        return;
      }
      self->startDescriptionElement(tag, atts);
      return;
    case ParsePass::Scan:
      self->scanStart(tag, atts);
      return;
    case ParsePass::Render:
      self->renderStart(tag, atts);
      return;
  }
}

void XMLCALL Fb2::endElement(void* userData, const XML_Char* name) {
  auto* self = static_cast<Fb2*>(userData);
  if (self->stopRequested) return;
  const char* tag = localName(name);
  switch (self->pass) {
    case ParsePass::Metadata:
      self->endDescriptionElement(tag);
      break;
    case ParsePass::Scan:
      self->scanEnd(tag);
      break;
    case ParsePass::Render:
      self->renderEnd(tag);
      break;
  }
  self->depth--;
}

void XMLCALL Fb2::characterData(void* userData, const XML_Char* text, int length) {
  auto* self = static_cast<Fb2*>(userData);
  if (length <= 0 || self->stopRequested) return;
  const auto size = static_cast<size_t>(length);

  if (self->bodyDepth == INT_MAX) {
    if (self->pass == ParsePass::Render) {
      if (self->activeImage >= 0) self->feedBase64(text, size);
      return;
    }
    if (self->inBookTitle) appendCapped(self->title, text, size, MAX_METADATA_BYTES);
    if (self->inFirstName) appendCapped(self->authorFirst, text, size, MAX_METADATA_BYTES);
    if (self->inMiddleName) appendCapped(self->authorMiddle, text, size, MAX_METADATA_BYTES);
    if (self->inLastName) appendCapped(self->authorLast, text, size, MAX_METADATA_BYTES);
    if (self->inNickname) appendCapped(self->authorNickname, text, size, MAX_METADATA_BYTES);
    if (self->inLanguage) appendCapped(self->language, text, size, 32);
    return;
  }

  // Body text. Both passes count the same bytes so their chapter splits agree.
  if (!self->isChapterActive()) {
    if (!containsNonWhitespace(text, size) || !self->ensureChapter()) return;
  }
  if (self->pass == ParsePass::Render) {
    self->writeEscaped(text, size);
  } else if (self->tocCapture) {
    appendCapped(self->tocTitle, text, size, MAX_TOC_TITLE_BYTES);
  }
  self->chapterTextBytes += size;
}

int XMLCALL Fb2::unknownEncoding(void*, const XML_Char* name, XML_Encoding* info) {
  if (!Fb2Encoding::isSupported(name)) {
    LOG_ERR("FB2", "Unsupported encoding: %s", name ? name : "?");
    return XML_STATUS_ERROR;
  }
  for (int i = 0; i < 256; ++i) info->map[i] = Fb2Encoding::decodeByte(name, static_cast<uint8_t>(i));
  info->data = nullptr;
  info->convert = nullptr;
  info->release = nullptr;
  return XML_STATUS_OK;
}

// --- <description> -------------------------------------------------------------

void Fb2::startDescriptionElement(const char* tag, const XML_Char** atts) {
  if (isTag(tag, "description")) {
    descriptionDepth = depth;
  } else if (isTag(tag, "title-info")) {
    titleInfoDepth = depth;
  } else if (titleInfoDepth == INT_MAX) {
    return;
  } else if (isTag(tag, "book-title")) {
    inBookTitle = true;
    title.clear();
  } else if (isTag(tag, "author")) {
    authorDepth = depth;
    authorFirst.clear();
    authorMiddle.clear();
    authorLast.clear();
    authorNickname.clear();
  } else if (authorDepth != INT_MAX && isTag(tag, "first-name")) {
    inFirstName = true;
  } else if (authorDepth != INT_MAX && isTag(tag, "middle-name")) {
    inMiddleName = true;
  } else if (authorDepth != INT_MAX && isTag(tag, "last-name")) {
    inLastName = true;
  } else if (authorDepth != INT_MAX && isTag(tag, "nickname")) {
    inNickname = true;
  } else if (isTag(tag, "lang")) {
    inLanguage = true;
    language.clear();
  } else if (isTag(tag, "coverpage")) {
    inCoverpage = true;
  } else if (inCoverpage && isTag(tag, "image") && coverImageId.empty()) {
    const char* href = getAttribute(atts, "href");
    if (href) {
      const char* idStart = href[0] == '#' ? href + 1 : href;
      constexpr size_t MAX_IMAGE_ID_BYTES = 256;
      size_t n = 0;
      while (n < MAX_IMAGE_ID_BYTES && idStart[n] != '\0') ++n;
      coverImageId.assign(idStart, n);
    }
  }
}

void Fb2::endDescriptionElement(const char* tag) {
  if (isTag(tag, "book-title")) {
    inBookTitle = false;
  } else if (isTag(tag, "first-name")) {
    inFirstName = false;
  } else if (isTag(tag, "middle-name")) {
    inMiddleName = false;
  } else if (isTag(tag, "last-name")) {
    inLastName = false;
  } else if (isTag(tag, "nickname")) {
    inNickname = false;
  } else if (isTag(tag, "lang")) {
    inLanguage = false;
  } else if (isTag(tag, "coverpage")) {
    inCoverpage = false;
  } else if (depth == authorDepth && isTag(tag, "author")) {
    finishAuthor();
    authorDepth = INT_MAX;
  } else if (depth == titleInfoDepth && isTag(tag, "title-info")) {
    titleInfoDepth = INT_MAX;
  } else if (depth == descriptionDepth && isTag(tag, "description")) {
    descriptionDepth = INT_MAX;
    if (pass == ParsePass::Metadata) stopParser();
  }
}

void Fb2::finishAuthor() {
  normalizeText(authorFirst);
  normalizeText(authorMiddle);
  normalizeText(authorLast);
  normalizeText(authorNickname);
  std::string fullName;
  for (const auto* part : {&authorFirst, &authorMiddle, &authorLast}) {
    if (part->empty()) continue;
    if (!fullName.empty()) fullName.push_back(' ');
    fullName += *part;
  }
  if (fullName.empty()) fullName = authorNickname;
  if (fullName.empty() || author.size() >= MAX_METADATA_BYTES) return;
  if (!author.empty()) author += ", ";
  author += fullName;
}

void Fb2::normalizeMetadata() {
  normalizeText(title);
  normalizeText(author);
  normalizeText(language);
  if (language.empty()) language = "und";
}

void Fb2::applyTitleFallback() {
  normalizeMetadata();
  if (!title.empty()) return;
  const size_t slash = filepath.find_last_of('/');
  const size_t start = slash == std::string::npos ? 0 : slash + 1;
  const size_t dot = filepath.find_last_of('.');
  title = filepath.substr(start, dot == std::string::npos || dot <= start ? std::string::npos : dot - start);
}

// --- Chapter state machine (shared by scan and render) -----------------------

bool Fb2::isChapterActive() const { return pass == ParsePass::Render ? chapterOut.isOpen : currentChapter >= 0; }

bool Fb2::ensureChapter() {
  if (isChapterActive()) return true;
  chapterTextBytes = 0;
  if (pass != ParsePass::Render) {
    currentChapter = chapterCount++;
    return true;
  }
  if (nextRenderChapter >= chapterCount) {
    fail("render found more chapters than the scan");
    return false;
  }
  currentChapter = nextRenderChapter++;
  char relative[40];
  snprintf(relative, sizeof(relative), "/OEBPS/text/chapter_%d.xhtml", currentChapter);
  if (!chapterOut.begin(packagePath + relative, work, OUT_BUFFER_BYTES)) {
    fail("could not create a chapter file");
    return false;
  }
  chapterOut.write(
      "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
      "<html xmlns=\"http://www.w3.org/1999/xhtml\"><head><meta charset=\"UTF-8\"/>"
      "<link rel=\"stylesheet\" type=\"text/css\" href=\"../style.css\"/><title>");
  writeEscaped(title.data(), title.size());
  chapterOut.write("</title></head><body>\n");
  return true;
}

bool Fb2::startChapter() {
  endChapter();
  return ensureChapter();
}

void Fb2::endChapter() {
  if (pass != ParsePass::Render) {
    currentChapter = -1;
    return;
  }
  if (!chapterOut.isOpen) return;
  chapterOut.write("\n</body></html>\n");
  if (!chapterOut.finish()) fail("could not write a chapter file");
  currentChapter = -1;
}

void Fb2::beginBody() {
  endChapter();
  bodyDepth = depth;
  bodyCount++;
  // FB2 keeps notes and comments in bodies after the main one. Each note is a
  // tiny <section>, so they share size-bounded chapters instead of producing
  // hundreds of spine items.
  notesBody = bodyCount > 1;
  sections.clear();
}

void Fb2::endBody() {
  endChapter();
  bodyDepth = INT_MAX;
  notesBody = false;
  sections.clear();
}

// Called for every element start inside a body, before the element's own
// handling. Opens, splits or continues chapters identically in both passes.
bool Fb2::enterBodyElement(const char* tag) {
  const bool topLevel = depth == bodyDepth + 1;
  if (isTag(tag, "section")) {
    if (!topLevel) return ensureChapter();
    if (!notesBody || (isChapterActive() && chapterTextBytes >= MAX_CHAPTER_TEXT_BYTES)) return startChapter();
    return ensureChapter();
  }
  const bool inTopSection = sections.size() == 1 && sections.back().depth == bodyDepth + 1;
  const bool directParagraph =
      isTag(tag, "p") && ((inTopSection && depth == bodyDepth + 2) || (sections.empty() && topLevel));
  if (directParagraph && isChapterActive() && chapterTextBytes >= MAX_CHAPTER_TEXT_BYTES) {
    if (pass == ParsePass::Render && inTopSection) writeLiteral("</section>");
    if (!startChapter()) return false;
    if (pass == ParsePass::Render && inTopSection) writeLiteral("<section class=\"continuation\">");
    return true;
  }
  return ensureChapter();
}

void Fb2::leaveSection() {
  const bool topLevel = sections.back().depth == bodyDepth + 1;
  sections.pop_back();
  if (topLevel && !notesBody) endChapter();
}

bool Fb2::isSectionTitle() const { return !sections.empty() && sections.back().depth == depth - 1; }

bool Fb2::isBodyTitle() const { return sections.empty() && depth == bodyDepth + 1; }

// --- Scan pass ------------------------------------------------------------------

void Fb2::scanStart(const char* tag, const XML_Char** atts) {
  if (bodyDepth == INT_MAX) {
    if (isTag(tag, "binary")) {
      binaryDepth = depth;
      const char* id = getAttribute(atts, "id");
      const int type = classifyImage(getAttribute(atts, "content-type"));
      constexpr size_t MAX_FB2_IMAGES = 512;
      constexpr size_t MAX_IMAGE_ID_BYTES = 256;
      if (id && id[0] && type >= 0 && images.size() < MAX_FB2_IMAGES && findImage(id) < 0) {
        size_t n = 0;
        while (n < MAX_IMAGE_ID_BYTES && id[n] != '\0') ++n;
        ImageInfo image;
        image.id.assign(id, n);
        image.type = static_cast<uint8_t>(type);
        images.push_back(std::move(image));
      }
    } else if (isTag(tag, "body")) {
      beginBody();
    } else if (binaryDepth == INT_MAX) {
      startDescriptionElement(tag, atts);
    }
    return;
  }

  const char* id = getAttribute(atts, "id");
  if (!enterBodyElement(tag)) return;
  if (isTag(tag, "section")) {
    sectionSerial++;
    sections.push_back({depth, id && id[0] ? hashId(id) : automaticAnchor("section", sectionSerial)});
  }
  if (id && id[0]) recordAnchor(id);

  if (isTag(tag, "title")) {
    titleSerial++;
    titleElementDepth = depth;
    tocTitle.clear();
    const bool sectionTitle = isSectionTitle();
    const bool bodyTitle = isBodyTitle();
    // Note numbers ("1", "2", ...) would flood the TOC; a notes body title stays.
    tocCapture = bodyTitle || (sectionTitle && !notesBody);
    if (tocCapture) {
      tocLevel = static_cast<uint8_t>(std::clamp(static_cast<int>(sections.size()), 1, 255));
      tocChapter = static_cast<uint16_t>(currentChapter);
      tocAnchor = sectionTitle ? sections.back().anchor : automaticAnchor("title", titleSerial);
    }
  } else if (isTag(tag, "p") && tocCapture && !tocTitle.empty()) {
    tocTitle.push_back(' ');  // "<p>Chapter 1</p><p>Name</p>" -> "Chapter 1 Name"
  }
}

void Fb2::scanEnd(const char* tag) {
  if (bodyDepth == INT_MAX) {
    if (depth == binaryDepth && isTag(tag, "binary")) {
      binaryDepth = INT_MAX;
    } else if (binaryDepth == INT_MAX) {
      endDescriptionElement(tag);
    }
    return;
  }
  if (depth == titleElementDepth && isTag(tag, "title")) {
    if (tocCapture) writeTocEntry();
    titleElementDepth = INT_MAX;
    tocCapture = false;
    tocTitle.clear();
  } else if (isTag(tag, "section") && !sections.empty() && sections.back().depth == depth) {
    leaveSection();
  } else if (depth == bodyDepth && isTag(tag, "body")) {
    endBody();
  }
}

void Fb2::recordAnchor(const char* id) {
  uint8_t record[ANCHOR_RECORD_BYTES];
  putLe(record, hashId(id), 8);
  putLe(record + 8, static_cast<uint16_t>(std::max(currentChapter, 0)), 2);
  recordOut.write(record, sizeof(record));
  anchorCount++;
}

bool Fb2::loadAnchorTable() {
  anchorTable = nullptr;
  if (anchorCount == 0) return true;
  const size_t tableBytes = anchorCount * sizeof(AnchorEntry);
  if (workIsScratch && workLen >= WORK_HEADER_BYTES + tableBytes) {
    // WORK_HEADER_BYTES is a multiple of 4 and the lent framebuffer is a heap
    // allocation, so the table is suitably aligned.
    anchorTable = reinterpret_cast<AnchorEntry*>(work + WORK_HEADER_BYTES);
  } else if (anchorCount <= MAX_HEAP_ANCHORS) {
    anchorHeap = makeUniqueNoThrow<AnchorEntry[]>(anchorCount);
    anchorTable = anchorHeap.get();
  }
  if (!anchorTable) {
    LOG_INF("FB2", "%u link targets exceed the RAM table; resolving links from SD", static_cast<unsigned>(anchorCount));
    return true;
  }

  HalFile records;
  if (!Storage.openFileForRead("FB2", cachePath + ANCHOR_RECORDS_FILE, records)) {
    LOG_ERR("FB2", "Could not reopen link targets");
    return false;
  }
  // The output buffer is idle between passes; read whole records through it.
  constexpr size_t CHUNK = (OUT_BUFFER_BYTES / ANCHOR_RECORD_BYTES) * ANCHOR_RECORD_BYTES;
  size_t loaded = 0;
  while (loaded < anchorCount) {
    const size_t want = std::min(CHUNK, (anchorCount - loaded) * ANCHOR_RECORD_BYTES);
    if (records.read(work, want) != static_cast<int>(want)) break;
    for (size_t offset = 0; offset < want; offset += ANCHOR_RECORD_BYTES, ++loaded) {
      const uint64_t hash = getLe(work + offset, 8);
      anchorTable[loaded] = {static_cast<uint32_t>(hash >> 32), static_cast<uint32_t>(hash),
                             static_cast<uint16_t>(getLe(work + offset + 8, 2)), 0};
    }
  }
  records.close();
  if (loaded != anchorCount) {
    LOG_ERR("FB2", "Link target file is short (%u of %u)", static_cast<unsigned>(loaded),
            static_cast<unsigned>(anchorCount));
    return false;
  }
  compact::sort(anchorTable, anchorTable + anchorCount, [](const AnchorEntry& a, const AnchorEntry& b) {
    return a.hashHi != b.hashHi ? a.hashHi < b.hashHi : a.hashLo < b.hashLo;
  });
  return true;
}

bool Fb2::findAnchorChapter(const uint64_t hash, uint16_t& chapter) const {
  if (anchorCount == 0) return false;
  const auto hi = static_cast<uint32_t>(hash >> 32);
  const auto lo = static_cast<uint32_t>(hash);
  if (anchorTable) {
    const AnchorEntry* begin = anchorTable;
    const AnchorEntry* end = begin + anchorCount;
    const AnchorEntry* it = std::lower_bound(begin, end, hash, [](const AnchorEntry& entry, uint64_t wanted) {
      const uint64_t value = (static_cast<uint64_t>(entry.hashHi) << 32) | entry.hashLo;
      return value < wanted;
    });
    if (it == end || it->hashHi != hi || it->hashLo != lo) return false;
    chapter = it->chapter;
    return true;
  }

  // Bounded-RAM fallback: scan the records file through the idle record buffer.
  HalFile records;
  if (!Storage.openFileForRead("FB2", cachePath + ANCHOR_RECORDS_FILE, records)) return false;
  uint8_t* const buffer = work + OUT_BUFFER_BYTES;
  constexpr size_t CHUNK = (RECORD_BUFFER_BYTES / ANCHOR_RECORD_BYTES) * ANCHOR_RECORD_BYTES;
  bool found = false;
  for (;;) {
    const int bytesRead = records.read(buffer, CHUNK);
    if (bytesRead < static_cast<int>(ANCHOR_RECORD_BYTES)) break;
    for (size_t offset = 0; offset + ANCHOR_RECORD_BYTES <= static_cast<size_t>(bytesRead);
         offset += ANCHOR_RECORD_BYTES) {
      if (getLe(buffer + offset, 8) == hash) {
        chapter = static_cast<uint16_t>(getLe(buffer + offset + 8, 2));
        found = true;
        break;
      }
    }
    if (found) break;
  }
  records.close();
  return found;
}

// --- NCX (written during the scan pass through chapterOut) ---------------------

void Fb2::ensureNcxHeader() {
  if (ncxHeaderWritten) return;
  ncxHeaderWritten = true;
  // <description> precedes the bodies, so the title is complete here.
  applyTitleFallback();
  chapterOut.write(
      "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
      "<ncx xmlns=\"http://www.daisy.org/z3986/2005/ncx/\" version=\"2005-1\">"
      "<head><meta name=\"dtb:uid\" content=\"fb2\"/></head><docTitle><text>");
  writeEscapedTo(chapterOut, title.data(), title.size());
  chapterOut.write("</text></docTitle><navMap>\n");
}

void Fb2::writeTocEntry() {
  normalizeText(tocTitle);
  if (tocTitle.empty()) return;
  ensureNcxHeader();
  const int targetDepth = std::min(std::max(1, static_cast<int>(tocLevel)), ncxOpenDepth + 1);
  while (ncxOpenDepth >= targetDepth) {
    chapterOut.write("</navPoint>\n");
    --ncxOpenDepth;
  }
  char buffer[96];
  snprintf(buffer, sizeof(buffer), "<navPoint id=\"nav-%d\" playOrder=\"%d\"><navLabel><text>", ncxPlayOrder,
           ncxPlayOrder);
  chapterOut.write(buffer);
  writeEscapedTo(chapterOut, tocTitle.data(), tocTitle.size());
  char anchor[21];
  formatAnchor(tocAnchor, anchor);
  snprintf(buffer, sizeof(buffer), "</text></navLabel><content src=\"text/chapter_%u.xhtml#%s\"/>\n",
           static_cast<unsigned>(tocChapter), anchor);
  chapterOut.write(buffer);
  ncxOpenDepth = targetDepth;
  ++ncxPlayOrder;
}

bool Fb2::finishNcx() {
  ensureNcxHeader();
  if (ncxPlayOrder == 1) {
    // No titled sections: one entry per chapter so the chapter list still works.
    // Labels are numbers, not words, because book data carries no UI language.
    for (int chapter = 0; chapter < chapterCount; ++chapter) {
      char buffer[128];
      snprintf(buffer, sizeof(buffer), "<navPoint id=\"nav-%d\" playOrder=\"%d\"><navLabel><text>", chapter + 1,
               chapter + 1);
      chapterOut.write(buffer);
      if (chapter == 0) {
        writeEscapedTo(chapterOut, title.data(), title.size());
      } else {
        snprintf(buffer, sizeof(buffer), "%d", chapter + 1);
        chapterOut.write(buffer);
      }
      snprintf(buffer, sizeof(buffer), "</text></navLabel><content src=\"text/chapter_%d.xhtml\"/></navPoint>\n",
               chapter);
      chapterOut.write(buffer);
    }
  } else {
    while (ncxOpenDepth-- > 0) chapterOut.write("</navPoint>\n");
  }
  chapterOut.write("</navMap></ncx>\n");
  return chapterOut.finish();
}

// --- Render pass ----------------------------------------------------------------

void Fb2::writeEscaped(const char* text, const size_t length, const bool attribute) {
  writeEscapedTo(chapterOut, text, length, attribute);
}

void Fb2::writeLiteral(const char* value) { chapterOut.write(value); }

void Fb2::writeAnchorAttribute(const uint64_t anchor) {
  char value[21];
  formatAnchor(anchor, value);
  writeLiteral(" id=\"");
  writeLiteral(value);
  writeLiteral("\"");
}

void Fb2::writeElementId(const XML_Char** atts) {
  const char* id = getAttribute(atts, "id");
  if (id && id[0]) writeAnchorAttribute(hashId(id));
}

void Fb2::writeOpenTag(const char* tag, const char* cssClass, const XML_Char** atts) {
  writeLiteral("<");
  writeLiteral(tag);
  if (cssClass) {
    writeLiteral(" class=\"");
    writeLiteral(cssClass);
    writeLiteral("\"");
  }
  writeElementId(atts);
  writeLiteral(">");
}

void Fb2::writeChapterHref(const int chapter) {
  char value[32];
  snprintf(value, sizeof(value), "chapter_%d.xhtml", chapter);
  writeLiteral(value);
}

void Fb2::writeImageHref(const size_t index) {
  char value[40];
  snprintf(value, sizeof(value), "../images/image_%u.%s", static_cast<unsigned>(index),
           imageExtension(images[index].type));
  writeLiteral(value);
}

void Fb2::renderStart(const char* tag, const XML_Char** atts) {
  if (bodyDepth == INT_MAX) {
    if (isTag(tag, "binary")) {
      beginBinary(atts);
    } else if (isTag(tag, "body")) {
      beginBody();
    }
    return;
  }

  if (!enterBodyElement(tag)) return;

  if (isTag(tag, "section")) {
    sectionSerial++;
    const char* id = getAttribute(atts, "id");
    const uint64_t anchor = id && id[0] ? hashId(id) : automaticAnchor("section", sectionSerial);
    sections.push_back({depth, anchor});
    writeLiteral("<section");
    writeAnchorAttribute(anchor);
    writeLiteral(">");
  } else if (isTag(tag, "title")) {
    titleSerial++;
    titleElementDepth = depth;
    titleParagraphCount = 0;
    const bool sectionTitle = isSectionTitle();
    const bool bodyTitle = isBodyTitle();
    titleHeading = 0;
    if (bodyTitle || (sectionTitle && !notesBody)) {
      titleHeading = static_cast<uint8_t>(std::clamp(static_cast<int>(sections.size()), 1, MAX_HEADING_LEVEL));
      const char open[4] = {'<', 'h', static_cast<char>('0' + titleHeading), '\0'};
      writeLiteral(open);
      if (bodyTitle) writeAnchorAttribute(automaticAnchor("title", titleSerial));
      writeLiteral(">");
    } else {
      writeLiteral("<p class=\"title\">");
    }
  } else if (isTag(tag, "p")) {
    if (titleElementDepth != INT_MAX) {
      if (titleParagraphCount++ > 0) writeLiteral("<br/>");
    } else {
      writeOpenTag("p", nullptr, atts);
    }
  } else if (isTag(tag, "subtitle")) {
    writeOpenTag("p", "subtitle", atts);
  } else if (isTag(tag, "emphasis")) {
    writeLiteral("<em>");
  } else if (isTag(tag, "strong")) {
    writeLiteral("<strong>");
  } else if (isTag(tag, "strikethrough")) {
    writeLiteral("<span class=\"strike\">");
  } else if (isTag(tag, "code")) {
    writeLiteral("<span class=\"code\">");
  } else if (isTag(tag, "sup")) {
    writeLiteral("<sup>");
  } else if (isTag(tag, "sub")) {
    writeLiteral("<sub>");
  } else if (isTag(tag, "poem") || isTag(tag, "stanza") || isTag(tag, "annotation")) {
    writeOpenTag("div", tag, atts);
  } else if (isTag(tag, "cite") || isTag(tag, "epigraph")) {
    writeOpenTag("blockquote", tag, atts);
  } else if (isTag(tag, "v") || isTag(tag, "text-author") || isTag(tag, "date")) {
    writeOpenTag("p", tag, atts);
  } else if (isTag(tag, "empty-line")) {
    writeLiteral("<p class=\"empty-line\">&#160;</p>");
  } else if (isTag(tag, "image")) {
    const char* href = getAttribute(atts, "href");
    const int index = href ? findImage(href[0] == '#' ? href + 1 : href) : -1;
    if (index >= 0) {
      writeLiteral("<img src=\"");
      writeImageHref(static_cast<size_t>(index));
      writeLiteral("\" alt=\"\"/>");
    }
  } else if (isTag(tag, "a")) {
    writeLiteral("<a");
    writeElementId(atts);
    const char* href = getAttribute(atts, "href");
    if (href && href[0]) {
      writeLiteral(" href=\"");
      if (href[0] == '#') {
        const uint64_t target = hashId(href + 1);
        uint16_t targetChapter = 0;
        if (findAnchorChapter(target, targetChapter) && targetChapter != currentChapter) {
          writeChapterHref(targetChapter);
        }
        char anchor[21];
        formatAnchor(target, anchor);
        writeLiteral("#");
        writeLiteral(anchor);
      } else {
        writeEscaped(href, strlen(href), true);
      }
      writeLiteral("\"");
    }
    writeLiteral(">");
  } else if (isTag(tag, "table") || isTag(tag, "tr") || isTag(tag, "td") || isTag(tag, "th")) {
    writeOpenTag(tag, nullptr, atts);
  }
}

void Fb2::renderEnd(const char* tag) {
  if (bodyDepth == INT_MAX) {
    if (depth == binaryDepth && isTag(tag, "binary")) endBinary();
    return;
  }

  if (depth == titleElementDepth && isTag(tag, "title")) {
    if (titleHeading > 0) {
      const char close[6] = {'<', '/', 'h', static_cast<char>('0' + titleHeading), '>', '\0'};
      writeLiteral(close);
    } else {
      writeLiteral("</p>");
    }
    titleElementDepth = INT_MAX;
  } else if (isTag(tag, "p")) {
    if (titleElementDepth == INT_MAX) writeLiteral("</p>");
  } else if (isTag(tag, "subtitle") || isTag(tag, "v") || isTag(tag, "text-author") || isTag(tag, "date")) {
    writeLiteral("</p>");
  } else if (isTag(tag, "emphasis")) {
    writeLiteral("</em>");
  } else if (isTag(tag, "strong")) {
    writeLiteral("</strong>");
  } else if (isTag(tag, "strikethrough") || isTag(tag, "code")) {
    writeLiteral("</span>");
  } else if (isTag(tag, "sup")) {
    writeLiteral("</sup>");
  } else if (isTag(tag, "sub")) {
    writeLiteral("</sub>");
  } else if (isTag(tag, "poem") || isTag(tag, "stanza") || isTag(tag, "annotation")) {
    writeLiteral("</div>");
  } else if (isTag(tag, "cite") || isTag(tag, "epigraph")) {
    writeLiteral("</blockquote>");
  } else if (isTag(tag, "a")) {
    writeLiteral("</a>");
  } else if (isTag(tag, "table") || isTag(tag, "tr") || isTag(tag, "td") || isTag(tag, "th")) {
    writeLiteral("</");
    writeLiteral(tag);
    writeLiteral(">");
  } else if (isTag(tag, "section") && !sections.empty() && sections.back().depth == depth) {
    writeLiteral("</section>");
    leaveSection();
  } else if (depth == bodyDepth && isTag(tag, "body")) {
    endBody();
  }
}

// --- Images ---------------------------------------------------------------------

int Fb2::findImage(const char* id) const {
  if (!id || !id[0]) return -1;
  const auto it = std::find_if(images.begin(), images.end(), [id](const ImageInfo& image) { return image.id == id; });
  return it == images.end() ? -1 : static_cast<int>(it - images.begin());
}

void Fb2::beginBinary(const XML_Char** atts) {
  binaryDepth = depth;
  base64Count = 0;
  binaryWriteOk = true;
  activeImage = -1;
  // Binaries live after the bodies; one inside a chapter would share its buffer.
  if (chapterOut.isOpen) return;
  const int index = findImage(getAttribute(atts, "id"));
  if (index < 0 || images[index].written) return;
  char relative[48];
  snprintf(relative, sizeof(relative), "/OEBPS/images/image_%d.%s", index, imageExtension(images[index].type));
  if (!binaryOut.begin(packagePath + relative, work, OUT_BUFFER_BYTES)) return;  // the image is skipped, not fatal
  activeImage = index;
}

void Fb2::feedBase64(const char* text, const size_t length) {
  if (activeImage < 0 || !binaryWriteOk) return;
  for (size_t i = 0; i < length; ++i) {
    const auto c = static_cast<unsigned char>(text[i]);
    if (std::isspace(c)) continue;
    const int value = base64Value(c);
    if (value < 0) {
      binaryWriteOk = false;
      return;
    }
    base64Quartet[base64Count++] = static_cast<uint8_t>(value);
    if (base64Count != 4) continue;
    base64Count = 0;
    if (base64Quartet[0] >= 64 || base64Quartet[1] >= 64) {
      binaryWriteOk = false;
      return;
    }
    uint8_t decoded[3];
    size_t decodedCount = 1;
    decoded[0] = static_cast<uint8_t>((base64Quartet[0] << 2) | (base64Quartet[1] >> 4));
    if (base64Quartet[2] < 64) {
      decoded[1] = static_cast<uint8_t>((base64Quartet[1] << 4) | (base64Quartet[2] >> 2));
      decodedCount = 2;
      if (base64Quartet[3] < 64) {
        decoded[2] = static_cast<uint8_t>((base64Quartet[2] << 6) | base64Quartet[3]);
        decodedCount = 3;
      }
    }
    binaryOut.write(decoded, decodedCount);
  }
}

void Fb2::endBinary() {
  if (activeImage >= 0) {
    // Some encoders drop the '=' padding: decode a 2- or 3-symbol tail.
    if (binaryWriteOk && (base64Count == 2 || base64Count == 3)) {
      for (uint8_t i = base64Count; i < 4; ++i) base64Quartet[i] = 64;
      base64Count = 3;
      feedBase64("=", 1);
    }
    if (base64Count != 0) binaryWriteOk = false;
    const bool closed = binaryOut.finish();
    if (binaryWriteOk && closed) {
      images[activeImage].written = true;
    } else {
      char relative[48];
      snprintf(relative, sizeof(relative), "/OEBPS/images/image_%d.%s", activeImage,
               imageExtension(images[activeImage].type));
      Storage.remove((packagePath + relative).c_str());
      LOG_ERR("FB2", "Skipped undecodable image %s", images[activeImage].id.c_str());
    }
  }
  base64Count = 0;
  binaryDepth = INT_MAX;
  activeImage = -1;
}

// --- Package files ------------------------------------------------------------

bool Fb2::writeContainerFile() const {
  return writeStaticFile(packagePath + "/META-INF/container.xml",
                         "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
                         "<container version=\"1.0\" xmlns=\"urn:oasis:names:tc:opendocument:xmlns:container\">"
                         "<rootfiles><rootfile full-path=\"OEBPS/content.opf\" "
                         "media-type=\"application/oebps-package+xml\"/></rootfiles></container>\n");
}

bool Fb2::writeStyleFile() const {
  return writeStaticFile(packagePath + "/OEBPS/style.css",
                         "body { text-align: justify; }\n"
                         "h1, h2, h3, h4, h5, h6 { text-align: center; font-weight: bold; margin: 1em 0 0.7em 0; }\n"
                         ".title { font-weight: bold; margin: 0.7em 0 0.3em 0; }\n"
                         ".subtitle { text-align: center; font-style: italic; margin: 0.7em 0; }\n"
                         ".epigraph, .cite { margin: 0.7em 1.5em; font-style: italic; }\n"
                         ".poem { margin: 0.7em 1em; }\n"
                         ".v { text-indent: 0; text-align: left; margin: 0; }\n"
                         ".text-author { text-align: right; font-style: italic; text-indent: 0; }\n"
                         ".empty-line { margin: 0.6em 0; text-indent: 0; }\n"
                         ".annotation { font-style: italic; }\n"
                         ".strike { text-decoration: line-through; }\n"
                         ".code { font-family: monospace; }\n"
                         "img { display: block; margin: 0.5em auto; max-width: 100%; }\n");
}

bool Fb2::writeOpfFile() {
  Output& opf = chapterOut;
  if (!opf.begin(packagePath + "/OEBPS/content.opf", work, OUT_BUFFER_BYTES)) return false;
  opf.write(
      "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
      "<package xmlns=\"http://www.idpf.org/2007/opf\" version=\"2.0\" unique-identifier=\"bookid\">"
      "<metadata xmlns:dc=\"http://purl.org/dc/elements/1.1/\"><dc:title>");
  writeEscapedTo(opf, title.data(), title.size());
  opf.write("</dc:title>");
  if (!author.empty()) {
    opf.write("<dc:creator>");
    writeEscapedTo(opf, author.data(), author.size());
    opf.write("</dc:creator>");
  }
  opf.write("<dc:language>");
  writeEscapedTo(opf, language.data(), language.size());
  // Content-derived, so the identifier survives a rename or move.
  char buffer[112];
  snprintf(buffer, sizeof(buffer), "</dc:language><dc:identifier id=\"bookid\">fb2-%08lx%08lx</dc:identifier>",
           static_cast<unsigned long>(sourceFingerprint >> 32),
           static_cast<unsigned long>(sourceFingerprint & 0xFFFFFFFFu));
  opf.write(buffer);

  const int cover = findImage(coverImageId.c_str());
  const bool hasCover = cover >= 0 && images[cover].written;
  if (hasCover) opf.write("<meta name=\"cover\" content=\"cover-image\"/>");
  opf.write(
      "</metadata><manifest>"
      "<item id=\"ncx\" href=\"toc.ncx\" media-type=\"application/x-dtbncx+xml\"/>"
      "<item id=\"style\" href=\"style.css\" media-type=\"text/css\"/>");
  for (int i = 0; i < chapterCount; ++i) {
    snprintf(buffer, sizeof(buffer),
             "<item id=\"c%d\" href=\"text/chapter_%d.xhtml\" media-type=\"application/xhtml+xml\"/>", i, i);
    opf.write(buffer);
  }
  for (size_t i = 0; i < images.size(); ++i) {
    if (!images[i].written) continue;
    if (hasCover && static_cast<int>(i) == cover) {
      opf.write("<item id=\"cover-image\"");
    } else {
      snprintf(buffer, sizeof(buffer), "<item id=\"img%u\"", static_cast<unsigned>(i));
      opf.write(buffer);
    }
    snprintf(buffer, sizeof(buffer), " href=\"images/image_%u.%s\" media-type=\"%s\"/>", static_cast<unsigned>(i),
             imageExtension(images[i].type), imageMediaType(images[i].type));
    opf.write(buffer);
  }
  opf.write("</manifest><spine toc=\"ncx\">");
  for (int i = 0; i < chapterCount; ++i) {
    snprintf(buffer, sizeof(buffer), "<itemref idref=\"c%d\"/>", i);
    opf.write(buffer);
  }
  opf.write("</spine></package>\n");
  if (!opf.finish()) {
    LOG_ERR("FB2", "Could not write content.opf");
    return false;
  }
  return true;
}
