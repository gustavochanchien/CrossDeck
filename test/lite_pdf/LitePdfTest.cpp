#include <gtest/gtest.h>

#include <cstdint>
#include <fstream>
#include <string>
#include <vector>

#include "HalStorage.h"
#include "LitePdf.h"
#include "ScopedTempDir.h"

namespace {

using litepdf::cacheTxtPathForPdf;
using litepdf::extractImagePageToFile;
using litepdf::extractTextToFile;
using litepdf::inspectPdf;
using litepdf::PdfImagePage;
using litepdf::PdfInspection;
using litepdf::PdfKind;

class LitePdfTest : public ::testing::Test {
 protected:
  ScopedTempDir tempDir;

  void SetUp() override { Storage.setRoot(tempDir.path()); }

  void writeLogicalFile(const std::string& logicalPath, const std::string& bytes) {
    const auto physical = Storage.resolve(logicalPath.c_str());
    std::filesystem::create_directories(physical.parent_path());
    std::ofstream out(physical, std::ios::binary | std::ios::trunc);
    ASSERT_TRUE(out.is_open());
    out.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
    ASSERT_TRUE(out.good());
  }

  std::string readLogicalFile(const std::string& logicalPath) {
    const auto physical = Storage.resolve(logicalPath.c_str());
    std::ifstream in(physical, std::ios::binary);
    EXPECT_TRUE(in.is_open());
    return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
  }
};

std::string buildSimplePdf(const std::string& bodyObjects,
                           const std::string& trailerDict = "<< /Size 10 /Root 1 0 R >>") {
  std::string pdf = "%PDF-1.4\n";
  pdf += bodyObjects;
  pdf += "trailer\n";
  pdf += trailerDict;
  pdf += "\nstartxref\n0\n%%EOF\n";
  return pdf;
}

TEST_F(LitePdfTest, UncompressedTextPdfInspectsAndExtractsParagraphsAndUtf8) {
  const std::string stream =
      "BT\n"
      "/F1 12 Tf\n"
      "72 720 Td\n"
      "(Hello \\(World\\) \\223Smart\\224 caf\\351!) Tj\n"
      "0 -14 Td\n"
      "[(Line) -250 (Two) -40 (Joined)] TJ\n"
      "0 -30 Td\n"
      "<FEFF00550054004600310036> Tj\n"
      "T*\n"
      "<00480069> Tj\n"
      "(Quote line) '\n"
      "1 0 0 1 72 600 Tm\n"
      "(Matrix start) Tj\n"
      "1 0 0 1 72 586 Tm\n"
      "(Matrix next) Tj\n"
      "ET\n";

  const std::string objects =
      "1 0 obj << /Type /Catalog /Pages 2 0 R >> endobj\n"
      "2 0 obj << /Type /Pages /Kids [3 0 R] /Count 1 >> endobj\n"
      "3 0 obj << /Type /Page /Parent 2 0 R /Resources << /Font << /F1 5 0 R >> >> /Contents 4 0 R >> endobj\n"
      "4 0 obj << /Length " +
      std::to_string(stream.size()) + " >>\nstream\n" + stream +
      "endstream\nendobj\n"
      "6 0 obj << /Title (My Sample \\(PDF\\)) >> endobj\n";

  writeLogicalFile("/books/sample.pdf", buildSimplePdf(objects));

  const PdfInspection info = inspectPdf("/books/sample.pdf");
  EXPECT_EQ(info.kind, PdfKind::Text);
  EXPECT_EQ(info.pageCount, 1u);
  EXPECT_EQ(info.title, "My Sample (PDF)");
  EXPECT_TRUE(info.imagePages.empty());

  const std::string outPath = cacheTxtPathForPdf("/books/sample.pdf");
  std::string err;
  ASSERT_TRUE(extractTextToFile("/books/sample.pdf", outPath, &err)) << err;
  EXPECT_FALSE(Storage.exists((outPath + ".tmp").c_str()));

  const std::string txt = readLogicalFile(outPath);
  const std::string expected =
      "Hello (World) \xE2\x80\x9CSmart\xE2\x80\x9D caf\xC3\xA9!\n"
      "Line TwoJoined\n"
      "\n"
      "UTF16\n"
      "Hi\n"
      "Quote line\n"
      "Matrix start\n"
      "Matrix next\n";
  EXPECT_EQ(txt, expected);
}

TEST_F(LitePdfTest, FlateDecodeTextPdfDecompressesAndExtractsCleanly) {
  // Valid RFC 1950 zlib stream for:
  //   BT /F1 12 Tf 72 720 Td (Compressed Hello \(Flate\)!) Tj
  //   0 -14 Td [(Cross) -250 (Deck) -40 (OS)] TJ
  //   0 -28 Td <FEFF00430061006600E9> Tj ET
  static constexpr uint8_t kFlatePayload[] = {
      0x78, 0xda, 0x15, 0xcc, 0xb1, 0x0e, 0xc2, 0x20, 0x14, 0x85, 0xe1, 0x9d, 0xa7, 0x38, 0x6e, 0x30, 0x34, 0x5e, 0x10,
      0x5b, 0x4d, 0x8c, 0x83, 0x15, 0x62, 0x5c, 0x1c, 0xbc, 0x9b, 0xed, 0x60, 0x2c, 0x0e, 0x8a, 0xc1, 0x14, 0xdf, 0x3f,
      0xc2, 0x70, 0x92, 0x7f, 0xf8, 0x72, 0x0e, 0x2c, 0x96, 0x5e, 0x43, 0x1b, 0xf0, 0x53, 0x74, 0x06, 0x9d, 0x21, 0xf0,
      0x24, 0x64, 0x9f, 0x3e, 0xdf, 0x39, 0xe4, 0x1c, 0x26, 0x9c, 0x42, 0x8c, 0x09, 0x83, 0xf4, 0xf1, 0xfe, 0x0b, 0x83,
      0x5a, 0x28, 0xf0, 0x4b, 0x10, 0x1a, 0x6d, 0xab, 0xbc, 0xc9, 0x7e, 0x4e, 0x39, 0x2b, 0x34, 0x66, 0x4d, 0x90, 0xc7,
      0xf0, 0x78, 0x97, 0xb6, 0x25, 0x2f, 0x57, 0x35, 0x82, 0xcf, 0x95, 0x9a, 0x4d, 0xa5, 0x3b, 0xef, 0xbc, 0x27, 0xb2,
      0x2b, 0xa2, 0x56, 0x97, 0xb5, 0x44, 0x6e, 0xbb, 0xaf, 0x6f, 0x8e, 0xc5, 0x1f, 0x6f, 0x60, 0x21, 0x96,
  };
  const std::string flateBytes(reinterpret_cast<const char*>(kFlatePayload), sizeof(kFlatePayload));

  // Use indirect /Length 5 0 R on page 1 and direct /Length on page 2 to test both paths.
  const std::string objects =
      "1 0 obj << /Type /Catalog /Pages 2 0 R >> endobj\n"
      "2 0 obj << /Type /Pages /Kids [3 0 R 6 0 R] /Count 2 >> endobj\n"
      "3 0 obj << /Type /Page /Parent 2 0 R /Contents 4 0 R >> endobj\n"
      "4 0 obj << /Filter /FlateDecode /Length 5 0 R >>\r\nstream\r\n" +
      flateBytes + "\r\nendstream\nendobj\n" + "5 0 obj " + std::to_string(flateBytes.size()) +
      " endobj\n"
      "6 0 obj << /Type /Page /Parent 2 0 R /Contents 7 0 R >> endobj\n"
      "7 0 obj << /Filter [/FlateDecode] /Length " +
      std::to_string(flateBytes.size()) + " >>\nstream\n" + flateBytes + "\nendstream\nendobj\n";

  writeLogicalFile("/books/flate.pdf", buildSimplePdf(objects));

  const PdfInspection info = inspectPdf("/books/flate.pdf");
  EXPECT_EQ(info.kind, PdfKind::Text);
  EXPECT_EQ(info.pageCount, 2u);

  const std::string outPath = "/.crosspoint/pdf_cache/flate_out.txt";
  std::string err;
  ASSERT_TRUE(extractTextToFile("/books/flate.pdf", outPath, &err)) << err;

  const std::string txt = readLogicalFile(outPath);
  const std::string singlePage =
      "Compressed Hello (Flate)!\n"
      "Cross DeckOS\n"
      "\n"
      "Caf\xC3\xA9\n";
  EXPECT_EQ(txt, singlePage + "\n" + singlePage);
}

TEST_F(LitePdfTest, EmbeddedDctDecodeImagePagesInspectAndExtractExactBytes) {
  // Build two distinct synthetic JPEG payloads (page 1 > 4 KB to exercise chunked streaming copy).
  std::string jpg1;
  jpg1.push_back(static_cast<char>(0xFF));
  jpg1.push_back(static_cast<char>(0xD8));
  jpg1.push_back(static_cast<char>(0xFF));
  jpg1.push_back(static_cast<char>(0xE0));
  for (int i = 0; i < 6000; ++i) {
    jpg1.push_back(static_cast<char>((i * 37) & 0xFF));
  }
  jpg1.push_back(static_cast<char>(0xFF));
  jpg1.push_back(static_cast<char>(0xD9));

  std::string jpg2;
  jpg2.push_back(static_cast<char>(0xFF));
  jpg2.push_back(static_cast<char>(0xD8));
  jpg2.append("PAGE_TWO_JPEG_PAYLOAD");
  jpg2.push_back(static_cast<char>(0xFF));
  jpg2.push_back(static_cast<char>(0xD9));

  const std::string draw1 = "q 600 0 0 800 0 0 cm /Im1 Do Q";
  const std::string draw2 = "q 640 0 0 900 0 0 cm /Im2 Do Q";

  const std::string objects =
      "1 0 obj << /Type /Catalog /Pages 2 0 R >> endobj\n"
      "2 0 obj << /Type /Pages /Kids [3 0 R 6 0 R] /Count 2 >> endobj\n"
      "3 0 obj << /Type /Page /Parent 2 0 R /Contents 4 0 R >> endobj\n"
      "4 0 obj << /Length " +
      std::to_string(draw1.size()) + " >>\nstream\n" + draw1 +
      "\nendstream\nendobj\n"
      "5 0 obj << /Type /XObject /Subtype /Image /Width 600 /Height 800 /Filter /DCTDecode /Length " +
      std::to_string(jpg1.size()) + " >>\nstream\n" + jpg1 +
      "\nendstream\nendobj\n"
      "6 0 obj << /Type /Page /Parent 2 0 R /Contents 7 0 R >> endobj\n"
      "7 0 obj << /Length " +
      std::to_string(draw2.size()) + " >>\nstream\n" + draw2 +
      "\nendstream\nendobj\n"
      "8 0 obj << /Type /XObject /Subtype /Image /Width 640 /Height 900 /Filter [/DCTDecode] /Length " +
      std::to_string(jpg2.size()) + " >>\r\nstream\r\n" + jpg2 + "\r\nendstream\nendobj\n";

  writeLogicalFile("/comics/scan.pdf", buildSimplePdf(objects));

  const PdfInspection info = inspectPdf("/comics/scan.pdf");
  EXPECT_EQ(info.kind, PdfKind::ImagePages);
  EXPECT_EQ(info.pageCount, 2u);
  ASSERT_EQ(info.imagePages.size(), 2u);
  EXPECT_EQ(info.imagePages[0].width, 600u);
  EXPECT_EQ(info.imagePages[0].height, 800u);
  EXPECT_EQ(info.imagePages[0].streamLength, jpg1.size());
  EXPECT_EQ(info.imagePages[1].width, 640u);
  EXPECT_EQ(info.imagePages[1].height, 900u);
  EXPECT_EQ(info.imagePages[1].streamLength, jpg2.size());

  ASSERT_TRUE(extractImagePageToFile("/comics/scan.pdf", info.imagePages[0], "/.crosspoint/pdf_cache/p1.jpg"));
  ASSERT_TRUE(extractImagePageToFile("/comics/scan.pdf", info.imagePages[1], "/.crosspoint/pdf_cache/p2.jpg"));
  EXPECT_EQ(readLogicalFile("/.crosspoint/pdf_cache/p1.jpg"), jpg1);
  EXPECT_EQ(readLogicalFile("/.crosspoint/pdf_cache/p2.jpg"), jpg2);

  // Extracting from a non-JPEG offset must fail cleanly without creating output.
  PdfImagePage badPage = info.imagePages[0];
  badPage.streamOffset = 0;
  EXPECT_FALSE(extractImagePageToFile("/comics/scan.pdf", badPage, "/.crosspoint/pdf_cache/bad.jpg"));
  EXPECT_FALSE(Storage.exists("/.crosspoint/pdf_cache/bad.jpg"));
}

TEST_F(LitePdfTest, EncryptedPdfReturnsEncryptedWithoutCrashing) {
  const std::string objects =
      "1 0 obj << /Type /Catalog /Pages 2 0 R >> endobj\n"
      "2 0 obj << /Type /Pages /Kids [3 0 R] /Count 1 >> endobj\n"
      "3 0 obj << /Type /Page /Parent 2 0 R >> endobj\n"
      "9 0 obj << /Filter /Standard /V 4 /R 4 >> endobj\n";
  const std::string trailer = "<< /Size 10 /Root 1 0 R /Encrypt 9 0 R >>";

  writeLogicalFile("/books/locked.pdf", buildSimplePdf(objects, trailer));

  const PdfInspection info = inspectPdf("/books/locked.pdf");
  EXPECT_EQ(info.kind, PdfKind::Encrypted);
  EXPECT_TRUE(info.imagePages.empty());
  EXPECT_NE(info.message.find("Encrypted PDF"), std::string::npos);

  std::string err;
  EXPECT_FALSE(extractTextToFile("/books/locked.pdf", "/.crosspoint/pdf_cache/locked.txt", &err));
  EXPECT_NE(err.find("Encrypted"), std::string::npos);
  EXPECT_FALSE(Storage.exists("/.crosspoint/pdf_cache/locked.txt"));
}

TEST_F(LitePdfTest, TruncatedGarbageAndHugeLengthFailGracefully) {
  // 1. Not a PDF at all.
  writeLogicalFile("/bad/garbage.pdf", "THIS IS NOT A PDF FILE AT ALL 1234567890");
  EXPECT_EQ(inspectPdf("/bad/garbage.pdf").kind, PdfKind::Invalid);
  EXPECT_FALSE(extractTextToFile("/bad/garbage.pdf", "/.crosspoint/pdf_cache/g.txt"));

  // 2. Empty and missing files.
  writeLogicalFile("/bad/empty.pdf", "");
  EXPECT_EQ(inspectPdf("/bad/empty.pdf").kind, PdfKind::Invalid);
  EXPECT_EQ(inspectPdf("/bad/missing.pdf").kind, PdfKind::Invalid);

  // 3. Huge /Length overflow + truncated stream with missing endstream.
  const std::string hugeLenPdf =
      "%PDF-1.7\n"
      "1 0 obj << /Type /Page /Length 99999999999999999999999999 /Filter /FlateDecode >>\n"
      "stream\n"
      "truncated corrupt payload without endstream";
  writeLogicalFile("/bad/huge.pdf", hugeLenPdf);
  const PdfInspection hugeInfo = inspectPdf("/bad/huge.pdf");
  EXPECT_EQ(hugeInfo.kind, PdfKind::Unsupported);
  EXPECT_FALSE(extractTextToFile("/bad/huge.pdf", "/.crosspoint/pdf_cache/huge.txt"));

  // 4. Corrupt FlateDecode stream with valid endstream -> fails cleanly as Unsupported.
  const std::string corruptFlatePdf =
      "%PDF-1.4\n"
      "1 0 obj << /Type /Page >> endobj\n"
      "2 0 obj << /Filter /FlateDecode /Length 12 >>\n"
      "stream\n"
      "NOT_ZLIBDATA\n"
      "endstream\nendobj\n"
      "%%EOF\n";
  writeLogicalFile("/bad/corrupt_flate.pdf", corruptFlatePdf);
  EXPECT_EQ(inspectPdf("/bad/corrupt_flate.pdf").kind, PdfKind::Unsupported);
  EXPECT_FALSE(extractTextToFile("/bad/corrupt_flate.pdf", "/.crosspoint/pdf_cache/cf.txt"));
  EXPECT_FALSE(Storage.exists("/.crosspoint/pdf_cache/cf.txt"));
  EXPECT_FALSE(Storage.exists("/.crosspoint/pdf_cache/cf.txt.tmp"));
}

TEST_F(LitePdfTest, CacheTxtPathIsDeterministicUnderCrosspointPdfCache) {
  const std::string p1 = cacheTxtPathForPdf("/Books/Dune.pdf");
  const std::string p2 = cacheTxtPathForPdf("/Books/Dune.pdf");
  const std::string p3 = cacheTxtPathForPdf("/Books/Other.pdf");

  EXPECT_EQ(p1, p2);
  EXPECT_NE(p1, p3);
  EXPECT_EQ(p1.rfind("/.crosspoint/pdf_cache/", 0), 0u);
  EXPECT_EQ(p1.substr(p1.size() - 4), ".txt");
  // "/.crosspoint/pdf_cache/" (23) + 16 hex + ".txt" (4) = 43 chars.
  EXPECT_EQ(p1.size(), 43u);
}

}  // namespace
