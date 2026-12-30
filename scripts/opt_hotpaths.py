"""Promote select CPU-hot translation units from -Os to -O2.

The ESP32-C3 runs at 160 MHz with a 16 KB instruction cache and no FPU.
Compiling the whole firmware with -O2/-O3 would blow the OTA partition and
thrash icache, while compiling only the hottest tight loops (Lua VM dispatch,
framebuffer blitting/dithering, and image decoders) with -O2 delivers major
runtime speedups for a tiny flash footprint.
"""

HOTPATH_PATTERNS = (
    # Lua 5.4 bytecode VM & core table/API hot loops
    "*/lib/lua/src/lvm.c",
    "*/lib/lua/src/ltable.c",
    "*/lib/lua/src/lapi.c",
    # E-ink framebuffer renderer & pixel quantization
    "*/lib/GfxRenderer/GfxRenderer.cpp",
    "*/lib/GfxRenderer/BitmapHelpers.cpp",
    # Image decoders & BMP converters
    "*/JPEGDEC/src/JPEGDEC.cpp",
    "*/PNGdec/src/PNGdec.cpp",
    "*/lib/JpegToBmpConverter/JpegToBmpConverter.cpp",
    "*/lib/PngToBmpConverter/PngToBmpConverter.cpp",
    "*/lib/WebpToBmpConverter/WebpToBmpConverter.cpp",
    "*/lib/BmpToBmpConverter/BmpToBmpConverter.cpp",
)


def _swap_os_to_o2(flags, ensure_o2=False, allow_jump_tables=False):
    updated = []
    for flag in flags:
        s = str(flag)
        if allow_jump_tables and s == "-fno-jump-tables":
            continue
        updated.append("-O2" if s == "-Os" else flag)
    if ensure_o2 and "-O2" not in [str(flag) for flag in updated]:
        updated.append("-O2")
    if allow_jump_tables and "-fjump-tables" not in [str(flag) for flag in updated]:
        updated.append("-fjump-tables")
    return updated


def _promote_hotpath_o2(target_env, node):
    # Enable jump tables only for Lua's 83-opcode bytecode dispatch loop (runs in flash, never ISR).
    is_lvm = node.srcnode().get_path().endswith("/lib/lua/src/lvm.c")
    return target_env.Object(
        node,
        CCFLAGS=_swap_os_to_o2(target_env.get("CCFLAGS", []), ensure_o2=True, allow_jump_tables=is_lvm),
        CFLAGS=_swap_os_to_o2(target_env.get("CFLAGS", []), ensure_o2=False, allow_jump_tables=is_lvm),
        CXXFLAGS=_swap_os_to_o2(target_env.get("CXXFLAGS", []), ensure_o2=False, allow_jump_tables=False),
    )


try:
    Import("env")  # noqa: F821
except NameError:
    pass
else:
    for _pattern in HOTPATH_PATTERNS:
        env.AddBuildMiddleware(_promote_hotpath_o2, _pattern)  # noqa: F821
