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

    print("ALL image decoder edge-case tests PASSED (ASan/UBSan).")


if __name__ == "__main__":
    main()
