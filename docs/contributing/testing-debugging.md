# Testing and Debugging

CrossPoint runs on real hardware, so debugging usually combines local build checks and on-device logs.

## Local checks

Make sure `clang-format` 21+ is installed and available in `PATH` before running the formatting step.
If needed, see [Getting Started](./getting-started.md).

```sh
./bin/clang-format-fix
pio check --fail-on-defect low --fail-on-defect medium --fail-on-defect high
pio run
```

## QA tooling

Three tools cover what the unit tests do not: malformed book files, translation mistakes, and what the
device actually shows. The first two run in CI on every pull request.

### Format fuzzer (`test/format_fuzz/`)

A structure-aware mutation fuzzer for the parsers that read untrusted files from the SD card: `ZipFile`
(EPUB containers) and `XtcParser` (XTC/XTCH page tables). It builds valid seed files in code, adds the
small EPUB fixtures from `test/epubs/`, then rewrites the length, offset and count fields with boundary
values (0, 1, 0xFFFF, 0x7FFFFFFF, 0xFFFFFFFF, file size ± n), flips bits, truncates, splices, inserts and
deletes blocks, and injects SD read failures. The target is built with `-fsanitize=address,undefined`:
a sanitizer report, a parser loop that stops making progress, or a broken output contract fails the run.
The seed and iteration count are fixed, so a run is deterministic; the default 20,000 cases take a few
seconds.

```sh
cmake -S test -B build/test -G Ninja
cmake --build build/test --target FormatFuzz
ctest --test-dir build/test -L fuzz --output-on-failure      # what CI runs
build/test/format_fuzz/FormatFuzz --iterations 200000 --seed 7 --corpus-dir test/epubs   # longer local run
```

Lines such as `AddressSanitizer failed to allocate 0x80000000 bytes` are expected: the harness caps
allocations at 64 MB so a header claiming gigabytes fails the way it would on the device. On a finding,
the input is saved under `build/test/format_fuzz/artifacts/` (CI uploads it as `format-fuzz-reproducer`)
with a `--replay` command that reproduces it. Fix the parser, add a unit test next to the parser's
existing tests (`test/zip_file/`, `test/xtc_parser/`), and add the input to `regressionInputs()` in
`FormatFuzz.cpp` so every run replays it.

### Translation validator (`scripts/validate_i18n.py`)

Checks every `lib/I18n/translations/*.yaml` against `english.yaml` and against the glyph tables of the
built-in UI fonts (Ubuntu 8/10/12):

```sh
python3 scripts/validate_i18n.py               # CI mode: fails on errors only
python3 scripts/validate_i18n.py --verbose     # also list every untranslated key
python3 scripts/validate_i18n.py --strict      # fail on warnings too
```

Errors are problems that break the build or misbehave on the device: lines `gen_i18n.py` cannot parse,
duplicate keys or metadata, `STR_*` keys used in code but missing from English, printf conversions that
take different arguments than English (count, order or type), stray control characters, and English
text the built-in fonts cannot draw. Warnings cover the rest: untranslated keys (English is shown),
keys English no longer has, empty values, changed leading/trailing whitespace, and characters a
translation uses that the built-in fonts lack. Glyph coverage is checked for the languages in
`BUILTIN_FONT_LANGUAGES`; a language that needs an SD-card UI font goes in `SD_FONT_LANGUAGES` instead.

### Device screenshots (`scripts/capture_device_screenshot.py`)

Saves the device's framebuffer as a PNG over USB serial, for bug reports and UI review. It needs
`pyserial`, which PlatformIO's Python already includes. Close any serial monitor first: only one program
can hold the port.

```sh
~/.platformio/penv/bin/python scripts/capture_device_screenshot.py -o home.png
~/.platformio/penv/bin/python scripts/capture_device_screenshot.py --pre "KEY NEXT" --settle 1.5 -o next.png
~/.platformio/penv/bin/python scripts/capture_device_screenshot.py --log 10   # print 10 s of device logs
```

`--pre` sends remote button presses (`CONFIRM`, `BACK`, `HOME`, `NEXT`, `PREV`, `ALTNEXT`, `ALTPREV`)
before the capture; those need firmware built with `CROSSPOINT_SERIAL_TEST_HOOKS` (`env:default` has
it), while the capture itself works on any build. The panel size is detected from the dump (X4: 800x480, X3: 792x528); `--rotate`
(default 270, portrait) turns the landscape buffer upright.

## Device smoke checks

When testing a firmware build over Wi-Fi / Hotspot File Transfer, confirm `/api/status` returns valid JSON (this guards against portal Home blank fields and Companion "Device Offline" regressions):

```sh
curl -fsS http://<device-ip>/api/status | python3 -m json.tool
```

## Flash and monitor

Flash firmware:

```sh
pio run --target upload
```

Open serial monitor:

```sh
pio device monitor
```

Optional enhanced monitor:

```sh
python3 -m pip install pyserial colorama matplotlib
python3 scripts/debugging_monitor.py
```

## Useful bug report contents

- Firmware version and build environment
- Exact steps to reproduce
- Expected vs actual behavior
- Serial logs from boot through failure
- Whether issue reproduces after clearing `.crosspoint/` cache on SD card

## Common troubleshooting references

- [User Guide troubleshooting section](../../USER_GUIDE.md#7-troubleshooting-issues--escaping-bootloop)
- [Webserver troubleshooting](../troubleshooting.md)
