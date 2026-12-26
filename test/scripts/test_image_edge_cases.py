#!/usr/bin/env python3
"""Host ASan/UBSan regression tests for image decoder edge cases (IMG-02..IMG-12)."""

from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[2]

STUB_HAL_STORAGE_H = r"""#pragma once
#include <cstddef>
#include <string>

class HalFile {
 public:
  bool isOpen() const { return open_; }
  bool close() { open_ = false; return true; }
  size_t write(const void*, size_t n) { return n; }
 private:
  bool open_ = false;
};

class HalStorage {
 public:
  bool openFileForWrite(const char*, const std::string&, HalFile&) { return true; }
  bool remove(const char*) { return true; }
};

inline HalStorage Storage;
"""

CPP_HARNESS = r"""
#include <cassert>
#include <cstdint>
#include <string>

#include <HalStorage.h>
#include <Logging.h>

#include "Epub/converters/PixelCache.h"

int main() {
  // IMG-02: Zero-dimension PNG cache request must fail cleanly without dividing by zero (UBSan catches div0)
  PixelCache cache;
  assert(!cache.begin("/tmp/zero.pxc", 0, 0, 10, 10, 1));
  assert(!cache.begin("/tmp/zero_w.pxc", 0, 100, 10, 10, 1));
  assert(!cache.begin("/tmp/zero_h.pxc", 100, 0, 10, 10, 1));
  assert(!cache.begin("/tmp/neg.pxc", -4, 10, 10, 10, 1));
  return 0;
}
"""


def main() -> None:
    with tempfile.TemporaryDirectory() as tmp:
        tmp_path = Path(tmp)
        stub_dir = tmp_path / "stubs"
        stub_dir.mkdir()
        (stub_dir / "HalStorage.h").write_text(STUB_HAL_STORAGE_H, encoding="utf-8")
        src = tmp_path / "test_pixel_cache_div0.cpp"
        exe = tmp_path / "test_pixel_cache_div0"
        src.write_text(CPP_HARNESS, encoding="utf-8")
        subprocess.run(
            [
                "c++",
                "-std=c++17",
                "-O1",
                "-g",
                "-fsanitize=address,undefined",
                "-fno-omit-frame-pointer",
                f"-I{stub_dir}",
                f"-I{ROOT / 'test/weather_anki_store/stubs'}",
                f"-I{ROOT / 'lib/Epub'}",
                str(src),
                "-o",
                str(exe),
            ],
            check=True,
        )
        subprocess.run([str(exe)], check=True)

    # Verify static invariants for IMG-07, IMG-09, IMG-10, IMG-12
    png_fb = (ROOT / "lib/Epub/Epub/converters/PngToFramebufferConverter.cpp").read_text(encoding="utf-8")
    assert "sizeof(PNG)" in png_fb
    assert "new (std::nothrow) HalFile()" in png_fb
    assert "ctx.dstWidth <= 0 || ctx.dstHeight <= 0" in png_fb

    sd_font = (ROOT / "lib/EpdFont/SdCardFont.cpp").read_text(encoding="utf-8")
    assert "static_cast<uint64_t>(iv.last) - static_cast<uint64_t>(iv.first) + 1ULL" in sd_font

    dpw = (ROOT / "lib/Epub/Epub/converters/DirectPixelWriter.h").read_text(encoding="utf-8")
    assert (
        "static_cast<unsigned>(phyX) >= static_cast<unsigned>(displayWidth)" in dpw
        or "static_cast<unsigned>(phyX) >= static_cast<unsigned>(displayWidthBytes * 8)" in dpw
    )

    # Host ASan/UBSan test of real ImageBlock.cpp render-failure tracking & retry lifecycle
    test_image_block_render_failure_retry()

    # Verify EpubReaderActivity low-heap chapter image decode invariants
    era_h = (ROOT / "src/activities/reader/EpubReaderActivity.h").read_text(encoding="utf-8")
    era_cpp = (ROOT / "src/activities/reader/EpubReaderActivity.cpp").read_text(encoding="utf-8")
    assert "bool pageHadImageRenderFailure = false;" in era_h

    rc_start = era_cpp.index("void EpubReaderActivity::renderContents(")
    rc_end = era_cpp.index("int EpubReaderActivity::clippingAtPoint(", rc_start)
    rc_body = era_cpp[rc_start:rc_end]
    # Proactive suspension runs before imageGrayscale gating (covers IMAGES_DISPLAY_BW too)
    assert "page->hasImagesNeedingDecode()" in rc_body
    assert rc_body.index("page->hasImagesNeedingDecode()") < rc_body.index("const bool imageGrayscale")
    assert rc_body.index("section->suspendBuild()") < rc_body.index("page->render(")
    # Low-heap retry fallback clears caches/failures, decodes, re-prewarms, and redraws cleanly
    retry_pos = rc_body.index("if (ImageBlock::hasRenderFailures())")
    retry_block = rc_body[retry_pos:]
    assert "section->suspendBuild()" in retry_block
    assert "ImageBlock::releaseRenderCache()" in retry_block
    assert "fcm->releaseSdFontCaches()" in retry_block
    assert "ImageBlock::clearRenderFailures()" in retry_block
    assert "renderer.clearScreen()" in retry_block

    # Self-healing safety net in backgroundBuildTick + cleared on turns / updated after renderContents
    bg_start = era_cpp.index("bool EpubReaderActivity::backgroundBuildTick()")
    bg_end = era_cpp.index("void EpubReaderActivity::idlePrewarmTick()", bg_start)
    bg_body = era_cpp[bg_start:bg_end]
    assert "!section->isBuilding()" in bg_body
    assert "pageHadImageRenderFailure" in bg_body
    assert "requestUpdate()" in bg_body
    assert "pageHadImageRenderFailure = ImageBlock::hasRenderFailures();" in era_cpp

    print("ALL image decoder edge-case tests PASSED (ASan/UBSan).")


def test_image_block_render_failure_retry() -> None:
    """Compile real ImageBlock.cpp under ASan/UBSan and verify hasRenderFailures() + retry."""
    stubs = {
        "HalStorage.h": r"""#pragma once
#include <cstddef>
#include <cstdint>
#include <map>
#include <string>
#include <vector>

class HalFile {
 public:
  void bind(const std::vector<uint8_t>* d) { data_ = d; pos_ = 0; open_ = (d != nullptr); }
  bool isOpen() const { return open_; }
  bool close() { open_ = false; return true; }
  size_t size() const { return data_ ? data_->size() : 0; }
  bool seek(size_t p) { pos_ = p; return true; }
  int read(void* dst, size_t n) {
    if (!data_ || pos_ >= data_->size()) return 0;
    size_t avail = data_->size() - pos_;
    if (n > avail) n = avail;
    __builtin_memcpy(dst, data_->data() + pos_, n);
    pos_ += n;
    return static_cast<int>(n);
  }
 private:
  const std::vector<uint8_t>* data_ = nullptr;
  size_t pos_ = 0;
  bool open_ = false;
};

class HalStorage {
 public:
  std::map<std::string, std::vector<uint8_t>> files;
  bool exists(const char* path) const { return files.count(path) != 0; }
  bool openFileForRead(const char*, const std::string& path, HalFile& f) {
    auto it = files.find(path);
    if (it == files.end()) return false;
    f.bind(&it->second);
    return true;
  }
};

inline HalStorage Storage;
""",
        "HalDisplay.h": "#pragma once\n",
        "ImageOpsConfig.h": "#pragma once\n#define CROSSPOINT_ACCELERATED_IMAGES 0\n",
        "Memory.h": r"""#pragma once
#include <memory>
#include <new>
template <typename T>
std::unique_ptr<T> makeUniqueNoThrow(size_t n) {
  return std::unique_ptr<T>(new (std::nothrow) typename std::remove_extent<T>::type[n]);
}
struct FakeEsp {
  size_t getFreeHeap() const { return 128 * 1024; }
  size_t getMaxAllocHeap() const { return 64 * 1024; }
};
inline FakeEsp ESP;
""",
        "FontCacheManager.h": r"""#pragma once
class FontCacheManager {
 public:
  bool scanning = false;
  bool isScanning() const { return scanning; }
};
""",
        "BitmapHelpers.h": r"""#pragma once
#include <cstdint>
struct GrayPixel { bool write; bool black; };
inline GrayPixel grayPlanePixel(uint8_t, bool, bool) { return {false, false}; }
""",
        "GfxRenderer.h": r"""#pragma once
#include <cstdint>
class FontCacheManager;
class GfxRenderer {
 public:
  enum RenderMode { BW, GRAYSCALE_LSB, GRAYSCALE_MSB };
  enum Orientation { Portrait, LandscapeClockwise, PortraitInverted, LandscapeCounterClockwise };
  FontCacheManager* fcm = nullptr;
  int placeholderCalls = 0;
  int preservePolarityCalls = 0;
  uint8_t fb[1024] = {};

  FontCacheManager* getFontCacheManager() const { return fcm; }
  int getScreenWidth() const { return 480; }
  int getScreenHeight() const { return 800; }
  bool glyphIntersectsStrip(int, int, int, int) const { return true; }
  void fillRect(int, int, int, int, bool state) { if (state) ++placeholderCalls; }
  void preserveImagePolarity(int, int, int, int) { ++preservePolarityCalls; }
  uint8_t* getWriteTarget() { return fb; }
  int getWriteOriginY() const { return 0; }
  int getWriteRows() const { return 64; }
  RenderMode getRenderMode() const { return BW; }
  bool grayPlanesAreAbsolute() const { return false; }
  bool imagesDitheredInBw() const { return false; }
  uint16_t getDisplayWidthBytes() const { return 16; }
  int getDisplayWidth() const { return 128; }
  int getDisplayHeight() const { return 64; }
  Orientation getOrientation() const { return LandscapeCounterClockwise; }
};
""",
        "BufferedFile.h": r"""#pragma once
namespace serialization {
class BufferedFileReader {};
class BufferedFileWriter { public: bool ok() const { return true; } };
}
""",
        "Serialization.h": r"""#pragma once
#include <string>
namespace serialization {
class BufferedFileReader;
class BufferedFileWriter;
inline void writeString(BufferedFileWriter&, const std::string&) {}
template <typename T> inline void writePod(BufferedFileWriter&, const T&) {}
inline bool readString(BufferedFileReader&, std::string&, size_t) { return false; }
template <typename T> inline bool tryReadPod(BufferedFileReader&, T&) { return false; }
}
""",
    }

    harness = r"""
#include <cassert>
#include <string>
#include <vector>

#include <FontCacheManager.h>
#include <GfxRenderer.h>
#include <HalStorage.h>
#include <Logging.h>

#include "Epub/blocks/ImageBlock.h"
#include "Epub/converters/ImageDecoderFactory.h"

namespace {
struct FakeDecoder final : public ImageToFramebufferDecoder {
  bool shouldSucceed = false;
  int calls = 0;
  bool decodeToFramebuffer(const std::string&, GfxRenderer&, const RenderConfig&) override {
    ++calls;
    return shouldSucceed;
  }
  bool getDimensions(const std::string&, ImageDimensions&) const override { return false; }
  const char* getFormatName() const override { return "FAKE"; }
};

FakeDecoder gDecoder;
}  // namespace

ImageToFramebufferDecoder* ImageDecoderFactory::getDecoder(const std::string&) { return &gDecoder; }
bool ImageDecoderFactory::isFormatSupported(const std::string&) { return true; }

int main() {
  GfxRenderer renderer;
  FontCacheManager fcm;
  renderer.fcm = &fcm;

  // 1. Clean initial state
  ImageBlock::clearRenderFailures();
  assert(!ImageBlock::hasRenderFailures());

  // 2. Missing image file records failure and draws placeholder
  ImageBlock missing("/img/missing.png", "", 40, 40);
  assert(missing.needsDecode());
  missing.render(renderer, 10, 10);
  assert(ImageBlock::hasRenderFailures());
  assert(!missing.needsDecode());
  assert(renderer.placeholderCalls == 1);
  assert(renderer.preservePolarityCalls == 0);

  // 3. Clearing failures resets hasRenderFailures() and allows retry
  ImageBlock::clearRenderFailures();
  assert(!ImageBlock::hasRenderFailures());
  assert(missing.needsDecode());

  // 4. Simulated low-heap decode failure -> clear -> retry succeeds
  Storage.files["/img/ch1.png"] = {0x89, 'P', 'N', 'G', 0x0D, 0x0A};
  ImageBlock chapterImg("/img/ch1.png", "", 60, 60);
  gDecoder.shouldSucceed = false;
  gDecoder.calls = 0;
  chapterImg.render(renderer, 0, 0);
  assert(gDecoder.calls == 1);
  assert(ImageBlock::hasRenderFailures());
  assert(!chapterImg.needsDecode());

  // Retry after freeing build/font caches: clearRenderFailures() + re-render succeeds
  ImageBlock::clearRenderFailures();
  assert(!ImageBlock::hasRenderFailures());
  assert(chapterImg.needsDecode());
  gDecoder.shouldSucceed = true;
  chapterImg.render(renderer, 0, 0);
  assert(gDecoder.calls == 2);
  assert(!ImageBlock::hasRenderFailures());
  assert(renderer.preservePolarityCalls == 1);

  return 0;
}
"""

    with tempfile.TemporaryDirectory() as tmp:
        tmp_path = Path(tmp)
        stub_dir = tmp_path / "stubs"
        stub_dir.mkdir()
        for name, content in stubs.items():
            (stub_dir / name).write_text(content, encoding="utf-8")
        src = tmp_path / "test_image_block_retry.cpp"
        exe = tmp_path / "test_image_block_retry"
        src.write_text(harness, encoding="utf-8")
        subprocess.run(
            [
                "c++",
                "-std=c++17",
                "-O1",
                "-g",
                "-fsanitize=address,undefined",
                "-fno-omit-frame-pointer",
                f"-I{stub_dir}",
                f"-I{ROOT / 'test/weather_anki_store/stubs'}",
                f"-I{ROOT / 'lib/Epub'}",
                str(ROOT / "lib/Epub/Epub/blocks/ImageBlock.cpp"),
                str(src),
                "-o",
                str(exe),
            ],
            check=True,
        )
        subprocess.run([str(exe)], check=True)


if __name__ == "__main__":
    main()
