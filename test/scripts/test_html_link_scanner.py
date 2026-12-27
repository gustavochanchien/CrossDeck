#!/usr/bin/env python3
"""Host ASan/UBSan unit tests for src/util/HtmlLinkScanner.h and HTML catalog wiring."""

import json
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]

CPP_HARNESS = r"""
#include <cassert>
#include <cstring>
#include <iostream>
#include <string>
#include <vector>

#include "util/HtmlLinkScanner.h"

using namespace html_links;

static std::vector<Link> scanChunked(const std::string& html, const Options& opts, size_t chunkSize,
                                     bool* outTruncated = nullptr) {
  std::vector<Link> out;
  struct ReaderCtx {
    const std::string* html;
    size_t pos;
    size_t chunk;
  } rctx{&html, 0, chunkSize};

  HtmlLinkScanner scanner(
      opts,
      [](void* ctx, Link& link) { static_cast<std::vector<Link>*>(ctx)->push_back(std::move(link)); },
      &out);

  if (chunkSize == 0) {
    // Use parse() with 2 KB internal buffer
    bool ok = scanner.parse(
        [](void* ctx, char* buf, size_t len) -> int {
          auto* r = static_cast<ReaderCtx*>(ctx);
          if (r->pos >= r->html->size()) return 0;
          const size_t n = std::min(len, r->html->size() - r->pos);
          std::memcpy(buf, r->html->data() + r->pos, n);
          r->pos += n;
          return static_cast<int>(n);
        },
        &rctx);
    assert(ok);
  } else {
    for (size_t pos = 0; pos < html.size(); pos += chunkSize) {
      const size_t n = std::min(chunkSize, html.size() - pos);
      scanner.feed(html.data() + pos, n);
    }
    scanner.finish();
  }

  if (outTruncated) *outTruncated = scanner.truncated();
  assert(scanner.emittedCount() == out.size());
  return out;
}

static void assertSameLinks(const std::vector<Link>& a, const std::vector<Link>& b) {
  assert(a.size() == b.size());
  for (size_t i = 0; i < a.size(); ++i) {
    assert(a[i].url == b[i].url);
    assert(a[i].label == b[i].label);
    assert(a[i].ext == b[i].ext);
    assert(a[i].isFolder == b[i].isFolder);
  }
}

static void testApacheListing() {
  const std::string html = R"HTML(
<!DOCTYPE HTML PUBLIC "-//W3C//DTD HTML 3.2 Final//EN">
<html>
 <head><title>Index of /books</title></head>
 <body>
<h1>Index of /books</h1>
  <table>
   <tr><th><a href="?C=N;O=D">Name</a></th><th><a href="?C=M;O=A">Last modified</a></th><th><a href="?C=S;O=A">Size</a></th><th><a href="?C=D;O=A">Description</a></th></tr>
   <tr><td><a href="../">Parent Directory</a></td></tr>
   <tr><td><a href="Sci-Fi/">Sci-Fi/</a></td></tr>
   <tr><td><a href="Dune%20(1965).epub">Dune (1965).epub</a></td></tr>
   <tr><td><a href="Notes.TXT">Notes.TXT</a></td></tr>
   <tr><td><a href="Manga.xtch">Manga.xtch</a></td></tr>
   <tr><td><a href="cover.jpg">cover.jpg</a></td></tr>
   <tr><td><a href="manual.pdf">manual.pdf</a></td></tr>
   <tr><td><a href="README.md">README.md</a></td></tr>
  </table>
 </body>
</html>
)HTML";

  Options opts;
  opts.baseUrl = "http://192.168.1.50/books/";
  auto links = scanChunked(html, opts, 0);
  assert(links.size() == 5);

  assert(links[0].url == "http://192.168.1.50/books/Sci-Fi/");
  assert(links[0].label == "Sci-Fi");
  assert(links[0].isFolder);

  assert(links[1].url == "http://192.168.1.50/books/Dune%20(1965).epub");
  assert(links[1].label == "Dune (1965).epub");
  assert(!links[1].isFolder);
  assert(links[1].ext == "EPUB");

  assert(links[2].url == "http://192.168.1.50/books/Notes.TXT");
  assert(!links[2].isFolder);
  assert(links[2].ext == "TXT");

  assert(links[3].url == "http://192.168.1.50/books/Manga.xtch");
  assert(!links[3].isFolder);
  assert(links[3].ext == "XTCH");

  assert(links[4].url == "http://192.168.1.50/books/README.md");
  assert(!links[4].isFolder);
  assert(links[4].ext == "MD");
}

static void testNginxAndPythonListings() {
  const std::string nginxHtml = R"HTML(
<html>
<head><title>Index of /lib/</title></head>
<body>
<h1>Index of /lib/</h1><hr><pre><a href="../">../</a>
<a href="classics/">classics/</a>                                          27-Dec-2026 10:00 -
<a href="moby_dick.epub">moby_dick.epub</a>                                27-Dec-2026 10:01 412000
<a href="comic.xtc">comic.xtc</a>                                          27-Dec-2026 10:02 912000
</pre><hr></body>
</html>
)HTML";

  Options opts;
  opts.baseUrl = "https://books.local/lib/";
  auto links = scanChunked(nginxHtml, opts, 0);
  assert(links.size() == 3);
  assert(links[0].isFolder && links[0].url == "https://books.local/lib/classics/" && links[0].label == "classics");
  assert(!links[1].isFolder && links[1].url == "https://books.local/lib/moby_dick.epub" && links[1].ext == "EPUB");
  assert(!links[2].isFolder && links[2].url == "https://books.local/lib/comic.xtc" && links[2].ext == "XTC");

  const std::string pyHtml = R"HTML(
<!DOCTYPE HTML>
<html lang="en">
<body>
<h1>Directory listing for /</h1>
<hr>
<ul>
<li><a href="Fiction/">Fiction/</a></li>
<li><a href="Non%20Fiction/">Non Fiction/</a></li>
<li><a href="story.epub">story.epub</a></li>
<li><a href="index.css">index.css</a></li>
</ul>
</body>
</html>
)HTML";

  opts.baseUrl = "http://10.0.0.5:8000/";
  links = scanChunked(pyHtml, opts, 0);
  assert(links.size() == 3);
  assert(links[0].isFolder && links[0].label == "Fiction");
  assert(links[1].isFolder && links[1].label == "Non Fiction");
  assert(!links[2].isFolder && links[2].url == "http://10.0.0.5:8000/story.epub");
}

static void testMessyHtmlAndChunkBoundaries() {
  const std::string messy = R"HTML(
<!doctype html>
<html>
<head>
  <link rel="stylesheet" href="theme.css">
  <style>/* <a href="fake_style.epub">Fake Style</a> */</style>
  <script>
    const html = '<a href="fake_js.epub">Fake JS</a>';
    // fake closing </scr</script>
  </script>
</head>
<body>
  <!-- <a href="fake_comment.epub">Commented Out</a> -->
  <A data-href="wrong.epub" title="a > b" HREF = 'sub/first.epub'>
    <span class="ico"><img src="icon.png"/></span>
    <b>First &amp; Best</b> <!-- inline comment --> Book &#8212; Vol.&nbsp;1
  </A>
  <a href=unquoted.epub>Unquoted &lt;2&gt; &#x27;Test&#x27; &quot;Q&quot; &#39;A&#39;</a>
  <a href="unclosed1.epub">Unclosed One <a href="unclosed2.epub">Unclosed Two &amp; A < B</a>
  <a href="selfclosing.epub" />
  <a href="tail_eof.epub">Tail Without Close Tag
)HTML";

  Options opts;
  opts.baseUrl = "https://example.org/dir/index.html";
  const auto baseline = scanChunked(messy, opts, 0);
  assert(baseline.size() == 6);

  assert(baseline[0].url == "https://example.org/dir/sub/first.epub");
  assert(baseline[0].label == "First & Best Book \xE2\x80\x94 Vol. 1");
  assert(!baseline[0].isFolder && baseline[0].ext == "EPUB");

  assert(baseline[1].url == "https://example.org/dir/unquoted.epub");
  assert(baseline[1].label == "Unquoted <2> 'Test' \"Q\" 'A'");

  assert(baseline[2].url == "https://example.org/dir/unclosed1.epub");
  assert(baseline[2].label == "Unclosed One");

  assert(baseline[3].url == "https://example.org/dir/unclosed2.epub");
  assert(baseline[3].label == "Unclosed Two & A < B");

  assert(baseline[4].url == "https://example.org/dir/selfclosing.epub");
  assert(baseline[4].label == "selfclosing.epub");

  assert(baseline[5].url == "https://example.org/dir/tail_eof.epub");
  assert(baseline[5].label == "Tail Without Close Tag");

  // Chunk boundaries splitting mid-tag, mid-attribute, mid-comment, mid-script!
  for (size_t chunk : {size_t{1}, size_t{3}, size_t{7}, size_t{17}, size_t{64}, size_t{256}}) {
    auto streamed = scanChunked(messy, opts, chunk);
    assertSameLinks(baseline, streamed);
  }
}

static void testUrlResolutionAndNoiseFiltering() {
  const std::string html = R"HTML(
<a href="">Empty</a>
<a href="#top">Top Anchor</a>
<a href="javascript:void(0)">JS Link</a>
<a href="JAVASCRIPT:alert(1)">JS Upper</a>
<a href="mailto:user@example.com">Email</a>
<a href="data:text/html,hi">Data URI</a>
<a href=".">Dot</a>
<a href="./">Dot Slash</a>
<a href="..">Parent</a>
<a href="../">Parent Slash</a>
<a href="/dir/index.html">Self Root Rel</a>
<a href="https://host.example/dir/index.html">Self Abs</a>
<a href="sub/book.epub">Relative Book</a>
<a href="/books/a.epub?dl=1&amp;v=2#frag">Root Relative Query Book</a>
<a href="//cdn.example/x.epub">Protocol Relative Book</a>
<a href="http://other.example/z.epub">HTTP Abs Book</a>
<a href="https://other.example/catalog/page2.htm">HTML Page</a>
<a href="../sibling/browse.html">Sibling HTML</a>
<a href="/genre/fantasy">No-Ext Route</a>
<a href="?page=2">Next Page Query</a>
<a href="style.css">CSS</a>
<a href="bundle.js">JS</a>
<a href="img.png">PNG</a>
<a href="pic.jpg">JPG</a>
<a href="anim.gif">GIF</a>
<a href="vec.svg">SVG</a>
<a href="fav.ico">ICO</a>
<a href="font.woff">WOFF</a>
<a href="font2.woff2">WOFF2</a>
<a href="api.json">JSON</a>
<a href="feed.xml">XML</a>
<a href="sub/book.epub">Duplicate Relative Book</a>
)HTML";

  Options opts;
  opts.baseUrl = "https://host.example/dir/index.html";
  opts.skipSelf = true;
  auto links = scanChunked(html, opts, 17);

  assert(links.size() == 8);
  assert(links[0].url == "https://host.example/dir/sub/book.epub" && !links[0].isFolder && links[0].ext == "EPUB");
  assert(links[1].url == "https://host.example/books/a.epub?dl=1&v=2" && !links[1].isFolder && links[1].ext == "EPUB");
  assert(links[2].url == "https://cdn.example/x.epub" && !links[2].isFolder && links[2].ext == "EPUB");
  assert(links[3].url == "http://other.example/z.epub" && !links[3].isFolder && links[3].ext == "EPUB");
  assert(links[4].url == "https://other.example/catalog/page2.htm" && links[4].isFolder);
  assert(links[5].url == "https://host.example/sibling/browse.html" && links[5].isFolder);
  assert(links[6].url == "https://host.example/genre/fantasy" && links[6].isFolder);
  assert(links[7].url == "https://host.example/dir/index.html?page=2" && links[7].isFolder);
}

static void testCustomExtensions() {
  const std::string html = R"HTML(
<a href="doc.pdf">Manual PDF</a>
<a href="issue.cbz">Comic CBZ</a>
<a href="book.epub">Regular EPUB</a>
<a href="readme.txt">Plain Text</a>
<a href="more/">More Folder</a>
)HTML";

  Options opts;
  opts.baseUrl = "http://nas.local/docs/";
  opts.extensions = {".pdf", "cbz"};
  auto links = scanChunked(html, opts, 17);

  // Only .pdf, .cbz (downloadable) and more/ (folder) should pass; .epub/.txt must NOT become folders.
  assert(links.size() == 3);
  assert(links[0].url == "http://nas.local/docs/doc.pdf" && !links[0].isFolder && links[0].ext == "PDF");
  assert(links[1].url == "http://nas.local/docs/issue.cbz" && !links[1].isFolder && links[1].ext == "CBZ");
  assert(links[2].url == "http://nas.local/docs/more/" && links[2].isFolder);
}

static void test200EntryCap() {
  std::string exact200;
  for (int i = 0; i < 200; ++i) {
    exact200 += "<a href=\"book_" + std::to_string(i) + ".epub\">Book " + std::to_string(i) + "</a>\n";
  }
  Options opts;
  opts.baseUrl = "http://host/books/";
  bool trunc = true;
  auto links200 = scanChunked(exact200, opts, 0, &trunc);
  assert(links200.size() == 200);
  assert(!trunc);

  std::string over250 = exact200;
  for (int i = 200; i < 250; ++i) {
    over250 += "<a href=\"book_" + std::to_string(i) + ".epub\">Book " + std::to_string(i) + "</a>\n";
  }
  auto links250 = scanChunked(over250, opts, 64, &trunc);
  assert(links250.size() == HtmlLinkScanner::MAX_ITEMS);
  assert(trunc);
  assert(links250.front().url == "http://host/books/book_0.epub");
  assert(links250.back().url == "http://host/books/book_199.epub");
}

static void testFilenameInference() {
  assert(inferFilename("http://host/books/My%20Book.epub", "Download EPUB", false) == "My Book.epub");
  assert(inferFilename("http://host/books/My%20Book.epub?sig=1", "My Book", true) == "My Book.epub");
  assert(inferFilename("http://host/books/My%20Book.epub", "My Book.epub", true) == "My Book.epub");
  assert(inferFilename("http://host/books/ch01.xtch?token=x", "Chapter 1", true) == "Chapter 1.xtch");
  assert(inferFilename("http://host/books/notes.txt", "notes.txt", false) == "notes.txt");
  assert(inferFilename("http://host/dl/42", "Custom Title", false) == "Custom Title");
}

int main() {
  testApacheListing();
  testNginxAndPythonListings();
  testMessyHtmlAndChunkBoundaries();
  testUrlResolutionAndNoiseFiltering();
  testCustomExtensions();
  test200EntryCap();
  testFilenameInference();
  std::cout << "ALL HtmlLinkScanner C++20 ASan/UBSan tests PASSED.\n";
  return 0;
}
"""


def main() -> None:
    with tempfile.TemporaryDirectory() as tmp:
        src = Path(tmp) / "test_html_link_scanner.cpp"
        exe = Path(tmp) / "test_html_link_scanner"
        src.write_text(CPP_HARNESS, encoding="utf-8")
        subprocess.run(
            [
                "c++",
                "-std=c++20",
                "-Wall",
                "-Wextra",
                "-Werror",
                "-O1",
                "-g",
                "-fsanitize=address,undefined",
                "-fno-omit-frame-pointer",
                f"-I{ROOT / 'src'}",
                str(src),
                "-o",
                str(exe),
            ],
            check=True,
        )
        subprocess.run([str(exe)], check=True)

    # Verify firmware capability & PluginCatalogActivity wiring
    fw_id = (ROOT / "src/util/FirmwareIdentity.h").read_text(encoding="utf-8")
    assert "catalog.html_links" in fw_id, "FirmwareIdentity.h must advertise catalog.html_links"

    pcat_h = (ROOT / "src/activities/plugins/PluginCatalogActivity.h").read_text(encoding="utf-8")
    pcat_cpp = (ROOT / "src/activities/plugins/PluginCatalogActivity.cpp").read_text(encoding="utf-8")
    assert "isHtmlList()" in pcat_h and "parseHtmlList()" in pcat_h
    assert "html_links::HtmlLinkScanner" in pcat_cpp and "html_links::inferFilename" in pcat_cpp

    # Verify example plugin manifests parse cleanly
    ex_dir = ROOT / "examples/plugins/html-book-browser"
    manifest = json.loads((ex_dir / "manifest.json").read_text(encoding="utf-8"))
    device = json.loads((ex_dir / "device.json").read_text(encoding="utf-8"))
    assert manifest["title"]
    assert device["browse"]["format"] == "html"
    assert device["config"]["file"] == "config.json"
    assert (ex_dir / "README.md").is_file()

    print("ALL HTML link scanner & plugin integration checks PASSED.")


if __name__ == "__main__":
    main()
