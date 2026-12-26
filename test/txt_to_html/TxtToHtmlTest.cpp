#include <gtest/gtest.h>

#include <string>
#include <string_view>

#include "Print.h"
#include "TxtToHtml.h"

namespace {

class StringPrint : public Print {
 public:
  std::string str;
  size_t write(uint8_t b) override {
    str.push_back(static_cast<char>(b));
    return 1;
  }
  size_t write(const uint8_t* buffer, size_t size) override {
    str.append(reinterpret_cast<const char*>(buffer), size);
    return size;
  }
};

const std::string kHeader =
    "<?xml version=\"1.0\" encoding=\"utf-8\"?>\n"
    "<!-- TXT_CACHE_VERSION: 2 -->\n"
    "<!DOCTYPE html>\n<html>\n<head><title>test</title></head>\n<body>\n";
const std::string kFooter = "\n</body>\n</html>\n";

std::string convert(std::string_view content) {
  StringPrint out;
  EXPECT_TRUE(TxtToHtml::stream("test.txt", content, out));
  return out.str;
}

TEST(TxtToHtmlTest, LeadingSpacesIndentation) {
  EXPECT_EQ(convert("  two spaces"), kHeader + "&#160;&#160;two spaces" + kFooter);
  EXPECT_EQ(convert("    four spaces"), kHeader + "&#160;&#160;&#160;&#160;four spaces" + kFooter);
  EXPECT_EQ(convert("Line 1\n   three spaces"), kHeader + "Line 1<br />&#160;&#160;&#160;three spaces" + kFooter);
}

TEST(TxtToHtmlTest, MidLineConsecutiveSpaces) {
  EXPECT_EQ(convert("One space"), kHeader + "One space" + kFooter);
  EXPECT_EQ(convert("Two  spaces"), kHeader + "Two&#160; spaces" + kFooter);
  EXPECT_EQ(convert("Three   spaces"), kHeader + "Three&#160;&#160; spaces" + kFooter);
  EXPECT_EQ(convert("Four    spaces"), kHeader + "Four&#160;&#160;&#160; spaces" + kFooter);
}

TEST(TxtToHtmlTest, PreservesCacheVersionTagsForBothFormats) {
  StringPrint out;
  ASSERT_TRUE(TxtToHtml::stream("test.MD", "text", out));
  EXPECT_EQ(out.str,
            "<?xml version=\"1.0\" encoding=\"utf-8\"?>\n<!-- MD_CACHE_VERSION: 2 -->\n"
            "<!DOCTYPE html>\n<html>\n<head><title>test</title></head>\n<body>\ntext" +
                kFooter);
  EXPECT_NE(out.str.find(TxtToHtml::cacheVersionTag("test.MD")), std::string::npos);
  EXPECT_NE(convert("text").find(TxtToHtml::cacheVersionTag("test.txt")), std::string::npos);
}

TEST(TxtToHtmlTest, RepairsEncodingForExpat) {
  // With an explicit UTF-8 BOM, stray continuation bytes, cut-off sequences,
  // overlong forms, surrogates, and U+FFFF each become one U+FFFD; valid UTF-8 is kept.
  const std::string fffd = "\xEF\xBF\xBD";
  EXPECT_EQ(convert("\xEF\xBB\xBF" "caf\xE9 \x80 \xE2\x82 x \xC0\xAF \xED\xA0\x80 \xEF\xBF\xBF \xE2\x82\xAC"),
            kHeader + "caf" + fffd + " " + fffd + " " + fffd + " x " + fffd + fffd + " " + fffd + " " + fffd +
                " \xE2\x82\xAC" + kFooter);
  EXPECT_EQ(convert("\xEF\xBB\xBF" "end \xE2\x82"), kHeader + "end " + fffd + kFooter);
}

TEST(TxtToHtmlTest, FallsBackToWindows1252WhenNotValidUtf8) {
  // Windows-1252 bytes (é=0xE9, €=0x80, “=0x93, ”=0x94, —=0x97, undefined 0x81->U+FFFD).
  const std::string fffd = "\xEF\xBF\xBD";
  EXPECT_EQ(convert("caf\xE9 \x80 \x93hi\x94 \x97 \x81"),
            kHeader + "caf\xC3\xA9 \xE2\x82\xAC \xE2\x80\x9Chi\xE2\x80\x9D \xE2\x80\x94 " + fffd + kFooter);

  // Pure ASCII first 8 KB chunk followed by Windows-1252 in the second chunk.
  std::string lateWin1252(8200, 'a');
  lateWin1252 += "caf\xE9";
  const std::string html = convert(lateWin1252);
  EXPECT_NE(html.find("acaf\xC3\xA9" + kFooter), std::string::npos);
}

TEST(TxtToHtmlTest, DecodesUtf16LeAndBeWithBom) {
  auto encodeUtf16 = [](const std::initializer_list<uint16_t> units, const bool littleEndian) {
    std::string bytes;
    bytes.push_back(static_cast<char>(littleEndian ? 0xFF : 0xFE));
    bytes.push_back(static_cast<char>(littleEndian ? 0xFE : 0xFF));
    for (const uint16_t u : units) {
      if (littleEndian) {
        bytes.push_back(static_cast<char>(u & 0xFF));
        bytes.push_back(static_cast<char>(u >> 8));
      } else {
        bytes.push_back(static_cast<char>(u >> 8));
        bytes.push_back(static_cast<char>(u & 0xFF));
      }
    }
    return bytes;
  };

  // "café <中>\r\n😀" with surrogate pair (0xD83D, 0xDE00) -> U+1F600.
  const std::initializer_list<uint16_t> sample = {'c', 'a', 'f', 0x00E9, ' ', '<', 0x4E2D, '>', '\r', '\n', 0xD83D,
                                                  0xDE00};
  const std::string expected = kHeader + "caf\xC3\xA9 &lt;\xE4\xB8\xAD&gt;<br />\xF0\x9F\x98\x80" + kFooter;
  EXPECT_EQ(convert(encodeUtf16(sample, true)), expected);
  EXPECT_EQ(convert(encodeUtf16(sample, false)), expected);

  // Unpaired surrogates and odd trailing byte become U+FFFD.
  std::string malformed = encodeUtf16({0xD83D, 'A', 0xDC00}, true);
  malformed.push_back(0x42);
  EXPECT_EQ(convert(malformed), kHeader + "\xEF\xBF\xBD" "A\xEF\xBF\xBD\xEF\xBF\xBD" + kFooter);

  // UTF-16 LE surrogate pair split across the 8192-byte read boundary.
  std::string longLe;
  longLe.push_back(static_cast<char>(0xFF));
  longLe.push_back(static_cast<char>(0xFE));
  for (int i = 0; i < 4094; ++i) {
    longLe.push_back('a');
    longLe.push_back(0);
  }
  // Offset 8190..8193: high surrogate (0xD83D) at 8190-8191, low surrogate (0xDE00) at 8192-8193.
  longLe.push_back(static_cast<char>(0x3D));
  longLe.push_back(static_cast<char>(0xD8));
  longLe.push_back(static_cast<char>(0x00));
  longLe.push_back(static_cast<char>(0xDE));
  const std::string html = convert(longLe);
  EXPECT_NE(html.find("a\xF0\x9F\x98\x80" + kFooter), std::string::npos);
  EXPECT_EQ(html.find("\xEF\xBF\xBD"), std::string::npos);
}

TEST(TxtToHtmlTest, HandlesEmptyInput) { EXPECT_EQ(convert(""), kHeader + kFooter); }

TEST(TxtToHtmlTest, KeepsSequencesSplitAcrossReads) {
  // The streamer reads 8 KB at a time; put a euro sign across the boundary.
  std::string content(8191, 'a');
  content += "\xE2\x82\xAC";
  const std::string html = convert(content);
  EXPECT_NE(html.find("a\xE2\x82\xAC" + kFooter), std::string::npos);
  EXPECT_EQ(html.find("\xEF\xBF\xBD"), std::string::npos);
}

}  // namespace
