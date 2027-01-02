#pragma once

#include <cstdint>
#include <string>
#include <vector>

namespace litepdf {

enum class PdfKind : uint8_t {
  Invalid = 0,
  Encrypted,
  Text,
  ImagePages,
  Unsupported,
};

struct PdfImagePage {
  uint64_t streamOffset = 0;
  uint32_t streamLength = 0;
  uint16_t width = 0;
  uint16_t height = 0;
};

struct PdfInspection {
  PdfKind kind = PdfKind::Invalid;
  uint32_t pageCount = 0;
  std::vector<PdfImagePage> imagePages;
  std::string title;
  std::string message;
};

// Streaming inspection of a PDF on SD using bounded (< 48 KB) heap.
// Classifies the PDF as Text, ImagePages (embedded JPEG DCTDecode), Encrypted,
// Unsupported, or Invalid without loading the file into RAM.
PdfInspection inspectPdf(const std::string& pdfPath);

// Streams PDF content streams (uncompressed and FlateDecode), extracts UTF-8
// text from BT..ET text operators, and writes atomically via outTxtPath + ".tmp"
// followed by Storage.replaceFile(). Returns true only when non-empty readable
// text was extracted.
bool extractTextToFile(const std::string& pdfPath, const std::string& outTxtPath, std::string* outError = nullptr);

// Streams a single embedded JPEG page from pdfPath into outJpgPath in 4 KB
// chunks after verifying JPEG SOI (FF D8) magic.
bool extractImagePageToFile(const std::string& pdfPath, const PdfImagePage& page, const std::string& outJpgPath);

// Deterministic FNV-1a hex cache path under /.crosspoint/pdf_cache/<hash>.txt.
std::string cacheTxtPathForPdf(const std::string& pdfPath);

}  // namespace litepdf
