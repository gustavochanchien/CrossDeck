#!/usr/bin/env python3
"""Regression tests for firmware size-budget enforcement and S3 CI matrix (L-20, WEB-17)."""

from __future__ import annotations

import importlib.util
from pathlib import Path
import sys
import tempfile

REPO = Path(__file__).resolve().parents[2]


def load_size_checker():
    script = REPO / "scripts" / "check_firmware_size.py"
    spec = importlib.util.spec_from_file_location("check_firmware_size", script)
    assert spec and spec.loader
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


class FakeEnv(dict):
    def __init__(self, project_dir: str, options: dict[str, str]):
        super().__init__(PROJECT_DIR=project_dir)
        self._options = options
        self.exit_codes: list[int] = []

    def GetProjectOption(self, name: str):
        return self._options.get(name)

    def Exit(self, code: int):
        self.exit_codes.append(code)
        raise SystemExit(code)


def test_size_checker_logic() -> None:
    mod = load_size_checker()

    limit, labels = mod._get_app_partition_limit(str(REPO / "partitions.csv"))
    assert limit == 0x640000, f"expected 0x640000, got {limit:#x}"
    assert "app0" in labels and "app1" in labels

    picco_limit, picco_labels = mod._get_app_partition_limit(str(REPO / "partitions_picco.csv"), "app")
    assert picco_limit == 0xE70000, f"expected 0xE70000, got {picco_limit:#x}"
    assert picco_labels == "app"

    with tempfile.TemporaryDirectory() as td:
        bin_path = Path(td) / "firmware.bin"

        # Case 1: fits with >= 64 KB headroom
        bin_path.write_bytes(b"\x00" * (0x640000 - 65536))
        env = FakeEnv(
            str(REPO),
            {
                "board_build.partitions": "partitions.csv",
                "custom_firmware_min_free_bytes": "64K",
            },
        )
        mod.check_firmware_size([], [str(bin_path)], env)
        assert env.exit_codes == []

        # Case 2: fits in partition but breaches 64 KB minimum headroom -> must fail
        bin_path.write_bytes(b"\x00" * (0x640000 - 65535))
        env = FakeEnv(
            str(REPO),
            {
                "board_build.partitions": "partitions.csv",
                "custom_firmware_min_free_bytes": "64K",
            },
        )
        try:
            mod.check_firmware_size([], [str(bin_path)], env)
            raise AssertionError("expected SystemExit when headroom drops below 64K")
        except SystemExit as exc:
            assert exc.code == 1

        # Case 3: exceeds partition limit -> must fail
        bin_path.write_bytes(b"\x00" * (0x640000 + 1))
        env = FakeEnv(str(REPO), {"board_build.partitions": "partitions.csv"})
        try:
            mod.check_firmware_size([], [str(bin_path)], env)
            raise AssertionError("expected SystemExit on partition overflow")
        except SystemExit as exc:
            assert exc.code == 1


def test_ci_and_platformio_wiring() -> None:
    pio_ini = (REPO / "platformio.ini").read_text(encoding="utf-8")
    assert "post:scripts/check_firmware_size.py" in pio_ini, "check_firmware_size.py must be wired in platformio.ini"
    assert "custom_firmware_min_free_bytes" in pio_ini, "headroom option must be configured in platformio.ini"
    assert pio_ini.count("custom_firmware_app_partition = app") >= 3, "picco envs must select the app partition"

    ci_yml = (REPO / ".github" / "workflows" / "ci.yml").read_text(encoding="utf-8")
    for env_name in ("default", "x4pro", "sticky"):
        assert f"env: {env_name}" in ci_yml, f"CI build matrix must include {env_name}"


def main() -> int:
    test_size_checker_logic()
    test_ci_and_platformio_wiring()
    print("FirmwareSizeCheckTest PASSED")
    return 0


if __name__ == "__main__":
    sys.exit(main())
