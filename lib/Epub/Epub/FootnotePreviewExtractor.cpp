#include "FootnotePreviewExtractor.h"

#include <cstring>

#include "htmlEntities.h"

namespace {

bool isAsciiSpace(const char c) { return c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '\f'; }

bool isTagNameChar(const char c) {
  return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '_' ||
         c == ':';
}

bool endsWithBytes(const std::string& s, const char* suffix, const size_t suffixLen) {
  return s.size() >= suffixLen && memcmp(s.data() + s.size() - suffixLen, suffix, suffixLen) == 0;
}

bool stripTrailingBacklinkOrSpace(std::string& s) {
  if (s.empty()) return false;
  if (s.back() == ' ') {
    s.pop_back();
    return true;
  }
  // Common EPUB footnote return glyphs (with optional Unicode variation selectors).
  static constexpr const char* kSuffixes[] = {
      "\xEF\xB8\x8E",  // U+FE0E text variation selector
      "\xEF\xB8\x8F",  // U+FE0F emoji variation selector
      "\xE2\x86\xA9",  // U+21A9 ↩
      "\xE2\x86\x91",  // U+2191 ↑
      "\xE2\x86\xB5",  // U+21B5 ↵
      "\xE2\x8F\x8E",  // U+23CE ⏎
  };
  for (const char* suffix : kSuffixes) {
    const size_t len = strlen(suffix);
    if (endsWithBytes(s, suffix, len)) {
      s.resize(s.size() - len);
      return true;
    }
  }
  return false;
}

}  // namespace

FootnotePreviewExtractor::FootnotePreviewExtractor(std::string targetAnchor, const size_t maxBytes)
    : targetAnchor(std::move(targetAnchor)), maxBytes(maxBytes > 0 ? maxBytes : DEFAULT_MAX_BYTES) {
  preview.reserve(this->maxBytes <= 512 ? this->maxBytes : 512);
}

char FootnotePreviewExtractor::toLowerAscii(const char c) {
  return (c >= 'A' && c <= 'Z') ? static_cast<char>(c + ('a' - 'A')) : c;
}

bool FootnotePreviewExtractor::isBlockTag(const char* tag) {
  static constexpr const char* kBlocks[] = {
      "aside", "p",          "div",     "li", "dd", "dt", "section", "article", "blockquote",
      "tr",    "td",         "th",      "h1", "h2", "h3", "h4",      "h5",      "h6",
      "body",  "figcaption", "address", "hr", "ul", "ol", "dl",      "table",
  };
  for (const char* b : kBlocks) {
    if (strcmp(tag, b) == 0) return true;
  }
  return false;
}

bool FootnotePreviewExtractor::isSkipContentTag(const char* tag) {
  return strcmp(tag, "script") == 0 || strcmp(tag, "style") == 0 || strcmp(tag, "head") == 0 ||
         strcmp(tag, "title") == 0;
}

void FootnotePreviewExtractor::resetTagState() {
  tagClosing = false;
  tagSelfClosing = false;
  tagMatchedAnchor = false;
  tagHasOtherId = false;
  tagName[0] = '\0';
  tagNameLen = 0;
  attrName[0] = '\0';
  attrNameLen = 0;
  attrVal[0] = '\0';
  attrValLen = 0;
  attrQuote = 0;
}

void FootnotePreviewExtractor::finishAttribute() {
  if (attrNameLen == 0) return;
  attrName[attrNameLen] = '\0';
  attrVal[attrValLen] = '\0';

  if (strcmp(attrName, "id") == 0 || strcmp(attrName, "name") == 0 || strcmp(attrName, "xml:id") == 0) {
    if (!targetAnchor.empty() && targetAnchor.size() == attrValLen &&
        memcmp(attrVal, targetAnchor.data(), attrValLen) == 0) {
      tagMatchedAnchor = true;
    } else if (attrValLen > 0) {
      tagHasOtherId = true;
    }
  }

  attrNameLen = 0;
  attrValLen = 0;
}

void FootnotePreviewExtractor::onTagComplete() {
  finishAttribute();
  tagName[tagNameLen] = '\0';
  if (tagNameLen == 0) return;

  if (tagClosing) {
    if (isSkipContentTag(tagName)) {
      if (skipDepth > 0) skipDepth--;
      return;
    }
    if (skipDepth > 0) return;

    if (captureMode == CaptureMode::CAPTURE_ELEMENT) {
      if (strcmp(tagName, captureTag) == 0) {
        elementDepth--;
        if (elementDepth <= 0) {
          done = true;
          return;
        }
      }
      if (isBlockTag(tagName) && !preview.empty()) {
        pendingSpace = true;
      }
    } else if (captureMode == CaptureMode::CAPTURE_UNTIL_BLOCK_END) {
      if (isBlockTag(tagName)) {
        done = true;
      }
    }
    return;
  }

  // Opening or self-closing tag.
  if (isSkipContentTag(tagName)) {
    if (!tagSelfClosing) skipDepth++;
    return;
  }
  if (skipDepth > 0) return;

  if (captureMode == CaptureMode::SEARCHING) {
    const bool isMatch = !targetAnchor.empty() ? tagMatchedAnchor : (strcmp(tagName, "body") == 0);
    if (!isMatch) return;

    matched = true;
    if (!tagSelfClosing && isBlockTag(tagName)) {
      captureMode = CaptureMode::CAPTURE_ELEMENT;
      strncpy(captureTag, tagName, sizeof(captureTag) - 1);
      captureTag[sizeof(captureTag) - 1] = '\0';
      elementDepth = 1;
    } else {
      captureMode = CaptureMode::CAPTURE_UNTIL_BLOCK_END;
    }
    return;
  }

  if (captureMode == CaptureMode::CAPTURE_ELEMENT) {
    if (!tagSelfClosing && strcmp(tagName, captureTag) == 0) {
      if (strcmp(captureTag, "p") == 0) {
        // HTML5 implicit </p> before another <p>.
        done = true;
        return;
      }
      elementDepth++;
    }
    if ((strcmp(tagName, "br") == 0 || isBlockTag(tagName)) && !preview.empty()) {
      pendingSpace = true;
    }
    return;
  }

  // CAPTURE_UNTIL_BLOCK_END: inline/self-closing anchor inside or immediately
  // preceding a footnote block.
  if (isBlockTag(tagName)) {
    if (preview.empty() && !tagSelfClosing) {
      // Pattern: <a id="fn5"></a><p>Footnote body...</p>
      captureMode = CaptureMode::CAPTURE_ELEMENT;
      strncpy(captureTag, tagName, sizeof(captureTag) - 1);
      captureTag[sizeof(captureTag) - 1] = '\0';
      elementDepth = 1;
    } else {
      done = true;
    }
    return;
  }

  if (tagHasOtherId && !preview.empty()) {
    // Another anchored note started inside the same container.
    done = true;
    return;
  }

  if (strcmp(tagName, "br") == 0 && !preview.empty()) {
    pendingSpace = true;
  }
}

void FootnotePreviewExtractor::appendCodepoint(const uint32_t cp) {
  if (cp == 0 || cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF)) return;
  char encoded[4];
  size_t len = 0;
  if (cp < 0x80) {
    encoded[0] = static_cast<char>(cp);
    len = 1;
  } else if (cp < 0x800) {
    encoded[0] = static_cast<char>(0xC0 | (cp >> 6));
    encoded[1] = static_cast<char>(0x80 | (cp & 0x3F));
    len = 2;
  } else if (cp < 0x10000) {
    encoded[0] = static_cast<char>(0xE0 | (cp >> 12));
    encoded[1] = static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
    encoded[2] = static_cast<char>(0x80 | (cp & 0x3F));
    len = 3;
  } else {
    encoded[0] = static_cast<char>(0xF0 | (cp >> 18));
    encoded[1] = static_cast<char>(0x80 | ((cp >> 12) & 0x3F));
    encoded[2] = static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
    encoded[3] = static_cast<char>(0x80 | (cp & 0x3F));
    len = 4;
  }
  emitCodepointBytes(encoded, len);
}

void FootnotePreviewExtractor::emitCodepointBytes(const char* data, const size_t len) {
  if (done || len == 0) return;

  // Collapse ASCII whitespace & NBSP (U+00A0).
  if ((len == 1 && static_cast<unsigned char>(data[0]) <= 0x20) ||
      (len == 2 && static_cast<unsigned char>(data[0]) == 0xC2 && static_cast<unsigned char>(data[1]) == 0xA0)) {
    if (!preview.empty()) pendingSpace = true;
    return;
  }

  // Drop soft hyphen (U+00AD) and zero-width formatting characters (U+200B..U+200F).
  if (len == 2 && static_cast<unsigned char>(data[0]) == 0xC2 && static_cast<unsigned char>(data[1]) == 0xAD) {
    return;
  }
  if (len == 3 && static_cast<unsigned char>(data[0]) == 0xE2 && static_cast<unsigned char>(data[1]) == 0x80 &&
      static_cast<unsigned char>(data[2]) >= 0x8B && static_cast<unsigned char>(data[2]) <= 0x8F) {
    return;
  }

  const size_t spaceBytes = (pendingSpace && !preview.empty()) ? 1 : 0;
  if (preview.size() + spaceBytes + len > maxBytes) {
    truncated = true;
    done = true;
    return;
  }

  if (spaceBytes != 0) {
    preview.push_back(' ');
    pendingSpace = false;
  }
  preview.append(data, len);
}

void FootnotePreviewExtractor::emitUtf8Bytes(const char* data, const size_t len) {
  for (size_t i = 0; i < len && !done; i++) {
    const uint8_t b = static_cast<uint8_t>(data[i]);
    if (utf8Expected == 0) {
      if (b < 0x80) {
        const char ch = static_cast<char>(b);
        emitCodepointBytes(&ch, 1);
      } else if ((b & 0xE0) == 0xC0) {
        utf8Buf[0] = static_cast<char>(b);
        utf8Len = 1;
        utf8Expected = 2;
      } else if ((b & 0xF0) == 0xE0) {
        utf8Buf[0] = static_cast<char>(b);
        utf8Len = 1;
        utf8Expected = 3;
      } else if ((b & 0xF8) == 0xF0) {
        utf8Buf[0] = static_cast<char>(b);
        utf8Len = 1;
        utf8Expected = 4;
      }
      // Stray continuation bytes are ignored.
    } else if ((b & 0xC0) == 0x80) {
      utf8Buf[utf8Len++] = static_cast<char>(b);
      if (utf8Len == utf8Expected) {
        emitCodepointBytes(utf8Buf, utf8Len);
        utf8Len = 0;
        utf8Expected = 0;
      }
    } else {
      // Malformed sequence: discard incomplete bytes and reprocess this byte.
      utf8Len = 0;
      utf8Expected = 0;
      i--;
    }
  }
}

void FootnotePreviewExtractor::flushEntityAsLiteral() {
  if (!inEntity) return;
  inEntity = false;
  const uint8_t len = entityLen;
  entityLen = 0;
  if (len > 0) emitUtf8Bytes(entityBuf, len);
}

void FootnotePreviewExtractor::resolveEntity() {
  inEntity = false;
  const uint8_t len = entityLen;
  entityLen = 0;
  if (len < 3) {
    emitUtf8Bytes(entityBuf, len);
    return;
  }

  // Numeric entity: &#123; or &#x1F;
  if (entityBuf[1] == '#') {
    uint32_t cp = 0;
    bool ok = false;
    if (len >= 4 && (entityBuf[2] == 'x' || entityBuf[2] == 'X')) {
      for (uint8_t i = 3; i + 1 < len; i++) {
        const char c = entityBuf[i];
        uint32_t d = 0;
        if (c >= '0' && c <= '9') {
          d = static_cast<uint32_t>(c - '0');
        } else if (c >= 'a' && c <= 'f') {
          d = static_cast<uint32_t>(10 + (c - 'a'));
        } else if (c >= 'A' && c <= 'F') {
          d = static_cast<uint32_t>(10 + (c - 'A'));
        } else {
          ok = false;
          break;
        }
        cp = (cp << 4) | d;
        ok = true;
        if (cp > 0x10FFFF) {
          ok = false;
          break;
        }
      }
    } else {
      for (uint8_t i = 2; i + 1 < len; i++) {
        const char c = entityBuf[i];
        if (c < '0' || c > '9') {
          ok = false;
          break;
        }
        cp = cp * 10u + static_cast<uint32_t>(c - '0');
        ok = true;
        if (cp > 0x10FFFF) {
          ok = false;
          break;
        }
      }
    }
    if (ok) {
      appendCodepoint(cp);
      return;
    }
    emitUtf8Bytes(entityBuf, len);
    return;
  }

  if (const char* decoded = lookupHtmlEntity(entityBuf, len)) {
    emitUtf8Bytes(decoded, strlen(decoded));
    return;
  }

  emitUtf8Bytes(entityBuf, len);
}

void FootnotePreviewExtractor::processTextByte(const uint8_t b) {
  if (captureMode == CaptureMode::SEARCHING || skipDepth > 0 || done) return;
  const char c = static_cast<char>(b);

  if (inEntity) {
    if (c == ';') {
      if (entityLen < sizeof(entityBuf) - 1) {
        entityBuf[entityLen++] = ';';
        entityBuf[entityLen] = '\0';
        resolveEntity();
      } else {
        flushEntityAsLiteral();
        emitUtf8Bytes(&c, 1);
      }
      return;
    }
    if (c == '&') {
      flushEntityAsLiteral();
      inEntity = true;
      entityBuf[0] = '&';
      entityLen = 1;
      return;
    }
    if (isAsciiSpace(c) || entityLen >= sizeof(entityBuf) - 2) {
      flushEntityAsLiteral();
      emitUtf8Bytes(&c, 1);
      return;
    }
    entityBuf[entityLen++] = c;
    return;
  }

  if (c == '&') {
    inEntity = true;
    entityBuf[0] = '&';
    entityLen = 1;
    return;
  }

  emitUtf8Bytes(&c, 1);
}

bool FootnotePreviewExtractor::feed(const uint8_t* data, const size_t len) {
  if (!data || len == 0) return !done;

  for (size_t i = 0; i < len && !done; i++) {
    if (++bytesScanned > MAX_SCAN_BYTES) {
      done = true;
      break;
    }
    const uint8_t b = data[i];
    const char c = static_cast<char>(b);

    switch (parseState) {
      case ParseState::TEXT:
        if (c == '<') {
          flushEntityAsLiteral();
          resetTagState();
          parseState = ParseState::TAG_OPEN;
        } else {
          processTextByte(b);
        }
        break;

      case ParseState::TAG_OPEN:
        if (c == '/') {
          tagClosing = true;
          parseState = ParseState::TAG_NAME;
        } else if (c == '!') {
          commentDashCount = 0;
          parseState = ParseState::COMMENT_START_1;
        } else if (c == '?') {
          parseState = ParseState::DECL_OR_PI;
        } else if (isTagNameChar(c)) {
          tagName[tagNameLen++] = toLowerAscii(c);
          parseState = ParseState::TAG_NAME;
        } else {
          // Stray '<' in text.
          processTextByte('<');
          parseState = ParseState::TEXT;
          if (c == '<') {
            resetTagState();
            parseState = ParseState::TAG_OPEN;
          } else {
            processTextByte(b);
          }
        }
        break;

      case ParseState::TAG_NAME:
        if (isTagNameChar(c)) {
          if (static_cast<size_t>(tagNameLen) + 1 < sizeof(tagName)) {
            tagName[tagNameLen++] = toLowerAscii(c);
          }
        } else if (c == '>') {
          onTagComplete();
          parseState = ParseState::TEXT;
        } else if (c == '/') {
          tagSelfClosing = true;
          parseState = ParseState::TAG_SPACE;
        } else {
          parseState = ParseState::TAG_SPACE;
        }
        break;

      case ParseState::TAG_SPACE:
        if (c == '>') {
          onTagComplete();
          parseState = ParseState::TEXT;
        } else if (c == '/') {
          tagSelfClosing = true;
        } else if (!isAsciiSpace(c)) {
          attrNameLen = 0;
          attrValLen = 0;
          if (static_cast<size_t>(attrNameLen) + 1 < sizeof(attrName)) {
            attrName[attrNameLen++] = toLowerAscii(c);
          }
          parseState = ParseState::ATTR_NAME;
        }
        break;

      case ParseState::ATTR_NAME:
        if (c == '=') {
          parseState = ParseState::ATTR_BEFORE_VAL;
        } else if (c == '>') {
          onTagComplete();
          parseState = ParseState::TEXT;
        } else if (c == '/') {
          finishAttribute();
          tagSelfClosing = true;
          parseState = ParseState::TAG_SPACE;
        } else if (isAsciiSpace(c)) {
          parseState = ParseState::ATTR_AFTER_NAME;
        } else if (static_cast<size_t>(attrNameLen) + 1 < sizeof(attrName)) {
          attrName[attrNameLen++] = toLowerAscii(c);
        }
        break;

      case ParseState::ATTR_AFTER_NAME:
        if (c == '=') {
          parseState = ParseState::ATTR_BEFORE_VAL;
        } else if (c == '>') {
          onTagComplete();
          parseState = ParseState::TEXT;
        } else if (c == '/') {
          finishAttribute();
          tagSelfClosing = true;
          parseState = ParseState::TAG_SPACE;
        } else if (!isAsciiSpace(c)) {
          finishAttribute();
          attrNameLen = 0;
          attrValLen = 0;
          attrName[attrNameLen++] = toLowerAscii(c);
          parseState = ParseState::ATTR_NAME;
        }
        break;

      case ParseState::ATTR_BEFORE_VAL:
        if (c == '"' || c == '\'') {
          attrQuote = c;
          attrValLen = 0;
          parseState = ParseState::ATTR_VAL_QUOTED;
        } else if (c == '>') {
          onTagComplete();
          parseState = ParseState::TEXT;
        } else if (!isAsciiSpace(c)) {
          attrValLen = 0;
          attrVal[attrValLen++] = c;
          parseState = ParseState::ATTR_VAL_UNQUOTED;
        }
        break;

      case ParseState::ATTR_VAL_QUOTED:
        if (c == attrQuote) {
          finishAttribute();
          parseState = ParseState::TAG_SPACE;
        } else if (static_cast<size_t>(attrValLen) + 1 < sizeof(attrVal)) {
          attrVal[attrValLen++] = c;
        }
        break;

      case ParseState::ATTR_VAL_UNQUOTED:
        if (isAsciiSpace(c)) {
          finishAttribute();
          parseState = ParseState::TAG_SPACE;
        } else if (c == '>') {
          onTagComplete();
          parseState = ParseState::TEXT;
        } else if (static_cast<size_t>(attrValLen) + 1 < sizeof(attrVal)) {
          attrVal[attrValLen++] = c;
        }
        break;

      case ParseState::COMMENT_START_1:
        if (c == '-') {
          parseState = ParseState::COMMENT_START_2;
        } else if (c == '>') {
          parseState = ParseState::TEXT;
        } else {
          parseState = ParseState::DECL_OR_PI;
        }
        break;

      case ParseState::COMMENT_START_2:
        if (c == '-') {
          commentDashCount = 0;
          parseState = ParseState::COMMENT_BODY;
        } else if (c == '>') {
          parseState = ParseState::TEXT;
        } else {
          parseState = ParseState::DECL_OR_PI;
        }
        break;

      case ParseState::COMMENT_BODY:
        if (c == '-') {
          if (commentDashCount < 2) commentDashCount++;
        } else if (c == '>' && commentDashCount >= 2) {
          parseState = ParseState::TEXT;
        } else {
          commentDashCount = 0;
        }
        break;

      case ParseState::DECL_OR_PI:
        if (c == '>') {
          parseState = ParseState::TEXT;
        }
        break;
    }
  }

  return !done;
}

void FootnotePreviewExtractor::finish() {
  if (finished) return;
  finished = true;
  flushEntityAsLiteral();
  utf8Len = 0;
  utf8Expected = 0;

  while (stripTrailingBacklinkOrSpace(preview)) {
  }

  if (truncated && preview.size() > 32) {
    const size_t minCut = preview.size() > 24 ? preview.size() - 24 : 0;
    const size_t lastSpace = preview.rfind(' ');
    if (lastSpace != std::string::npos && lastSpace >= minCut) {
      preview.resize(lastSpace);
    }
    while (stripTrailingBacklinkOrSpace(preview)) {
    }
  }
}
