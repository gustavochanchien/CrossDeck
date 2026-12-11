#!/usr/bin/env python3
"""
Self-contained WebAssembly 1.0 encoder that emits `examples/wasm-hello-counter/app.wasm`.
Produces a minimal (~360 byte), standards-compliant WASM binary matching `hello.c`
with zero external toolchain requirements.
"""

from pathlib import Path


def uleb(n: int) -> bytes:
    out = bytearray()
    while True:
        b = n & 0x7F
        n >>= 7
        if n:
            out.append(b | 0x80)
        else:
            out.append(b)
            break
    return bytes(out)


def sleb(n: int) -> bytes:
    out = bytearray()
    while True:
        b = n & 0x7F
        n >>= 7
        if (n == 0 and (b & 0x40) == 0) or (n == -1 and (b & 0x40) != 0):
            out.append(b)
            break
        out.append(b | 0x80)
    return bytes(out)


def vec(items: list[bytes]) -> bytes:
    return uleb(len(items)) + b"".join(items)


def w_str(s: str) -> bytes:
    b = s.encode("utf-8")
    return uleb(len(b)) + b


def section(sec_id: int, payload: bytes) -> bytes:
    return bytes([sec_id]) + uleb(len(payload)) + payload


def func_type(params: list[int], results: list[int]) -> bytes:
    return b"\x60" + uleb(len(params)) + bytes(params) + uleb(len(results)) + bytes(results)


def i32_const(v: int) -> bytes:
    return b"\x41" + sleb(v)


def local_get(i: int) -> bytes:
    return b"\x20" + uleb(i)


def local_set(i: int) -> bytes:
    return b"\x21" + uleb(i)


def local_tee(i: int) -> bytes:
    return b"\x22" + uleb(i)


def call(idx: int) -> bytes:
    return b"\x10" + uleb(idx)


I32 = 0x7F
VOID = 0x40

# Linear memory layout (1 page = 64 KB)
ADDR_KEY = 0x0100       # "count" (5 bytes)
ADDR_TITLE = 0x0110     # "Hello Counter" (13 bytes)
ADDR_HINT = 0x0120      # "UP/OK:+1  DOWN:-1  >:QR  BACK:Exit" (34 bytes)
ADDR_PREFIX = 0x0150    # "Count: " (7 bytes)
ADDR_BUF = 0x01A0       # formatted output buffer ("Count: 0000")
ADDR_DIGITS = 0x01D0    # reversed ASCII digit scratch (12 bytes)
ADDR_COUNT = 0x01E0     # i32 counter state (4 bytes, little-endian)

STR_KEY = b"count"
STR_TITLE = b"Hello Counter"
STR_HINT = b"UP/OK:+1  DOWN:-1  >:QR  BACK:Exit"
STR_PREFIX = b"Count: "


def build_hello_counter_wasm() -> bytes:
    # Type table
    types = [
        func_type([I32], []),                                # 0: clear(i32)
        func_type([I32, I32, I32, I32, I32, I32], []),       # 1: rect(6xi32)
        func_type([I32, I32, I32, I32, I32, I32], [I32]),    # 2: text(6xi32)->i32
        func_type([I32, I32, I32, I32], [I32]),              # 3: kv_read/kv_write(4xi32)->i32
        func_type([I32, I32, I32, I32], []),                 # 4: qr_export(4xi32)
        func_type([], []),                                   # 5: ()->() (on_init, on_render)
        func_type([I32, I32], [I32]),                        # 6: (i32, i32)->i32 (on_input)
        func_type([], [I32]),                                # 7: ()->i32 (format_count)
    ]

    # Imports (indices 0..7)
    imports = [
        w_str("crossink") + w_str("clear") + b"\x00" + uleb(0),      # 0
        w_str("crossink") + w_str("rect") + b"\x00" + uleb(1),       # 1
        w_str("crossink") + w_str("text") + b"\x00" + uleb(2),       # 2
        w_str("crossink") + w_str("kv_read") + b"\x00" + uleb(3),    # 3
        w_str("crossink") + w_str("kv_write") + b"\x00" + uleb(3),   # 4
        w_str("crossink") + w_str("qr_export") + b"\x00" + uleb(4),  # 5
        w_str("crossink") + w_str("screen_w") + b"\x00" + uleb(7),   # 6
        w_str("crossink") + w_str("screen_h") + b"\x00" + uleb(7),   # 7
    ]
    FN_CLEAR = 0
    FN_RECT = 1
    FN_TEXT = 2
    FN_KV_READ = 3
    FN_KV_WRITE = 4
    FN_QR_EXPORT = 5
    FN_SCREEN_W = 6
    FN_SCREEN_H = 7

    # Local functions (indices 8..11)
    # 8: format_count() -> i32 (writes "Count: <N>" at ADDR_BUF, returns byte length)
    # 9: on_init() -> ()
    # 10: on_input(btn, pressed) -> i32
    # 11: on_render() -> ()
    FN_FORMAT = 8
    FN_INIT = 9
    FN_INPUT = 10
    FN_RENDER = 11
    func_type_idxs = [uleb(7), uleb(5), uleb(6), uleb(5)]

    # Memory section: min=1 page, max=1 page
    memories = [b"\x01" + uleb(1) + uleb(1)]

    # Export section
    exports = [
        w_str("memory") + b"\x02" + uleb(0),
        w_str("on_init") + b"\x00" + uleb(FN_INIT),
        w_str("on_input") + b"\x00" + uleb(FN_INPUT),
        w_str("on_render") + b"\x00" + uleb(FN_RENDER),
    ]

    # Function 6: format_count() -> i32
    # Locals: 0=v, 1=d (digit count), 2=pos (output length)
    b_fmt = bytearray()
    b_fmt += vec([uleb(3) + bytes([I32])])
    # Copy 7-byte "Count: " prefix from ADDR_PREFIX to ADDR_BUF
    for i in range(len(STR_PREFIX)):
        b_fmt += i32_const(ADDR_BUF + i)
        b_fmt += i32_const(STR_PREFIX[i])
        b_fmt += b"\x3a\x00\x00"  # i32.store8 align=0 offset=0
    b_fmt += i32_const(len(STR_PREFIX)) + local_set(2)  # pos = 7
    # v = mem[ADDR_COUNT]; if (v < 0) v = 0;
    b_fmt += i32_const(ADDR_COUNT) + b"\x28\x02\x00" + local_tee(0)  # i32.load
    b_fmt += i32_const(0) + b"\x48"  # i32.lt_s
    b_fmt += b"\x04\x40" + i32_const(0) + local_set(0) + b"\x0b"  # if { v = 0 }
    # if (v == 0) { mem8[ADDR_BUF + pos] = '0'; pos += 1; } else { extract digits }
    b_fmt += local_get(0) + b"\x45"  # i32.eqz
    b_fmt += b"\x04\x40"  # if
    b_fmt += i32_const(ADDR_BUF) + local_get(2) + b"\x6a" + i32_const(ord("0")) + b"\x3a\x00\x00"
    b_fmt += local_get(2) + i32_const(1) + b"\x6a" + local_set(2)
    b_fmt += b"\x05"  # else
    b_fmt += i32_const(0) + local_set(1)  # d = 0
    # loop: while v > 0
    b_fmt += b"\x03\x40"
    b_fmt += i32_const(ADDR_DIGITS) + local_get(1) + b"\x6a"
    b_fmt += i32_const(ord("0")) + local_get(0) + i32_const(10) + b"\x6f" + b"\x6a"  # '0' + v % 10
    b_fmt += b"\x3a\x00\x00"  # store8
    b_fmt += local_get(1) + i32_const(1) + b"\x6a" + local_set(1)  # d++
    b_fmt += local_get(0) + i32_const(10) + b"\x6d" + local_tee(0)  # v /= 10
    b_fmt += i32_const(0) + b"\x4a"  # i32.gt_s
    b_fmt += b"\x0d\x00"  # br_if 0 (continue loop)
    b_fmt += b"\x0b"  # end loop
    # loop: reverse digits into ADDR_BUF + pos
    b_fmt += b"\x03\x40"
    b_fmt += local_get(1) + i32_const(1) + b"\x6b" + local_set(1)  # d--
    b_fmt += i32_const(ADDR_BUF) + local_get(2) + b"\x6a"
    b_fmt += i32_const(ADDR_DIGITS) + local_get(1) + b"\x6a" + b"\x2d\x00\x00"  # i32.load8_u
    b_fmt += b"\x3a\x00\x00"  # store8
    b_fmt += local_get(2) + i32_const(1) + b"\x6a" + local_set(2)  # pos++
    b_fmt += local_get(1) + i32_const(0) + b"\x4a"  # d > 0
    b_fmt += b"\x0d\x00"  # br_if 0
    b_fmt += b"\x0b"  # end loop
    b_fmt += b"\x0b"  # end if/else
    b_fmt += local_get(2)  # return pos
    b_fmt += b"\x0b"  # end func

    # Function 7: on_init() -> ()
    # if (kv_read("count", 5, ADDR_COUNT, 4) != 4) mem[ADDR_COUNT] = 0;
    b_init = bytearray()
    b_init += vec([])
    b_init += i32_const(ADDR_KEY) + i32_const(len(STR_KEY)) + i32_const(ADDR_COUNT) + i32_const(4)
    b_init += call(FN_KV_READ)
    b_init += i32_const(4) + b"\x47"  # i32.ne
    b_init += b"\x04\x40"
    b_init += i32_const(ADDR_COUNT) + i32_const(0) + b"\x36\x02\x00"  # i32.store
    b_init += b"\x0b"
    b_init += b"\x0b"

    # Function 8: on_input(btn: 0, pressed: 1) -> i32
    # Local 2: temp count / len
    b_in = bytearray()
    b_in += vec([uleb(1) + bytes([I32])])
    # if (!pressed) return 0;
    b_in += local_get(1) + b"\x45" + b"\x04\x40" + i32_const(0) + b"\x0f" + b"\x0b"
    # if (btn == 0 || btn == 4) { count++; kv_write; return 1; }
    b_in += local_get(0) + i32_const(0) + b"\x46"
    b_in += local_get(0) + i32_const(4) + b"\x46"
    b_in += b"\x72"  # i32.or
    b_in += b"\x04\x40"
    b_in += i32_const(ADDR_COUNT)
    b_in += i32_const(ADDR_COUNT) + b"\x28\x02\x00" + i32_const(1) + b"\x6a"
    b_in += b"\x36\x02\x00"
    b_in += i32_const(ADDR_KEY) + i32_const(len(STR_KEY)) + i32_const(ADDR_COUNT) + i32_const(4)
    b_in += call(FN_KV_WRITE) + b"\x1a"  # drop
    b_in += i32_const(1) + b"\x0f"
    b_in += b"\x0b"
    # if (btn == 1) { if (count > 0) count--; kv_write; return 1; }
    b_in += local_get(0) + i32_const(1) + b"\x46"
    b_in += b"\x04\x40"
    b_in += i32_const(ADDR_COUNT) + b"\x28\x02\x00" + local_tee(2)
    b_in += i32_const(0) + b"\x4a"  # > 0
    b_in += b"\x04\x40"
    b_in += i32_const(ADDR_COUNT) + local_get(2) + i32_const(1) + b"\x6b" + b"\x36\x02\x00"
    b_in += b"\x0b"
    b_in += i32_const(ADDR_KEY) + i32_const(len(STR_KEY)) + i32_const(ADDR_COUNT) + i32_const(4)
    b_in += call(FN_KV_WRITE) + b"\x1a"
    b_in += i32_const(1) + b"\x0f"
    b_in += b"\x0b"
    # if (btn == 3) { len = format_count(); qr_export(TITLE, 13, BUF, len); return 1; }
    b_in += local_get(0) + i32_const(3) + b"\x46"
    b_in += b"\x04\x40"
    b_in += call(FN_FORMAT) + local_set(2)
    b_in += i32_const(ADDR_TITLE) + i32_const(len(STR_TITLE)) + i32_const(ADDR_BUF) + local_get(2)
    b_in += call(FN_QR_EXPORT)
    b_in += i32_const(1) + b"\x0f"
    b_in += b"\x0b"
    # if (btn == 5) return 2;
    b_in += local_get(0) + i32_const(5) + b"\x46" + b"\x04\x40" + i32_const(2) + b"\x0f" + b"\x0b"
    # default return 0
    b_in += i32_const(0)
    b_in += b"\x0b"

    # Function 11: on_render() -> ()
    # Locals: 0=formatted length, 1=boxW (screen_w - 72), 2=boxH (screen_h - 76)
    b_ren = bytearray()
    b_ren += vec([uleb(3) + bytes([I32])])
    b_ren += call(FN_SCREEN_W) + i32_const(72) + b"\x6b" + local_set(1)
    b_ren += call(FN_SCREEN_H) + i32_const(76) + b"\x6b" + local_set(2)
    # clear(1)
    b_ren += i32_const(1) + call(FN_CLEAR)
    # rect(36, 24, boxW, boxH, 0, 1)
    b_ren += i32_const(36) + i32_const(24) + local_get(1) + local_get(2) + i32_const(0) + i32_const(1)
    b_ren += call(FN_RECT)
    # rect(36, 96, boxW, 2, 1, 1)
    b_ren += i32_const(36) + i32_const(96) + local_get(1) + i32_const(2) + i32_const(1) + i32_const(1)
    b_ren += call(FN_RECT)
    # text(56, 48, TITLE, 13, 2, 1)
    b_ren += i32_const(56) + i32_const(48) + i32_const(ADDR_TITLE) + i32_const(len(STR_TITLE)) + i32_const(2) + i32_const(1)
    b_ren += call(FN_TEXT) + b"\x1a"
    # len = format_count(); text(56, 160, BUF, len, 2, 1)
    b_ren += call(FN_FORMAT) + local_set(0)
    b_ren += i32_const(56) + i32_const(160) + i32_const(ADDR_BUF) + local_get(0) + i32_const(2) + i32_const(1)
    b_ren += call(FN_TEXT) + b"\x1a"
    # text(56, 24 + boxH - 36, HINT, 34, 0, 0)
    b_ren += i32_const(56) + local_get(2) + i32_const(12) + b"\x6b" + i32_const(ADDR_HINT) + i32_const(len(STR_HINT)) + i32_const(0) + i32_const(0)
    b_ren += call(FN_TEXT) + b"\x1a"
    b_ren += b"\x0b"

    def code_entry(body: bytearray) -> bytes:
        return uleb(len(body)) + bytes(body)

    code_entries = [code_entry(b_fmt), code_entry(b_init), code_entry(b_in), code_entry(b_ren)]

    def data_seg(offset: int, payload: bytes) -> bytes:
        return b"\x00" + i32_const(offset) + b"\x0b" + uleb(len(payload)) + payload

    data_segs = [
        data_seg(ADDR_KEY, STR_KEY),
        data_seg(ADDR_TITLE, STR_TITLE),
        data_seg(ADDR_HINT, STR_HINT),
        data_seg(ADDR_PREFIX, STR_PREFIX),
    ]

    wasm = bytearray(b"\x00asm\x01\x00\x00\x00")
    wasm += section(1, vec(types))
    wasm += section(2, vec(imports))
    wasm += section(3, vec(func_type_idxs))
    wasm += section(5, vec(memories))
    wasm += section(7, vec(exports))
    wasm += section(10, vec(code_entries))
    wasm += section(11, vec(data_segs))
    return bytes(wasm)


def main() -> None:
    out_path = Path(__file__).resolve().parent / "app.wasm"
    wasm = build_hello_counter_wasm()
    out_path.write_bytes(wasm)
    print(f"Generated {out_path} ({len(wasm)} bytes, magic={wasm[:4]!r})")


if __name__ == "__main__":
    main()
