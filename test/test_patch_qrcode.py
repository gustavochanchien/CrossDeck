import importlib.util
from pathlib import Path
import tempfile
import unittest

SCRIPT = Path(__file__).resolve().parents[1] / "scripts" / "patch_qrcode.py"
SPEC = importlib.util.spec_from_file_location("patch_qrcode", SCRIPT)
PATCH = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(PATCH)


class Environment:
    def __init__(self, root, name="active"):
        self.root = root
        self.name = name

    def subst(self, value):
        return {"$PROJECT_LIBDEPS_DIR": str(self.root), "$PIOENV": self.name}[value]


class PatchQrCodeTest(unittest.TestCase):
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.root = Path(self.temp.name)
        self.addCleanup(self.temp.cleanup)

    def library(self, name="active"):
        library = self.root / name / "QRCode"
        source = library / "src"
        source.mkdir(parents=True)
        (source / "qrcode.c").write_text(PATCH.PEC_OLD + "\n" + PATCH.PEC_END_OLD + "\n" + PATCH.INIT_OLD)
        return library

    def test_active_environment_and_idempotence(self):
        active = self.library()
        sibling = self.library("sibling")
        env = Environment(self.root)
        self.assertTrue(PATCH.patch_qrcode(env, require_found=True))
        first = (active / "src" / "qrcode.c").read_bytes()
        self.assertTrue(PATCH.patch_qrcode(env, require_found=True))
        self.assertEqual(first, (active / "src" / "qrcode.c").read_bytes())
        self.assertIn(PATCH.PEC_NEW, first.decode())
        self.assertIn(PATCH.PEC_END_NEW, first.decode())
        self.assertIn(PATCH.INIT_NEW, first.decode())
        self.assertIn(PATCH.INIT_OLD, (sibling / "src" / "qrcode.c").read_text())

    def test_unknown_source_fails_without_rewriting(self):
        source = self.library() / "src" / "qrcode.c"
        source.write_text("unknown upstream qrcode source")
        with self.assertRaises(RuntimeError):
            PATCH.patch_source(source)
        self.assertEqual(source.read_text(), "unknown upstream qrcode source")

    def test_missing_active_dependency_fails_when_required(self):
        self.library("sibling")
        self.assertFalse(PATCH.patch_qrcode(Environment(self.root)))
        with self.assertRaises(SystemExit):
            PATCH.patch_qrcode(Environment(self.root), require_found=True)


if __name__ == "__main__":
    unittest.main()
