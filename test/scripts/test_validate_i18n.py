#!/usr/bin/env python3
"""Tests for scripts/validate_i18n.py: printf parsing, glyph coverage, and severity of each check."""

from pathlib import Path
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "scripts"))
import validate_i18n as v  # noqa: E402


def write(path: Path, text: str) -> Path:
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(text, encoding="utf-8")
    return path


def font_header(face: str, intervals: str) -> str:
    return f"static const EpdUnicodeInterval {face}Intervals[] = {{\n{intervals}\n}};\n"


class PrintfScanTest(unittest.TestCase):
    def test_argument_types_in_order(self):
        scan = v.scan_printf("Page %d/%d, %.2f%% overall")
        self.assertEqual(scan.types, ["int", "int", "double"])
        self.assertEqual(scan.stray, [])

    def test_star_width_and_length_modifiers_consume_arguments(self):
        self.assertEqual(v.scan_printf("%*d %lu %s").types, ["int", "int", "l int", "string"])

    def test_positional_arguments_are_ordered_by_position(self):
        self.assertEqual(v.scan_printf("%2$s %1$d").types, ["int", "string"])

    def test_literal_percent_signs(self):
        self.assertEqual(v.scan_printf("100%").stray, [3])
        self.assertEqual(v.scan_printf("+20% (Default)").arguments, [])
        # "% d" is a valid conversion (space flag): why labels like "Oculta el % de" only warn.
        self.assertEqual(v.scan_printf("el % de").types, ["int"])


class CoverageTest(unittest.TestCase):
    def test_arabic_letters_count_through_presentation_forms(self):
        coverage = v.FontCoverage({"face": [(0x20, 0x7E), (0xFE8D, 0xFE8E)]})  # ALEF isolated/final forms
        self.assertEqual(coverage.missing_faces(0x0627), [])  # ARABIC LETTER ALEF
        self.assertEqual(coverage.missing_faces(0x0628), ["face"])  # BEH has no forms in this font
        self.assertEqual(coverage.missing_faces(ord("é")), ["face"])


class ValidateTest(unittest.TestCase):
    def run_validator(self, english: str, other: str, code: str = "STR_OK"):
        with tempfile.TemporaryDirectory() as temp:
            base = Path(temp)
            write(base / "tr/english.yaml", '_language_name: "English"\n_language_code: "EN"\n_bcp47: "en"\n' + english)
            write(base / "tr/german.yaml", '_language_name: "Deutsch"\n_language_code: "DE"\n_bcp47: "de"\n' + other)
            for face in v.UI_FONT_FACES:
                write(base / f"fonts/{face}.h", font_header(face, "    { 0x20, 0x7E, 0x0 },"))
            write(base / "src/main.cpp", f"auto s = tr({code});\n")
            report, _, _ = v.validate(base / "tr", base / "fonts", [base / "src"])
            return report

    def messages(self, report, severity):
        return [f.message for f in report.findings if f.severity == severity]

    def test_clean_translation_passes(self):
        report = self.run_validator('STR_OK: "Saved %d files"\n', 'STR_OK: "Kept %d files"\n')
        self.assertEqual(report.findings, [])

    def test_printf_mismatch_is_an_error(self):
        for translated in ('"Kept files"', '"Kept %s files"', '"Kept %d %d files"', '"Kept %d files 100%"'):
            with self.subTest(translated=translated):
                report = self.run_validator('STR_OK: "Saved %d files"\n', f"STR_OK: {translated}\n")
                self.assertEqual(len(self.messages(report, "error")), 1, report.findings)

    def test_same_argument_different_conversion_is_a_warning(self):
        report = self.run_validator('STR_OK: "Saved %d files"\n', 'STR_OK: "Kept %u files"\n')
        self.assertEqual(self.messages(report, "error"), [])
        self.assertEqual(len(self.messages(report, "warning")), 1)

    def test_structural_problems_are_errors(self):
        report = self.run_validator(
            'STR_OK: "Ok"\n', 'STR_OK: "A"\nSTR_OK: "B"\nnot yaml\nSTR_BELL: "\x07"\n', code="STR_MISSING"
        )
        errors = "\n".join(self.messages(report, "error"))
        self.assertIn("duplicate key STR_OK", errors)
        self.assertIn("cannot parse", errors)
        self.assertIn("STR_MISSING is referenced in code", errors)
        self.assertIn("control character U+0007", errors)

    def test_hygiene_problems_are_warnings(self):
        report = self.run_validator(
            'STR_OK: "Ok"\nSTR_PREFIX: "Book: "\nSTR_TODO: "Later"\n',
            'STR_OK: "  "\nSTR_PREFIX: "Livre :"\nSTR_EXTRA: "Extra"\n',
        )
        self.assertEqual(self.messages(report, "error"), [])
        warnings = "\n".join(self.messages(report, "warning"))
        self.assertIn("STR_OK: empty value", warnings)
        self.assertIn("STR_PREFIX: leading/trailing whitespace", warnings)
        self.assertIn("1 of 3 keys untranslated", warnings)
        self.assertIn("not in english.yaml", warnings)

    def test_missing_glyph_is_an_error_for_english_only(self):
        report = self.run_validator('STR_OK: "Price €"\n', 'STR_OK: "Prix é"\n')
        self.assertEqual(len(self.messages(report, "error")), 1)
        self.assertIn("U+20AC", self.messages(report, "error")[0])
        self.assertTrue(any("U+00E9" in m for m in self.messages(report, "warning")))

    def test_repository_translations_have_no_errors(self):
        report, languages, _ = v.validate(
            ROOT / "lib/I18n/translations", ROOT / "lib/EpdFont/builtinFonts", [ROOT / "src", ROOT / "lib"]
        )
        self.assertGreater(languages, 1)
        self.assertEqual([f.render(ROOT) for f in report.findings if f.severity == "error"], [])


if __name__ == "__main__":
    unittest.main()
