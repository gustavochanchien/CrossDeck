#pragma once

#include <FsHelpers.h>

#include <cstdint>
#include <string_view>

namespace reader_dispatch {

enum class ReaderTarget : uint8_t {
  CrossPointEpub = 0,     // EpubReaderActivity (EPUB, FB2, TXT, MD)
  CrossPointXtc,          // XtcReaderActivity (XTC, XTCH)
  CrossPointImageViewer,  // BmpViewerActivity (BMP/JPG/PNG when user picks CrossPoint for Images)
  FileReaderVisual,       // VisualFileReaderActivity (CBZ, WebP, images when FileReader is selected)
  FileReaderPdfAuto,      // LitePdf auto-detect: Text -> cached TXT in EpubReader, ImagePages -> VisualFileReader
  FileReaderPdfText,      // LitePdf text extraction -> EpubReader
  FileReaderPdfImages,    // LitePdf embedded JPEG pages -> VisualFileReader
  FileReaderTextCode,     // Plain-text / code / config files (.json, .csv, .log, .lua, .ini, .yaml, .xml, ...)
};

// Persisted per-filetype default reader preferences (0 is always the default).
// Filetypes unsupported by CrossPoint/FreeInk default to FileReader (0).
struct ReaderPreferences {
  // Images (.jpg/.jpeg/.png/.bmp/.webp): 0 = FileReader (default), 1 = CrossPoint (BMP/JPG/PNG; WebP stays FileReader)
  uint8_t images = 0;
  // Comics (.cbz): 0 = FileReader (RTL) [default], 1 = FileReader (LTR)
  uint8_t comics = 0;
  // PDF (.pdf): 0 = FileReader (Auto) [default], 1 = FileReader (Text), 2 = FileReader (Images)
  uint8_t pdf = 0;
  // Text & Code (.json/.csv/.log/.lua/.ini/.yaml/.yml/.xml/.cfg/.conf): 0 = FileReader [default], 1 = CrossPoint
  uint8_t textCode = 0;
};

inline ReaderTarget resolveReaderForPath(std::string_view path, const ReaderPreferences& prefs) {
  if (FsHelpers::hasXtcExtension(path)) {
    return ReaderTarget::CrossPointXtc;
  }
  if (FsHelpers::hasCbzExtension(path)) {
    return ReaderTarget::FileReaderVisual;
  }
  if (FsHelpers::hasPdfExtension(path)) {
    if (prefs.pdf == 1) return ReaderTarget::FileReaderPdfText;
    if (prefs.pdf == 2) return ReaderTarget::FileReaderPdfImages;
    return ReaderTarget::FileReaderPdfAuto;
  }
  if (FsHelpers::hasWebpExtension(path)) {
    // CrossPoint's BmpViewerActivity does not decode WebP; always route to FileReader.
    return ReaderTarget::FileReaderVisual;
  }
  if (FsHelpers::hasImageExtension(path)) {
    return (prefs.images == 1) ? ReaderTarget::CrossPointImageViewer : ReaderTarget::FileReaderVisual;
  }
  if (FsHelpers::hasPlainTextCodeExtension(path)) {
    return (prefs.textCode == 1) ? ReaderTarget::CrossPointEpub : ReaderTarget::FileReaderTextCode;
  }
  return ReaderTarget::CrossPointEpub;
}

inline bool defaultCbzRtl(const ReaderPreferences& prefs) { return prefs.comics == 0; }

}  // namespace reader_dispatch
