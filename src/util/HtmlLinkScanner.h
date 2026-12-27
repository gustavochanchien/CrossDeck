#pragma once

#include <algorithm>
#include <cctype>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
#include <string_view>
#include <vector>

// Pure header-only streaming HTML link scanner for PluginCatalogActivity
// ("format": "html", capability "catalog.html_links").
//
// Reads arbitrary HTML bytes in small chunks (2 KB read buffer) with zero
// full-page DOM allocation and zero bare `new`, safe on 380 KB SRAM ESP32-C3.
namespace html_links {

struct Link {
  std::string url;    // Resolved absolute http(s) URL (without #fragment)
  std::string label;  // Tag-stripped, entity-decoded, trimmed anchor label
  std::string ext;    // Uppercase extension without dot for downloadable files (e.g. "EPUB")
  bool isFolder = false;
};

struct Options {
  std::string baseUrl;                  // Current page URL for relative resolution and skipSelf
  bool skipSelf = true;                 // Drop links resolving to baseUrl itself
  bool skipParent = true;               // Drop literal ".", "./", "..", "../" links
  bool deduplicate = true;              // Drop duplicate resolved URLs within a page
  std::vector<std::string> extensions;  // Allowed file extensions (case-insensitive); empty => defaults
};

namespace detail {

inline bool isAsciiSpace(const char c) {
  return c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '\v' || c == '\f';
}

inline char asciiLower(const char c) { return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c; }

inline char asciiUpper(const char c) { return (c >= 'a' && c <= 'z') ? static_cast<char>(c - 'a' + 'A') : c; }

inline bool isAsciiAlpha(const char c) { return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z'); }

inline bool isAsciiAlnum(const char c) { return isAsciiAlpha(c) || (c >= '0' && c <= '9'); }

inline int hexDigitValue(const char c) {
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'a' && c <= 'f') return c - 'a' + 10;
  if (c >= 'A' && c <= 'F') return c - 'A' + 10;
  return -1;
}

inline bool equalsIgnoreCase(std::string_view a, std::string_view b) {
  if (a.size() != b.size()) return false;
  for (size_t i = 0; i < a.size(); ++i) {
    if (asciiLower(a[i]) != asciiLower(b[i])) return false;
  }
  return true;
}

inline bool endsWithIgnoreCase(std::string_view str, std::string_view suffix) {
  if (str.size() < suffix.size()) return false;
  return equalsIgnoreCase(str.substr(str.size() - suffix.size()), suffix);
}

inline bool startsWithIgnoreCase(std::string_view str, std::string_view prefix) {
  if (str.size() < prefix.size()) return false;
  return equalsIgnoreCase(str.substr(0, prefix.size()), prefix);
}

inline std::string_view trimAscii(std::string_view s) {
  while (!s.empty() && isAsciiSpace(s.front())) s.remove_prefix(1);
  while (!s.empty() && isAsciiSpace(s.back())) s.remove_suffix(1);
  return s;
}

inline void appendUtf8(std::string& out, const uint32_t cp) {
  if (cp == 0 || cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF)) return;
  if (cp <= 0x7F) {
    out.push_back(static_cast<char>(cp));
  } else if (cp <= 0x7FF) {
    out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
    out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
  } else if (cp <= 0xFFFF) {
    out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
    out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
    out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
  } else {
    out.push_back(static_cast<char>(0xF0 | (cp >> 18)));
    out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
    out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
    out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
  }
}

// Truncates a UTF-8 string cleanly on a codepoint boundary to <= maxBytes.
inline void truncateUtf8(std::string& s, const size_t maxBytes) {
  if (s.size() <= maxBytes) return;
  size_t len = maxBytes;
  while (len > 0 && (static_cast<unsigned char>(s[len]) & 0xC0) == 0x80) --len;
  s.resize(len);
}

inline uint64_t fnv1a64(std::string_view s) {
  uint64_t h = 14695981039346656037ULL;
  for (const char c : s) {
    h ^= static_cast<uint8_t>(c);
    h *= 1099511628211ULL;
  }
  return h;
}

inline bool isApacheSortQuery(std::string_view query) {
  // Apache mod_autoindex column sort links: "?C=N;O=D", "?C=M;O=A", etc.
  if (query.size() < 8 || query[0] != '?') return false;
  if (query[1] != 'C' || query[2] != '=') return false;
  const char col = query[3];
  if (col != 'N' && col != 'M' && col != 'S' && col != 'D') return false;
  if (query[4] != ';' && query[4] != '&') return false;
  return query[5] == 'O' && query[6] == '=' && (query[7] == 'A' || query[7] == 'D') && query.size() == 8;
}

inline constexpr const char* const DEFAULT_EXTENSIONS[] = {
    ".epub", ".xtc", ".xtch", ".txt", ".md",
};

// Non-HTML asset/binary extensions skipped when classifying navigable pages.
// Explicit `options.extensions` matches run first, so configuring e.g. ".pdf"
// in device.json overrides this skip list.
inline constexpr const char* const NOISE_EXTENSIONS[] = {
    ".css",  ".js",   ".mjs",  ".cjs", ".map",    ".png", ".jpg",  ".jpeg", ".gif",  ".webp", ".bmp",  ".svg", ".ico",
    ".tif",  ".tiff", ".avif", ".ttf", ".otf",    ".eot", ".json", ".xml",  ".rss",  ".atom", ".pdf",  ".zip", ".tar",
    ".gz",   ".tgz",  ".bz2",  ".xz",  ".7z",     ".rar", ".zst",  ".mp3",  ".mp4",  ".m4a",  ".m4b",  ".wav", ".ogg",
    ".flac", ".webm", ".avi",  ".mkv", ".mov",    ".exe", ".dmg",  ".deb",  ".rpm",  ".apk",  ".iso",  ".bin", ".wasm",
    ".mobi", ".azw",  ".azw3", ".fb2", ".djvu",   ".cbz", ".cbr",  ".doc",  ".docx", ".xls",  ".xlsx", ".ppt", ".pptx",
    ".csv",  ".log",  ".asc",  ".sig", ".sha256", ".md5", ".yaml", ".yml",  ".toml", ".ini",  ".opf",  ".ncx",
};

}  // namespace detail

// Decodes basic HTML entities (&amp;, &lt;, &gt;, &quot;, &apos;, &nbsp;,
// &#NN;, &#xNN;). When collapseWhitespace is true, collapses ASCII whitespace
// runs into single spaces and trims leading/trailing spaces.
inline std::string decodeHtmlEntities(std::string_view input, const bool collapseWhitespace = false) {
  std::string out;
  out.reserve(input.size());

  const auto appendText = [&](std::string_view chunk) {
    if (!collapseWhitespace) {
      out.append(chunk.data(), chunk.size());
      return;
    }
    for (const char c : chunk) {
      if (detail::isAsciiSpace(c)) {
        if (!out.empty() && out.back() != ' ') out.push_back(' ');
      } else {
        out.push_back(c);
      }
    }
  };

  for (size_t i = 0; i < input.size();) {
    if (input[i] == '&') {
      const size_t maxScan = std::min<size_t>(12, input.size() - i - 1);
      size_t semi = std::string_view::npos;
      for (size_t k = 1; k <= maxScan; ++k) {
        if (input[i + k] == ';') {
          semi = i + k;
          break;
        }
        if (input[i + k] == '&' || detail::isAsciiSpace(input[i + k])) break;
      }
      if (semi != std::string_view::npos) {
        const std::string_view ent = input.substr(i + 1, semi - i - 1);
        if (detail::equalsIgnoreCase(ent, "amp")) {
          appendText("&");
          i = semi + 1;
          continue;
        }
        if (detail::equalsIgnoreCase(ent, "lt")) {
          appendText("<");
          i = semi + 1;
          continue;
        }
        if (detail::equalsIgnoreCase(ent, "gt")) {
          appendText(">");
          i = semi + 1;
          continue;
        }
        if (detail::equalsIgnoreCase(ent, "quot")) {
          appendText("\"");
          i = semi + 1;
          continue;
        }
        if (detail::equalsIgnoreCase(ent, "apos")) {
          appendText("'");
          i = semi + 1;
          continue;
        }
        if (detail::equalsIgnoreCase(ent, "nbsp")) {
          appendText(" ");
          i = semi + 1;
          continue;
        }
        if (ent.size() >= 2 && ent[0] == '#') {
          const bool hex = (ent[1] == 'x' || ent[1] == 'X');
          size_t pos = hex ? 2 : 1;
          if (pos < ent.size()) {
            uint32_t cp = 0;
            bool ok = true;
            const uint32_t base = hex ? 16 : 10;
            for (; pos < ent.size(); ++pos) {
              const int d = hex ? detail::hexDigitValue(ent[pos])
                                : ((ent[pos] >= '0' && ent[pos] <= '9') ? (ent[pos] - '0') : -1);
              if (d < 0 || cp > (0x10FFFFU - static_cast<uint32_t>(d)) / base) {
                ok = false;
                break;
              }
              cp = cp * base + static_cast<uint32_t>(d);
            }
            if (ok && cp != 0 && !(cp >= 0xD800 && cp <= 0xDFFF)) {
              if (cp == 0xA0 && collapseWhitespace) {
                appendText(" ");
              } else {
                std::string utf8;
                detail::appendUtf8(utf8, cp);
                appendText(utf8);
              }
              i = semi + 1;
              continue;
            }
          }
        }
      }
    }
    appendText(input.substr(i, 1));
    ++i;
  }

  if (collapseWhitespace) {
    while (!out.empty() && out.back() == ' ') out.pop_back();
  }
  return out;
}

// Percent-decodes a URL path segment. '+' remains literal (path encoding, not form).
inline std::string urlDecode(std::string_view input) {
  std::string out;
  out.reserve(input.size());
  for (size_t i = 0; i < input.size(); ++i) {
    if (input[i] == '%' && i + 2 < input.size()) {
      const int hi = detail::hexDigitValue(input[i + 1]);
      const int lo = detail::hexDigitValue(input[i + 2]);
      if (hi >= 0 && lo >= 0) {
        out.push_back(static_cast<char>((hi << 4) | lo));
        i += 2;
        continue;
      }
    }
    out.push_back(input[i]);
  }
  return out;
}

// RFC 3986 dot-segment normalization on a URL path (preserving leading & trailing '/').
inline std::string normalizePath(std::string_view rawPath) {
  const bool trailingSlash =
      !rawPath.empty() &&
      (rawPath.back() == '/' || (rawPath.size() >= 2 && rawPath.substr(rawPath.size() - 2) == "/.") ||
       (rawPath.size() >= 3 && rawPath.substr(rawPath.size() - 3) == "/..") || rawPath == "." || rawPath == "..");

  std::vector<std::string_view> segs;
  size_t pos = 0;
  while (pos < rawPath.size()) {
    while (pos < rawPath.size() && rawPath[pos] == '/') ++pos;
    if (pos >= rawPath.size()) break;
    size_t next = rawPath.find('/', pos);
    if (next == std::string_view::npos) next = rawPath.size();
    const std::string_view seg = rawPath.substr(pos, next - pos);
    if (seg == "..") {
      if (!segs.empty()) segs.pop_back();
    } else if (seg != ".") {
      segs.push_back(seg);
    }
    pos = next;
  }

  std::string out;
  out.reserve(rawPath.size() + 2);
  for (const auto& seg : segs) {
    out.push_back('/');
    out.append(seg.data(), seg.size());
  }
  if (out.empty()) {
    out.push_back('/');
  } else if (trailingSlash && out.back() != '/') {
    out.push_back('/');
  }
  return out;
}

// Extracts scheme, origin ("scheme://host[:port]"), path (starting with '/'),
// and optional "?query" from an absolute http(s) URL (ignoring "#fragment").
inline bool splitAbsoluteUrl(std::string_view url, std::string_view& scheme, std::string_view& origin,
                             std::string_view& path, std::string_view& query) {
  const size_t frag = url.find('#');
  if (frag != std::string_view::npos) url = url.substr(0, frag);
  const size_t sep = url.find("://");
  if (sep == std::string_view::npos || sep == 0) return false;
  scheme = url.substr(0, sep);
  if (!detail::equalsIgnoreCase(scheme, "http") && !detail::equalsIgnoreCase(scheme, "https")) return false;
  const size_t hostStart = sep + 3;
  if (hostStart >= url.size()) return false;
  const size_t afterHost = url.find_first_of("/?", hostStart);
  if (afterHost == hostStart) return false;  // empty host
  if (afterHost == std::string_view::npos) {
    origin = url;
    path = "/";
    query = {};
    return true;
  }
  origin = url.substr(0, afterHost);
  const size_t qPos = url.find('?', afterHost);
  if (qPos == std::string_view::npos) {
    path = url.substr(afterHost);
    query = {};
  } else {
    path = qPos == afterHost ? std::string_view("/") : url.substr(afterHost, qPos - afterHost);
    query = url.substr(qPos);
  }
  return true;
}

// Resolves `rawHref` against `baseUrl`. Returns "" for empty, fragment-only,
// or non-HTTP(S) links (javascript:, mailto:, data:, tel:, ftp:, etc.).
inline std::string resolveUrl(std::string_view baseUrl, std::string_view rawHref) {
  std::string_view href = detail::trimAscii(rawHref);
  if (href.empty() || href.front() == '#') return {};
  const size_t frag = href.find('#');
  if (frag != std::string_view::npos) {
    href = href.substr(0, frag);
    if (href.empty()) return {};
  }

  // Check for explicit scheme per RFC 3986: ALPHA *( ALPHA / DIGIT / "+" / "-" / "." ) ":"
  if (detail::isAsciiAlpha(href.front())) {
    size_t i = 1;
    while (i < href.size() && (detail::isAsciiAlnum(href[i]) || href[i] == '+' || href[i] == '-' || href[i] == '.')) {
      ++i;
    }
    if (i < href.size() && href[i] == ':') {
      const std::string_view scheme = href.substr(0, i);
      if ((detail::equalsIgnoreCase(scheme, "http") || detail::equalsIgnoreCase(scheme, "https")) &&
          i + 2 < href.size() && href[i + 1] == '/' && href[i + 2] == '/') {
        std::string_view s, o, p, q;
        if (!splitAbsoluteUrl(href, s, o, p, q)) return {};
        return std::string(href);
      }
      return {};  // javascript:, mailto:, data:, tel:, etc.
    }
  }

  std::string_view baseScheme, baseOrigin, basePath, baseQuery;
  if (!splitAbsoluteUrl(baseUrl, baseScheme, baseOrigin, basePath, baseQuery)) return {};

  // Protocol-relative: "//host/path"
  if (href.size() >= 2 && href[0] == '/' && href[1] == '/') {
    std::string out;
    out.reserve(baseScheme.size() + 1 + href.size());
    out.append(baseScheme.data(), baseScheme.size());
    out.push_back(':');
    out.append(href.data(), href.size());
    std::string_view s, o, p, q;
    if (!splitAbsoluteUrl(out, s, o, p, q)) return {};
    return out;
  }

  // Query-relative: "?page=2"
  if (href.front() == '?') {
    std::string out;
    out.reserve(baseOrigin.size() + basePath.size() + href.size());
    out.append(baseOrigin.data(), baseOrigin.size());
    out.append(basePath.data(), basePath.size());
    out.append(href.data(), href.size());
    return out;
  }

  // Split path and optional ?query from href.
  const size_t qPos = href.find('?');
  const std::string_view hrefPath = qPos == std::string_view::npos ? href : href.substr(0, qPos);
  const std::string_view hrefQuery = qPos == std::string_view::npos ? std::string_view{} : href.substr(qPos);

  std::string joinedPath;
  if (hrefPath.front() == '/') {
    joinedPath = normalizePath(hrefPath);
  } else {
    const size_t lastSlash = basePath.rfind('/');
    const std::string_view baseDir =
        lastSlash == std::string_view::npos ? std::string_view("/") : basePath.substr(0, lastSlash + 1);
    std::string combined;
    combined.reserve(baseDir.size() + hrefPath.size());
    combined.append(baseDir.data(), baseDir.size());
    combined.append(hrefPath.data(), hrefPath.size());
    joinedPath = normalizePath(combined);
  }

  std::string out;
  out.reserve(baseOrigin.size() + joinedPath.size() + hrefQuery.size());
  out.append(baseOrigin.data(), baseOrigin.size());
  out.append(joinedPath);
  out.append(hrefQuery.data(), hrefQuery.size());
  return out;
}

// Infers a clean download filename from a resolved URL and link label.
// When `preferTitle` is false (download.filename omitted), prefers the decoded
// URL basename if it carries a file extension, falling back to `label` + ext.
// When `preferTitle` is true (download.filename == "{title}"), prefers `label`
// and preserves the URL's extension if `label` does not already end with it.
inline std::string inferFilename(std::string_view resolvedUrl, std::string_view label, const bool preferTitle = false) {
  std::string_view scheme, origin, path, query;
  std::string decodedBase;
  if (splitAbsoluteUrl(resolvedUrl, scheme, origin, path, query)) {
    while (path.size() > 1 && path.back() == '/') path.remove_suffix(1);
    const size_t slash = path.rfind('/');
    const std::string_view seg = slash == std::string_view::npos ? path : path.substr(slash + 1);
    decodedBase = urlDecode(seg);
  }

  std::string ext;
  const size_t dot = decodedBase.rfind('.');
  if (dot != std::string::npos && dot > 0) {
    const size_t extLen = decodedBase.size() - dot;
    if (extLen >= 2 && extLen <= 16) {
      bool allAlnum = true;
      for (size_t i = dot + 1; i < decodedBase.size(); ++i) {
        if (!detail::isAsciiAlnum(decodedBase[i])) {
          allAlnum = false;
          break;
        }
      }
      if (allAlnum) ext = decodedBase.substr(dot);
    }
  }

  const std::string_view cleanLabel = detail::trimAscii(label);
  if (preferTitle && !cleanLabel.empty()) {
    std::string name(cleanLabel);
    if (!ext.empty() && !detail::endsWithIgnoreCase(name, ext)) name += ext;
    return name;
  }
  if (!decodedBase.empty() && !ext.empty()) return decodedBase;
  if (!cleanLabel.empty()) {
    std::string name(cleanLabel);
    if (!ext.empty() && !detail::endsWithIgnoreCase(name, ext)) name += ext;
    return name;
  }
  return !decodedBase.empty() ? decodedBase : std::string("book.epub");
}

class HtmlLinkScanner {
 public:
  static constexpr size_t MAX_ITEMS = 200;
  static constexpr size_t MAX_URL_CHARS = 768;
  static constexpr size_t MAX_LABEL_CHARS = 256;
  static constexpr size_t READ_BUF_SIZE = 2048;

  using LinkSink = void (*)(void* ctx, Link& link);
  using ReadFn = int (*)(void* ctx, char* buf, size_t len);

  HtmlLinkScanner(Options options, const LinkSink sink, void* sinkCtx)
      : options_(std::move(options)), sink_(sink), sinkCtx_(sinkCtx) {
    std::string_view s, o, p, q;
    if (splitAbsoluteUrl(options_.baseUrl, s, o, p, q)) {
      baseOrigin_.assign(o.data(), o.size());
      basePath_ = normalizePath(p);
      baseQuery_.assign(q.data(), q.size());
    }
  }

  // Streams HTML in 2 KB chunks through `read` until EOF or MAX_ITEMS reached.
  // Returns false only if `read` fails (< 0).
  bool parse(const ReadFn read, void* readCtx) {
    if (!read) return false;
    for (;;) {
      const int n = read(readCtx, buf_, sizeof(buf_));
      if (n < 0) return false;
      if (n == 0) break;
      feed(buf_, static_cast<size_t>(n));
      if (truncated_) break;
    }
    finish();
    return true;
  }

  void feed(const char* data, const size_t len) {
    if (!data || truncated_) return;
    for (size_t i = 0; i < len; ++i) {
      if (truncated_) return;
      step(data[i]);
    }
  }

  void finish() {
    if (inAnchor_ && !truncated_) emitAnchor();
    inAnchor_ = false;
  }

  size_t emittedCount() const { return emitted_; }
  bool truncated() const { return truncated_; }

 private:
  enum class State : uint8_t {
    Text,
    TagOpen,
    BangStart,
    BangDash1,
    Comment,
    DeclSkip,
    TagName,
    CloseTagName,
    SkipCloseTag,
    SkipTag,
    RawText,
    AttrSpace,
    AttrName,
    AttrAfterName,
    AttrValStart,
    AttrValQuoted,
    AttrValUnquoted,
  };

  enum class RawTag : uint8_t { None, Script, Style };

  void appendLabelChar(const char c) {
    if (inAnchor_ && rawLabel_.size() < MAX_LABEL_CHARS * 2) rawLabel_.push_back(c);
  }

  void finishAnchorOpenTag(const bool selfClosing) {
    state_ = State::Text;
    if (hrefFound_ && !hrefOverflow_) {
      inAnchor_ = true;
      rawLabel_.clear();
      if (selfClosing) {
        emitAnchor();
        inAnchor_ = false;
      }
    }
  }

  void beginTagName(const char firstChar) {
    tagNameLen_ = 0;
    tagNameOverflow_ = false;
    tagName_[tagNameLen_++] = detail::asciiLower(firstChar);
    state_ = State::TagName;
  }

  void beginAttrName(const char firstChar) {
    attrNameLen_ = 0;
    attrNameOverflow_ = false;
    attrName_[attrNameLen_++] = detail::asciiLower(firstChar);
    state_ = State::AttrName;
  }

  bool isTagName(const char* expected) const {
    if (tagNameOverflow_) return false;
    const size_t n = std::strlen(expected);
    return tagNameLen_ == n && std::memcmp(tagName_, expected, n) == 0;
  }

  bool isHrefAttr() const { return !attrNameOverflow_ && attrNameLen_ == 4 && std::memcmp(attrName_, "href", 4) == 0; }

  void startSkipTag(const RawTag rawTag) {
    pendingRawTag_ = rawTag;
    skipQuote_ = 0;
    skipSawEq_ = false;
    state_ = State::SkipTag;
  }

  void enterRawText(const RawTag rawTag) {
    rawTag_ = rawTag;
    rawMatchPos_ = 0;
    state_ = State::RawText;
  }

  void step(const char c) {
    switch (state_) {
      case State::Text:
        if (c == '<') {
          state_ = State::TagOpen;
        } else {
          appendLabelChar(c);
        }
        return;

      case State::TagOpen:
        if (c == '/') {
          tagNameLen_ = 0;
          tagNameOverflow_ = false;
          state_ = State::CloseTagName;
        } else if (c == '!') {
          state_ = State::BangStart;
        } else if (c == '?') {
          state_ = State::DeclSkip;
        } else if (detail::isAsciiAlpha(c)) {
          beginTagName(c);
        } else {
          // Literal '<' in text (e.g. "a < b")
          appendLabelChar('<');
          state_ = State::Text;
          if (c == '<') {
            state_ = State::TagOpen;
          } else {
            appendLabelChar(c);
          }
        }
        return;

      case State::BangStart:
        if (c == '-') {
          state_ = State::BangDash1;
        } else if (c == '>') {
          state_ = State::Text;
        } else {
          state_ = State::DeclSkip;
        }
        return;

      case State::BangDash1:
        if (c == '-') {
          commentDashes_ = 0;
          state_ = State::Comment;
        } else if (c == '>') {
          state_ = State::Text;
        } else {
          state_ = State::DeclSkip;
        }
        return;

      case State::Comment:
        if (c == '-') {
          if (commentDashes_ < 2) ++commentDashes_;
        } else if (c == '>' && commentDashes_ >= 2) {
          state_ = State::Text;
        } else {
          commentDashes_ = 0;
        }
        return;

      case State::DeclSkip:
        if (c == '>') state_ = State::Text;
        return;

      case State::TagName:
        if (detail::isAsciiAlnum(c) || c == '-' || c == ':') {
          if (tagNameLen_ < sizeof(tagName_)) {
            tagName_[tagNameLen_++] = detail::asciiLower(c);
          } else {
            tagNameOverflow_ = true;
          }
          return;
        }
        if (isTagName("a")) {
          // Flush any previous unclosed <a> before starting the next one.
          if (inAnchor_) {
            emitAnchor();
            inAnchor_ = false;
            if (truncated_) return;
          }
          currentHref_.clear();
          hrefFound_ = false;
          hrefOverflow_ = false;
          sawAttrSlash_ = false;
          if (c == '>') {
            finishAnchorOpenTag(false);
          } else {
            sawAttrSlash_ = (c == '/');
            state_ = State::AttrSpace;
          }
        } else {
          const RawTag raw = isTagName("script") ? RawTag::Script : (isTagName("style") ? RawTag::Style : RawTag::None);
          if (c == '>') {
            if (raw != RawTag::None) {
              enterRawText(raw);
            } else {
              state_ = State::Text;
            }
          } else {
            startSkipTag(raw);
          }
        }
        return;

      case State::CloseTagName:
        if (detail::isAsciiAlnum(c) || c == '-' || c == ':') {
          if (tagNameLen_ < sizeof(tagName_)) {
            tagName_[tagNameLen_++] = detail::asciiLower(c);
          } else {
            tagNameOverflow_ = true;
          }
          return;
        }
        if (c == '>') {
          if (inAnchor_ && isTagName("a")) {
            emitAnchor();
            inAnchor_ = false;
          }
          state_ = State::Text;
        } else {
          state_ = State::SkipCloseTag;
        }
        return;

      case State::SkipCloseTag:
        if (c == '>') {
          if (inAnchor_ && isTagName("a")) {
            emitAnchor();
            inAnchor_ = false;
          }
          state_ = State::Text;
        }
        return;

      case State::SkipTag:
        if (skipQuote_ != 0) {
          if (c == skipQuote_) skipQuote_ = 0;
        } else if (c == '>') {
          if (pendingRawTag_ != RawTag::None) {
            enterRawText(pendingRawTag_);
          } else {
            state_ = State::Text;
          }
        } else if (c == '=') {
          skipSawEq_ = true;
        } else if ((c == '"' || c == '\'') && skipSawEq_) {
          skipQuote_ = c;
          skipSawEq_ = false;
        } else if (!detail::isAsciiSpace(c)) {
          skipSawEq_ = false;
        }
        return;

      case State::RawText: {
        const char* target = rawTag_ == RawTag::Script ? "</script" : "</style";
        const size_t targetLen = rawTag_ == RawTag::Script ? 8 : 7;
        if (rawMatchPos_ == targetLen) {
          if (c == '>') {
            rawTag_ = RawTag::None;
            state_ = State::Text;
          } else if (detail::isAsciiSpace(c) || c == '/') {
            pendingRawTag_ = RawTag::None;
            rawTag_ = RawTag::None;
            skipQuote_ = 0;
            skipSawEq_ = false;
            state_ = State::SkipTag;
          } else {
            rawMatchPos_ = (c == '<') ? 1 : 0;
          }
        } else if (detail::asciiLower(c) == target[rawMatchPos_]) {
          ++rawMatchPos_;
        } else {
          rawMatchPos_ = (c == '<') ? 1 : 0;
        }
        return;
      }

      case State::AttrSpace:
        if (detail::isAsciiSpace(c)) {
          sawAttrSlash_ = false;
        } else if (c == '/') {
          sawAttrSlash_ = true;
        } else if (c == '>') {
          finishAnchorOpenTag(sawAttrSlash_);
        } else {
          sawAttrSlash_ = false;
          beginAttrName(c);
        }
        return;

      case State::AttrName:
        if (c == '=') {
          capturingHref_ = isHrefAttr() && !hrefFound_;
          state_ = State::AttrValStart;
        } else if (detail::isAsciiSpace(c)) {
          state_ = State::AttrAfterName;
        } else if (c == '>') {
          finishAnchorOpenTag(false);
        } else if (c == '/') {
          sawAttrSlash_ = true;
          state_ = State::AttrSpace;
        } else {
          if (attrNameLen_ < sizeof(attrName_)) {
            attrName_[attrNameLen_++] = detail::asciiLower(c);
          } else {
            attrNameOverflow_ = true;
          }
        }
        return;

      case State::AttrAfterName:
        if (detail::isAsciiSpace(c)) return;
        if (c == '=') {
          capturingHref_ = isHrefAttr() && !hrefFound_;
          state_ = State::AttrValStart;
        } else if (c == '>') {
          finishAnchorOpenTag(false);
        } else if (c == '/') {
          sawAttrSlash_ = true;
          state_ = State::AttrSpace;
        } else {
          beginAttrName(c);
        }
        return;

      case State::AttrValStart:
        if (detail::isAsciiSpace(c)) return;
        if (c == '"' || c == '\'') {
          attrQuote_ = c;
          state_ = State::AttrValQuoted;
        } else if (c == '>') {
          finishAnchorOpenTag(false);
        } else {
          state_ = State::AttrValUnquoted;
          if (capturingHref_) {
            if (currentHref_.size() < MAX_URL_CHARS) {
              currentHref_.push_back(c);
            } else {
              hrefOverflow_ = true;
            }
          }
        }
        return;

      case State::AttrValQuoted:
        if (c == attrQuote_) {
          if (capturingHref_) hrefFound_ = true;
          capturingHref_ = false;
          state_ = State::AttrSpace;
        } else if (capturingHref_) {
          if (currentHref_.size() < MAX_URL_CHARS) {
            currentHref_.push_back(c);
          } else {
            hrefOverflow_ = true;
          }
        }
        return;

      case State::AttrValUnquoted:
        if (detail::isAsciiSpace(c)) {
          if (capturingHref_) hrefFound_ = true;
          capturingHref_ = false;
          state_ = State::AttrSpace;
        } else if (c == '>') {
          if (capturingHref_) hrefFound_ = true;
          capturingHref_ = false;
          finishAnchorOpenTag(false);
        } else if (capturingHref_) {
          if (currentHref_.size() < MAX_URL_CHARS) {
            currentHref_.push_back(c);
          } else {
            hrefOverflow_ = true;
          }
        }
        return;
    }
  }

  bool isSelfUrl(std::string_view origin, std::string_view path, std::string_view query) const {
    if (baseOrigin_.empty() || !detail::equalsIgnoreCase(origin, baseOrigin_)) return false;
    const std::string normPath = normalizePath(path);
    auto stripTrail = [](std::string_view p) {
      return (p.size() > 1 && p.back() == '/') ? p.substr(0, p.size() - 1) : p;
    };
    if (stripTrail(normPath) != stripTrail(basePath_)) return false;
    if (query == baseQuery_) return true;
    // Skip Apache mod_autoindex column-sort links pointing back at the same directory.
    if (detail::isApacheSortQuery(query)) return true;
    return false;
  }

  bool matchesConfiguredExtension(std::string_view path, std::string& outExt) const {
    auto tryExt = [&](std::string_view ext) -> bool {
      if (ext.empty()) return false;
      std::string dotted;
      std::string_view pattern = ext;
      if (ext.front() != '.') {
        dotted.reserve(ext.size() + 1);
        dotted.push_back('.');
        dotted.append(ext.data(), ext.size());
        pattern = dotted;
      }
      if (!detail::endsWithIgnoreCase(path, pattern)) return false;
      outExt.clear();
      outExt.reserve(pattern.size() - 1);
      for (size_t i = 1; i < pattern.size(); ++i) outExt.push_back(detail::asciiUpper(pattern[i]));
      return true;
    };

    if (!options_.extensions.empty()) {
      for (const auto& ext : options_.extensions) {
        if (tryExt(ext)) return true;
      }
      return false;
    }
    for (const char* ext : detail::DEFAULT_EXTENSIONS) {
      if (tryExt(ext)) return true;
    }
    return false;
  }

  bool classifyPath(std::string_view path, bool& isFolder, std::string& outExt) const {
    outExt.clear();
    if (matchesConfiguredExtension(path, outExt)) {
      isFolder = false;
      return true;
    }

    if (path.empty() || path.back() == '/') {
      isFolder = true;
      return true;
    }

    const size_t slash = path.rfind('/');
    const std::string_view lastSeg = slash == std::string_view::npos ? path : path.substr(slash + 1);
    const size_t dot = lastSeg.rfind('.');
    if (dot == std::string_view::npos) {
      isFolder = true;
      return true;
    }

    const std::string_view ext = lastSeg.substr(dot);
    if (detail::equalsIgnoreCase(ext, ".html") || detail::equalsIgnoreCase(ext, ".htm") ||
        detail::equalsIgnoreCase(ext, ".xhtml")) {
      isFolder = true;
      return true;
    }
    if (detail::startsWithIgnoreCase(ext, ".woff")) return false;
    for (const char* bookExt : detail::DEFAULT_EXTENSIONS) {
      if (detail::equalsIgnoreCase(ext, bookExt)) return false;
    }
    for (const char* noise : detail::NOISE_EXTENSIONS) {
      if (detail::equalsIgnoreCase(ext, noise)) return false;
    }

    isFolder = true;
    return true;
  }

  void emitAnchor() {
    if (!sink_) return;
    if (emitted_ >= MAX_ITEMS) {
      truncated_ = true;
      return;
    }

    const std::string decodedHref = decodeHtmlEntities(currentHref_, false);
    const std::string_view trimmedHref = detail::trimAscii(decodedHref);
    if (trimmedHref.empty()) return;

    if (options_.skipParent &&
        (trimmedHref == ".." || trimmedHref == "../" || trimmedHref == "." || trimmedHref == "./")) {
      return;
    }

    const std::string resolved = resolveUrl(options_.baseUrl, trimmedHref);
    if (resolved.empty() || resolved.size() > MAX_URL_CHARS) return;

    std::string_view scheme, origin, path, query;
    if (!splitAbsoluteUrl(resolved, scheme, origin, path, query)) return;

    if (options_.skipSelf && isSelfUrl(origin, path, query)) return;

    bool isFolder = false;
    std::string ext;
    if (!classifyPath(path, isFolder, ext)) return;

    if (options_.deduplicate) {
      const uint64_t hash = detail::fnv1a64(resolved);
      for (size_t i = 0; i < seenCount_; ++i) {
        if (seenHashes_[i] == hash) return;
      }
      if (seenCount_ < MAX_ITEMS) seenHashes_[seenCount_++] = hash;
    }

    std::string label = decodeHtmlEntities(rawLabel_, true);
    if (label.empty()) {
      std::string_view p = path;
      while (p.size() > 1 && p.back() == '/') p.remove_suffix(1);
      const size_t slash = p.rfind('/');
      const std::string_view seg = slash == std::string_view::npos ? p : p.substr(slash + 1);
      label = urlDecode(seg);
      if (label.empty()) label.assign(origin.data(), origin.size());
    } else if (isFolder && label.size() > 1 && label.back() == '/') {
      label.pop_back();
    }
    detail::truncateUtf8(label, MAX_LABEL_CHARS);

    Link link;
    link.url = resolved;
    link.label = std::move(label);
    link.ext = std::move(ext);
    link.isFolder = isFolder;
    ++emitted_;
    sink_(sinkCtx_, link);
  }

  Options options_;
  std::string baseOrigin_;
  std::string basePath_;
  std::string baseQuery_;
  LinkSink sink_ = nullptr;
  void* sinkCtx_ = nullptr;

  char buf_[READ_BUF_SIZE] = {};
  uint64_t seenHashes_[MAX_ITEMS] = {};
  size_t seenCount_ = 0;
  size_t emitted_ = 0;
  bool truncated_ = false;

  State state_ = State::Text;
  RawTag pendingRawTag_ = RawTag::None;
  RawTag rawTag_ = RawTag::None;
  size_t rawMatchPos_ = 0;
  uint8_t commentDashes_ = 0;
  char skipQuote_ = 0;
  bool skipSawEq_ = false;

  char tagName_[12] = {};
  size_t tagNameLen_ = 0;
  bool tagNameOverflow_ = false;

  char attrName_[8] = {};
  size_t attrNameLen_ = 0;
  bool attrNameOverflow_ = false;
  char attrQuote_ = 0;
  bool capturingHref_ = false;
  bool hrefFound_ = false;
  bool hrefOverflow_ = false;
  bool sawAttrSlash_ = false;

  bool inAnchor_ = false;
  std::string currentHref_;
  std::string rawLabel_;
};

}  // namespace html_links
