#include "MangaXtcBuilder.h"
#include "MangaDexClient.h"

#include <JpegToBmpConverter.h>
#include <Logging.h>
#include <Memory.h>
#include <PngToBmpConverter.h>
#include <WebpToBmpConverter.h>
#include <Xtc/XtcTypes.h>

#include <algorithm>
#include <cstring>

namespace neko {

namespace {

constexpr uint64_t kMetadataOffset = 0x38;
constexpr size_t kMetadataSize = 256;       // 128 B title + 64 B author + 64 B padding
constexpr uint64_t kPageTableOffset = 0x138;

uint16_t readLE16(const uint8_t* p) { return static_cast<uint16_t>(p[0]) | (static_cast<uint16_t>(p[1]) << 8); }
uint16_t readBE16(const uint8_t* p) { return static_cast<uint16_t>((static_cast<uint16_t>(p[0]) << 8) | p[1]); }
uint32_t readLE32(const uint8_t* p) {
  return static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8) | (static_cast<uint32_t>(p[2]) << 16) |
         (static_cast<uint32_t>(p[3]) << 24);
}
uint32_t readBE32(const uint8_t* p) {
  return (static_cast<uint32_t>(p[0]) << 24) | (static_cast<uint32_t>(p[1]) << 16) |
         (static_cast<uint32_t>(p[2]) << 8) | static_cast<uint32_t>(p[3]);
}
int32_t readLE32Signed(const uint8_t* p) { return static_cast<int32_t>(readLE32(p)); }

constexpr uint32_t kPngFastMaxWidth = 2560;
constexpr uint32_t kPngFastMaxHeight = 3840;
constexpr uint32_t kPngAbsMaxWidth = 4608;
constexpr uint32_t kPngAbsMaxHeight = 6144;
constexpr int kWebpMaxWidth = 2048;
constexpr int kWebpMaxHeight = 4096;

void classifyJpegSof(const uint8_t* sofPayload, size_t payloadLen, bool isProgressive, int8_t adobeTransform,
                     MangaImageProbe& out) {
  out.headerComplete = true;
  out.progressiveJpeg = isProgressive;
  if (payloadLen < 6) return;
  const uint8_t prec = sofPayload[0];
  out.height = static_cast<int>(readBE16(sofPayload + 1));
  out.width = static_cast<int>(readBE16(sofPayload + 3));
  const uint8_t numComps = sofPayload[5];
  if (out.width <= 0 || out.height <= 0 || out.width > 4096 || out.height > 6144) return;

  if (!isProgressive) {
    out.fullResDecodable = true;
    out.decodable = true;
    return;
  }

  // Standard 8-bit grayscale or YCbCr progressive JPEGs are decoded at full (<=2048x3072)
  // or crisp 1/2 (<=4096x6144) resolution by ProgressiveJpegDecoder.
  bool streamingProgOk = (prec == 8) && (numComps == 1 || numComps == 3) &&
                         (payloadLen >= static_cast<size_t>(6 + numComps * 3));
  if (streamingProgOk) {
    uint8_t ids[3] = {};
    uint8_t h0 = 1, v0 = 1, maxH = 1, maxV = 1;
    for (int i = 0; i < numComps; ++i) {
      const uint8_t* c = sofPayload + 6 + i * 3;
      ids[i] = c[0];
      const uint8_t h = c[1] >> 4;
      const uint8_t v = c[1] & 0x0F;
      const uint8_t q = c[2];
      if (h < 1 || h > 4 || v < 1 || v > 4 || q >= 4) {
        streamingProgOk = false;
        break;
      }
      if (i == 0) {
        h0 = h;
        v0 = v;
      }
      if (h > maxH) maxH = h;
      if (v > maxV) maxV = v;
    }
    if (streamingProgOk) {
      if (h0 != maxH || v0 != maxV) streamingProgOk = false;
      if (numComps == 3 && ids[0] == 'R' && ids[1] == 'G' && ids[2] == 'B') streamingProgOk = false;
      if (numComps == 3 && adobeTransform == 0) streamingProgOk = false;
    }
  }

  out.fullResDecodable = streamingProgOk;
  out.decodable = true;
}

void probeJpegBytes(const uint8_t* data, size_t len, MangaImageProbe& out) {
  size_t pos = 2;
  int markersVisited = 0;
  int8_t adobeTransform = -1;
  while (pos + 2 <= len && markersVisited < 128) {
    markersVisited++;
    uint8_t b = data[pos++];
    if (b != 0xFF) continue;
    while (b == 0xFF) {
      if (pos >= len) return;
      b = data[pos++];
    }
    if (b == 0x00 || (b >= 0xD0 && b <= 0xD7) || b == 0x01) continue;
    if (b == 0xD9 || b == 0xDA) {
      out.headerComplete = true;
      return;
    }
    if (pos + 2 > len) return;
    const uint16_t segLen = readBE16(data + pos);
    if (segLen < 2) {
      out.headerComplete = true;
      return;
    }
    if (pos + segLen > len) return;  // Need more bytes

    const uint8_t* payload = data + pos + 2;
    const size_t payloadLen = static_cast<size_t>(segLen - 2);
    if (b == 0xEE && payloadLen >= 12 && memcmp(payload, "Adobe", 5) == 0) {
      adobeTransform = static_cast<int8_t>(payload[11]);
    } else if (b == 0xC0 || b == 0xC1 || b == 0xC2) {
      classifyJpegSof(payload, payloadLen, b == 0xC2, adobeTransform, out);
      return;
    } else if ((b >= 0xC3 && b <= 0xCF && b != 0xC4 && b != 0xC8 && b != 0xCC) || b == 0xCC) {
      out.headerComplete = true;
      return;
    }
    pos += segLen;
  }
}

void probeJpegHeader(HalFile& file, MangaImageProbe& out) {
  if (!file.seek(2)) return;  // Skip SOI (0xFF 0xD8)
  const size_t fileSize = file.size();
  size_t pos = 2;
  int markersVisited = 0;
  int8_t adobeTransform = -1;
  while (pos + 4 <= fileSize && markersVisited < 128) {
    markersVisited++;
    if (!file.seek(pos)) return;
    uint8_t b = 0;
    if (file.read(&b, 1) != 1) return;
    pos++;
    if (b != 0xFF) continue;
    while (b == 0xFF && pos < fileSize) {
      if (file.read(&b, 1) != 1) return;
      pos++;
    }
    if (b == 0x00 || (b >= 0xD0 && b <= 0xD7) || b == 0x01) continue;  // Stuffed byte / RST / TEM
    if (b == 0xD9 || b == 0xDA) {
      out.headerComplete = true;
      return;
    }

    uint8_t lenBuf[2];
    if (file.read(lenBuf, 2) != 2) return;
    const uint16_t segLen = readBE16(lenBuf);
    if (segLen < 2 || pos + segLen > fileSize) {
      out.headerComplete = true;
      return;
    }

    if (b == 0xEE && segLen >= 14) {
      uint8_t adobe[12];
      if (file.read(adobe, 12) == 12 && memcmp(adobe, "Adobe", 5) == 0) {
        adobeTransform = static_cast<int8_t>(adobe[11]);
      }
    } else if (b == 0xC0 || b == 0xC1 || b == 0xC2) {
      uint8_t sof[24] = {};
      const size_t payloadLen = static_cast<size_t>(segLen - 2);
      const size_t want = std::min(payloadLen, sizeof(sof));
      if (file.read(sof, want) != static_cast<int>(want)) return;
      classifyJpegSof(sof, want, b == 0xC2, adobeTransform, out);
      return;
    } else if ((b >= 0xC3 && b <= 0xCF && b != 0xC4 && b != 0xC8 && b != 0xCC) || b == 0xCC) {
      out.headerComplete = true;
      return;
    }

    pos += segLen;
  }
}

void probePngBytes(const uint8_t* hdr, size_t len, MangaImageProbe& out) {
  if (len < 29) return;
  out.headerComplete = true;
  if (memcmp(hdr + 12, "IHDR", 4) != 0) return;

  const uint32_t w = readBE32(hdr + 16);
  const uint32_t h = readBE32(hdr + 20);
  const uint8_t bitDepth = hdr[24];
  const uint8_t colorType = hdr[25];
  const uint8_t compression = hdr[26];
  const uint8_t filter = hdr[27];
  const uint8_t interlace = hdr[28];

  out.width = static_cast<int>(w);
  out.height = static_cast<int>(h);
  if (w == 0 || h == 0 || w > kPngAbsMaxWidth || h > kPngAbsMaxHeight) return;
  if (compression != 0 || filter != 0 || interlace != 0) return;

  uint32_t rawRowBytes = 0;
  switch (colorType) {
    case 0:  // grayscale
      if (bitDepth != 1 && bitDepth != 2 && bitDepth != 4 && bitDepth != 8 && bitDepth != 16) return;
      rawRowBytes = (bitDepth == 16) ? (w * 2) : (bitDepth == 8 ? w : (w * bitDepth + 7) / 8);
      break;
    case 2:  // RGB
      if (bitDepth != 8 && bitDepth != 16) return;
      rawRowBytes = w * ((bitDepth == 16) ? 6u : 3u);
      break;
    case 3:  // palette
      if (bitDepth != 1 && bitDepth != 2 && bitDepth != 4 && bitDepth != 8) return;
      rawRowBytes = (w * bitDepth + 7) / 8;
      break;
    case 4:  // gray+alpha
      if (bitDepth != 8 && bitDepth != 16) return;
      rawRowBytes = w * ((bitDepth == 16) ? 4u : 2u);
      break;
    case 6:  // RGBA
      if (bitDepth != 8 && bitDepth != 16) return;
      rawRowBytes = w * ((bitDepth == 16) ? 8u : 4u);
      break;
    default:
      return;
  }
  if (rawRowBytes > 16384) return;
  out.decodable = true;
  out.fullResDecodable = true;
  // Normal & B4/A4 manga PNGs (up to 2560x3840, e.g. 2150x3035) download & decode losslessly
  // directly; print-master mega PNGs (> 2560x3840, e.g. 4299x6071 6 MB) prefer crisp full-res
  // /data-saver/ JPEGs when available while remaining decodable if no fallback exists.
  out.oversizedForFastDownload = (w > kPngFastMaxWidth || h > kPngFastMaxHeight);
}

void probeWebpBytes(const uint8_t* data, size_t len, MangaImageProbe& out) {
  if (len < 20) return;
  size_t pos = 12;
  while (pos + 8 <= len) {
    const uint8_t* hdr = data + pos;
    const uint32_t chunkSize = readLE32(hdr + 4);
    const size_t dataPos = pos + 8;
    if (memcmp(hdr, "VP8 ", 4) == 0) {
      if (dataPos + 10 > len) return;
      out.headerComplete = true;
      const uint8_t* fh = data + dataPos;
      if ((fh[0] & 1U) == 0 && fh[3] == 0x9D && fh[4] == 0x01 && fh[5] == 0x2A) {
        const int w = static_cast<int>(readLE16(fh + 6) & 0x3FFFU);
        const int h = static_cast<int>(readLE16(fh + 8) & 0x3FFFU);
        out.width = w;
        out.height = h;
        if (w > 0 && h > 0 && w <= kWebpMaxWidth && h <= kWebpMaxHeight) {
          out.fullResDecodable = true;
          out.decodable = true;
        }
      }
      return;
    }
    if (memcmp(hdr, "VP8L", 4) == 0 || memcmp(hdr, "ANIM", 4) == 0 || memcmp(hdr, "ANMF", 4) == 0) {
      out.headerComplete = true;
      return;
    }
    if (memcmp(hdr, "VP8X", 4) == 0) {
      if (dataPos + 1 > len) return;
      if ((data[dataPos] & 0x02) != 0) {
        out.headerComplete = true;  // Animated WebP not supported
        return;
      }
    }
    const uint64_t padded = static_cast<uint64_t>(chunkSize) + (chunkSize & 1U);
    if (padded > len - dataPos) return;  // Need more bytes
    pos = dataPos + static_cast<size_t>(padded);
  }
}

// Stream a 1-bit BMP file onto a centered white pageWidth x pageHeight XTG page inside xtcOut.
bool appendBmpAsXtgPage(HalFile& bmpFile, HalFile& xtcOut, uint16_t pageWidth, uint16_t pageHeight,
                        xtc::PageTableEntry& outEntry, bool (*shouldCancel)(void*) = nullptr,
                        void* cancelCtx = nullptr) {
  if (!bmpFile.seek(0)) return false;
  uint8_t hdr[54];
  if (bmpFile.read(hdr, sizeof(hdr)) != static_cast<int>(sizeof(hdr))) return false;
  if (hdr[0] != 'B' || hdr[1] != 'M') return false;

  const uint32_t pixelOffset = readLE32(hdr + 10);
  const int32_t bmpW = readLE32Signed(hdr + 18);
  const int32_t bmpHSigned = readLE32Signed(hdr + 22);
  const uint16_t bpp = readLE16(hdr + 28);
  const bool topDown = bmpHSigned < 0;
  const int32_t bmpH = topDown ? -bmpHSigned : bmpHSigned;

  if (bpp != 1 || bmpW <= 0 || bmpH <= 0 || bmpW > 4096 || bmpH > 4096) {
    LOG_ERR("NEKO", "Unexpected 1-bit BMP header (%dx%d, bpp=%u)", bmpW, bmpH, bpp);
    return false;
  }

  const size_t bmpRowBytes = static_cast<size_t>(((bmpW + 31) / 32) * 4);
  const size_t xtgRowBytes = (static_cast<size_t>(pageWidth) + 7) / 8;
  const uint32_t xtgBitmapBytes = static_cast<uint32_t>(xtgRowBytes * pageHeight);

  auto bmpRow = makeUniqueNoThrow<uint8_t[]>(bmpRowBytes);
  auto outRow = makeUniqueNoThrow<uint8_t[]>(xtgRowBytes);
  if (!bmpRow || !outRow) {
    LOG_ERR("NEKO", "OOM allocating XTG row buffers");
    return false;
  }

  const uint64_t pageOffset = xtcOut.position();
  xtc::XtgPageHeader pageHdr{};
  pageHdr.magic = xtc::XTG_MAGIC;
  pageHdr.width = pageWidth;
  pageHdr.height = pageHeight;
  pageHdr.colorMode = 0;
  pageHdr.compression = 0;
  pageHdr.dataSize = xtgBitmapBytes;
  pageHdr.md5 = 0;

  if (xtcOut.write(reinterpret_cast<const uint8_t*>(&pageHdr), sizeof(pageHdr)) != sizeof(pageHdr)) {
    return false;
  }

  const int copyW = std::min<int>(bmpW, pageWidth);
  const int copyH = std::min<int>(bmpH, pageHeight);
  const int padLeft = (static_cast<int>(pageWidth) - copyW) / 2;
  const int padTop = (static_cast<int>(pageHeight) - copyH) / 2;
  const int srcOffsetX = (bmpW > pageWidth) ? ((bmpW - pageWidth) / 2) : 0;
  const int srcOffsetY = (bmpH > pageHeight) ? ((bmpH - pageHeight) / 2) : 0;

  for (int y = 0; y < static_cast<int>(pageHeight); ++y) {
    if ((y & 15) == 0 && shouldCancel && shouldCancel(cancelCtx)) {
      return false;
    }
    // Pure white background (1 = white, 0 = black in XTG 1-bit format)
    memset(outRow.get(), 0xFF, xtgRowBytes);

    if (y >= padTop && y < padTop + copyH) {
      const int srcY = srcOffsetY + (y - padTop);
      const int fileRow = topDown ? srcY : (bmpH - 1 - srcY);
      const size_t rowPos = static_cast<size_t>(pixelOffset) + static_cast<size_t>(fileRow) * bmpRowBytes;
      if (!bmpFile.seek(rowPos) || bmpFile.read(bmpRow.get(), bmpRowBytes) != static_cast<int>(bmpRowBytes)) {
        return false;
      }

      if (srcOffsetX == 0 && (padLeft & 7) == 0) {
        // Fast byte-aligned copy path (common when manga width fills the page)
        const int dstByteStart = padLeft >> 3;
        const int fullBytes = copyW >> 3;
        if (fullBytes > 0) {
          memcpy(outRow.get() + dstByteStart, bmpRow.get(), static_cast<size_t>(fullBytes));
        }
        const int remBits = copyW & 7;
        if (remBits > 0) {
          const uint8_t mask = static_cast<uint8_t>(0xFFU << (8 - remBits));
          outRow[dstByteStart + fullBytes] =
              static_cast<uint8_t>((bmpRow[fullBytes] & mask) | (0xFFU & ~mask));
        }
      } else {
        // Bit-exact centered blit when horizontally padded
        for (int x = 0; x < copyW; ++x) {
          const int sx = srcOffsetX + x;
          const uint8_t bit = (bmpRow[sx >> 3] >> (7 - (sx & 7))) & 1U;
          if (bit == 0) {
            const int dx = padLeft + x;
            outRow[dx >> 3] &= static_cast<uint8_t>(~(1U << (7 - (dx & 7))));
          }
        }
      }
    }

    if (xtcOut.write(outRow.get(), xtgRowBytes) != xtgRowBytes) {
      return false;
    }
  }

  outEntry.dataOffset = pageOffset;
  outEntry.dataSize = static_cast<uint32_t>(sizeof(pageHdr) + xtgBitmapBytes);
  outEntry.width = pageWidth;
  outEntry.height = pageHeight;
  return true;
}

}  // namespace

MangaImageFormat detectImageFormat(HalFile& file) {
  if (!file.seek(0)) return MangaImageFormat::UNKNOWN;
  uint8_t magic[12] = {};
  const int n = file.read(magic, sizeof(magic));
  file.seek(0);
  if (n < 3) return MangaImageFormat::UNKNOWN;

  if (magic[0] == 0xFF && magic[1] == 0xD8 && magic[2] == 0xFF) {
    return MangaImageFormat::JPEG;
  }
  if (n >= 8 && magic[0] == 0x89 && magic[1] == 0x50 && magic[2] == 0x4E && magic[3] == 0x47 && magic[4] == 0x0D &&
      magic[5] == 0x0A && magic[6] == 0x1A && magic[7] == 0x0A) {
    return MangaImageFormat::PNG;
  }
  if (n >= 12 && memcmp(magic, "RIFF", 4) == 0 && memcmp(magic + 8, "WEBP", 4) == 0) {
    return MangaImageFormat::WEBP;
  }
  return MangaImageFormat::UNKNOWN;
}

MangaImageProbe probeImageHeaderBytes(const uint8_t* data, size_t len) {
  MangaImageProbe out{};
  if (!data || len < 3) return out;
  if (data[0] == 0xFF && data[1] == 0xD8 && data[2] == 0xFF) {
    out.format = MangaImageFormat::JPEG;
    probeJpegBytes(data, len, out);
    return out;
  }
  if (len >= 8 && data[0] == 0x89 && data[1] == 0x50 && data[2] == 0x4E && data[3] == 0x47 && data[4] == 0x0D &&
      data[5] == 0x0A && data[6] == 0x1A && data[7] == 0x0A) {
    out.format = MangaImageFormat::PNG;
    probePngBytes(data, len, out);
    return out;
  }
  if (len >= 12 && memcmp(data, "RIFF", 4) == 0 && memcmp(data + 8, "WEBP", 4) == 0) {
    out.format = MangaImageFormat::WEBP;
    probeWebpBytes(data, len, out);
    return out;
  }
  if (len >= 12) {
    out.headerComplete = true;
  }
  return out;
}

MangaImageProbe probeImageFile(const std::string& srcPath) {
  MangaImageProbe out{};
  HalFile file;
  if (!Storage.openFileForRead("NEKO", srcPath, file)) return out;

  uint8_t prefix[256] = {};
  const int n = file.read(prefix, sizeof(prefix));
  if (n > 0) {
    out = probeImageHeaderBytes(prefix, static_cast<size_t>(n));
  }
  if (!out.headerComplete) {
    if (out.format == MangaImageFormat::JPEG) {
      probeJpegHeader(file, out);
    } else if (out.format == MangaImageFormat::WEBP) {
      int w = 0;
      int h = 0;
      if (WebpToBmpConverter::probeDimensions(file, w, h)) {
        out.width = w;
        out.height = h;
        out.headerComplete = true;
        out.fullResDecodable = true;
        out.decodable = true;
      }
    }
  }
  file.close();
  return out;
}

bool shouldEarlyRejectPrimary(const MangaImageProbe& probe) {
  return probe.headerComplete && (!probe.fullResDecodable || probe.oversizedForFastDownload);
}

bool shouldPreferFallback(const MangaImageProbe& primary, const MangaImageProbe& fallback) {
  if (!fallback.decodable) return false;
  const bool primaryFastFullRes = primary.fullResDecodable && !primary.oversizedForFastDownload;
  const bool fallbackFastFullRes = fallback.fullResDecodable && !fallback.oversizedForFastDownload;
  if (fallbackFastFullRes && !primaryFastFullRes) return true;
  if (!primary.decodable) return true;
  if (fallback.fullResDecodable && !primary.fullResDecodable) return true;
  if (fallback.fullResDecodable == primary.fullResDecodable && fallback.width > primary.width) return true;
  return false;
}

bool convertImageTo1BitBmp(const std::string& srcPath, const std::string& bmpPath, int maxWidth, int maxHeight,
                           bool (*shouldCancel)(void*), void* cancelCtx) {
  if (shouldCancel && shouldCancel(cancelCtx)) return false;
  HalFile inFile;
  if (!Storage.openFileForRead("NEKO", srcPath, inFile)) {
    LOG_ERR("NEKO", "Failed to open page image: %s", srcPath.c_str());
    return false;
  }

  const MangaImageFormat fmt = detectImageFormat(inFile);
  if (fmt == MangaImageFormat::UNKNOWN) {
    LOG_ERR("NEKO", "Unsupported image magic in: %s", srcPath.c_str());
    inFile.close();
    return false;
  }

  Storage.remove(bmpPath.c_str());
  HalFile bmpOut;
  if (!Storage.openFileForWrite("NEKO", bmpPath, bmpOut)) {
    LOG_ERR("NEKO", "Failed to open temp BMP: %s", bmpPath.c_str());
    inFile.close();
    return false;
  }

  bool ok = false;
  switch (fmt) {
    case MangaImageFormat::JPEG:
      ok = JpegToBmpConverter::jpegFileTo1BitBmpStreamWithSize(inFile, bmpOut, maxWidth, maxHeight, false, true,
                                                               shouldCancel, cancelCtx);
      break;
    case MangaImageFormat::PNG:
      ok = PngToBmpConverter::pngFileTo1BitBmpStreamWithSize(inFile, bmpOut, maxWidth, maxHeight, false, true,
                                                             shouldCancel, cancelCtx);
      break;
    case MangaImageFormat::WEBP:
      ok = WebpToBmpConverter::webpFileTo1BitBmpStreamWithSize(inFile, bmpOut, maxWidth, maxHeight, false, true,
                                                               shouldCancel, cancelCtx);
      break;
    default:
      ok = false;
      break;
  }

  bmpOut.close();
  inFile.close();
  if (!ok) {
    Storage.remove(bmpPath.c_str());
  }
  return ok;
}

uint16_t readXtcPageCount(const std::string& xtcPath, uint16_t* outWidth, uint16_t* outHeight) {
  if (outWidth) *outWidth = 0;
  if (outHeight) *outHeight = 0;
  if (xtcPath.empty() || !Storage.exists(xtcPath.c_str())) return 0;
  HalFile f;
  if (!Storage.openFileForRead("NEKO", xtcPath.c_str(), f)) return 0;

  const uint64_t fileSize = f.fileSize64();
  if (fileSize < sizeof(xtc::XtcHeader)) {
    f.close();
    return 0;
  }

  xtc::XtcHeader header{};
  if (f.read(reinterpret_cast<uint8_t*>(&header), sizeof(header)) != static_cast<int>(sizeof(header))) {
    f.close();
    return 0;
  }

  if ((header.magic != xtc::XTC_MAGIC && header.magic != xtc::XTCH_MAGIC) || header.pageCount == 0) {
    f.close();
    return 0;
  }

  const uint64_t tableBytes = static_cast<uint64_t>(header.pageCount) * sizeof(xtc::PageTableEntry);
  if (header.pageTableOffset < sizeof(xtc::XtcHeader) || header.pageTableOffset > fileSize ||
      tableBytes > fileSize - header.pageTableOffset) {
    f.close();
    return 0;
  }

  // Verify the final page table entry fits inside fileSize to catch truncated files.
  const uint64_t lastEntryOffset =
      header.pageTableOffset + static_cast<uint64_t>(header.pageCount - 1) * sizeof(xtc::PageTableEntry);
  xtc::PageTableEntry lastEntry{};
  const bool entryOk = f.seek64(lastEntryOffset) &&
                       f.read(reinterpret_cast<uint8_t*>(&lastEntry), sizeof(lastEntry)) ==
                           static_cast<int>(sizeof(lastEntry));
  f.close();
  if (!entryOk || lastEntry.dataSize == 0 || lastEntry.dataOffset > fileSize ||
      static_cast<uint64_t>(lastEntry.dataSize) > fileSize - lastEntry.dataOffset) {
    return 0;
  }

  if (outWidth) *outWidth = lastEntry.width;
  if (outHeight) *outHeight = lastEntry.height;
  return header.pageCount;
}

bool isOfflineChapterComplete(const std::string& xtcPath, uint16_t expectedPages, uint16_t minWidth) {
  uint16_t pageW = 0;
  const uint16_t existingPages = readXtcPageCount(xtcPath, &pageW);
  if (existingPages == 0) return false;
  if (minWidth > 0 && pageW < minWidth) return false;
  if (expectedPages == 0) return true;
  return chapterDownloadMeetsCompleteness(existingPages, expectedPages);
}

bool buildChapterXtc(const std::vector<std::string>& imagePaths, const std::string& tempBmpPath,
                     const std::string& outXtcPath, const std::string& title, const std::string& author,
                     uint16_t pageWidth, uint16_t pageHeight,
                     const std::function<void(size_t done, size_t total)>& onProgress, const bool* cancelFlag,
                     size_t* outPackedPages, bool (*shouldCancel)(void*), void* cancelCtx) {
  if (outPackedPages) *outPackedPages = 0;
  if (imagePaths.empty() || imagePaths.size() > 65535 || pageWidth == 0 || pageHeight == 0) {
    return false;
  }

  // Ensure parent directory exists
  const size_t lastSlash = outXtcPath.rfind('/');
  if (lastSlash != std::string::npos && lastSlash > 0) {
    const std::string parentDir = outXtcPath.substr(0, lastSlash);
    if (!Storage.ensureDirectoryExists(parentDir.c_str())) {
      LOG_ERR("NEKO", "Failed creating manga directory: %s", parentDir.c_str());
      return false;
    }
  }

  const std::string tmpXtcPath = outXtcPath + ".tmp";
  Storage.remove(tmpXtcPath.c_str());

  HalFile xtcOut;
  if (!Storage.openFileForWrite("NEKO", tmpXtcPath, xtcOut)) {
    LOG_ERR("NEKO", "Failed creating temp XTC: %s", tmpXtcPath.c_str());
    return false;
  }

  // Write placeholder XtcHeader (56 bytes) + metadata block (256 bytes) + reserved page table
  xtc::XtcHeader header{};
  header.magic = xtc::XTC_MAGIC;
  header.versionMajor = 1;
  header.versionMinor = 0;
  header.pageCount = 0;
  header.readDirection = 1;  // Manga RTL reading order
  header.hasMetadata = 1;
  header.hasThumbnails = 0;
  header.hasChapters = 0;
  header.currentPage = 0;
  header.metadataOffset = kMetadataOffset;
  header.pageTableOffset = kPageTableOffset;
  header.dataOffset = kPageTableOffset + static_cast<uint64_t>(imagePaths.size()) * sizeof(xtc::PageTableEntry);
  header.thumbOffset = 0;
  header.chapterOffset = 0;
  header.padding = 0;

  uint8_t metaBlock[kMetadataSize];
  memset(metaBlock, 0, sizeof(metaBlock));
  if (!title.empty()) {
    const size_t n = std::min<size_t>(title.size(), 127);
    memcpy(metaBlock, title.data(), n);
  }
  if (!author.empty()) {
    const size_t n = std::min<size_t>(author.size(), 63);
    memcpy(metaBlock + 128, author.data(), n);
  }

  bool ok = xtcOut.write(reinterpret_cast<const uint8_t*>(&header), sizeof(header)) == sizeof(header) &&
            xtcOut.write(metaBlock, sizeof(metaBlock)) == sizeof(metaBlock);

  const xtc::PageTableEntry emptyEntry{};
  for (size_t i = 0; ok && i < imagePaths.size(); ++i) {
    ok = xtcOut.write(reinterpret_cast<const uint8_t*>(&emptyEntry), sizeof(emptyEntry)) == sizeof(emptyEntry);
  }

  std::vector<xtc::PageTableEntry> packedEntries;
  packedEntries.reserve(imagePaths.size());

  auto isCancelled = [&]() -> bool {
    return (cancelFlag && *cancelFlag) || (shouldCancel && shouldCancel(cancelCtx));
  };

  for (size_t i = 0; ok && i < imagePaths.size(); ++i) {
    if (isCancelled()) {
      ok = false;
      break;
    }
    if (onProgress) onProgress(i, imagePaths.size());
    if (isCancelled()) {
      ok = false;
      break;
    }

    if (!convertImageTo1BitBmp(imagePaths[i], tempBmpPath, pageWidth, pageHeight, shouldCancel, cancelCtx)) {
      if (isCancelled()) {
        ok = false;
        break;
      }
      LOG_ERR("NEKO", "Skipping undecodable page %u/%u: %s", static_cast<unsigned>(i + 1),
              static_cast<unsigned>(imagePaths.size()), imagePaths[i].c_str());
      continue;
    }

    HalFile bmpIn;
    if (!Storage.openFileForRead("NEKO", tempBmpPath, bmpIn)) {
      Storage.remove(tempBmpPath.c_str());
      continue;
    }

    xtc::PageTableEntry entry{};
    const bool appended = appendBmpAsXtgPage(bmpIn, xtcOut, pageWidth, pageHeight, entry, shouldCancel, cancelCtx);
    bmpIn.close();
    Storage.remove(tempBmpPath.c_str());
    if (!appended) {
      ok = false;
      break;
    }
    packedEntries.push_back(entry);
  }

  if (ok && onProgress) onProgress(imagePaths.size(), imagePaths.size());

  if (!ok || packedEntries.empty()) {
    xtcOut.close();
    Storage.remove(tmpXtcPath.c_str());
    Storage.remove(tempBmpPath.c_str());
    return false;
  }

  // Patch final header and page table at the start of the temp XTC file
  header.pageCount = static_cast<uint16_t>(packedEntries.size());
  header.dataOffset = packedEntries.front().dataOffset;

  ok = xtcOut.seek(0) && xtcOut.write(reinterpret_cast<const uint8_t*>(&header), sizeof(header)) == sizeof(header) &&
       xtcOut.seek(static_cast<size_t>(kPageTableOffset));
  for (size_t i = 0; ok && i < packedEntries.size(); ++i) {
    ok = xtcOut.write(reinterpret_cast<const uint8_t*>(&packedEntries[i]), sizeof(xtc::PageTableEntry)) ==
         sizeof(xtc::PageTableEntry);
  }
  xtcOut.flush();
  xtcOut.close();

  if (!ok) {
    Storage.remove(tmpXtcPath.c_str());
    return false;
  }

  // Crash-safe atomic swap into final /Manga/<Series>/<Chapter>.xtc
  if (!Storage.replaceFile(tmpXtcPath.c_str(), outXtcPath.c_str())) {
    LOG_ERR("NEKO", "Failed atomic replaceFile -> %s", outXtcPath.c_str());
    Storage.remove(tmpXtcPath.c_str());
    return false;
  }

  if (outPackedPages) *outPackedPages = packedEntries.size();
  LOG_INF("NEKO", "Built XTC chapter (%u pages): %s", static_cast<unsigned>(packedEntries.size()), outXtcPath.c_str());
  return true;
}

}  // namespace neko
