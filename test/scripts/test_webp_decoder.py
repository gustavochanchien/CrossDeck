#!/usr/bin/env python3
"""Host ASan/UBSan test suite for lib/WebpToBmpConverter streaming VP8 decoder.

Always runs deterministic embedded VP8/VP8L/malformed checks (zero external deps,
safe for GitHub Actions CI). When `cwebp` and `ffmpeg` are installed locally, also
encodes live multi-segment, multi-partition, odd-dimension, VP8X, and full manga-page
WebP images and cross-checks decoded pixels directly against ffmpeg/libwebp reference output.
"""

from __future__ import annotations

import base64
import math
import os
import shutil
import struct
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]

# 64x64 cwebp -q 75 test image:
#   top-left (4..27, 4..27): black box (10) inside white border (245)
#   top-right: solid white (245)
#   bottom-left: solid black (15)
#   bottom-right: diagonal high-contrast stripes (240 / 20)
EMBEDDED_VP8_B64 = (
    "UklGRgYCAABXRUJQVlA4IPoBAACwEACdASpAAEAAPpFCm0olo6IhqAgAsBIJaQATjnwBqhHAP2jqAfYByg7wD+AfQBwhWAaIH4Pygd4N8A6CH9P/"
    "5f9i/rPoC7KPkA/xf9D/ADtAfoB/9/4B/APkA/QD9AP4B////+mbWXcKNW5ZB4ul+HYPSLYFOBF8KjDhS46r5NFshQ3jC6NIDTRUixyAAP7+q0L/"
    "/5eEO3+xMAAPL8KKH237Ak47Du8b1F1280Q2LIB6Mc8TRDsl0DH+Kn1zJ1fW0tQ4ms5ti1/uaugyJOgOvrg7eAoJUmrIsU+sDNP4PrFfPDLTfnVI"
    "4oTCI1bu2aTCWCCWgWOVwKVLR47UV+KWM6qxw6YsJ0rdzos9Vu3JIZzD8vY2CuHgNd+Kn1zJ1fW0tQ4ms5lxveD1QJFdtgxi1JXEZbRLRsLUq/sxi"
    "rsAvr47kJfed03V1KL72H0bHsH8ePrI4TiEKN51gta/LGsY3Rs7IP7v+Iq8xUYhNWOlD2ur2waMxCt8jhgsQo3nWC1r8saxjgMm3fNok59CuGhb1"
    "TAeWezAtjWJ+1ChhKH/XjAIvHaivxSxnBcESwy03qXs1ab8972NnzBvcLrySoy04pb4ko5cXK6fgSCAAagsyspIYo1YTCtWWvpJRnKAb+slt49Ai"
    "VJu8oLGyQjr7soVOtRSf+idDKAAAA=="
)

# 64x64 cwebp -lossless (VP8L) fixture — must be cleanly rejected
EMBEDDED_VP8L_B64 = (
    "UklGRnwAAABXRUJQVlA4THAAAAAvP8APACegpm0D5urkT7A4SkRN2wbM1cmfYHH0UdO2AXN18idYHH3mP9oGAIBt/oOito2kobAUqmGwDFblD2sy"
    "r71eEf1X27YNoxTbGXPG3EBFWR+cDdXAsqX63iC16juDaga1AWoD1GRQxaDq+/9d"
)


def write_stubs(stub_dir: Path) -> None:
  (stub_dir / "freertos").mkdir(parents=True, exist_ok=True)
  (stub_dir / "freertos" / "FreeRTOS.h").write_text("#pragma once\n", encoding="utf-8")
  (stub_dir / "freertos" / "task.h").write_text(
      "#pragma once\ninline void vTaskDelay(unsigned) {}\n", encoding="utf-8"
  )
  (stub_dir / "Logging.h").write_text(
      "#pragma once\n"
      "#define LOG_DBG(tag, fmt, ...) ((void)0)\n"
      "#define LOG_INF(tag, fmt, ...) ((void)0)\n"
      "#define LOG_WRN(tag, fmt, ...) ((void)0)\n"
      "#define LOG_ERR(tag, fmt, ...) ((void)0)\n",
      encoding="utf-8",
  )
  (stub_dir / "Print.h").write_text(
      "#pragma once\n"
      "#include <cstddef>\n"
      "#include <cstdint>\n"
      "class Print {\n"
      " public:\n"
      "  virtual ~Print() = default;\n"
      "  virtual size_t write(uint8_t b) = 0;\n"
      "  virtual size_t write(const uint8_t* buf, size_t size) {\n"
      "    size_t n = 0;\n"
      "    for (size_t i = 0; i < size; ++i) n += write(buf[i]);\n"
      "    return n;\n"
      "  }\n"
      "};\n",
      encoding="utf-8",
  )
  (stub_dir / "HalDisplay.h").write_text(
      "#pragma once\n"
      "class HalDisplay {\n"
      " public:\n"
      "  int getDisplayWidth() const { return 792; }\n"
      "  int getDisplayHeight() const { return 528; }\n"
      "};\n"
      "inline HalDisplay display;\n",
      encoding="utf-8",
  )
  (stub_dir / "HalStorage.h").write_text(
      "#pragma once\n"
      "#include <Print.h>\n"
      "#include <algorithm>\n"
      "#include <cstdint>\n"
      "#include <cstring>\n"
      "#include <vector>\n"
      "class HalFile : public Print {\n"
      " public:\n"
      "  std::vector<uint8_t> data;\n"
      "  size_t pos = 0;\n"
      "  explicit HalFile(std::vector<uint8_t> bytes = {}) : data(std::move(bytes)), pos(0) {}\n"
      "  size_t size() const { return data.size(); }\n"
      "  size_t position() const { return pos; }\n"
      "  bool seek(size_t p) { if (p > data.size()) return false; pos = p; return true; }\n"
      "  int read(void* out, size_t count) {\n"
      "    if (pos >= data.size()) return 0;\n"
      "    size_t n = std::min(count, data.size() - pos);\n"
      "    std::memcpy(out, data.data() + pos, n);\n"
      "    pos += n;\n"
      "    return static_cast<int>(n);\n"
      "  }\n"
      "  size_t write(uint8_t b) override { data.push_back(b); return 1; }\n"
      "  size_t write(const uint8_t* buf, size_t n) override {\n"
      "    data.insert(data.end(), buf, buf + n);\n"
      "    return n;\n"
      "  }\n"
      "};\n",
      encoding="utf-8",
  )


HARNESS_CPP = r"""
#include <HalStorage.h>
#include <WebpToBmpConverter.h>

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <string>
#include <vector>

static bool readAll(const char* path, std::vector<uint8_t>& out) {
  std::ifstream f(path, std::ios::binary);
  if (!f) return false;
  out.assign(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());
  return true;
}

static bool writeAll(const char* path, const std::vector<uint8_t>& data) {
  std::ofstream f(path, std::ios::binary);
  if (!f) return false;
  f.write(reinterpret_cast<const char*>(data.data()), static_cast<std::streamsize>(data.size()));
  return static_cast<bool>(f);
}

int main(int argc, char** argv) {
  if (argc < 3) {
    std::fprintf(stderr, "Usage: %s <probe|1bit|2bit> <in.webp> [out.bmp] [maxW] [maxH] [crop]\n", argv[0]);
    return 2;
  }
  const std::string mode = argv[1];
  std::vector<uint8_t> bytes;
  if (!readAll(argv[2], bytes)) return 3;
  HalFile inFile(std::move(bytes));

  if (mode == "probe") {
    int w = 0, h = 0;
    if (!WebpToBmpConverter::probeDimensions(inFile, w, h)) return 1;
    std::printf("%d %d\n", w, h);
    return 0;
  }

  HalFile outFile;
  bool ok = false;
  if (mode == "1bit") {
    int maxW = (argc >= 5) ? std::atoi(argv[4]) : 0;
    int maxH = (argc >= 6) ? std::atoi(argv[5]) : 0;
    bool crop = (argc >= 7) ? (std::atoi(argv[6]) != 0) : false;
    ok = WebpToBmpConverter::webpFileTo1BitBmpStreamWithSize(inFile, outFile, maxW, maxH, crop);
  } else if (mode == "2bit") {
    bool crop = (argc >= 5) ? (std::atoi(argv[4]) != 0) : true;
    ok = WebpToBmpConverter::webpFileToBmpStream(inFile, outFile, crop, false);
  } else {
    return 2;
  }

  if (!ok) return 1;
  if (argc >= 4 && !writeAll(argv[3], outFile.data)) return 4;
  return 0;
}
"""


def parse_bmp(bmp_bytes: bytes) -> tuple[int, int, int, list[list[int]]]:
  assert bmp_bytes[:2] == b"BM", "Invalid BMP magic"
  pixel_offset = struct.unpack_from("<I", bmp_bytes, 10)[0]
  width = struct.unpack_from("<i", bmp_bytes, 18)[0]
  height_signed = struct.unpack_from("<i", bmp_bytes, 22)[0]
  bpp = struct.unpack_from("<H", bmp_bytes, 28)[0]
  height = abs(height_signed)
  top_down = height_signed < 0
  assert width > 0 and height > 0 and bpp in (1, 2)
  row_bytes = ((width * bpp + 31) // 32) * 4
  assert len(bmp_bytes) == pixel_offset + row_bytes * height, (
      f"BMP size mismatch: {len(bmp_bytes)} != {pixel_offset + row_bytes * height}"
  )
  pixels: list[list[int]] = [[0] * width for _ in range(height)]
  for row in range(height):
    dst_y = row if top_down else (height - 1 - row)
    base = pixel_offset + row * row_bytes
    if bpp == 1:
      for x in range(width):
        bit = (bmp_bytes[base + (x >> 3)] >> (7 - (x & 7))) & 1
        pixels[dst_y][x] = 255 if bit else 0
    else:
      for x in range(width):
        shift = 6 - ((x * 2) & 7)
        val = (bmp_bytes[base + ((x * 2) >> 3)] >> shift) & 3
        pixels[dst_y][x] = val * 85
  return width, height, bpp, pixels


def block_mae(img_a: list[list[int]], img_b: list[list[int]], block: int = 8) -> float:
  """Compare local block brightness averages (handles 1-bit dithering vs grayscale cleanly)."""
  h = len(img_a)
  w = len(img_a[0])
  assert len(img_b) == h and len(img_b[0]) == w
  total = 0.0
  count = 0
  for by in range(0, h - block + 1, block):
    for bx in range(0, w - block + 1, block):
      sa = 0
      sb = 0
      for dy in range(block):
        row_a = img_a[by + dy]
        row_b = img_b[by + dy]
        for dx in range(block):
          sa += row_a[bx + dx]
          sb += row_b[bx + dx]
      total += abs(sa - sb) / (block * block)
      count += 1
  return total / max(count, 1)


def wrap_vp8_as_vp8x(vp8_webp: bytes, animated: bool = False) -> bytes:
  """Wrap an existing simple VP8 WebP file inside a VP8X + EXIF + VP8 container."""
  assert vp8_webp[:4] == b"RIFF" and vp8_webp[8:12] == b"WEBP" and vp8_webp[12:16] == b"VP8 "
  vp8_chunk = vp8_webp[12:]
  # 10-byte VP8X payload: flags (1B), reserved (3B), width-1 (3B LE), height-1 (3B LE)
  flags = 0x08 | (0x02 if animated else 0x00)  # EXIF flag (+ optional ANIM)
  vp8x_payload = struct.pack("<BBBB", flags, 0, 0, 0) + (63).to_bytes(3, "little") + (63).to_bytes(3, "little")
  exif_payload = b"Exif\x00\x00CROSSDECK"  # 15 bytes -> odd size tests RIFF 2-byte padding!
  body = (
      b"WEBP"
      + b"VP8X"
      + struct.pack("<I", len(vp8x_payload))
      + vp8x_payload
      + b"EXIF"
      + struct.pack("<I", len(exif_payload))
      + exif_payload
      + b"\x00"  # odd chunk pad byte
      + vp8_chunk
  )
  return b"RIFF" + struct.pack("<I", len(body)) + body


def main() -> int:
  cxx = shutil.which("c++") or shutil.which("clang++") or shutil.which("g++")
  if not cxx:
    print("FAIL: no C++ compiler found", file=sys.stderr)
    return 1

  with tempfile.TemporaryDirectory(prefix="crossdeck_webp_test_") as tmp:
    tmp_dir = Path(tmp)
    stub_dir = tmp_dir / "stubs"
    write_stubs(stub_dir)
    harness_cpp = tmp_dir / "harness.cpp"
    harness_cpp.write_text(HARNESS_CPP, encoding="utf-8")
    exe = tmp_dir / "webp_test"

    cmd = [
        cxx,
        "-std=c++20",
        "-O1",
        "-g",
        "-Wall",
        "-Wextra",
        "-Werror",
        "-fsanitize=address,undefined",
        f"-I{stub_dir}",
        f"-I{ROOT / 'lib' / 'WebpToBmpConverter'}",
        f"-I{ROOT / 'lib' / 'GfxRenderer'}",
        f"-I{ROOT / 'lib' / 'Memory'}",
        str(harness_cpp),
        str(ROOT / "lib" / "WebpToBmpConverter" / "WebpToBmpConverter.cpp"),
        str(ROOT / "lib" / "GfxRenderer" / "BmpStreamWriter.cpp"),
        str(ROOT / "lib" / "GfxRenderer" / "BitmapHelpers.cpp"),
        "-o",
        str(exe),
    ]
    subprocess.check_call(cmd)

    # 1. Deterministic embedded VP8 test (always runs in CI)
    vp8_bytes = base64.b64decode(EMBEDDED_VP8_B64)
    vp8_file = tmp_dir / "embedded.webp"
    vp8_file.write_bytes(vp8_bytes)

    probe_out = subprocess.check_output([str(exe), "probe", str(vp8_file)], text=True).strip()
    assert probe_out == "64 64", f"Unexpected probe output: {probe_out}"

    bmp_1bit = tmp_dir / "embedded_1bit.bmp"
    subprocess.check_call([str(exe), "1bit", str(vp8_file), str(bmp_1bit), "0", "0", "0"])
    w, h, bpp, px = parse_bmp(bmp_1bit.read_bytes())
    assert (w, h, bpp) == (64, 64, 1)

    # Check quadrant luminance expectations of embedded pattern:
    # - Center of black box in top-left (8..24, 8..24) must be dark (< 40)
    tl_box = sum(px[y][x] for y in range(8, 24) for x in range(8, 24)) / (16 * 16)
    # - Top-right quadrant (36..60, 4..28) must be bright (> 220)
    tr_quad = sum(px[y][x] for y in range(4, 28) for x in range(36, 60)) / (24 * 24)
    # - Bottom-left quadrant (4..28, 36..60) must be dark (< 40)
    bl_quad = sum(px[y][x] for y in range(36, 60) for x in range(4, 28)) / (24 * 24)
    # - Bottom-right quadrant (diagonal stripes) must be mid-gray average (85..170)
    br_quad = sum(px[y][x] for y in range(36, 60) for x in range(36, 60)) / (24 * 24)
    assert tl_box < 40, f"Top-left black box too bright: {tl_box:.1f}"
    assert tr_quad > 220, f"Top-right white quadrant too dark: {tr_quad:.1f}"
    assert bl_quad < 40, f"Bottom-left black quadrant too bright: {bl_quad:.1f}"
    assert 85 < br_quad < 170, f"Bottom-right striped quadrant out of range: {br_quad:.1f}"
    print(f"PASS: embedded VP8 64x64 decode (TL={tl_box:.1f}, TR={tr_quad:.1f}, BL={bl_quad:.1f}, BR={br_quad:.1f})")

    # 2. VP8X + odd-sized EXIF metadata container test
    vp8x_file = tmp_dir / "vp8x_exif.webp"
    vp8x_file.write_bytes(wrap_vp8_as_vp8x(vp8_bytes, animated=False))
    bmp_vp8x = tmp_dir / "vp8x_out.bmp"
    subprocess.check_call([str(exe), "1bit", str(vp8x_file), str(bmp_vp8x), "0", "0", "0"])
    assert bmp_vp8x.read_bytes() == bmp_1bit.read_bytes(), "VP8X wrapper altered decoded output"
    print("PASS: VP8X + EXIF metadata chunk skipping")

    # 3. Clean rejections: VP8L lossless, Animated VP8X, garbage, truncated
    vp8l_file = tmp_dir / "embedded_lossless.webp"
    vp8l_file.write_bytes(base64.b64decode(EMBEDDED_VP8L_B64))
    assert subprocess.run([str(exe), "probe", str(vp8l_file)]).returncode != 0, "VP8L must be rejected"
    assert subprocess.run([str(exe), "1bit", str(vp8l_file), str(tmp_dir / "x.bmp")]).returncode != 0

    anim_file = tmp_dir / "anim.webp"
    anim_file.write_bytes(wrap_vp8_as_vp8x(vp8_bytes, animated=True))
    assert subprocess.run([str(exe), "probe", str(anim_file)]).returncode != 0, "Animated VP8X must be rejected"

    for name, bad in [
        ("empty", b""),
        ("not_webp", b"RIFF\x10\x00\x00\x00WAVEfmt "),
        ("trunc_hdr", vp8_bytes[:24]),
        ("trunc_mid", vp8_bytes[: len(vp8_bytes) // 2]),
        ("bad_startcode", vp8_bytes[:23] + b"\x00\x00\x00" + vp8_bytes[26:]),
    ]:
      bad_path = tmp_dir / f"bad_{name}.webp"
      bad_path.write_bytes(bad)
      res = subprocess.run([str(exe), "1bit", str(bad_path), str(tmp_dir / f"bad_{name}.bmp")])
      # Must NEVER crash/UBSan; corrupt/truncated streams should reject cleanly (non-zero)
      assert res.returncode in (0, 1), f"Crash on malformed input {name}: rc={res.returncode}"
      if name in ("empty", "not_webp", "trunc_hdr", "bad_startcode"):
        assert res.returncode == 1, f"Expected rejection on {name}, got rc={res.returncode}"
    print("PASS: VP8L, animated VP8X, and malformed/truncated inputs handled safely under ASan/UBSan")

    # 4. Live cwebp + ffmpeg visual cross-verification when tools are available locally
    cwebp = shutil.which("cwebp") or ("/opt/homebrew/bin/cwebp" if os.path.exists("/opt/homebrew/bin/cwebp") else None)
    ffmpeg = shutil.which("ffmpeg") or ("/opt/homebrew/bin/ffmpeg" if os.path.exists("/opt/homebrew/bin/ffmpeg") else None)
    if cwebp and ffmpeg:
      cases = [
          ("gradient_128", 128, 128, ["-q", "80"], "gradient"),
          ("odd_manga_137x211", 137, 211, ["-q", "60", "-segments", "4"], "manga"),
          ("multipart_320x480", 320, 480, ["-q", "55", "-partition_limit", "50", "-m", "6"], "manga"),
          ("fullpage_800x1200", 800, 1200, ["-q", "70", "-segments", "4"], "manga"),
      ]
      for cname, cw, ch, flags, pattern in cases:
        ppm = tmp_dir / f"{cname}.ppm"
        rgb = bytearray(cw * ch * 3)
        idx = 0
        for y in range(ch):
          for x in range(cw):
            if pattern == "gradient":
              v = int((x * 255) / max(cw - 1, 1)) if y < ch // 2 else int((y * 255) / max(ch - 1, 1))
            else:
              # Realistic synthetic manga panel: white gutter, black panel borders, screentone, speech bubble
              margin = 10
              if x < margin or x >= cw - margin or y < margin or y >= ch - margin:
                v = 250
              elif abs(x - margin) < 3 or abs(x - (cw - margin)) < 3 or abs(y - margin) < 3 or abs(y - (ch - margin)) < 3:
                v = 12
              elif abs(y - ch // 2) < 4:
                v = 248
              elif (x - cw // 3) ** 2 + (y - ch // 4) ** 2 < (min(cw, ch) // 6) ** 2:
                v = 250  # speech bubble interior
              elif (x - cw // 3) ** 2 + (y - ch // 4) ** 2 < (min(cw, ch) // 6 + 3) ** 2:
                v = 15  # speech bubble outline
              elif y < ch // 2:
                v = 210 if ((x // 2 + y // 2) % 2 == 0) else 80  # screentone
              else:
                v = int(20 + 215 * (0.5 + 0.5 * math.sin(x * 0.09) * math.cos(y * 0.07)))
            rgb[idx] = v
            rgb[idx + 1] = v
            rgb[idx + 2] = v
            idx += 3
        ppm.write_bytes(f"P6\n{cw} {ch}\n255\n".encode() + bytes(rgb))

        webp_path = tmp_dir / f"{cname}.webp"
        subprocess.check_call([cwebp, "-quiet", *flags, str(ppm), "-o", str(webp_path)])

        # Decode reference luminance via ffmpeg
        ref_raw = subprocess.check_output(
            [ffmpeg, "-v", "error", "-i", str(webp_path), "-f", "rawvideo", "-pix_fmt", "gray", "-"]
        )
        assert len(ref_raw) == cw * ch
        ref_img = [list(ref_raw[y * cw : (y + 1) * cw]) for y in range(ch)]

        # Decode with our streaming VP8 decoder (1:1 1-bit BMP)
        out_bmp = tmp_dir / f"{cname}.bmp"
        subprocess.check_call([str(exe), "1bit", str(webp_path), str(out_bmp), "0", "0", "0"])
        dw, dh, dbpp, dec_img = parse_bmp(out_bmp.read_bytes())
        assert (dw, dh, dbpp) == (cw, ch, 1)

        mae = block_mae(dec_img, ref_img, block=8)
        assert mae < 20.0, f"{cname}: block MAE too high vs ffmpeg reference ({mae:.2f})"
        print(f"PASS: live cwebp+ffmpeg {cname} ({cw}x{ch}, 8x8 block MAE={mae:.2f})")

        # Also test aspect-fit scaling to X3 display (528x792) on the full manga page
        if cname == "fullpage_800x1200":
          scaled_bmp = tmp_dir / f"{cname}_x3.bmp"
          subprocess.check_call([str(exe), "1bit", str(webp_path), str(scaled_bmp), "528", "792", "0"])
          sw, sh, sbpp, _ = parse_bmp(scaled_bmp.read_bytes())
          assert sw <= 528 and sh <= 792 and (sw == 528 or sh == 792) and sbpp == 1
          bmp2 = tmp_dir / f"{cname}_2bit.bmp"
          subprocess.check_call([str(exe), "2bit", str(webp_path), str(bmp2), "0"])
          w2, h2, bpp2, _ = parse_bmp(bmp2.read_bytes())
          assert w2 <= 528 and h2 <= 792 and bpp2 == 2
          print(f"PASS: full manga page scaling -> 1-bit {sw}x{sh}, 2-bit {w2}x{h2}")
    else:
      print("INFO: cwebp/ffmpeg not in PATH; skipped live encode cross-check (embedded checks passed)")

  print("ALL WEBP DECODER TESTS PASSED")
  return 0


if __name__ == "__main__":
  raise SystemExit(main())
