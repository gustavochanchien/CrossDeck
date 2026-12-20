#!/usr/bin/env python3
"""Host ASan/UBSan tests for bounded streaming EPUB footnote preview extraction (#97)."""

from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]

HARNESS = r"""
#include <cassert>
#include <cstdio>
#include <cstring>
#include <string>

#include "Epub/FootnotePreviewExtractor.h"

static bool isValidUtf8(const std::string& s) {
  size_t i = 0;
  while (i < s.size()) {
    const unsigned char c = static_cast<unsigned char>(s[i]);
    if (c < 0x80) {
      i += 1;
    } else if ((c & 0xE0) == 0xC0) {
      if (i + 1 >= s.size() || (static_cast<unsigned char>(s[i + 1]) & 0xC0) != 0x80) return false;
      i += 2;
    } else if ((c & 0xF0) == 0xE0) {
      if (i + 2 >= s.size() || (static_cast<unsigned char>(s[i + 1]) & 0xC0) != 0x80 ||
          (static_cast<unsigned char>(s[i + 2]) & 0xC0) != 0x80)
        return false;
      i += 3;
    } else if ((c & 0xF8) == 0xF0) {
      if (i + 3 >= s.size() || (static_cast<unsigned char>(s[i + 1]) & 0xC0) != 0x80 ||
          (static_cast<unsigned char>(s[i + 2]) & 0xC0) != 0x80 ||
          (static_cast<unsigned char>(s[i + 3]) & 0xC0) != 0x80)
        return false;
      i += 4;
    } else {
      return false;
    }
  }
  return true;
}

static FootnotePreviewExtractor runChunked(const std::string& html, const std::string& anchor, size_t chunkSize,
                                           size_t maxBytes = FootnotePreviewExtractor::DEFAULT_MAX_BYTES,
                                           size_t* bytesFedOut = nullptr) {
  FootnotePreviewExtractor ex(anchor, maxBytes);
  size_t fed = 0;
  for (size_t pos = 0; pos < html.size(); pos += chunkSize) {
    const size_t n = std::min(chunkSize, html.size() - pos);
    const bool keepGoing = ex.feed(html.data() + pos, n);
    fed += n;
    if (!keepGoing) break;
  }
  ex.finish();
  if (bytesFedOut) *bytesFedOut = fed;
  assert(isValidUtf8(ex.text()));
  return ex;
}

int main() {
  // 1. EPUB 3 <aside epub:type="footnote"> with entities, whitespace, and trailing backlink arrow.
  {
    const std::string html =
        "<html><head><title>Notes</title><style>.fn{color:red;}</style></head><body>"
        "<!-- <aside id=\"fn1\">Decoy comment</aside> -->"
        "<aside epub:type=\"footnote\" id=\"fn1\">"
        "<p>  1. See Smith &amp; Jones &#8212; &ldquo;History&rdquo; (AT&T ed.) <a href=\"#ref1\">\xE2\x86\xA9\xEF\xB8\x8E</a></p>"
        "</aside>"
        "<aside id=\"fn2\"><p>Second note.</p></aside>"
        "</body></html>";
    for (size_t chunk : {size_t(1), size_t(7), size_t(64), html.size()}) {
      size_t fed = 0;
      auto ex = runChunked(html, "fn1", chunk, 384, &fed);
      assert(ex.found());
      assert(!ex.isTruncated());
      assert(ex.text() == "1. See Smith & Jones \xE2\x80\x94 \xE2\x80\x9CHistory\xE2\x80\x9D (AT&T ed.)");
      if (chunk == 7) {
        // Must stop early once </aside> closes instead of scanning fn2.
        assert(fed < html.size());
      }
    }
  }

  // 2. EPUB 2 <p id=...> and <div id=...> with nested paragraphs and <br/>.
  {
    const std::string html =
        "<body>"
        "<p id=\"note2\"><a href=\"#b2\">[2]</a> The Battle of Hastings occurred in 1066.</p>"
        "<div class=\"fn\" id=\"note3\"><p>First sentence.</p><p>Second<br/>line.</p></div>"
        "</body>";
    auto ex2 = runChunked(html, "note2", 13);
    assert(ex2.found());
    assert(!ex2.isTruncated());
    assert(ex2.text() == "[2] The Battle of Hastings occurred in 1066.");

    auto ex3 = runChunked(html, "note3", 11);
    assert(ex3.found());
    assert(!ex3.isTruncated());
    assert(ex3.text() == "First sentence. Second line.");
  }

  // 3. Inline/empty anchor patterns (<a id="..."/> inside <p>, before <p>, and sibling anchors).
  {
    const std::string html =
        "<body>"
        "<p><a id=\"fn4\" name=\"fn4\"></a>4. Anchor inside paragraph.</p>"
        "<p>Unrelated next paragraph.</p>"
        "<p><a id=\"fn5\" href=\"#back5\">5</a>. Text after anchor.</p>"
        "<a id=\"fn6\"></a><p>Anchor before paragraph.</p><p>Later paragraph.</p>"
        "<p><span id=\"fn7\">7.</span> First inline note <span id=\"fn8\">8.</span> Second inline note</p>"
        "</body>";
    auto ex4 = runChunked(html, "fn4", 9);
    assert(ex4.found());
    assert(ex4.text() == "4. Anchor inside paragraph.");

    auto ex5 = runChunked(html, "fn5", 5);
    assert(ex5.found());
    assert(ex5.text() == "5. Text after anchor.");

    auto ex6 = runChunked(html, "fn6", 7);
    assert(ex6.found());
    assert(ex6.text() == "Anchor before paragraph.");

    auto ex7 = runChunked(html, "fn7", 3);
    assert(ex7.found());
    assert(ex7.text() == "7. First inline note");
  }

  // 4. Missing anchor returns found() == false and empty text.
  {
    const std::string html = "<body><aside id=\"fn1\"><p>Note one.</p></aside></body>";
    auto ex = runChunked(html, "does-not-exist", 16);
    assert(!ex.found());
    assert(ex.text().empty());
    assert(!ex.isTruncated());
  }

  // 5. Empty anchor extracts from <body> (standalone footnote XHTML file).
  {
    const std::string html =
        "<html><head><title>Ignored Title</title></head>"
        "<body><p>Standalone footnote text &#x2019;ok&#x2019;.</p></body></html>";
    auto ex = runChunked(html, "", 8);
    assert(ex.found());
    assert(!ex.isTruncated());
    assert(ex.text() == "Standalone footnote text \xE2\x80\x99ok\xE2\x80\x99.");
  }

  // 6. Bounded truncation at UTF-8 codepoint boundaries (CJK + accented Latin) with early stop.
  {
    std::string html = "<body><aside id=\"long\"><p>";
    for (int i = 0; i < 60; i++) {
      html += "\xE4\xB8\xAD\xE6\x96\x87\xE6\xB3\xA8\xE9\x87\x8A ";  // "中文注释 " (13 bytes each)
    }
    html += "</p></aside></body>";
    size_t fed = 0;
    auto ex = runChunked(html, "long", 5, 64, &fed);
    assert(ex.found());
    assert(ex.isTruncated());
    assert(!ex.text().empty());
    assert(ex.text().size() <= 64);
    assert(isValidUtf8(ex.text()));
    assert(fed < html.size() / 2);
  }

  // 7. Script/style inside footnote are ignored.
  {
    const std::string html =
        "<body><div id=\"fn9\"><script>var secret = 1;</script><p>Visible note.</p></div></body>";
    auto ex = runChunked(html, "fn9", 6);
    assert(ex.found());
    assert(ex.text() == "Visible note.");
  }

  printf("FootnotePreviewExtractor tests PASSED\n");
  return 0;
}
"""


def main() -> None:
  with tempfile.TemporaryDirectory(prefix="crossdeck-fn-preview-") as tmp:
    src = Path(tmp) / "test_footnote_preview.cpp"
    exe = Path(tmp) / "test_footnote_preview"
    src.write_text(HARNESS, encoding="utf-8")
    subprocess.run(
        [
            "c++",
            "-std=c++17",
            "-Wall",
            "-Wextra",
            "-Werror",
            "-fsanitize=address,undefined",
            f"-I{ROOT / 'lib' / 'Epub'}",
            str(src),
            str(ROOT / "lib" / "Epub" / "Epub" / "FootnotePreviewExtractor.cpp"),
            str(ROOT / "lib" / "Epub" / "Epub" / "htmlEntities.cpp"),
            "-o",
            str(exe),
        ],
        check=True,
    )
    subprocess.run([str(exe)], check=True)


if __name__ == "__main__":
  main()
