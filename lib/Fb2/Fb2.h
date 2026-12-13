// Adapted from InkPointX lib/Fb2/Fb2.h
// (https://github.com/yokki-vans/InkPointX, branch dev) under the MIT License.
// See licenses/borrowed-code.txt.
#pragma once

#include <HalStorage.h>
#include <expat.h>

#include <climits>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

// Streaming FB2 -> unpacked EPUB package converter.
//
// The package is written to <cachePath>/package and lib/Epub then reads it like
// any EPUB, so FB2 books share layout, SD fonts, images, TOC, footnotes,
// bookmarks, progress and dictionary lookups with EPUB. Nothing is held in RAM
// beyond the parser state: the source is streamed through Expat twice.
//   1. Scan pass: metadata, chapter boundaries, link targets (ids), image ids,
//      and the NCX table of contents (written as it goes).
//   2. Render pass: XHTML chapters, with links resolved across chapters, and
//      base64 <binary> images decoded straight into image files.
// Working buffers come from the lent framebuffer (buildscratch) when a reader
// is indexing, otherwise from a small heap block (see acquireWorkArea()).
class Fb2 {
 public:
  // Conversion milestones, so the caller can log heap use (lib code stays
  // free of ESP.* calls and runs in host tests).
  using StageHook = void (*)(const char* stage);

  Fb2(std::string sourcePath, std::string cachePath);
  ~Fb2();

  Fb2(const Fb2&) = delete;
  Fb2& operator=(const Fb2&) = delete;

  static std::string packagePathFor(const std::string& cachePath);

  // True when <cachePath>/package was built by this converter version from the
  // current bytes of the source (size + 3 x 1 KB fingerprint). Reads ~3 KB.
  static bool isPackageCurrent(const std::string& sourcePath, const std::string& cachePath);

  // Book title and author from <description>, stopping at the first <body>, so
  // a library scan never parses the text or images. Encoded like the book.
  static bool readMetadata(const std::string& sourcePath, std::string& title, std::string& author);

  // (Re)builds the package. cachePath is wiped first: a changed book invalidates
  // every derived cache (layout, progress, thumbnails). On failure cachePath is
  // removed so a half-written package is never used.
  bool buildPackage();

  void setStageHook(StageHook hook) { stageHook = hook; }

  [[nodiscard]] const std::string& getPackagePath() const { return packagePath; }
  [[nodiscard]] const std::string& getTitle() const { return title; }
  [[nodiscard]] const std::string& getAuthor() const { return author; }
  [[nodiscard]] const std::string& getLanguage() const { return language; }
  [[nodiscard]] int getChapterCount() const { return chapterCount; }
  [[nodiscard]] size_t getImageCount() const { return images.size(); }
  [[nodiscard]] size_t getAnchorCount() const { return anchorCount; }
  // True when the build used the lent framebuffer instead of the heap.
  [[nodiscard]] bool usedBuildScratch() const { return workIsScratch; }

 private:
  enum class ParsePass : uint8_t { Metadata, Scan, Render };

  struct ImageInfo {
    std::string id;
    uint8_t type = 0;  // 0 jpeg, 1 png, 2 gif
    bool written = false;
  };

  // Sorted in RAM for binary search while rendering links. 12 bytes, 4-aligned.
  struct AnchorEntry {
    uint32_t hashHi;
    uint32_t hashLo;
    uint16_t chapter;
    uint16_t reserved;
  };

  // Sequential writer over a borrowed buffer, so the many tiny element writes
  // reach the SD card as buffer-sized transfers.
  struct Output {
    HalFile file;
    uint8_t* buf = nullptr;
    size_t cap = 0;
    size_t fill = 0;
    bool isOpen = false;
    bool ok = true;

    bool begin(const std::string& path, uint8_t* buffer, size_t capacity);
    void write(const void* data, size_t length);
    void write(const char* text);
    bool finish();
  };

  std::string filepath;
  std::string cachePath;
  std::string packagePath;
  std::string title;
  std::string author;
  std::string language = "und";
  std::string coverImageId;
  uint64_t sourceSize = 0;
  uint64_t sourceFingerprint = 0;
  StageHook stageHook = nullptr;

  XML_Parser parser = nullptr;
  ParsePass pass = ParsePass::Scan;
  bool stopRequested = false;
  bool failed = false;

  // Working memory: [output buffer | anchor record buffer | anchor table].
  uint8_t* work = nullptr;
  size_t workLen = 0;
  bool workIsScratch = false;
  std::unique_ptr<uint8_t[]> workHeap;
  std::unique_ptr<AnchorEntry[]> anchorHeap;
  AnchorEntry* anchorTable = nullptr;
  size_t anchorCount = 0;

  Output chapterOut;  // render: chapter XHTML; scan: toc.ncx
  Output recordOut;   // scan: anchor records
  Output binaryOut;   // render: decoded image (shares the chapter buffer; never open together)

  int depth = 0;
  int titleInfoDepth = INT_MAX;
  int authorDepth = INT_MAX;
  int descriptionDepth = INT_MAX;
  int bodyDepth = INT_MAX;
  int bodyCount = 0;
  bool notesBody = false;
  int titleElementDepth = INT_MAX;
  uint8_t titleHeading = 0;  // h1..h6 for section/body titles, 0 for poem/stanza/note titles
  int binaryDepth = INT_MAX;
  int sectionSerial = 0;
  int titleSerial = 0;
  int currentChapter = -1;
  int chapterCount = 0;
  int nextRenderChapter = 0;
  size_t chapterTextBytes = 0;
  int titleParagraphCount = 0;
  bool inBookTitle = false;
  bool inFirstName = false;
  bool inMiddleName = false;
  bool inLastName = false;
  bool inNickname = false;
  bool inLanguage = false;
  bool inCoverpage = false;
  bool binaryWriteOk = true;
  int activeImage = -1;
  uint8_t base64Quartet[4] = {};
  uint8_t base64Count = 0;

  std::string authorFirst;
  std::string authorMiddle;
  std::string authorLast;
  std::string authorNickname;
  std::string tocTitle;
  uint8_t tocLevel = 1;
  uint16_t tocChapter = 0;
  uint64_t tocAnchor = 0;
  bool tocCapture = false;
  bool ncxHeaderWritten = false;
  int ncxOpenDepth = 0;
  int ncxPlayOrder = 1;
  struct SectionFrame {
    int depth;
    uint64_t anchor;
  };
  std::vector<SectionFrame> sections;
  std::vector<ImageInfo> images;

  static void XMLCALL startElement(void* userData, const XML_Char* name, const XML_Char** atts);
  static void XMLCALL endElement(void* userData, const XML_Char* name);
  static void XMLCALL characterData(void* userData, const XML_Char* text, int length);
  static int XMLCALL unknownEncoding(void* userData, const XML_Char* name, XML_Encoding* info);

  void stage(const char* name) const {
    if (stageHook) stageHook(name);
  }
  bool acquireWorkArea();
  void releaseWorkArea();
  bool parseSource(ParsePass parsePass);
  void resetParserState(ParsePass parsePass);
  void stopParser();

  void startDescriptionElement(const char* tag, const XML_Char** atts);
  void endDescriptionElement(const char* tag);
  void scanStart(const char* tag, const XML_Char** atts);
  void scanEnd(const char* tag);
  void renderStart(const char* tag, const XML_Char** atts);
  void renderEnd(const char* tag);

  // Chapter boundaries: one state machine for both passes so their numbering
  // can never diverge.
  void beginBody();
  bool enterBodyElement(const char* tag);
  void leaveSection();
  void endBody();
  bool ensureChapter();
  bool startChapter();
  void endChapter();
  bool isChapterActive() const;
  void fail(const char* reason);

  void finishAuthor();
  void normalizeMetadata();
  void applyTitleFallback();
  // Classifies a <title> starting at the current depth.
  bool isSectionTitle() const;
  bool isBodyTitle() const;

  static void writeEscapedTo(Output& out, const char* text, size_t length, bool attribute = false);
  void writeEscaped(const char* text, size_t length, bool attribute = false);
  void writeLiteral(const char* value);
  void writeAnchorAttribute(uint64_t anchor);
  void writeElementId(const XML_Char** atts);
  void writeOpenTag(const char* tag, const char* cssClass, const XML_Char** atts);
  void writeChapterHref(int chapter);
  void writeImageHref(size_t index);

  void recordAnchor(const char* id);
  bool loadAnchorTable();
  bool findAnchorChapter(uint64_t hash, uint16_t& chapter) const;

  void ensureNcxHeader();
  void writeTocEntry();
  bool finishNcx();
  bool writeContainerFile() const;
  bool writeStyleFile() const;
  bool writeOpfFile();
  bool writeStateFile() const;

  void beginBinary(const XML_Char** atts);
  void feedBase64(const char* text, size_t length);
  void endBinary();
  int findImage(const char* id) const;
};
