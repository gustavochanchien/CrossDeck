#!/usr/bin/env python3
"""Validate lib/I18n/translations/*.yaml against english.yaml and the built-in UI fonts.

English is the reference: the generator (scripts/gen_i18n.py) builds the StrId
list from it and every other language falls back to English for keys it does
not translate. This script reports what would break the build or misbehave on
the device as ERRORS, and translation hygiene as WARNINGS:

  ERROR    lines gen_i18n.py cannot parse, duplicate keys, missing or duplicate
           metadata (_language_code, _language_name, _bcp47, _order)
  ERROR    STR_* keys referenced in src/ or lib/ but missing from english.yaml
  ERROR    printf conversions that consume different arguments than English
           (count, order or type), or a stray '%' in a format string
  ERROR    control characters other than \\n
  ERROR    English text with a glyph missing from a built-in UI font
  WARNING  keys missing from a translation (English is shown instead)
  WARNING  keys English does not have (never compiled in), empty values
  WARNING  leading/trailing whitespace that differs from English
  WARNING  printf-like sequences in a translation whose English has none
  WARNING  glyphs missing from the built-in UI fonts for a translation

Glyph coverage is checked against the EpdUnicodeInterval tables of the UI
faces (src/main.cpp binds Ubuntu 8/10/12 to SMALL_FONT_ID, UI_10_FONT_ID and
UI_12_FONT_ID) for the languages in BUILTIN_FONT_LANGUAGES. Languages that
need an SD-card UI font (docs/sd-card-fonts.md, "Menu Fonts") belong in
SD_FONT_LANGUAGES instead. Arabic-script letters count as covered when the
font has the contextual presentation forms the runtime shaper draws.

Exit status: 0 when there are no errors (or warnings, with --strict), 1
otherwise, 2 on usage or I/O problems.

Adapted from InkPointX scripts/validate_i18n.py
(https://github.com/yokki-vans/InkPointX, branch dev) under the MIT License,
Copyright (c) 2025 Dave Allie. See licenses/borrowed-code.txt.
"""

from __future__ import annotations

import argparse
import os
import re
import sys
import unicodedata
from dataclasses import dataclass, field
from pathlib import Path
from typing import Dict, Iterable, List, Optional, Sequence, Tuple

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(Path(__file__).resolve().parent))
from gen_i18n import YAML_KEY_RE, _unescape_yaml_value, find_used_string_keys  # noqa: E402

METADATA_REQUIRED = ("_language_code", "_language_name", "_bcp47")
METADATA_UNIQUE = ("_language_code", "_bcp47", "_order")

# Built-in faces the UI renders with (src/main.cpp: smallFont, ui10*, ui12*).
UI_FONT_FACES = (
    "ubuntu_8_regular",
    "ubuntu_10_regular",
    "ubuntu_10_bold",
    "ubuntu_12_regular",
    "ubuntu_12_bold",
)

# Languages whose UI strings the built-in fonts are expected to render.
# Glyph gaps here are reported (as errors for English, warnings otherwise).
BUILTIN_FONT_LANGUAGES = frozenset(
    {
        "EN", "AR", "AZ", "BE", "BG", "BS", "CA", "CAV", "CS", "DA", "DE", "ES",
        "FA", "FI", "FR", "HE", "HU", "ID", "IT", "KK", "LT", "NB", "NL", "OOK",
        "P2", "PL", "PT", "RO", "RU", "SI", "SK", "SV", "TR", "UK", "VI",
    }
)
# Languages that intentionally rely on an SD-card UI font (for example CJK);
# their strings are not checked against the built-in faces. None today.
SD_FONT_LANGUAGES: frozenset = frozenset()

# %[n$][flags][width][.precision][length]conversion, as newlib's printf reads it.
PRINTF_RE = re.compile(
    r"%(?P<position>[1-9]\d*\$)?(?P<flags>[-+ #0']*)(?P<width>\*|\d+)?"
    r"(?:\.(?P<precision>\*|\d*))?(?P<length>hh|h|ll|l|j|z|t|L|q)?"
    r"(?P<conversion>[diouxXeEfFgGaAcspn%])"
)
ARGUMENT_CLASS = {
    **{c: "int" for c in "diouxXc"},
    **{c: "double" for c in "eEfFgGaA"},
    "s": "string",
    "p": "pointer",
    "n": "int*",
}

ARABIC_LETTERS = ((0x0600, 0x06FF), (0x0750, 0x077F))
ARABIC_PRESENTATION_FORMS = ((0xFB50, 0xFDFF), (0xFE70, 0xFEFF))
INTERVAL_BLOCK_RE = re.compile(r"static const EpdUnicodeInterval \w+Intervals\[\] = \{(.*?)\n\};", re.DOTALL)
INTERVAL_RE = re.compile(r"\{\s*(0x[0-9A-Fa-f]+|\d+)\s*,\s*(0x[0-9A-Fa-f]+|\d+)\s*,")


# ---------------------------------------------------------------------------
# Findings
# ---------------------------------------------------------------------------


@dataclass
class Finding:
    severity: str  # "error" or "warning"
    path: Path
    line: int
    message: str

    def render(self, root: Path) -> str:
        try:
            shown = self.path.resolve().relative_to(root)
        except ValueError:
            shown = self.path
        where = f"{shown}:{self.line}" if self.line else f"{shown}"
        return f"{self.severity.upper():7} {where}: {self.message}"


@dataclass
class Report:
    findings: List[Finding] = field(default_factory=list)

    def error(self, path: Path, line: int, message: str) -> None:
        self.findings.append(Finding("error", path, line, message))

    def warning(self, path: Path, line: int, message: str) -> None:
        self.findings.append(Finding("warning", path, line, message))

    def count(self, severity: str) -> int:
        return sum(1 for f in self.findings if f.severity == severity)


# ---------------------------------------------------------------------------
# YAML (the flat KEY: "value" subset gen_i18n.py accepts)
# ---------------------------------------------------------------------------


@dataclass
class Locale:
    path: Path
    values: Dict[str, str] = field(default_factory=dict)
    lines: Dict[str, int] = field(default_factory=dict)

    @property
    def code(self) -> str:
        return self.values.get("_language_code", "")

    def string_keys(self) -> List[str]:
        return [key for key in self.values if not key.startswith("_")]


def parse_locale(path: Path, report: Report) -> Locale:
    """Parse like gen_i18n.parse_yaml_file, but report every problem instead of stopping at the first."""
    locale = Locale(path)
    try:
        text = path.read_text(encoding="utf-8")
    except (OSError, UnicodeDecodeError) as exc:
        report.error(path, 0, f"cannot read as UTF-8: {exc}")
        return locale
    for number, raw in enumerate(text.splitlines(), start=1):
        if not raw.strip():
            continue
        match = YAML_KEY_RE.match(raw)
        if not match:
            report.error(path, number, f'gen_i18n.py cannot parse this line (expected KEY: "value"): {raw!r}')
            continue
        key, raw_value = match.group(1), match.group(2)
        try:
            value = _unescape_yaml_value(raw_value, str(path), number)
        except ValueError as exc:
            report.error(path, number, str(exc).split(": ", 1)[-1])
            continue
        if key in locale.values:
            report.error(path, number, f"duplicate key {key} (first defined on line {locale.lines[key]})")
            continue
        locale.values[key] = value
        locale.lines[key] = number
    return locale


# ---------------------------------------------------------------------------
# printf
# ---------------------------------------------------------------------------


@dataclass
class PrintfScan:
    arguments: List[Tuple[str, str]]  # (argument type, spelling) in consumption order
    stray: List[int]  # offsets of '%' that do not start a conversion

    @property
    def types(self) -> List[str]:
        return [kind for kind, _ in self.arguments]


def scan_printf(text: str) -> PrintfScan:
    arguments: List[Tuple[int, str, str]] = []
    stray: List[int] = []
    sequential = 0
    index = 0
    while True:
        index = text.find("%", index)
        if index < 0:
            break
        match = PRINTF_RE.match(text, index)
        if not match:
            stray.append(index)
            index += 1
            continue
        index = match.end()
        conversion = match.group("conversion")
        if conversion == "%":
            continue
        position = match.group("position")
        star_args = [match.group("width"), match.group("precision")].count("*")
        for _ in range(star_args):
            sequential += 1
            arguments.append((sequential, "int", "*"))
        length = match.group("length") or ""
        kind = ARGUMENT_CLASS[conversion]
        if length:
            kind = f"{length} {kind}"
        order = int(position[:-1]) if position else sequential + 1
        sequential = max(sequential, order)
        arguments.append((order, kind, match.group(0)))
    arguments.sort(key=lambda item: item[0])
    return PrintfScan([(kind, spelling) for _, kind, spelling in arguments], stray)


def describe(scan: PrintfScan) -> str:
    return "[" + ", ".join(spelling for _, spelling in scan.arguments) + "]"


def stray_percent(key: str, scan: PrintfScan) -> str:
    return f"{key}: '%' at offset {scan.stray[0]} is not a valid conversion (write %% for a literal percent)"


# ---------------------------------------------------------------------------
# Glyph coverage
# ---------------------------------------------------------------------------


def font_intervals(path: Path) -> List[Tuple[int, int]]:
    block = INTERVAL_BLOCK_RE.search(path.read_text(encoding="utf-8"))
    if not block:
        raise ValueError(f"{path}: no EpdUnicodeInterval table")
    return [(int(start, 0), int(end, 0)) for start, end in INTERVAL_RE.findall(block.group(1))]


def in_ranges(codepoint: int, ranges: Iterable[Tuple[int, int]]) -> bool:
    return any(start <= codepoint <= end for start, end in ranges)


def arabic_presentation_forms() -> Dict[int, List[int]]:
    """Map Arabic letters to the presentation forms whose compatibility decomposition is that letter."""
    forms: Dict[int, List[int]] = {}
    for start, end in ARABIC_PRESENTATION_FORMS:
        for codepoint in range(start, end + 1):
            decomposition = unicodedata.decomposition(chr(codepoint)).split()
            if len(decomposition) == 2 and decomposition[0].startswith("<"):
                forms.setdefault(int(decomposition[1], 16), []).append(codepoint)
    return forms


class FontCoverage:
    def __init__(self, faces: Dict[str, List[Tuple[int, int]]]):
        self.faces = faces
        self.forms = arabic_presentation_forms()

    def missing_faces(self, codepoint: int) -> List[str]:
        missing = []
        for name, intervals in self.faces.items():
            if in_ranges(codepoint, intervals):
                continue
            if in_ranges(codepoint, ARABIC_LETTERS) and any(
                in_ranges(form, intervals) for form in self.forms.get(codepoint, ())
            ):
                continue  # drawn through its shaped presentation forms
            missing.append(name)
        return missing


def describe_codepoint(codepoint: int) -> str:
    return f"U+{codepoint:04X} {unicodedata.name(chr(codepoint), 'UNNAMED')}"


# ---------------------------------------------------------------------------
# Checks
# ---------------------------------------------------------------------------


def edge_whitespace(value: str) -> Tuple[str, str]:
    return value[: len(value) - len(value.lstrip())], value[len(value.rstrip()) :]


def check_metadata(locales: Sequence[Locale], report: Report) -> None:
    for locale in locales:
        for key in METADATA_REQUIRED:
            if not locale.values.get(key, "").strip():
                report.error(locale.path, 0, f"missing {key}")
    for key in METADATA_UNIQUE:
        seen: Dict[str, Locale] = {}
        for locale in locales:
            value = locale.values.get(key)
            if not value:
                continue
            if value in seen:
                report.error(
                    locale.path, locale.lines.get(key, 0), f"{key} {value!r} is also used by {seen[value].path.name}"
                )
            else:
                seen[value] = locale


def check_code_references(english: Locale, src_dirs: Sequence[Path], report: Report) -> None:
    used = find_used_string_keys([str(d) for d in src_dirs])
    for key in sorted(used - set(english.values)):
        report.error(english.path, 0, f"{key} is referenced in code but not defined in {english.path.name}")


def check_strings(english: Locale, locale: Locale, report: Report, verbose: bool) -> None:
    is_english = locale is english
    for key in locale.string_keys():
        value = locale.values[key]
        line = locale.lines[key]
        for offset, char in enumerate(value):
            if unicodedata.category(char) == "Cc" and char != "\n":
                report.error(locale.path, line, f"{key}: control character U+{ord(char):04X} at offset {offset}")
        if is_english:
            if not value.strip():
                report.warning(locale.path, line, f"{key}: empty English text")
            english_scan = scan_printf(value)
            if english_scan.arguments and english_scan.stray:
                report.error(locale.path, line, stray_percent(key, english_scan))
            continue
        if key not in english.values:
            continue  # reported once per file below
        if not value.strip():
            report.warning(locale.path, line, f"{key}: empty value (English is shown instead)")
            continue
        source = english.values[key]
        source_scan = scan_printf(source)
        scan = scan_printf(value)
        if source_scan.arguments:
            if scan.types != source_scan.types:
                report.error(
                    locale.path,
                    line,
                    f"{key}: printf arguments {describe(scan)} do not match English {describe(source_scan)}",
                )
            elif [s for _, s in scan.arguments] != [s for _, s in source_scan.arguments]:
                report.warning(
                    locale.path,
                    line,
                    f"{key}: printf conversions {describe(scan)} differ from English {describe(source_scan)}",
                )
            if scan.stray:
                report.error(locale.path, line, stray_percent(key, scan))
        elif scan.arguments:
            report.warning(
                locale.path,
                line,
                f"{key}: {describe(scan)} reads as a printf conversion but English has none "
                "(harmless unless the string is used as a format)",
            )
        if edge_whitespace(value) != edge_whitespace(source):
            report.warning(
                locale.path,
                line,
                f"{key}: leading/trailing whitespace {edge_whitespace(value)!r} differs from English "
                f"{edge_whitespace(source)!r}",
            )

    if is_english:
        return
    english_keys = english.string_keys()
    missing = [key for key in english_keys if key not in locale.values]
    if missing:
        listed = ", ".join(missing) if verbose else ", ".join(missing[:5]) + (", ..." if len(missing) > 5 else "")
        report.warning(
            locale.path, 0, f"{len(missing)} of {len(english_keys)} keys untranslated (English is shown): {listed}"
        )
    extra = [key for key in locale.string_keys() if key not in english.values]
    if extra:
        report.warning(
            locale.path, 0, f"{len(extra)} key(s) not in {english.path.name} (never compiled in): {', '.join(extra)}"
        )


def check_glyphs(english: Locale, locale: Locale, coverage: FontCoverage, report: Report) -> None:
    code = locale.code
    is_english = locale is english
    if code in SD_FONT_LANGUAGES:
        keys = ["_language_name"]  # the language picker still draws it with the built-in font
    else:
        keys = ["_language_name"] + locale.string_keys()
        if code not in BUILTIN_FONT_LANGUAGES:
            report.warning(
                locale.path,
                0,
                f"language {code!r} is in neither BUILTIN_FONT_LANGUAGES nor SD_FONT_LANGUAGES "
                "in scripts/validate_i18n.py; checking it against the built-in fonts",
            )
    first_use: Dict[int, str] = {}
    for key in keys:
        if key not in locale.values or (not is_english and key.startswith("STR_") and key not in english.values):
            continue
        for char in locale.values[key]:
            if char != "\n":
                first_use.setdefault(ord(char), key)
    for codepoint, key in sorted(first_use.items()):
        faces = coverage.missing_faces(codepoint)
        if not faces:
            continue
        message = f"{describe_codepoint(codepoint)} (first used by {key}) is missing from {', '.join(faces)}"
        if is_english:
            report.error(locale.path, locale.lines.get(key, 0), message)
        else:
            report.warning(locale.path, locale.lines.get(key, 0), message)


def validate(
    translations_dir: Path, fonts_dir: Path, src_dirs: Sequence[Path], verbose: bool = False
) -> Tuple[Report, int, int]:
    report = Report()
    paths = sorted(translations_dir.glob("*.yaml"))
    if not paths:
        report.error(translations_dir, 0, "no translation files found")
        return report, 0, 0
    locales = [parse_locale(path, report) for path in paths]
    english_candidates = [locale for locale in locales if locale.code.upper() == "EN"]
    if len(english_candidates) != 1:
        found = len(english_candidates)
        report.error(translations_dir, 0, f"expected exactly one file with _language_code EN, found {found}")
        return report, len(locales), 0
    english = english_candidates[0]

    check_metadata(locales, report)
    check_code_references(english, src_dirs, report)

    faces: Dict[str, List[Tuple[int, int]]] = {}
    for face in UI_FONT_FACES:
        path = fonts_dir / f"{face}.h"
        try:
            faces[face] = font_intervals(path)
        except (OSError, ValueError) as exc:
            report.error(path, 0, f"cannot read the UI font's interval table: {exc}")
    coverage = FontCoverage(faces) if faces else None

    for locale in locales:
        check_strings(english, locale, report, verbose)
        if coverage:
            check_glyphs(english, locale, coverage, report)
    return report, len(locales), len(english.string_keys())


def main(argv: Optional[Sequence[str]] = None) -> int:
    parser = argparse.ArgumentParser(description=__doc__.split("\n\n", 1)[0])
    parser.add_argument("--translations-dir", type=Path, default=ROOT / "lib/I18n/translations")
    parser.add_argument("--fonts-dir", type=Path, default=ROOT / "lib/EpdFont/builtinFonts")
    parser.add_argument(
        "--src-dir", type=Path, action="append", dest="src_dirs", help="code scanned for STR_* keys (default: src, lib)"
    )
    parser.add_argument("--strict", action="store_true", help="fail on warnings too")
    parser.add_argument("--verbose", action="store_true", help="list every untranslated key")
    parser.add_argument(
        "--errors-only", action="store_true", help="print errors only (the summary still counts warnings)"
    )
    args = parser.parse_args(argv)

    src_dirs = args.src_dirs or [ROOT / "src", ROOT / "lib"]
    report, language_count, key_count = validate(args.translations_dir, args.fonts_dir, src_dirs, args.verbose)

    annotate = os.environ.get("GITHUB_ACTIONS") == "true"
    for finding in report.findings:
        if args.errors_only and finding.severity != "error":
            continue
        print(finding.render(ROOT))
        if annotate and finding.severity == "error":
            try:
                shown = finding.path.resolve().relative_to(ROOT)
            except ValueError:
                shown = finding.path
            print(f"::error file={shown},line={max(finding.line, 1)}::{finding.message}")

    errors = report.count("error")
    warnings = report.count("warning")
    print(f"i18n: {language_count} languages, {key_count} English keys: {errors} error(s), {warnings} warning(s)")
    if errors or (args.strict and warnings):
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
