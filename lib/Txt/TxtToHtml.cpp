#include "TxtToHtml.h"

#include <FsHelpers.h>
#include <Logging.h>
#include <Memory.h>

#include <algorithm>
#include <cstring>

namespace {
// Windows-1252 codepoints for 0x80..0x9F (0xA0..0xFF match Unicode U+00A0..U+00FF).
constexpr uint16_t WIN1252_80_9F[32] = {
    0x20AC, 0xFFFD, 0x201A, 0x0192, 0x201E, 0x2026, 0x2020, 0x2021, 0x02C6, 0x2030, 0x0160,
    0x2039, 0x0152, 0xFFFD, 0x017D, 0xFFFD, 0xFFFD, 0x2018, 0x2019, 0x201C, 0x201D, 0x2022,
    0x2013, 0x2014, 0x02DC, 0x2122, 0x0161, 0x203A, 0x0153, 0xFFFD, 0x017E, 0x0178,
};

uint32_t decodeWin1252(const uint8_t b) { return b < 0xA0 ? WIN1252_80_9F[b - 0x80] : static_cast<uint32_t>(b); }

enum class ChunkUtf8 : uint8_t { PureAscii, ValidUtf8, Invalid };

ChunkUtf8 classifyUtf8Chunk(const uint8_t* data, const int len, const bool allowTruncatedTail) {
  bool sawHigh = false;
  for (int i = 0; i < len;) {
    const uint8_t b = data[i];
    if (b < 0x80) {
      ++i;
      continue;
    }
    sawHigh = true;
    int need = 0;
    uint32_t cp = 0;
    if (b >= 0xC2 && b <= 0xDF) {
      need = 2;
      cp = b & 0x1F;
    } else if (b >= 0xE0 && b <= 0xEF) {
      need = 3;
      cp = b & 0x0F;
    } else if (b >= 0xF0 && b <= 0xF4) {
      need = 4;
      cp = b & 0x07;
    } else {
      return ChunkUtf8::Invalid;
    }
    if (i + need > len) {
      if (!allowTruncatedTail) return ChunkUtf8::Invalid;
      for (int k = 1; i + k < len; ++k) {
        if ((data[i + k] & 0xC0) != 0x80) return ChunkUtf8::Invalid;
      }
      break;
    }
    for (int k = 1; k < need; ++k) {
      if ((data[i + k] & 0xC0) != 0x80) return ChunkUtf8::Invalid;
      cp = (cp << 6) | (data[i + k] & 0x3F);
    }
    const uint32_t minimum = need == 2 ? 0x80u : need == 3 ? 0x800u : 0x10000u;
    if (cp < minimum || cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF) || cp == 0xFFFE || cp == 0xFFFF) {
      return ChunkUtf8::Invalid;
    }
    i += need;
  }
  return sawHigh ? ChunkUtf8::ValidUtf8 : ChunkUtf8::PureAscii;
}
}  // namespace

const char* TxtToHtml::cacheVersionTag(std::string_view filename) {
  return FsHelpers::hasMarkdownExtension(filename) ? "<!-- MD_CACHE_VERSION: 2 -->" : "<!-- TXT_CACHE_VERSION: 2 -->";
}

size_t TxtToHtml::escapedHtmlSize(const std::string_view text) {
  size_t size = 0;
  for (const char c : text) {
    size += c == '&' ? 5 : (c == '<' || c == '>') ? 4 : 1;
  }
  return size;
}

void TxtToHtml::appendEscapedHtml(std::string& out, const std::string_view text) {
  TxtToHtml::streamEscapedHtml([&out](std::string_view fragment) { out.append(fragment); }, text);
}

bool TxtToHtml::stream(std::string_view filename, void* readerCtx, int (*readFn)(void* ctx, uint8_t* buf, size_t size),
                       Print& out) {
  constexpr size_t IN_BUF_SIZE = 8192;
  constexpr size_t OUT_BUF_SIZE = 8192;

  auto inBuf = makeUniqueNoThrow<uint8_t[]>(IN_BUF_SIZE);
  auto outBuf = makeUniqueNoThrow<uint8_t[]>(OUT_BUF_SIZE);
  if (!inBuf || !outBuf) {
    LOG_ERR("TXT", "OOM: TXT/MD HTML streaming buffers");
    return false;
  }

  size_t outPos = 0;
  bool outputOk = true;
  auto flushOut = [&]() {
    if (outPos > 0) {
      const size_t written = out.write(outBuf.get(), outPos);
      outputOk = outputOk && (written == outPos);
      outPos = 0;
    }
  };

  auto writeByte = [&](uint8_t b) {
    outBuf[outPos++] = b;
    if (outPos == OUT_BUF_SIZE) flushOut();
  };

  auto writeStr = [&](std::string_view s) {
    for (char c : s) {
      writeByte(static_cast<uint8_t>(c));
    }
  };

  writeStr("<?xml version=\"1.0\" encoding=\"utf-8\"?>\n");
  writeStr(cacheVersionTag(filename));
  writeByte('\n');
  writeStr("<!DOCTYPE html>\n<html>\n<head><title>");
  std::string title = FsHelpers::getFileNameWithoutExtension(filename);
  TxtToHtml::streamEscapedHtml(writeStr, title);
  writeStr("</title></head>\n<body>\n");

  enum class Encoding : uint8_t { Auto, Utf8, Windows1252, Utf16Le, Utf16Be };
  Encoding encoding = Encoding::Auto;
  bool isStart = true;
  bool atLineStart = true;
  size_t pendingSpaces = 0;
  int bytesRead = 0;

  auto writeUtf8Codepoint = [&](uint32_t codepoint) {
    if (codepoint > 0x10FFFF || (codepoint >= 0xD800 && codepoint <= 0xDFFF) || codepoint == 0xFFFE ||
        codepoint == 0xFFFF) {
      codepoint = 0xFFFD;
    }
    if (codepoint < 0x80) {
      writeByte(static_cast<uint8_t>(codepoint));
    } else if (codepoint < 0x800) {
      writeByte(static_cast<uint8_t>(0xC0 | (codepoint >> 6)));
      writeByte(static_cast<uint8_t>(0x80 | (codepoint & 0x3F)));
    } else if (codepoint < 0x10000) {
      writeByte(static_cast<uint8_t>(0xE0 | (codepoint >> 12)));
      writeByte(static_cast<uint8_t>(0x80 | ((codepoint >> 6) & 0x3F)));
      writeByte(static_cast<uint8_t>(0x80 | (codepoint & 0x3F)));
    } else {
      writeByte(static_cast<uint8_t>(0xF0 | (codepoint >> 18)));
      writeByte(static_cast<uint8_t>(0x80 | ((codepoint >> 12) & 0x3F)));
      writeByte(static_cast<uint8_t>(0x80 | ((codepoint >> 6) & 0x3F)));
      writeByte(static_cast<uint8_t>(0x80 | (codepoint & 0x3F)));
    }
  };

  auto emitCodepoint = [&](uint32_t codepoint) {
    if (codepoint == '\r') return;

    if (codepoint == '\n') {
      pendingSpaces = 0;
      writeStr("<br />");
      atLineStart = true;
      return;
    }

    if (codepoint == ' ') {
      if (atLineStart) {
        writeStr("&#160;");
      } else {
        pendingSpaces++;
      }
      return;
    }

    if (pendingSpaces > 0) {
      for (size_t s = 0; s < pendingSpaces - 1; s++) {
        writeStr("&#160;");
      }
      writeByte(' ');
      pendingSpaces = 0;
    }
    atLineStart = false;

    if (codepoint == '&' || codepoint == '<' || codepoint == '>') {
      const char special = static_cast<char>(codepoint);
      TxtToHtml::streamEscapedHtml(writeStr, std::string_view(&special, 1));
    } else if (codepoint < 0x20 && codepoint != '\t') {
      writeByte(' ');
    } else {
      writeUtf8Codepoint(codepoint);
    }
  };

  // UTF-8 sequence state (sequences may span reads).
  size_t seqLen = 0;
  size_t seqNeed = 0;
  uint32_t cp = 0;
  auto abandonUtf8 = [&]() {
    if (seqNeed > 0) emitCodepoint(0xFFFD);
    seqLen = seqNeed = 0;
  };

  // UTF-16 streaming state (code units and surrogate pairs may span reads).
  bool hasPendingByte = false;
  uint8_t pendingByte = 0;
  uint16_t highSurrogate = 0;
  auto emitUtf16Unit = [&](const uint16_t unit) {
    if (highSurrogate != 0) {
      if (unit >= 0xDC00 && unit <= 0xDFFF) {
        const uint32_t pair =
            0x10000u + ((static_cast<uint32_t>(highSurrogate - 0xD800u) << 10) | static_cast<uint32_t>(unit - 0xDC00u));
        highSurrogate = 0;
        emitCodepoint(pair);
        return;
      }
      highSurrogate = 0;
      emitCodepoint(0xFFFD);
    }
    if (unit >= 0xD800 && unit <= 0xDBFF) {
      highSurrogate = unit;
    } else if (unit >= 0xDC00 && unit <= 0xDFFF) {
      emitCodepoint(0xFFFD);
    } else {
      emitCodepoint(unit);
    }
  };

  while ((bytesRead = readFn(readerCtx, inBuf.get(), IN_BUF_SIZE)) > 0) {
    int startIdx = 0;
    if (isStart) {
      isStart = false;
      if (bytesRead >= 3 && inBuf[0] == 0xEF && inBuf[1] == 0xBB && inBuf[2] == 0xBF) {
        encoding = Encoding::Utf8;
        startIdx = 3;
      } else if (bytesRead >= 2 && inBuf[0] == 0xFF && inBuf[1] == 0xFE) {
        encoding = Encoding::Utf16Le;
        startIdx = 2;
      } else if (bytesRead >= 2 && inBuf[0] == 0xFE && inBuf[1] == 0xFF) {
        encoding = Encoding::Utf16Be;
        startIdx = 2;
      }
    }

    if (encoding == Encoding::Auto) {
      const ChunkUtf8 kind =
          classifyUtf8Chunk(inBuf.get() + startIdx, bytesRead - startIdx, bytesRead == static_cast<int>(IN_BUF_SIZE));
      if (kind == ChunkUtf8::Invalid) {
        encoding = Encoding::Windows1252;
      } else if (kind == ChunkUtf8::ValidUtf8) {
        encoding = Encoding::Utf8;
      }
    }

    if (encoding == Encoding::Utf16Le || encoding == Encoding::Utf16Be) {
      const bool le = (encoding == Encoding::Utf16Le);
      for (int i = startIdx; i < bytesRead; i++) {
        if (!hasPendingByte) {
          pendingByte = inBuf[i];
          hasPendingByte = true;
        } else {
          const uint8_t b0 = pendingByte;
          const uint8_t b1 = inBuf[i];
          hasPendingByte = false;
          const uint16_t unit = le ? static_cast<uint16_t>(b0 | (b1 << 8)) : static_cast<uint16_t>((b0 << 8) | b1);
          emitUtf16Unit(unit);
        }
      }
      continue;
    }

    if (encoding == Encoding::Windows1252) {
      for (int i = startIdx; i < bytesRead; i++) {
        const uint8_t b = inBuf[i];
        emitCodepoint(b < 0x80 ? b : decodeWin1252(b));
      }
      continue;
    }

    // UTF-8 (or pure ASCII so far): validate sequences so expat never fails.
    for (int i = startIdx; i < bytesRead; i++) {
      const uint8_t b = inBuf[i];
      if (seqNeed > 0) {
        if ((b & 0xC0) == 0x80) {
          ++seqLen;
          cp = (cp << 6) | (b & 0x3F);
          if (seqLen == seqNeed) {
            const uint32_t minimum = seqNeed == 2 ? 0x80u : seqNeed == 3 ? 0x800u : 0x10000u;
            const bool valid =
                cp >= minimum && cp <= 0x10FFFF && !(cp >= 0xD800 && cp <= 0xDFFF) && cp != 0xFFFE && cp != 0xFFFF;
            emitCodepoint(valid ? cp : 0xFFFD);
            seqLen = seqNeed = 0;
          }
          continue;
        }
        abandonUtf8();
      }

      if (b < 0x80) {
        emitCodepoint(b);
      } else if (b >= 0xC2 && b <= 0xF4) {
        seqLen = 1;
        seqNeed = b <= 0xDF ? 2 : b <= 0xEF ? 3 : 4;
        cp = b & (b <= 0xDF ? 0x1F : b <= 0xEF ? 0x0F : 0x07);
      } else {
        emitCodepoint(0xFFFD);
      }
    }
  }
  abandonUtf8();
  if (highSurrogate != 0) emitCodepoint(0xFFFD);
  if (hasPendingByte) emitCodepoint(0xFFFD);

  if (bytesRead < 0) {
    LOG_ERR("TXT", "Read error while streaming TXT/MD: %.*s", static_cast<int>(filename.size()), filename.data());
    return false;
  }

  writeStr("\n</body>\n</html>\n");
  flushOut();
  if (!outputOk) {
    LOG_ERR("TXT", "Failed to stream complete HTML (write error or disk full)");
    return false;
  }
  return true;
}

bool TxtToHtml::stream(std::string_view filename, std::string_view content, Print& out) {
  struct ViewReader {
    std::string_view s;
    size_t pos = 0;
  } reader{content, 0};

  return stream(
      filename, &reader,
      [](void* ctx, uint8_t* buf, size_t size) -> int {
        auto* r = static_cast<ViewReader*>(ctx);
        if (r->pos >= r->s.size()) return 0;
        const size_t n = std::min(size, r->s.size() - r->pos);
        memcpy(buf, r->s.data() + r->pos, n);
        r->pos += n;
        return static_cast<int>(n);
      },
      out);
}
