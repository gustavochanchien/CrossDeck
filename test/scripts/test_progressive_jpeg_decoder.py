#!/usr/bin/env python3
"""Host ASan/UBSan test suite for lib/JpegToBmpConverter/ProgressiveJpegDecoder.

Runs deterministic embedded progressive JPEG fixtures (zero external deps, safe for CI):
  - 4:2:0 color progressive JPEG with odd dimensions (73x59 -> odd MCU edge blocks + 10 scans + redefined DHTs)
  - 4:2:0 color progressive JPEG with odd block counts (70x50 -> yBlocksW=9, yBlocksH=7, right+bottom MCU padding)
  - Grayscale progressive JPEG (64x64, non-interleaved multi-pass DC+AC refine)
  - Progressive JPEG with DRI restart markers (-restart 2 -> RST0..RST7 across concurrent cursors)
  - Wide >2048px progressive JPEG (2160x16 -> 1/2-scale 4x4 IDCT + 64-bit nzMask across 5 coeff chunks)
  - Auto 1/2-scale 4x4 IDCT when target <= 1/2 source, plus pure (3,3) zigzag[24] basis contrast check
  - Crafted 16-bit DQT (pq=1, 65535) progressive JPEG in 8x8 and 4x4 modes under ASan+UBSan (no overflow UB)
  - Baseline JPEG (SOF0) -> clean ProgressiveDecodeResult::Fallback with file rewound & 0 output bytes
  - Unsupported Adobe RGB APP14 progressive JPEG -> clean Fallback
  - Truncated/corrupted fuzz inputs -> no crashes/UB/leaks under ASan+UBSan
  - Mid-decode cancel callback -> clean abort
"""

from __future__ import annotations

import base64
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]

# 73x59 4:2:0 color progressive JPEG (cjpeg -progressive -optimize -quality 80):
#   TL: white with 1px dark diagonal + box border, TR: black with white diagonal,
#   BL: smooth horizontal gradient, BR: high-contrast diagonal stripes
PROG_420_ODD_B64 = (
    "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"
)

# 64x64 grayscale progressive JPEG (cjpeg -grayscale -progressive -optimize -quality 80)
PROG_GRAY_B64 = (
    "/9j/4AAQSkZJRgABAQAAAQABAAD/2wBDAAYEBQYFBAYGBQYHBwYIChAKCgkJChQODwwQFxQYGBcUFhYaHSUfGhsjHBYWICwgIyYnKSopGR8tMC0o"
    "MCUoKSj/wgALCABAAEABAREA/8QAGgABAAMBAQEAAAAAAAAAAAAABgADBQgCB//aAAgBAQAAAAHZRZ2j8sGeJ0TJp8zMxnj7xonUXO3tmM6G08yc"
    "7T2zPJkiYPfRA6ZImHUS8AmSJg8voDpkiYPfRP/EAB8QAAEEAQUBAAAAAAAAAAAAAAIAAQMEBRAUIiMzNP/aAAgBAQABBQK5ajgi3sSvW4yh3sS4"
    "ZuMhcS0yPh8iyPghJxLhm4yFxJXrcZQ72JXLUcEW9i0EnEuGbjIXEsj4LI+HyaiTiXDNx11XVdV0RA8XeNoRB4iIHirquq6rrvG0Ig8REDxd42q6"
    "rquq6EQeIiB4u8bQiDxV1XVdV0RA8XeNoRB4iIHi/8QAMxAAAQMBBAUJCQAAAAAAAAAAAQIDBPAhMVFxAAVC0eEQERMgMnOClLIUIjNSYWSxs+L/"
    "2gAIAQEABj8CSAl72bpEH3mVDo+ZQOF1ZdmR5de7RPMl/wCK3ewv5x9NOzI8uvdpso1mgZB8b6yKVAhQsIPKnvWvWnT7b9f8/jK5PetetPIFJJCh"
    "aCNNlGs0DIPjfWRSoEKFhB5E8yX/AIrd7C/nH007Mjy692iQEvezdIg+8yodHzKBwurLsyPLr3cgUkkKFoI02UazQMg+N9ZFKgQoWEHRPetetPIn"
    "vWvWnT7b9f8AP4yu5ApJIULQRpso1mgZB8b6y6jTz7RTETZFhi904muOy7rZ0eCMmqxdZYdKYibZUw3unAVxaefaKYibIsMXunE1x6my7rZ0eCMm"
    "qxdZYdKYibZUw3unAVxaefaKYibIsMXunE1x2XdbOjwRk1WPUdZYdKYibZUw3unAVxaefaKYibIsMXunE1x2XdbOjwRk1WLrLDpTETbKmG904CuP"
    "UaefaKYibIsMXunE1x2XdbOjwRk1WLrLDpTETbKmG904CuLTz7RTETZFhi904muP/8QAIhAAAQQBBAMBAQAAAAAAAAAAAQARMUEhYYGh0RBRwfAg"
    "/9oACAEBAAE/IRNgYZiWyfTgSDgOD4Ux1IMCC34U/jSAHA/sIb2rAxB9H+3XF0b2rgxB9hfGkAOB/YQ3tWBiD6PgdSDAgt+FMTYGGYlsn04Eg4Dg"
    "+VM3tXBiD7C+NIAcD+whvasDEH0f7dOuJvauDEH2F8aQA4H9hKKioqI3ktkg7nWbdey3s55t1N5LdIe51m3U3ktkg7nWbdaKioqLst7OebdTeS3SH"
    "udZt1N5LZIO51m3Xst7OebdaKioqI3kt0h7nWbdTeS2SDudZt17Leznm3U3kt0h7nWbdaKioqI3ktkg7nWbdey3s55t1N5LdIe51m3U3ktkg7nWbd"
    "f/2gAIAQEAAAAQgwEoDKCgoKD/xAAgEAEAAgIABwEAAAAAAAAAAAABESEAYRAgQXGBwfAx/9oACAEBAAE/EHJZ0NIBihAMoARwujO0pnC1iTAwfqw"
    "AqHB19SNugA7QYomSkGYQbESEed0edAmSkGZELESRM+pG3QAdoMUTJSDMINiJCPAztKZwtYkwMH6sAKhwdOSzoaQDFCAZQAjjdAmSkGZELESRM+p"
    "G3QAdoMUTJSDMINiJCPO6dHgTJSDMiFiJImfUjboAO0HKgBqUmzsohZXbA9ViZ5AG04DqUuzsohYVbANSk2dlELK7coAHqsTPIA2nAdSl2dlELCrY"
    "BqUmzsohZXbA9ViZ5AG08oADqUuzsohYVbANSk2dlELK7YHqsTPIA2nAdSl2dlELCrcoABqUmzsohZXbA9ViZ5AG04DqUuzsohYVbANSk2dlELK7Y"
    "H//2Q=="
)

# 73x59 4:2:0 color progressive JPEG with DRI restart markers (-restart 2)
PROG_DRI_B64 = (
    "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"
    "wYmyKB7u0ptq5pNO+hEGw8kra7mrn//2Q=="
)

# 2160x16 grayscale progressive JPEG (>2048px wide -> exercises 1/2-scale 4x4 IDCT + nzMask across 5 chunks):
#   x in [0..719]: diagonal stripes, [720..1439]: top half white / bottom half black, [1440..2159]: vertical bars
PROG_WIDE_HALF_B64 = (
    "/9j/4AAQSkZJRgABAQAAAQABAAD/2wBDAAgGBgcGBQgHBwcJCQgKDBQNDAsLDBkSEw8UHRofHh0aHBwgJC4nICIsIxwcKDcpLDAxNDQ0Hyc5PTgy"
    "PC4zNDL/wgALCAAQCHABAREA/8QAFwABAQEBAAAAAAAAAAAAAAAAAAcGAf/aAAgBAQAAAAHoAAAAAAAAAAAAAANyAAAAAAAAAAAAAACGXOGXOGXO"
    "GXOGXOGXOGXOGXOGXOGXOGXOGXOGXOGXOGXOGXOGXOGXOGXOGXOGXOGXOGXOGXOGXOGXOGXOGXOGXOGXOGXOGXOGXOGXOGXOGXOGXOGXOGXOGXOG"
    "XOGXOGXOGXOGXPDAAAAAAAAAAAAAAAwoAAAAAAAAAAAAAAFzhlzhlzhlzhlzhlzhlzhlzhlzhlzhlzhlzhlzhlzhlzhlzhlzhlzhlzhlzhlzhlzh"
    "lzhlzhlzhlzhlzhlzhlzhlzhlzhlzhlzhlzhlzhlzhlzhlzhlzhlzhlzhlzhlzhlzhlz/8QAFhABAQEAAAAAAAAAAAAAAAAAMwBw/9oACAEBAAEF"
    "AnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnnzV5555555555555555555"
    "555555555555555555555555555555555555555555555555555555555555555555555581/8QAHhAAAQIHAQAAAAAAAAAAAAAAAwHwAAUVISIz"
    "UXD/2gAIAQEABj8CqEwxAmoPW7RUJhiBNQet2ioTDECag9btFQmGIE1B63aKhMMQJqD1u0VCYYgTUHrdoqEwxAmoPW7RUJhiBNQet2ioTDECag9b"
    "tFQmGIE1B63aKhMMQJqD1u0VCYYgTUHrdoqEwxAmoPW7RUJhiBNQet2ioTDECag9btFQmGIE1B63aKhMMQJqD1u0VCYYgTUHrdoqEwxAmoPW7RUJ"
    "hiBNQet2ioTDECag9btFQmGIE1B63aKhMMQJqD1u0VCYYgTUHrdoqEwxAmoPW7RUJhiBNQet2ioTDECag9btFQmGIE1B63aKhMMQJqD1u0VCYYgT"
    "UHrdoqEwxAmoPW7RUJhiBNQet2ioTDECag9btFQmGIE1B63aKhMMQJqD1u0VCYYgTUHrdoqEwxAmoPW7RUJhiBNQet2ioTDECag9btFQmGIE1B63"
    "aKhMMQJqD1u0VCYYgTUHrdoqEwxAmoPW7RUJhiBNQet2ioTDECag9btFQmGIE1B63aKhMMQJqD1u0VCYYgTUHrdoqEwxAmoPW7RUJhiBNQet2ioT"
    "DECag9btFQmGIE1B63aKhMMQJqD1u0VCYYgTUHrdoqEwxAmoPW7RUJhiBNQet2ioTDECag9btFQmGIE1B63aKhMMQJqD1u0VCYYgTUHrdoqEwxAm"
    "oPW7RUJhiBNQet2ioTDECag9btFQmGIE1B63aKhMMQJqD1u0VCYYgTUHrdoqEwxAmoPW7RUJhiBNQet2ioTDECag9btFQmGIE1B63aKhMMQJqD1u"
    "0VCYYgTUHrdoqEwxAmoPW7RUJhiBNQet2ioTDECag9btFQmGIE1B63aKhMMQJqD1u0VCYYgTUHrdoqEwxAmoPW7RUJhiBNQet2ioTDECag9btFQm"
    "GIE1B63aKhMMQJqD1u0VCYYgTUHrdoqEwxAmoPW7RUJhiBNQet2ioTDECag9btFQmGIE1B63aKhMMQJqD1u0VCYYgTUHrdvNahMMQJqD1u0VCYYg"
    "TUHrdoqEwxAmoPW7RUJhiBNQet2ioTDECag9btFQmGIE1B63aKhMMQJqD1u0VCYYgTUHrdoqEwxAmoPW7RUJhiBNQet2ioTDECag9btFQmGIE1B6"
    "3aKhMMQJqD1u0VCYYgTUHrdoqEwxAmoPW7RUJhiBNQet2ioTDECag9btFQmGIE1B63aKhMMQJqD1u0VCYYgTUHrdoqEwxAmoPW7RUJhiBNQet2io"
    "TDECag9btFQmGIE1B63aKhMMQJqD1u0VCYYgTUHrdoqEwxAmoPW7RUJhiBNQet2ioTDECag9btFQmGIE1B63aKhMMQJqD1u0VCYYgTUHrdoqEwxA"
    "moPW7RUJhiBNQet2ioTDECag9btFQmGIE1B63aKhMMQJqD1u0VCYYgTUHrdoqEwxAmoPW7RUJhiBNQet2ioTDECag9btFQmGIE1B63aKhMMQJqD1"
    "u0VCYYgTUHrdoqEwxAmoPW7RUJhiBNQet2ioTDECag9btFQmGIE1B63aKhMMQJqD1u0VCYYgTUHrdoqEwxAmoPW7RUJhiBNQet2ioTDECag9btFQ"
    "mGIE1B63aKhMMQJqD1u0VCYYgTUHrdoqEwxAmoPW7RUJhiBNQet2ioTDECag9btFQmGIE1B63aKhMMQJqD1u0VCYYgTUHrdoqEwxAmoPW7RUJhiB"
    "NQet2ioTDECag9btFQmGIE1B63aKhMMQJqD1u0VCYYgTUHrdoqEwxAmoPW7RUJhiBNQet2ioTDECag9btFQmGIE1B63aKhMMQJqD1u0VCYYgTUHr"
    "doqEwxAmoPW7RUJhiBNQet2ioTDECag9btFQmGIE1B63aKhMMQJqD1u0VCYYgTUHrdoqEwxAmoPW7RUJhiBNQet2ioTDECag9btFQmGIE1B63aKh"
    "MMQJqD1u0VCYYgTUHrdoqEwxAmoPW7RUJhiBNQet2ioTDECag9btFQmGIE1B63bzX//EABwQAAAHAQEAAAAAAAAAAAAAABEhQWFxodEAcP/aAAgB"
    "AQABPyHeZhKNw7eZhKNw7eZhKNw7eZhKNw7eZhKNw7eZhKNw7eZhKNw7eZhKNw7eZhKNw7eZhKNw7eZhKNw7eZhKNw7eZhKNw7eZhKNw7eZhKNw7"
    "eZhKNw7eZhKNw7eZhKNw7eZhKNw7eZhKNw7eZhKNw7eZhKNw7eZhKNw7eZhKNw7eZhKNw7eZhKNw7eZhKNw7eZhKNw7eZhKNw7eZhKNw7eZhKNw7"
    "eZhKNw7eZhKNw7eZhKNw7eZhKNw7eZhKNw7eZhKNw7eZhKNw7eZhKNw7eZhKNw7eZhKNw7eZhKNw7eZhKNw7eZhKNw7eZhKNw7eZhKNw7eZhKNw7"
    "eZhKNw7eZhKNw7eZhKNw7eZhKNw7eZhKNw7eZhKNw7eZhKNw7eZhKNw7eZhKNw7eZhKNw7eZhKNw7eZhKNw7eZhKNw7eZhKNw7eZhKNw7eZhKNw7"
    "eZhKNw7eZhKNw7eZhKNw7eZhKNw7eZhKNw7eZhKNw7eZhKNw7eZhKNw7eZhKNw7eZhKNw7eZhKNw7eZhKNw7eZhKNw7eZhKNw7eZhKNw7eZhKNw7"
    "eZhKNw7eZhKNw7eZhKNw7eZhKNw7eZhKNw7eZhKNw7eZhKNw7eZhKNw7eZhKNw7eZhKNw7eZhKNw813mYSjcO3mYSjcO3mYSjcO3mYSjcO3mYSjc"
    "O3mYSjcO3mYSjcO3mYSjcO3mYSjcO3mYSjcO3mYSjcO3mYSjcO3mYSjcO3mYSjcO3mYSjcO3mYSjcO3mYSjcO3mYSjcO3mYSjcO3mYSjcO3mYSjc"
    "O3mYSjcO3mYSjcO3mYSjcO3mYSjcO3mYSjcO3mYSjcO3mYSjcO3mYSjcO3mYSjcO3mYSjcO3mYSjcO3mYSjcO3mYSjcO3mYSjcO3mYSjcO3mYSjc"
    "O3mYSjcO3mYSjcO3mYSjcO3mYSjcO3mYSjcO3mYSjcO3mYSjcO3mYSjcO3mYSjcO3mYSjcO3mYSjcO3mYSjcO3mYSjcO3mYSjcO3mYSjcO3mYSjc"
    "O3mYSjcO3mYSjcO3mYSjcO3mYSjcO3mYSjcO3mYSjcO3mYSjcO3mYSjcO3mYSjcO3mYSjcO3mYSjcO3mYSjcO3mYSjcO3mYSjcO3mYSjcO3mYSjc"
    "O3mYSjcO3mYSjcO3mYSjcO3mYSjcO3mYSjcO3mYSjcO3mYSjcO3mYSjcO3mYSjcO3mYSjcO3mYSjcO3mYSjcO3mYSjcO3mYSjcO3mYSjcO3mYSjc"
    "O3mYSjcO3mYSjcO3mYSjcO3mYSjcO3mYSjcPNf/aAAgBAQAAABAAAAAAAAAAAAAAAD//AP8A/wD/AP8A/wD/AP8A/wD/AP8A/wD/AP8A/wD/AP8A"
    "/wD/AP8A/wD8AAAAAAAAAAAAAAD/AP8A/wD/AP8A/wD/AP8A/wD/AP8A/wD/AP8A/wD/AP8A/wD/AP8A/wD/AP8A/8QAGRAAAwEBAQAAAAAAAAAA"
    "AAAAAREhMfFw/9oACAEBAAE/EOgjaLB1SygA9BG0WDqllAB6CNosHVLKAD0EbRYOqWUAHoI2iwdUsoAPQRtFg6pZQAegjaLB1SygA9BG0WDqllAB"
    "6CNosHVLKAD0EbRYOqWUAHoI2iwdUsoAPQRtFg6pZQAegjaLB1SygA9BG0WDqllAB6CNosHVLKAD0EbRYOqWUAHoI2iwdUsoAPQRtFg6pZQAegja"
    "LB1SygA9BG0WDqllAB6CNosHVLKAD0EbRYOqWUAHoI2iwdUsoAPQRtFg6pZQAegjaLB1SygA9BG0WDqllAB6CNosHVLKAD0EbRYOqWUAHoI2iwdU"
    "soAPQRtFg6pZQAegjaLB1SygA9BG0WDqllAB6CNosHVLKAD0EbRYOqWUAHoI2iwdUsoAPQRtFg6pZQAegjaLB1SygA9BG0WDqllAB6CNosHVLKAD"
    "0EbRYOqWUAHoI2iwdUsoAPQRtFg6pZQAegjaLB1SygA9BG0WDqllAB6CNosHVLKAD0EbRYOqWUAHoI2iwdUsoAPQRtFg6pZQAegjaLB1SygA9BG0"
    "WDqllAB6CNosHVLKAD0EbRYOqWUAHoI2iwdUsoAPQRtFg6pZQAegjaLB1SygA9BG0WDqllAB6CNosHVLKAD0EbRYOqWUAHoI2iwdUsoAPQRtFg6p"
    "ZQAegjaLB1SygA9BG0WDqllAB6CNosHVLKAD0EbRYOqWUAHoI2iwdUsoAPQRtFg6pZQAegjaLB1SygA9BG0WDqllAB6CNosHVLKAD0EbRYOqWUAH"
    "oI2iwdUsoAPQRtFg6pZQAegjaLB1SygA9BG0WDqllAB6CNosHVLKAD0EbRYOqWUAHoI2iwdUsoAPQRtFg6pZQAegjaLB1SygA9BG0WDqllAB6CNo"
    "sHVLKAD0EbRYOqWUAHoI2iwdUsoAPQRtFg6pZQAegjaLB1SygA9BG0WDqllAB6CNosHVLKAD0EbRYOqWUAHoI2iwdUsoAPQRtFg6pZQAfNOgjaLB"
    "1SygA9BG0WDqllAB6CNosHVLKAD0EbRYOqWUAHoI2iwdUsoAPQRtFg6pZQAegjaLB1SygA9BG0WDqllAB6CNosHVLKAD0EbRYOqWUAHoI2iwdUso"
    "APQRtFg6pZQAegjaLB1SygA9BG0WDqllAB6CNosHVLKAD0EbRYOqWUAHoI2iwdUsoAPQRtFg6pZQAegjaLB1SygA9BG0WDqllAB6CNosHVLKAD0E"
    "bRYOqWUAHoI2iwdUsoAPQRtFg6pZQAegjaLB1SygA9BG0WDqllAB6CNosHVLKAD0EbRYOqWUAHoI2iwdUsoAPQRtFg6pZQAegjaLB1SygA9BG0WD"
    "qllAB6CNosHVLKAD0EbRYOqWUAHoI2iwdUsoAPQRtFg6pZQAegjaLB1SygA9BG0WDqllAB6CNosHVLKAD0EbRYOqWUAHoI2iwdUsoAPQRtFg6pZQ"
    "AegjaLB1SygA9BG0WDqllAB6CNosHVLKAD0EbRYOqWUAHoI2iwdUsoAPQRtFg6pZQAegjaLB1SygA9BG0WDqllAB6CNosHVLKAD0EbRYOqWUAHoI"
    "2iwdUsoAPQRtFg6pZQAegjaLB1SygA9BG0WDqllAB6CNosHVLKAD0EbRYOqWUAHoI2iwdUsoAPQRtFg6pZQAegjaLB1SygA9BG0WDqllAB6CNosH"
    "VLKAD0EbRYOqWUAHoI2iwdUsoAPQRtFg6pZQAegjaLB1SygA9BG0WDqllAB6CNosHVLKAD0EbRYOqWUAHoI2iwdUsoAPQRtFg6pZQAegjaLB1Syg"
    "A9BG0WDqllAB6CNosHVLKAD0EbRYOqWUAHoI2iwdUsoAPQRtFg6pZQAegjaLB1SygA9BG0WDqllAB6CNosHVLKAD0EbRYOqWUAHoI2iwdUsoAPQR"
    "tFg6pZQAegjaLB1SygA9BG0WDqllAB6CNosHVLKAD0EbRYOqWUAHoI2iwdUsoAPQRtFg6pZQAfNP/9k="
)

# 64x64 baseline SOF0 JPEG (must return Fallback cleanly with 0 output bytes & file rewound to 0)
BASELINE_B64 = (
    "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"
)

# 70x50 4:2:0 color progressive JPEG (yBlocksW=9 odd, yBlocksH=7 odd -> exercises odd MCU padding on right+bottom)
PROG_420_ODD_BLOCKS_B64 = (
    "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"
)

# 64x64 pure (u=3, v=3) DCT basis pattern (zigzag index 24 -> 4x4 slot 15):
# verifies kZigZagTo4x4[24] == 15 in 1/2-scale 4x4 IDCT mode.
PROG_BASIS33_B64 = (
    "/9j/4AAQSkZJRgABAQAAAQABAAD/2wBDAAIBAQEBAQIBAQECAgICAgQDAgICAgUEBAMEBgUGBgYFBgYGBwkIBgcJBwYGCAsICQoKCgoKBggLDAsK"
    "DAkKCgr/wgALCABAAEABAREA/8QAFAABAAAAAAAAAAAAAAAAAAAAAP/aAAgBAQAAAAEAAAAAAAAAAP/EABQQAQAAAAAAAAAAAAAAAAAAAGD/2gAI"
    "AQEAAQUCAf/EABYQAAMAAAAAAAAAAAAAAAAAAAAm8P/aAAgBAQAGPwKaCaCaCaCaCaCaCaCaCaCaCaCaCaCaCaCaCaCaCaCaCaCaCaCaCaCaCaCa"
    "CaCaCaCaCaCaCaCaCaCaCaCaCaCaCaCaCaCaCaCaCaCaCaCaCaCaCaCaCaCaCaCaCaCaCaD/xAAUEAEAAAAAAAAAAAAAAAAAAABg/9oACAEBAAE/"
    "IQAAAAAAAAAAAf/aAAgBAQAAABAAAAAAAAAAAP/EABUQAQEAAAAAAAAAAAAAAAAAAAAx/9oACAEBAAE/EKUpSlKUpSlKUpSlKUpSlKUpSlKUpSlK"
    "UpSlKUpSlKUpSlKUpSlKUpT/2Q=="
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
#include <ProgressiveJpegDecoder.h>

#include <cassert>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <string>
#include <vector>

static std::vector<uint8_t> readBin(const std::string& p) {
  std::ifstream f(p, std::ios::binary);
  assert(f.good());
  return std::vector<uint8_t>((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
}

static uint32_t le32(const std::vector<uint8_t>& b, size_t off) {
  return static_cast<uint32_t>(b[off]) | (static_cast<uint32_t>(b[off + 1]) << 8) |
         (static_cast<uint32_t>(b[off + 2]) << 16) | (static_cast<uint32_t>(b[off + 3]) << 24);
}

static int bit1At(const std::vector<uint8_t>& bmp, int x, int y) {
  const uint32_t off = le32(bmp, 10);
  const int w = static_cast<int>(le32(bmp, 18));
  const size_t stride = static_cast<size_t>(((w + 31) / 32) * 4);
  return (bmp[off + static_cast<size_t>(y) * stride + static_cast<size_t>(x >> 3)] >> (7 - (x & 7))) & 1;
}

static double regionWhiteRatio(const std::vector<uint8_t>& bmp, int x0, int y0, int x1, int y1) {
  int white = 0, total = 0;
  for (int y = y0; y < y1; ++y) {
    for (int x = x0; x < x1; ++x) {
      white += bit1At(bmp, x, y);
      ++total;
    }
  }
  return total > 0 ? static_cast<double>(white) / total : 0.0;
}

static void assertQuadrantPattern(const std::vector<uint8_t>& bmp, int expectedW, int expectedH) {
  assert(bmp.size() > 62 && bmp[0] == 'B' && bmp[1] == 'M');
  assert(static_cast<int>(le32(bmp, 18)) == expectedW);
  assert(static_cast<int>(0u - le32(bmp, 22)) == expectedH);
  assert(bmp[28] == 1);
  // Top-left interior (away from thin dark border/diagonal) is mostly white
  const double tl = regionWhiteRatio(bmp, 8, 12, 20, 20);
  // Top-right interior (away from white diagonal) is mostly black
  const double tr = regionWhiteRatio(bmp, expectedW - 18, 4, expectedW - 4, 14);
  // Bottom-left gradient: left half darker than right half
  const double blLeft = regionWhiteRatio(bmp, 2, expectedH - 18, expectedW / 6, expectedH - 4);
  const double blRight = regionWhiteRatio(bmp, expectedW / 3, expectedH - 18, expectedW / 2 - 2, expectedH - 4);
  // Bottom-right diagonal stripes: balanced mix of black and white (not crushed flat by 1/8 scale!)
  const double br = regionWhiteRatio(bmp, expectedW / 2 + 4, expectedH / 2 + 4, expectedW - 4, expectedH - 4);
  assert(tl > 0.70);
  assert(tr < 0.25);
  assert(blRight > blLeft + 0.30);
  assert(br > 0.30 && br < 0.70);
}

int main(int argc, char** argv) {
  assert(argc == 8);
  const auto odd420 = readBin(argv[1]);
  const auto gray = readBin(argv[2]);
  const auto dri = readBin(argv[3]);
  const auto wideHalf = readBin(argv[4]);
  const auto baseline = readBin(argv[5]);
  const auto oddBlocks = readBin(argv[6]);
  const auto basis33 = readBin(argv[7]);

  // 1. 73x59 4:2:0 color progressive JPEG (odd block edges + 10 scans + redefined DHTs)
  {
    HalFile in(odd420);
    HalFile out;
    assert(ProgressiveJpegDecoder::tryDecodeToBmpStream(in, out, 0, 0, true, false, false, true) ==
           ProgressiveDecodeResult::Decoded);
    assertQuadrantPattern(out.data, 73, 59);
    std::printf("PASS: 73x59 4:2:0 odd-dimension progressive JPEG (full 1:1 8x8 IDCT)\n");
  }

  // 2. 64x64 grayscale progressive JPEG
  {
    HalFile in(gray);
    HalFile out;
    assert(ProgressiveJpegDecoder::tryDecodeToBmpStream(in, out, 0, 0, true, false, false, true) ==
           ProgressiveDecodeResult::Decoded);
    assertQuadrantPattern(out.data, 64, 64);
    std::printf("PASS: 64x64 grayscale progressive JPEG (full 1:1 8x8 IDCT)\n");
  }

  // 3. 73x59 4:2:0 progressive JPEG with DRI restart markers (-restart 2)
  {
    HalFile in(dri);
    HalFile out;
    assert(ProgressiveJpegDecoder::tryDecodeToBmpStream(in, out, 0, 0, true, false, false, true) ==
           ProgressiveDecodeResult::Decoded);
    assertQuadrantPattern(out.data, 73, 59);
    // Also verify DRI output matches non-DRI pixel-for-pixel!
    HalFile inNoDri(odd420);
    HalFile outNoDri;
    assert(ProgressiveJpegDecoder::tryDecodeToBmpStream(inNoDri, outNoDri, 0, 0, true, false, false, true) ==
           ProgressiveDecodeResult::Decoded);
    assert(out.data == outNoDri.data);
    std::printf("PASS: 73x59 progressive JPEG with DRI restart markers (bit-exact match vs non-DRI)\n");
  }

  // 4. 2160x16 wide progressive JPEG (>2048px -> 1/2-scale 4x4 IDCT + nzMask across 5 coeff chunks)
  {
    HalFile in(wideHalf);
    HalFile out;
    assert(ProgressiveJpegDecoder::tryDecodeToBmpStream(in, out, 0, 0, true, false, false, true) ==
           ProgressiveDecodeResult::Decoded);
    assert(static_cast<int>(le32(out.data, 18)) == 1080);
    assert(static_cast<int>(0u - le32(out.data, 22)) == 8);
    // Middle section (x in [360..720] at 1/2 scale): top half white (y=0..3), bottom half black (y=4..7)
    const double midTop = regionWhiteRatio(out.data, 370, 0, 710, 4);
    const double midBot = regionWhiteRatio(out.data, 370, 4, 710, 8);
    // Left section (stripes) & right section (vertical bars) have crisp ~50% mix
    const double leftMix = regionWhiteRatio(out.data, 8, 0, 350, 8);
    const double rightMix = regionWhiteRatio(out.data, 730, 0, 1070, 8);
    assert(midTop > 0.85 && midBot < 0.15);
    assert(leftMix > 0.30 && leftMix < 0.70);
    assert(rightMix > 0.30 && rightMix < 0.70);
    std::printf("PASS: 2160x16 wide progressive JPEG (1/2-scale 4x4 IDCT -> 1080x8, 5 chunks)\n");
  }

  // 5. Baseline SOF0 JPEG cleanly returns Fallback with file rewound to 0 and 0 output bytes
  {
    HalFile in(baseline);
    HalFile out;
    assert(ProgressiveJpegDecoder::tryDecodeToBmpStream(in, out, 0, 0, true, false, false, true) ==
           ProgressiveDecodeResult::Fallback);
    assert(in.position() == 0);
    assert(out.data.empty());
    std::printf("PASS: Baseline SOF0 JPEG returns Fallback cleanly with 0 output bytes\n");
  }

  // 6. Mid-decode cancel callback aborts cleanly
  {
    HalFile in(odd420);
    HalFile out;
    int calls = 0;
    auto cancelFn = [](void* raw) -> bool { return ++(*static_cast<int*>(raw)) >= 2; };
    assert(ProgressiveJpegDecoder::tryDecodeToBmpStream(in, out, 0, 0, true, false, false, true, cancelFn, &calls) ==
           ProgressiveDecodeResult::Failed);
    assert(calls >= 2);
    std::printf("PASS: Mid-decode cancel callback aborts cleanly\n");
  }

  // 7. Truncated & corrupted inputs never crash or leak under ASan/UBSan
  {
    for (size_t cut : {size_t{0}, size_t{2}, size_t{20}, size_t{100}, odd420.size() / 2, odd420.size() - 5}) {
      std::vector<uint8_t> trunc(odd420.begin(), odd420.begin() + std::min(cut, odd420.size()));
      HalFile in(trunc);
      HalFile out;
      (void)ProgressiveJpegDecoder::tryDecodeToBmpStream(in, out, 0, 0, true, false, false, true);
    }
    std::vector<uint8_t> garbage = {0xFF, 0xD8, 0xFF, 0xC2, 0x00, 0x0B, 0x08, 0x00, 0x10, 0x00, 0x10, 0x01, 0x01, 0x11, 0x00, 0xFF, 0xD9};
    HalFile inG(garbage);
    HalFile outG;
    assert(ProgressiveJpegDecoder::tryDecodeToBmpStream(inG, outG, 0, 0, true, false, false, true) ==
           ProgressiveDecodeResult::Fallback);
    std::printf("PASS: Truncated & malformed progressive JPEGs handled safely under ASan/UBSan\n");
  }

  // 8. Odd block counts (70x50 -> yBlocksW=9, yBlocksH=7) 4:2:0 progressive JPEG
  {
    HalFile in(oddBlocks);
    HalFile out;
    assert(ProgressiveJpegDecoder::tryDecodeToBmpStream(in, out, 0, 0, true, false, false, true) ==
           ProgressiveDecodeResult::Decoded);
    assertQuadrantPattern(out.data, 70, 50);
    std::printf("PASS: 70x50 4:2:0 odd-block-count progressive JPEG (yBlocksW=9, yBlocksH=7)\n");
  }

  // 9. Auto 1/2-scale 4x4 IDCT when target <= 1/2 source, plus pure (3,3) zigzag[24] basis check
  {
    // Decode 73x59 -> target 32x26 (triggers halfScale automatically for covers/thumbnails)
    HalFile inThumb(odd420);
    HalFile outThumb;
    assert(ProgressiveJpegDecoder::tryDecodeToBmpStream(inThumb, outThumb, 32, 26, true, false, false, false) ==
           ProgressiveDecodeResult::Decoded);
    assert(static_cast<int>(le32(outThumb.data, 18)) <= 32);
    assert(static_cast<int>(0u - le32(outThumb.data, 22)) <= 26);

    // Decode 64x64 pure (3,3) DCT basis (zigzag index 24 -> 4x4 slot 15) at 32x32 (1/2 scale):
    // without kZigZagTo4x4[24]==15, every 4x4 block would collapse to flat mid-gray!
    HalFile in33(basis33);
    HalFile out33;
    assert(ProgressiveJpegDecoder::tryDecodeToBmpStream(in33, out33, 32, 32, true, false, false, true) ==
           ProgressiveDecodeResult::Decoded);
    assert(static_cast<int>(le32(out33.data, 18)) == 32);
    assert(static_cast<int>(0u - le32(out33.data, 22)) == 32);
    int transitions = 0;
    for (int y = 0; y < 32; ++y) {
      for (int x = 1; x < 32; ++x) {
        if (bit1At(out33.data, x, y) != bit1At(out33.data, x - 1, y)) ++transitions;
      }
    }
    const double mix = regionWhiteRatio(out33.data, 0, 0, 32, 32);
    assert(mix > 0.35 && mix < 0.65);
    assert(transitions > 400);
    std::printf("PASS: Auto 1/2-scale 4x4 IDCT & zigzag[24] (3,3) basis accuracy (transitions=%d)\n", transitions);
  }

  // 10. Crafted 16-bit DQT (pq=1, all 65535) in both 8x8 and 4x4 modes: zero signed overflow UB under UBSan
  {
    std::vector<uint8_t> pq1;
    size_t i = 0;
    bool patched = false;
    while (i + 3 < basis33.size()) {
      if (!patched && basis33[i] == 0xFF && basis33[i + 1] == 0xDB) {
        const size_t segLen = (static_cast<size_t>(basis33[i + 2]) << 8) | basis33[i + 3];
        // Replace 8-bit DQT (tq=0) with 16-bit DQT (pq=1, tq=0, all 65535)
        pq1.push_back(0xFF);
        pq1.push_back(0xDB);
        pq1.push_back(0x00);
        pq1.push_back(131);  // 2 + 1 + 128
        pq1.push_back(0x10); // pq=1, tq=0
        pq1.insert(pq1.end(), 128, 0xFF);
        i += 2 + segLen;
        patched = true;
        continue;
      }
      pq1.push_back(basis33[i++]);
    }
    while (i < basis33.size()) pq1.push_back(basis33[i++]);
    assert(patched);

    HalFile inFull(pq1), outFull;
    assert(ProgressiveJpegDecoder::tryDecodeToBmpStream(inFull, outFull, 0, 0, true, false, false, true) ==
           ProgressiveDecodeResult::Decoded);
    HalFile inHalf(pq1), outHalf;
    assert(ProgressiveJpegDecoder::tryDecodeToBmpStream(inHalf, outHalf, 32, 32, true, false, false, true) ==
           ProgressiveDecodeResult::Decoded);
    std::printf("PASS: 16-bit DQT (65535) progressive JPEG safe in 8x8 & 4x4 IDCT under ASan/UBSan\n");
  }

  std::printf("ALL PROGRESSIVE JPEG DECODER TESTS PASSED\n");
  return 0;
}
"""


def main() -> int:
  cxx = shutil.which("c++") or shutil.which("clang++") or shutil.which("g++")
  if not cxx:
    print("FAIL: no C++ compiler found", file=sys.stderr)
    return 1

  with tempfile.TemporaryDirectory(prefix="crossdeck_prog_jpeg_test_") as tmp:
    tmp_dir = Path(tmp)
    stub_dir = tmp_dir / "stubs"
    write_stubs(stub_dir)

    paths = []
    for name, b64 in [
        ("odd420.jpg", PROG_420_ODD_B64),
        ("gray.jpg", PROG_GRAY_B64),
        ("dri.jpg", PROG_DRI_B64),
        ("wide.jpg", PROG_WIDE_HALF_B64),
        ("base.jpg", BASELINE_B64),
        ("oddblocks.jpg", PROG_420_ODD_BLOCKS_B64),
        ("basis33.jpg", PROG_BASIS33_B64),
    ]:
      p = tmp_dir / name
      p.write_bytes(base64.b64decode(b64))
      paths.append(str(p))

    harness = tmp_dir / "harness.cpp"
    harness.write_text(HARNESS_CPP, encoding="utf-8")
    exe = tmp_dir / "prog_jpeg_test"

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
        f"-I{ROOT / 'lib' / 'JpegToBmpConverter'}",
        f"-I{ROOT / 'lib' / 'GfxRenderer'}",
        f"-I{ROOT / 'lib' / 'Memory'}",
        str(harness),
        str(ROOT / "lib" / "JpegToBmpConverter" / "ProgressiveJpegDecoder.cpp"),
        str(ROOT / "lib" / "GfxRenderer" / "BmpStreamWriter.cpp"),
        str(ROOT / "lib" / "GfxRenderer" / "BitmapHelpers.cpp"),
        "-o",
        str(exe),
    ]
    subprocess.check_call(cmd)
    subprocess.check_call([str(exe)] + paths)

  return 0


if __name__ == "__main__":
  raise SystemExit(main())
