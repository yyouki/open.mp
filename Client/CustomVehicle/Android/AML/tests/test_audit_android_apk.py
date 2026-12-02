"""Unit tests for the Android APK fingerprint auditor."""

from __future__ import annotations

import hashlib
import sys
import tempfile
import unittest
import zipfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))

from audit_android_apk import audit_apks, inspect_elf


def make_elf(elf_class: int, machine: int, encoding: int = 1) -> bytes:
    """Build the minimum ELF header fields consumed by the auditor."""
    header = bytearray(64)
    header[0:4] = b"\x7fELF"
    header[4] = elf_class
    header[5] = encoding
    header[6] = 1  # Current ELF identification version.
    byte_order = "little" if encoding == 1 else "big"
    header[18:20] = machine.to_bytes(2, byte_order)
    header[20:24] = (1).to_bytes(4, byte_order)  # Current ELF header version.
    return bytes(header)


class InspectElfTests(unittest.TestCase):
    def test_accepts_arm32_for_armeabi_v7a(self) -> None:
        result = inspect_elf(make_elf(1, 40), "armeabi-v7a")
        self.assertTrue(result["elf_valid"])
        self.assertTrue(result["abi_compatible"])
        self.assertEqual(result["machine_name"], "ARM")

    def test_accepts_arm64_for_arm64_v8a(self) -> None:
        result = inspect_elf(make_elf(2, 183), "arm64-v8a")
        self.assertTrue(result["abi_compatible"])
        self.assertEqual(result["elf_class_name"], "ELF64")

    def test_rejects_wrong_elf_machine(self) -> None:
        result = inspect_elf(make_elf(2, 62), "arm64-v8a")
        self.assertFalse(result["abi_compatible"])
        self.assertTrue(result["issues"])

    def test_rejects_big_endian(self) -> None:
        result = inspect_elf(make_elf(2, 183, encoding=2), "arm64-v8a")
        self.assertFalse(result["abi_compatible"])

    def test_accepts_x86_and_x86_64_for_portable_android_targets(self) -> None:
        self.assertTrue(inspect_elf(make_elf(1, 3), "x86")["abi_compatible"])
        self.assertTrue(inspect_elf(make_elf(2, 62), "x86_64")["abi_compatible"])

    def test_rejects_truncated_or_non_elf_data(self) -> None:
        result = inspect_elf(b"not an elf", "arm64-v8a")
        self.assertFalse(result["elf_valid"])
        self.assertTrue(result["issues"])

        truncated = inspect_elf(make_elf(2, 183)[:32], "arm64-v8a")
        self.assertFalse(truncated["elf_valid"])
        self.assertIn("truncated ELF header", truncated["issues"][0])

    def test_rejects_unsupported_elf_header_version(self) -> None:
        invalid = bytearray(make_elf(2, 183))
        invalid[20:24] = (2).to_bytes(4, "little")
        result = inspect_elf(bytes(invalid), "arm64-v8a")
        self.assertFalse(result["elf_valid"])
        self.assertIn("ELF header version", result["issues"][0])


class ApkAuditTests(unittest.TestCase):
    def setUp(self) -> None:
        self.temp_dir = tempfile.TemporaryDirectory()
        self.addCleanup(self.temp_dir.cleanup)
        self.root = Path(self.temp_dir.name)

    def make_apk(self, filename: str, members: dict[str, bytes]) -> Path:
        apk = self.root / filename
        with zipfile.ZipFile(apk, "w", compression=zipfile.ZIP_DEFLATED) as archive:
            for name, data in members.items():
                archive.writestr(name, data)
        return apk

    def test_reads_game_and_host_libraries_and_hashes_exact_bytes(self) -> None:
        game = make_elf(2, 183)
        host = make_elf(2, 183)
        apk = self.make_apk("client.apk", {
            "lib/arm64-v8a/libGTASA.so": game,
            "lib/arm64-v8a/libsamp.so": host,
            "lib/arm64-v8a/libother.so": b"ignored",
        })

        report = audit_apks([apk])
        self.assertTrue(report["ok"], report["issues"])
        self.assertEqual(len(report["libraries"]), 2)
        game_record = next(item for item in report["libraries"] if item["library"] == "libGTASA.so")
        self.assertEqual(game_record["sha256"], hashlib.sha256(game).hexdigest())
        self.assertEqual(game_record["abi"], "arm64-v8a")

    def test_combines_split_apks(self) -> None:
        base = self.make_apk("base.apk", {
            "assets/readme.txt": b"base",
        })
        split = self.make_apk("split_config.arm64_v8a.apk", {
            "lib/arm64-v8a/libGTASA.so": make_elf(2, 183),
        })
        report = audit_apks([base, split])
        self.assertTrue(report["ok"], report["issues"])
        self.assertEqual(len(report["libraries"]), 1)

    def test_reports_conflicting_duplicate_libraries(self) -> None:
        first = self.make_apk("first.apk", {
            "lib/arm64-v8a/libGTASA.so": make_elf(2, 183),
        })
        second = self.make_apk("second.apk", {
            "lib/arm64-v8a/libGTASA.so": make_elf(2, 183) + b"different",
        })
        report = audit_apks([first, second])
        self.assertFalse(report["ok"])
        self.assertTrue(any("conflicting libGTASA.so" in issue for issue in report["issues"]))

    def test_reports_abi_mismatch(self) -> None:
        apk = self.make_apk("wrong-abi.apk", {
            "lib/arm64-v8a/libGTASA.so": make_elf(1, 40),
        })
        report = audit_apks([apk])
        self.assertFalse(report["ok"])
        self.assertTrue(any("does not match arm64-v8a" in issue for issue in report["issues"]))

    def test_reports_invalid_zip_and_missing_game_library(self) -> None:
        invalid = self.root / "invalid.apk"
        invalid.write_bytes(b"not a zip")
        report = audit_apks([invalid])
        self.assertFalse(report["ok"])
        self.assertTrue(any("could not read" in issue for issue in report["issues"]))
        self.assertTrue(any("no libGTASA.so" in issue for issue in report["issues"]))

    def test_same_hash_in_multiple_splits_is_not_a_conflict(self) -> None:
        game = make_elf(1, 40)
        first = self.make_apk("first.apk", {"lib/armeabi-v7a/libGTASA.so": game})
        second = self.make_apk("second.apk", {"lib/armeabi-v7a/libGTASA.so": game})
        report = audit_apks([first, second])
        self.assertTrue(report["ok"], report["issues"])


if __name__ == "__main__":
    unittest.main()
