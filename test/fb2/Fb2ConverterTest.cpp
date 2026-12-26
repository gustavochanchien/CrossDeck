// FB2 -> unpacked EPUB package conversion. The first five tests are adapted
// from InkPointX test/fb2_encoding/Fb2ParserTest.cpp
// (https://github.com/yokki-vans/InkPointX, branch dev) under the MIT License;
// see licenses/borrowed-code.txt. The rest cover CrossDeck's changes.
#include <BuildScratch.h>
#include <CacheIntegrity.h>
#include <HalStorage.h>
#include <expat.h>
#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <vector>

#include "Fb2.h"
#include "ScopedTempDir.h"

namespace {
constexpr char BOOK[] = "/books/book.fb2";
constexpr char CACHE[] = "/.crosspoint/fb2_test";

std::string readFile(const std::filesystem::path& path) {
  std::ifstream input(path, std::ios::binary);
  return std::string(std::istreambuf_iterator<char>(input), std::istreambuf_iterator<char>());
}

size_t countOf(const std::string& haystack, const std::string& needle) {
  size_t count = 0;
  for (size_t at = haystack.find(needle); at != std::string::npos; at = haystack.find(needle, at + needle.size())) {
    ++count;
  }
  return count;
}

// True when `xml` is a well-formed document: everything the converter writes
// must parse with the same Expat the reader uses.
bool isWellFormed(const std::string& xml) {
  XML_Parser parser = XML_ParserCreate(nullptr);
  const bool ok = XML_Parse(parser, xml.data(), static_cast<int>(xml.size()), XML_TRUE) == XML_STATUS_OK;
  XML_ParserFree(parser);
  return ok;
}

class Fb2ConverterTest : public testing::Test {
 protected:
  ScopedTempDir temp;

  void SetUp() override {
    std::filesystem::create_directories(temp.path() / "books");
    std::filesystem::create_directories(temp.path() / ".crosspoint");
    Storage.setRoot(temp.path());
  }

  void writeBook(const std::string& bytes) {
    std::ofstream output(temp.path() / "books" / "book.fb2", std::ios::binary | std::ios::trunc);
    output.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
  }

  std::string readLogical(const std::string& path) { return readFile(Storage.resolve(path.c_str())); }

  std::string package(const std::string& relative) { return readLogical(Fb2::packagePathFor(CACHE) + relative); }

  std::string chapter(int index) { return package("/OEBPS/text/chapter_" + std::to_string(index) + ".xhtml"); }

  void expectPackageWellFormed(const Fb2& book) {
    EXPECT_TRUE(isWellFormed(package("/META-INF/container.xml")));
    EXPECT_TRUE(isWellFormed(package("/OEBPS/content.opf")));
    EXPECT_TRUE(isWellFormed(package("/OEBPS/toc.ncx")));
    for (int i = 0; i < book.getChapterCount(); ++i) EXPECT_TRUE(isWellFormed(chapter(i))) << "chapter " << i;
  }
};
}  // namespace

TEST_F(Fb2ConverterTest, BuildsStructuredPackageFromMainAndNotesBodies) {
  writeBook(R"FB2(<?xml version="1.0" encoding="UTF-8"?>
<FictionBook xmlns:l="http://www.w3.org/1999/xlink">
  <description><title-info><book-title>Тестовая книга</book-title>
    <author><first-name>Иван</first-name><middle-name>Иванович</middle-name><last-name>Автор</last-name></author>
  </title-info></description>
  <body><section><title><p>Глава 1</p></title><p>Первый <emphasis>абзац</emphasis>.</p>
    <empty-line/><p>Второй абзац &amp; финал.</p></section></body>
  <body name="notes"><section><p>Скрытая сноска</p></section></body>
  <binary id="cover">VGhpcyBpcyBub3QgYm9vayB0ZXh0</binary>
</FictionBook>)FB2");

  Fb2 book(BOOK, CACHE);
  ASSERT_TRUE(book.buildPackage());
  EXPECT_EQ(book.getTitle(), "Тестовая книга");
  EXPECT_EQ(book.getAuthor(), "Иван Иванович Автор");
  EXPECT_EQ(book.getChapterCount(), 2);

  const std::string first = chapter(0);
  EXPECT_NE(first.find("<h1>"), std::string::npos);
  EXPECT_NE(first.find("Глава 1"), std::string::npos);
  EXPECT_NE(first.find("Первый <em>абзац</em>"), std::string::npos);
  EXPECT_NE(first.find("Второй абзац &amp; финал."), std::string::npos);
  EXPECT_EQ(first.find("VGhpcy"), std::string::npos);
  EXPECT_NE(chapter(1).find("Скрытая сноска"), std::string::npos);

  const std::string opf = package("/OEBPS/content.opf");
  EXPECT_NE(opf.find("text/chapter_0.xhtml"), std::string::npos);
  EXPECT_NE(opf.find("text/chapter_1.xhtml"), std::string::npos);
  EXPECT_NE(package("/OEBPS/toc.ncx").find("Глава 1"), std::string::npos);
  expectPackageWellFormed(book);
}

TEST_F(Fb2ConverterTest, ConvertsWindows1251ToUtf8) {
  std::string xml =
      "<?xml version=\"1.0\" encoding=\"windows-1251\"?>"
      "<FictionBook><description><title-info><book-title>";
  xml += std::string("\xD2\xE5\xF1\xF2", 4);  // Тест
  xml += "</book-title><author><first-name>";
  xml += std::string("\xC8\xE2\xE0\xED", 4);  // Иван
  xml += "</first-name></author></title-info></description><body><section><p>";
  xml += std::string("\xCF\xF0\xE8\xE2\xE5\xF2", 6);  // Привет
  xml += "</p></section></body></FictionBook>";
  writeBook(xml);

  Fb2 book(BOOK, CACHE);
  ASSERT_TRUE(book.buildPackage());
  EXPECT_EQ(book.getTitle(), "Тест");
  EXPECT_EQ(book.getAuthor(), "Иван");
  EXPECT_NE(chapter(0).find("Привет"), std::string::npos);
}

TEST_F(Fb2ConverterTest, ConvertsKoi8rToUtf8) {
  std::string xml = "<?xml version=\"1.0\" encoding=\"koi8-r\"?><FictionBook><description><title-info><book-title>";
  xml += std::string("\xF4\xC5\xD3\xD4", 4);  // Тест
  xml += "</book-title></title-info></description><body><section><p>";
  xml += std::string("\xF0\xD2\xC9\xD7\xC5\xD4", 6);  // Привет
  xml += "</p></section></body></FictionBook>";
  writeBook(xml);

  Fb2 book(BOOK, CACHE);
  ASSERT_TRUE(book.buildPackage());
  EXPECT_EQ(book.getTitle(), "Тест");
  EXPECT_NE(chapter(0).find("Привет"), std::string::npos);
}

TEST_F(Fb2ConverterTest, RejectsMalformedXmlWithoutPublishingCache) {
  writeBook("<?xml version=\"1.0\"?><FictionBook><body><section><p>broken");
  Fb2 book(BOOK, CACHE);
  EXPECT_FALSE(book.buildPackage());
  EXPECT_FALSE(Storage.exists(CACHE));
  EXPECT_FALSE(Fb2::isPackageCurrent(BOOK, CACHE));
}

TEST_F(Fb2ConverterTest, RejectsUnsupportedEncodingWithoutPublishingCache) {
  writeBook(
      "<?xml version=\"1.0\" encoding=\"shift_jis\"?><FictionBook><body><section><p>x</p></section></body>"
      "</FictionBook>");
  Fb2 book(BOOK, CACHE);
  EXPECT_FALSE(book.buildPackage());
  EXPECT_FALSE(Storage.exists(CACHE));
}

TEST_F(Fb2ConverterTest, PreservesCoverImagesAndCrossChapterFootnotes) {
  writeBook(R"FB2(<?xml version="1.0" encoding="UTF-8"?>
<FictionBook xmlns:l="http://www.w3.org/1999/xlink">
  <description><title-info><book-title>Книга с картинкой</book-title><lang>ru</lang>
    <coverpage><image l:href="#cover"/></coverpage></title-info></description>
  <body><section id="main"><title><p>Текст</p></title>
    <p>Смотри <a l:href="#note-1">[1]</a>.</p><image l:href="#cover"/>
  </section></body>
  <body name="notes"><section id="note-1"><title><p>Примечание</p></title><p>Текст сноски</p></section></body>
  <binary id="cover" content-type="image/png">iVBORw0KGgo=</binary>
</FictionBook>)FB2");

  Fb2 book(BOOK, CACHE);
  ASSERT_TRUE(book.buildPackage());
  EXPECT_EQ(book.getLanguage(), "ru");

  const std::string main = chapter(0);
  EXPECT_NE(main.find("href=\"chapter_1.xhtml#fb2-"), std::string::npos);
  EXPECT_NE(main.find("src=\"../images/image_0.png\""), std::string::npos);

  const std::string opf = package("/OEBPS/content.opf");
  EXPECT_NE(opf.find("<meta name=\"cover\" content=\"cover-image\"/>"), std::string::npos);
  EXPECT_NE(opf.find("id=\"cover-image\" href=\"images/image_0.png\" media-type=\"image/png\""), std::string::npos);

  const std::string image = package("/OEBPS/images/image_0.png");
  ASSERT_EQ(image.size(), 8u);
  EXPECT_EQ(static_cast<unsigned char>(image[0]), 0x89);
  EXPECT_EQ(image.substr(1, 3), "PNG");
}

TEST_F(Fb2ConverterTest, SplitsOversizedSingleSectionAtParagraphBoundary) {
  const std::string longParagraph(50 * 1024, 'A');
  writeBook(
      "<?xml version=\"1.0\" encoding=\"UTF-8\"?><FictionBook><description><title-info>"
      "<book-title>Большая секция</book-title></title-info></description><body><section><title><p>Глава</p>"
      "</title><p>" +
      longParagraph + "</p><p>Следующий абзац</p></section></body></FictionBook>");

  Fb2 book(BOOK, CACHE);
  ASSERT_TRUE(book.buildPackage());
  EXPECT_EQ(book.getChapterCount(), 2);
  EXPECT_NE(chapter(0).find(longParagraph), std::string::npos);
  const std::string continuation = chapter(1);
  EXPECT_NE(continuation.find("class=\"continuation\""), std::string::npos);
  EXPECT_NE(continuation.find("Следующий абзац"), std::string::npos);
  expectPackageWellFormed(book);
}

// --- CrossDeck behaviour -------------------------------------------------------

TEST_F(Fb2ConverterTest, ConvertsFixtureIntoWellFormedPackage) {
  writeBook(readFile(std::filesystem::path(FB2_FIXTURE_DIR) / "sample.fb2"));

  Fb2 book(BOOK, CACHE);
  ASSERT_TRUE(book.buildPackage());

  // Metadata: title-info only (not src-title-info / document-info), normalised.
  EXPECT_EQ(book.getTitle(), "Пример книги & сноски");
  EXPECT_EQ(book.getAuthor(), "Анна Писатель, Соавтор");
  EXPECT_EQ(book.getLanguage(), "ru");

  // Body title + epigraph, two top-level sections, and one merged notes chapter.
  ASSERT_EQ(book.getChapterCount(), 4);
  expectPackageWellFormed(book);

  const std::string preface = chapter(0);
  EXPECT_NE(preface.find("<h1 id=\"fb2-"), std::string::npos);
  EXPECT_NE(preface.find("<blockquote class=\"epigraph\">"), std::string::npos);
  EXPECT_NE(preface.find("<p class=\"text-author\">Мудрец</p>"), std::string::npos);

  const std::string first = chapter(1);
  EXPECT_NE(first.find("<h1>Глава первая<br/>Начало</h1>"), std::string::npos);
  EXPECT_NE(first.find("<em>курсивом</em>"), std::string::npos);
  EXPECT_NE(first.find("<strong>жирным</strong>"), std::string::npos);
  EXPECT_NE(first.find("<span class=\"strike\">зачёркнутым</span>"), std::string::npos);
  EXPECT_NE(first.find("<sup>2</sup>"), std::string::npos);
  EXPECT_NE(first.find("<h2>Часть 1.1</h2>"), std::string::npos);
  EXPECT_NE(first.find("<p class=\"title\">Стихотворение</p>"), std::string::npos);  // not a heading or TOC entry
  EXPECT_NE(first.find("<p class=\"v\">Строка один,</p>"), std::string::npos);
  EXPECT_NE(first.find("<blockquote class=\"cite\" id=\"fb2-"), std::string::npos);
  EXPECT_NE(first.find("<p class=\"empty-line\">&#160;</p>"), std::string::npos);
  EXPECT_NE(first.find("href=\"chapter_3.xhtml#fb2-"), std::string::npos);  // note link into the notes chapter
  EXPECT_NE(first.find("<img src=\"../images/image_1.jpg\" alt=\"\"/>"), std::string::npos);
  EXPECT_EQ(first.find("Аннотация"), std::string::npos);

  const std::string second = chapter(2);
  EXPECT_NE(second.find("<p class=\"subtitle\">Подзаголовок</p>"), std::string::npos);
  EXPECT_NE(second.find("href=\"chapter_1.xhtml#fb2-"), std::string::npos);  // back to #para-x
  EXPECT_NE(second.find("href=\"https://example.com/?a=1&amp;b=2\""), std::string::npos);
  EXPECT_NE(second.find("<table><tr><th>A</th><td>1 &lt; 2</td></tr></table>"), std::string::npos);

  // Both notes share one chapter; their sections keep the anchors links target.
  const std::string notes = chapter(3);
  EXPECT_NE(notes.find("Первая сноска."), std::string::npos);
  EXPECT_NE(notes.find("Вторая сноска."), std::string::npos);
  EXPECT_EQ(countOf(notes, "<section id=\"fb2-"), 2u);

  // TOC: body title, two chapters with one nested part, and the notes title;
  // never the poem title or note numbers.
  const std::string ncx = package("/OEBPS/toc.ncx");
  EXPECT_EQ(countOf(ncx, "<navPoint "), 5u);
  EXPECT_NE(ncx.find("<text>Глава первая Начало</text>"), std::string::npos);
  EXPECT_NE(ncx.find("<text>Примечания</text>"), std::string::npos);
  EXPECT_EQ(ncx.find("Стихотворение"), std::string::npos);
  EXPECT_EQ(ncx.find("<text>1</text>"), std::string::npos);
  const size_t part = ncx.find("Часть 1.1");
  const size_t chapterTwo = ncx.find("Глава вторая");
  ASSERT_NE(part, std::string::npos);
  ASSERT_NE(chapterTwo, std::string::npos);
  EXPECT_NE(ncx.substr(part, chapterTwo - part).find("</navPoint>\n</navPoint>"), std::string::npos);

  // Images: PNG cover, JPEG with an unpadded base64 tail, SVG skipped.
  EXPECT_EQ(book.getImageCount(), 2u);
  const std::string cover = package("/OEBPS/images/image_0.png");
  ASSERT_GE(cover.size(), 8u);
  EXPECT_EQ(cover.substr(1, 3), "PNG");
  const std::string jpeg = package("/OEBPS/images/image_1.jpg");
  ASSERT_EQ(jpeg.size(), 14u);
  EXPECT_EQ(static_cast<unsigned char>(jpeg[0]), 0xFF);
  EXPECT_EQ(static_cast<unsigned char>(jpeg[13]), 0xD9);
  const std::string opf = package("/OEBPS/content.opf");
  EXPECT_NE(opf.find("<meta name=\"cover\" content=\"cover-image\"/>"), std::string::npos);
  EXPECT_NE(opf.find("<dc:creator>Анна Писатель, Соавтор</dc:creator>"), std::string::npos);
  EXPECT_EQ(opf.find("svg"), std::string::npos);
  EXPECT_EQ(countOf(opf, "<itemref "), 4u);

  // Scratch files are gone; the package is current.
  EXPECT_FALSE(Storage.exists("/.crosspoint/fb2_test/.fb2_anchors.bin"));
  EXPECT_TRUE(Fb2::isPackageCurrent(BOOK, CACHE));
}

TEST_F(Fb2ConverterTest, SameSizeEditInvalidatesPackage) {
  // The edit must land in the sampled middle 1 KB: the fingerprint is
  // deliberately a sample, not a full hash.
  std::string body = "<p>" + std::string(8000, 'a') + "</p>";
  const std::string head = "<?xml version=\"1.0\"?><FictionBook><body><section>";
  const std::string tail = "</section></body></FictionBook>";
  writeBook(head + body + tail);
  {
    Fb2 book(BOOK, CACHE);
    ASSERT_TRUE(book.buildPackage());
  }
  ASSERT_TRUE(Fb2::isPackageCurrent(BOOK, CACHE));

  // Same length, one byte changed near the middle, timestamp irrelevant.
  body[body.size() / 2] = 'c';
  writeBook(head + body + tail);
  EXPECT_FALSE(Fb2::isPackageCurrent(BOOK, CACHE));

  Fb2 rebuilt(BOOK, CACHE);
  ASSERT_TRUE(rebuilt.buildPackage());
  EXPECT_TRUE(Fb2::isPackageCurrent(BOOK, CACHE));
  EXPECT_NE(chapter(0).find("aca"), std::string::npos);
}

TEST_F(Fb2ConverterTest, RebuildWipesDerivedCaches) {
  writeBook("<?xml version=\"1.0\"?><FictionBook><body><section><p>One</p></section></body></FictionBook>");
  {
    Fb2 book(BOOK, CACHE);
    ASSERT_TRUE(book.buildPackage());
  }
  // The EPUB engine stores progress and layout next to the package.
  std::ofstream(Storage.resolve("/.crosspoint/fb2_test/progress.bin")) << "old";
  writeBook("<?xml version=\"1.0\"?><FictionBook><body><section><p>Two</p></section></body></FictionBook>");
  Fb2 book(BOOK, CACHE);
  ASSERT_TRUE(book.buildPackage());
  EXPECT_FALSE(Storage.exists("/.crosspoint/fb2_test/progress.bin"));
}

TEST_F(Fb2ConverterTest, ReadMetadataStopsBeforeBody) {
  // Everything after <body> is broken; metadata must still come back.
  writeBook(R"FB2(<?xml version="1.0" encoding="UTF-8"?>
<FictionBook><description><title-info><author><last-name>Толстой</last-name></author>
<book-title>  Война
 и мир </book-title></title-info></description><body><section><p>unclosed)FB2");
  std::string title;
  std::string author;
  ASSERT_TRUE(Fb2::readMetadata(BOOK, title, author));
  EXPECT_EQ(title, "Война и мир");
  EXPECT_EQ(author, "Толстой");
  EXPECT_FALSE(Storage.exists(CACHE));
}

TEST_F(Fb2ConverterTest, ReadMetadataReportsEmptyTitleWithoutFilenameGuess) {
  writeBook("<?xml version=\"1.0\"?><FictionBook><description/><body/></FictionBook>");
  std::string title = "stale";
  std::string author = "stale";
  ASSERT_TRUE(Fb2::readMetadata(BOOK, title, author));
  EXPECT_TRUE(title.empty());
  EXPECT_TRUE(author.empty());
}

TEST_F(Fb2ConverterTest, FallsBackToFileNameAndNumberedTocWithoutTitles) {
  writeBook(
      "<?xml version=\"1.0\"?><FictionBook><body><section><p>A</p></section><section><p>B</p></section></body>"
      "</FictionBook>");
  Fb2 book(BOOK, CACHE);
  ASSERT_TRUE(book.buildPackage());
  EXPECT_EQ(book.getTitle(), "book");
  const std::string ncx = package("/OEBPS/toc.ncx");
  EXPECT_NE(ncx.find("<text>book</text></navLabel><content src=\"text/chapter_0.xhtml\"/>"), std::string::npos);
  EXPECT_NE(ncx.find("<text>2</text></navLabel><content src=\"text/chapter_1.xhtml\"/>"), std::string::npos);
  EXPECT_EQ(package("/OEBPS/content.opf").find("dc:creator"), std::string::npos);
}

TEST_F(Fb2ConverterTest, BodyLevelContentBetweenSectionsKeepsPassesInStep) {
  // Loose body-level elements between sections open their own chapters; both
  // passes must agree on that or the build fails.
  writeBook(R"FB2(<?xml version="1.0"?><FictionBook><body>
<section><p>One</p></section>
<empty-line/>
<poem><stanza><v>Interlude</v></stanza></poem>
<section><p>Two</p></section>
<p>Coda</p>
</body></FictionBook>)FB2");
  Fb2 book(BOOK, CACHE);
  ASSERT_TRUE(book.buildPackage());
  EXPECT_EQ(book.getChapterCount(), 4);
  EXPECT_NE(chapter(1).find("Interlude"), std::string::npos);
  EXPECT_NE(chapter(3).find("Coda"), std::string::npos);
  expectPackageWellFormed(book);
}

TEST_F(Fb2ConverterTest, UsesLentBuildScratchWhenAvailable) {
  writeBook(readFile(std::filesystem::path(FB2_FIXTURE_DIR) / "sample.fb2"));
  std::vector<uint8_t> framebuffer(48000);
  buildscratch::lend(framebuffer.data(), framebuffer.size());
  bool built = false;
  bool usedScratch = false;
  {
    Fb2 book(BOOK, CACHE);
    built = book.buildPackage();
    usedScratch = book.usedBuildScratch();
  }
  // Released at the end of the build, so the next consumer can claim it.
  uint8_t* again = buildscratch::claim(1);
  EXPECT_EQ(again, framebuffer.data());
  buildscratch::release(again);
  buildscratch::reclaim();
  ASSERT_TRUE(built);
  EXPECT_TRUE(usedScratch);
  EXPECT_NE(chapter(1).find("href=\"chapter_3.xhtml#fb2-"), std::string::npos);
}

TEST_F(Fb2ConverterTest, ResolvesLinksFromSdWhenTargetsExceedTheRamTable) {
  // Without lent scratch, more than 2048 link targets fall back to scanning the
  // records file; links must still reach the right chapter.
  std::string xml =
      "<?xml version=\"1.0\"?><FictionBook><body><section><p>See <a l:href=\"#t2199\">last</a></p>"
      "</section><section>";
  for (int i = 0; i < 2200; ++i) xml += "<p id=\"t" + std::to_string(i) + "\">x</p>";
  xml += "</section></body></FictionBook>";
  writeBook(xml);
  Fb2 book(BOOK, CACHE);
  ASSERT_TRUE(book.buildPackage());
  EXPECT_FALSE(book.usedBuildScratch());
  EXPECT_EQ(book.getAnchorCount(), 2200u);
  EXPECT_NE(chapter(0).find("href=\"chapter_1.xhtml#fb2-"), std::string::npos);
}

TEST_F(Fb2ConverterTest, MissingSourceFailsCleanly) {
  Fb2 book("/books/missing.fb2", CACHE);
  EXPECT_FALSE(book.buildPackage());
  EXPECT_FALSE(Fb2::isPackageCurrent("/books/missing.fb2", CACHE));
}

TEST_F(Fb2ConverterTest, DeeplyNestedSectionsFailCleanlyAtDepthCap) {
  std::string xml = "<?xml version=\"1.0\"?><FictionBook><body>";
  for (int i = 0; i < 3000; ++i) xml += "<section>";
  xml += "<p>deep</p>";
  for (int i = 0; i < 3000; ++i) xml += "</section>";
  xml += "</body></FictionBook>";
  writeBook(xml);
  Fb2 book(BOOK, CACHE);
  EXPECT_FALSE(book.buildPackage());
}

// --- CacheIntegrity --------------------------------------------------------------

TEST(CacheIntegrity, StablePathHashIsFnv1a64) {
  // Published FNV-1a 64-bit vectors: the key must never depend on the toolchain.
  EXPECT_EQ(cache_integrity::stablePathHash(""), 0xcbf29ce484222325ull);
  EXPECT_EQ(cache_integrity::stablePathHash("a"), 0xaf63dc4c8601ec8cull);
  EXPECT_EQ(cache_integrity::stablePathHash("foobar"), 0x85944171f73967e8ull);
  EXPECT_NE(cache_integrity::stablePathHash("/Books/a.fb2"), cache_integrity::stablePathHash("/Books/b.fb2"));
}

TEST(CacheIntegrity, FingerprintSamplesStartMiddleAndEnd) {
  ScopedTempDir temp;
  Storage.setRoot(temp.path());
  const auto write = [&](const std::string& bytes) {
    std::ofstream(temp.path() / "f.bin", std::ios::binary | std::ios::trunc) << bytes;
  };
  const auto fingerprint = [] {
    cache_integrity::SourceFingerprint result;
    EXPECT_TRUE(cache_integrity::fingerprintFile("/f.bin", result));
    return result;
  };

  std::string bytes(10000, 'x');
  write(bytes);
  const auto original = fingerprint();
  EXPECT_EQ(original.size, 10000u);
  EXPECT_EQ(fingerprint(), original);

  for (const size_t at : {size_t{10}, size_t{5000}, size_t{9990}}) {
    std::string edited = bytes;
    edited[at] = 'y';
    write(edited);
    EXPECT_FALSE(fingerprint() == original) << "edit at " << at;
  }

  write("tiny");
  const auto tiny = fingerprint();
  EXPECT_EQ(tiny.size, 4u);
  write("tinz");
  EXPECT_FALSE(fingerprint() == tiny);

  cache_integrity::SourceFingerprint missing;
  EXPECT_FALSE(cache_integrity::fingerprintFile("/nope.bin", missing));
}
