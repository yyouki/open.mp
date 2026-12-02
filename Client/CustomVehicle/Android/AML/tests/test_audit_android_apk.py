"""Unit tests for the Android APK manifest and native fingerprint auditor."""

from __future__ import annotations

import hashlib
import struct
import sys
import tempfile
import unittest
import zipfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))

from audit_android_apk import (
    ManifestParseError,
    audit_apks,
    inspect_elf,
    parse_android_manifest,
)


def _encode_length8(value: int) -> bytes:
    if value < 0x80:
        return bytes([value])
    return bytes([(value >> 8) | 0x80, value & 0xFF])


def make_binary_manifest(
    package: str = "com.example.samp",
    version_name: str = "2.10",
    version_code: int = 210,
    split_name: str | None = None,
    version_code_major: int | None = None,
    version_name_resource_id: int | None = None,
    custom_version_code: int | None = None,
) -> bytes:
    """Build a compact binary AXML manifest fixture with real chunk layouts."""
    values = [
        "manifest", "package", package, "versionCode", "versionName", version_name,
        "http://schemas.android.com/apk/res/android",
    ]
    if custom_version_code is not None:
        values.append("urn:custom")
    if split_name is not None:
        values.extend(["split", split_name])
    if version_code_major is not None:
        values.append("versionCodeMajor")
    indexes = {value: index for index, value in enumerate(values)}

    string_data = bytearray()
    offsets: list[int] = []
    for value in values:
        encoded = value.encode("utf-8")
        offsets.append(len(string_data))
        string_data.extend(_encode_length8(len(value)))
        string_data.extend(_encode_length8(len(encoded)))
        string_data.extend(encoded)
        string_data.append(0)

    pool_header_size = 28
    offsets_bytes = b"".join(struct.pack("<I", offset) for offset in offsets)
    strings_start = pool_header_size + len(offsets_bytes)
    pool_size = strings_start + len(string_data)
    string_pool = (
        struct.pack("<HHI", 0x0001, pool_header_size, pool_size)
        + struct.pack("<IIIII", len(values), 0, 0x100, strings_start, 0)
        + offsets_bytes
        + bytes(string_data)
    )

    attributes: list[bytes] = []

    def string_attribute(name: str, value: str) -> None:
        value_index = indexes[value]
        namespace_index = (
            0xFFFFFFFF if name in ("package", "split")
            else indexes["http://schemas.android.com/apk/res/android"]
        )
        attributes.append(struct.pack(
            "<IIIHBBI",
            namespace_index,
            indexes[name],
            value_index,
            8,
            0,
            0x03,
            value_index,
        ))

    def int_attribute(name: str, value: int) -> None:
        attributes.append(struct.pack(
            "<IIIHBBI",
            indexes["http://schemas.android.com/apk/res/android"],
            indexes[name],
            0xFFFFFFFF,
            8,
            0,
            0x10,
            value,
        ))

    string_attribute("package", package)
    int_attribute("versionCode", version_code)
    if version_name_resource_id is None:
        string_attribute("versionName", version_name)
    else:
        # Android TYPE_REFERENCE stores a resource ID, not a resolved string.
        attributes.append(struct.pack(
            "<IIIHBBI",
            indexes["http://schemas.android.com/apk/res/android"],
            indexes["versionName"],
            0xFFFFFFFF,
            8,
            0,
            0x01,
            version_name_resource_id,
        ))
    if split_name is not None:
        string_attribute("split", split_name)
    if version_code_major is not None:
        int_attribute("versionCodeMajor", version_code_major)
    if custom_version_code is not None:
        # A same-named attribute in another namespace must be ignored.
        attributes.append(struct.pack(
            "<IIIHBBI",
            indexes["urn:custom"],
            indexes["versionCode"],
            0xFFFFFFFF,
            8,
            0,
            0x10,
            custom_version_code,
        ))

    attr_ext = struct.pack(
        "<IIHHHHHH",
        0xFFFFFFFF,
        indexes["manifest"],
        20,  # attributeStart relative to the attribute extension
        20,  # attributeSize
        len(attributes),
        0,
        0,
        0,
    )
    start_tag_body = struct.pack("<II", 1, 0xFFFFFFFF) + attr_ext + b"".join(attributes)
    start_tag_size = 16 + len(attr_ext) + len(attributes) * 20
    start_tag = struct.pack("<HHI", 0x0102, 16, start_tag_size) + start_tag_body

    document_size = 8 + len(string_pool) + len(start_tag)
    document_header = struct.pack("<HHI", 0x0003, 8, document_size)
    return document_header + string_pool + start_tag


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


class ManifestParserTests(unittest.TestCase):
    def test_reads_binary_manifest_identity(self) -> None:
        identity = parse_android_manifest(make_binary_manifest())
        self.assertEqual(identity["package_name"], "com.example.samp")
        self.assertEqual(identity["version_name"], "2.10")
        self.assertEqual(identity["version_code"], 210)
        self.assertIsNone(identity["split_name"])

    def test_reads_split_name_from_binary_manifest(self) -> None:
        identity = parse_android_manifest(
            make_binary_manifest(split_name="config.arm64_v8a")
        )
        self.assertEqual(identity["split_name"], "config.arm64_v8a")

    def test_combines_version_code_major_and_minor(self) -> None:
        identity = parse_android_manifest(
            make_binary_manifest(version_code=210, version_code_major=2)
        )
        self.assertEqual(identity["version_code"], (2 << 32) | 210)

    def test_reads_text_manifest_fixture(self) -> None:
        manifest = (
            b'<manifest xmlns:android="http://schemas.android.com/apk/res/android" '
            b'package="com.example.text" android:versionCode="27" '
            b'android:versionName="2.7" />'
        )
        identity = parse_android_manifest(manifest)
        self.assertEqual(identity["package_name"], "com.example.text")
        self.assertEqual(identity["version_code"], 27)
        self.assertEqual(identity["version_name"], "2.7")

    def test_rejects_missing_package(self) -> None:
        manifest = make_binary_manifest(package="")
        with self.assertRaises(ManifestParseError):
            parse_android_manifest(manifest)

    def test_rejects_truncated_binary_manifest(self) -> None:
        with self.assertRaises(ManifestParseError):
            parse_android_manifest(make_binary_manifest()[:14])

    def test_reports_version_name_resource_as_unresolved(self) -> None:
        identity = parse_android_manifest(
            make_binary_manifest(version_name_resource_id=0x7F120001)
        )
        self.assertIsNone(identity["version_name"])
        self.assertEqual(identity["version_name_status"], "unresolved_resource")
        self.assertEqual(identity["version_name_resource_id"], 0x7F120001)

    def test_ignores_same_named_attribute_in_non_android_namespace(self) -> None:
        identity = parse_android_manifest(make_binary_manifest(custom_version_code=999))
        self.assertEqual(identity["version_code"], 210)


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

    def make_apk(
        self,
        filename: str,
        members: dict[str, bytes],
        manifest: bytes | None = None,
    ) -> Path:
        apk = self.root / filename
        members = dict(members)
        members["AndroidManifest.xml"] = (
            make_binary_manifest() if manifest is None else manifest
        )
        with zipfile.ZipFile(apk, "w", compression=zipfile.ZIP_DEFLATED) as archive:
            for name, data in members.items():
                archive.writestr(name, data)
        return apk

    def test_reports_manifest_identity_with_native_hashes(self) -> None:
        game = make_elf(2, 183)
        host = make_elf(2, 183)
        apk = self.make_apk("client.apk", {
            "lib/arm64-v8a/libGTASA.so": game,
            "lib/arm64-v8a/libsamp.so": host,
            "lib/arm64-v8a/libother.so": b"ignored",
        })

        report = audit_apks([apk])
        self.assertTrue(report["ok"], report["issues"])
        self.assertEqual(report["manifest_identity"]["package_name"], "com.example.samp")
        self.assertEqual(report["manifest_identity"]["version_name"], "2.10")
        self.assertEqual(report["manifest_identity"]["version_code"], 210)
        self.assertEqual(len(report["libraries"]), 2)
        game_record = next(item for item in report["libraries"] if item["library"] == "libGTASA.so")
        self.assertEqual(game_record["sha256"], hashlib.sha256(game).hexdigest())
        self.assertEqual(game_record["abi"], "arm64-v8a")

    def test_combines_base_and_split_apks(self) -> None:
        base = self.make_apk("base.apk", {
            "assets/readme.txt": b"base",
        })
        split = self.make_apk(
            "split_config.arm64_v8a.apk",
            {"lib/arm64-v8a/libGTASA.so": make_elf(2, 183)},
            make_binary_manifest(split_name="config.arm64_v8a"),
        )
        report = audit_apks([base, split])
        self.assertTrue(report["ok"], report["issues"])
        self.assertEqual(len(report["libraries"]), 1)
        self.assertEqual(len(report["apk_manifests"]), 2)
        self.assertEqual(
            report["apk_manifests"][1]["split_name"],
            "config.arm64_v8a",
        )

    def test_rejects_package_mismatch_across_split_apks(self) -> None:
        base = self.make_apk("base.apk", {"assets/base": b"x"})
        split = self.make_apk(
            "split.apk",
            {"lib/arm64-v8a/libGTASA.so": make_elf(2, 183)},
            make_binary_manifest(package="com.other.client", split_name="config.arm64_v8a"),
        )
        report = audit_apks([base, split])
        self.assertFalse(report["ok"])
        self.assertTrue(any("package_name mismatch" in issue for issue in report["issues"]))

    def test_rejects_version_mismatch_across_split_apks(self) -> None:
        base = self.make_apk("base.apk", {"assets/base": b"x"})
        split = self.make_apk(
            "split.apk",
            {"lib/arm64-v8a/libGTASA.so": make_elf(2, 183)},
            make_binary_manifest(version_code=211, split_name="config.arm64_v8a"),
        )
        report = audit_apks([base, split])
        self.assertFalse(report["ok"])
        self.assertTrue(any("version_code mismatch" in issue for issue in report["issues"]))

    def test_rejects_conflicting_duplicate_libraries(self) -> None:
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
        self.assertTrue(any("could not read manifest" in issue for issue in report["issues"]))
        self.assertTrue(any("no libGTASA.so" in issue for issue in report["issues"]))

    def test_rejects_oversized_manifest_before_reading(self) -> None:
        apk = self.root / "oversized-manifest.apk"
        with zipfile.ZipFile(apk, "w", compression=zipfile.ZIP_DEFLATED) as archive:
            archive.writestr("AndroidManifest.xml", b"x" * (1024 * 1024 + 1))
            archive.writestr("lib/arm64-v8a/libGTASA.so", make_elf(2, 183))
        report = audit_apks([apk])
        self.assertFalse(report["ok"])
        self.assertTrue(any("exceeds the 1048576-byte size limit" in issue for issue in report["issues"]))

    def test_reports_missing_manifest(self) -> None:
        apk = self.root / "no-manifest.apk"
        with zipfile.ZipFile(apk, "w") as archive:
            archive.writestr("lib/arm64-v8a/libGTASA.so", make_elf(2, 183))
        report = audit_apks([apk])
        self.assertFalse(report["ok"])
        self.assertTrue(any("AndroidManifest.xml is missing" in issue for issue in report["issues"]))

    def test_same_hash_in_multiple_splits_is_not_a_conflict(self) -> None:
        game = make_elf(1, 40)
        first = self.make_apk("first.apk", {"lib/armeabi-v7a/libGTASA.so": game})
        second = self.make_apk(
            "second.apk",
            {"lib/armeabi-v7a/libGTASA.so": game},
            make_binary_manifest(split_name="config.armeabi_v7a"),
        )
        report = audit_apks([first, second])
        self.assertTrue(report["ok"], report["issues"])


if __name__ == "__main__":
    unittest.main()
