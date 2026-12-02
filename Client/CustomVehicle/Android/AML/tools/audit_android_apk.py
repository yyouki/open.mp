#!/usr/bin/env python3
"""Audit Android APK manifests and native multiplayer/game library fingerprints."""

from __future__ import annotations

import argparse
import hashlib
import json
import sys
import xml.etree.ElementTree as ET
import zipfile
from pathlib import Path, PurePosixPath
from typing import Any

LIBRARY_NAMES = {"libGTASA.so", "libsamp.so"}
ABI_LAYOUTS = {
    "armeabi-v7a": {"elf_class": 1, "machine": 40, "machine_name": "ARM"},
    "arm64-v8a": {"elf_class": 2, "machine": 183, "machine_name": "AArch64"},
    "x86": {"elf_class": 1, "machine": 3, "machine_name": "Intel 80386"},
    "x86_64": {"elf_class": 2, "machine": 62, "machine_name": "AMD x86-64"},
}
ELF_MACHINE_NAMES = {
    3: "Intel 80386",
    40: "ARM",
    62: "AMD x86-64",
    183: "AArch64",
}
ANDROID_NS = "{http://schemas.android.com/apk/res/android}"
NO_INDEX = 0xFFFFFFFF
RES_XML_TYPE = 0x0003
RES_STRING_POOL_TYPE = 0x0001
RES_XML_START_ELEMENT_TYPE = 0x0102
TYPE_REFERENCE = 0x01
TYPE_STRING = 0x03
TYPE_INT_DEC = 0x10
MAX_MANIFEST_SIZE = 1024 * 1024
TYPE_INT_HEX = 0x11


class ManifestParseError(ValueError):
    """Raised when an APK manifest cannot be decoded safely."""


def _read_uint(data: bytes, offset: int, width: int, byte_order: str = "little") -> int:
    if offset < 0 or width <= 0 or offset + width > len(data):
        raise ManifestParseError("binary XML field extends beyond its containing data")
    return int.from_bytes(data[offset:offset + width], byteorder=byte_order)


def _read_length8(data: bytes, offset: int) -> tuple[int, int]:
    first = _read_uint(data, offset, 1)
    if first & 0x80:
        second = _read_uint(data, offset + 1, 1)
        return ((first & 0x7F) << 8) | second, offset + 2
    return first, offset + 1


def _read_length16(data: bytes, offset: int) -> tuple[int, int]:
    first = _read_uint(data, offset, 2)
    if first & 0x8000:
        second = _read_uint(data, offset + 2, 2)
        return ((first & 0x7FFF) << 16) | second, offset + 4
    return first, offset + 2


def _parse_string_pool(data: bytes, offset: int, chunk_size: int) -> list[str]:
    """Decode the Android binary XML string pool with strict bounds checks."""
    header_size = _read_uint(data, offset + 2, 2)
    if header_size < 28 or chunk_size < header_size:
        raise ManifestParseError("invalid Android string-pool header")

    string_count = _read_uint(data, offset + 8, 4)
    style_count = _read_uint(data, offset + 12, 4)
    flags = _read_uint(data, offset + 16, 4)
    strings_start = _read_uint(data, offset + 20, 4)
    styles_start = _read_uint(data, offset + 24, 4)
    if string_count > 1_000_000 or style_count > 1_000_000:
        raise ManifestParseError("unreasonable Android string-pool entry count")

    offsets_start = offset + header_size
    offsets_end = offsets_start + string_count * 4 + style_count * 4
    chunk_end = offset + chunk_size
    if offsets_end > chunk_end:
        raise ManifestParseError("string-pool offset table exceeds its chunk")

    string_data_start = offset + strings_start
    string_data_end = offset + (styles_start if styles_start else chunk_size)
    if string_data_start < offsets_end or string_data_end > chunk_end:
        raise ManifestParseError("string-pool string data has invalid bounds")

    strings: list[str] = []
    utf8 = bool(flags & 0x100)
    for index in range(string_count):
        relative_offset = _read_uint(data, offsets_start + index * 4, 4)
        cursor = string_data_start + relative_offset
        if cursor < string_data_start or cursor >= string_data_end:
            raise ManifestParseError("string-pool entry points outside string data")

        try:
            if utf8:
                _, cursor = _read_length8(data, cursor)  # UTF-16 character count.
                byte_length, cursor = _read_length8(data, cursor)
                end = cursor + byte_length
                if end >= string_data_end or data[end] != 0:
                    raise ManifestParseError("unterminated UTF-8 string-pool entry")
                value = data[cursor:end].decode("utf-8", errors="strict")
            else:
                char_length, cursor = _read_length16(data, cursor)
                end = cursor + char_length * 2
                if end + 2 > string_data_end or data[end:end + 2] != b"\x00\x00":
                    raise ManifestParseError("unterminated UTF-16 string-pool entry")
                value = data[cursor:end].decode("utf-16le", errors="strict")
        except UnicodeDecodeError as error:
            raise ManifestParseError(f"invalid string-pool encoding: {error}") from error
        strings.append(value)

    return strings


def _string_at(strings: list[str], index: int) -> str | None:
    if index == NO_INDEX:
        return None
    if index < 0 or index >= len(strings):
        raise ManifestParseError("binary XML contains an invalid string index")
    return strings[index]


def _typed_attribute_value(
    data: bytes,
    attribute_offset: int,
    strings: list[str],
) -> str | int | bool | dict[str, int] | None:
    value_size = _read_uint(data, attribute_offset + 12, 2)
    reserved = _read_uint(data, attribute_offset + 14, 1)
    value_type = _read_uint(data, attribute_offset + 15, 1)
    value_data = _read_uint(data, attribute_offset + 16, 4)
    if value_size < 8 or reserved != 0:
        raise ManifestParseError("invalid binary XML typed attribute value")

    if value_type == TYPE_REFERENCE:
        # Preserve the resource ID without pretending it is the resolved version name.
        return {"resource_id": value_data}
    if value_type == TYPE_STRING:
        return _string_at(strings, value_data)
    if value_type == TYPE_INT_DEC or value_type == TYPE_INT_HEX:
        return value_data
    if value_type == 0x12:
        return bool(value_data)
    return None


def _normalize_manifest_attributes(attributes: dict[str, Any]) -> dict[str, Any]:
    package_name = attributes.get("package")
    if not isinstance(package_name, str) or not package_name.strip():
        raise ManifestParseError("manifest package attribute is missing or empty")

    version_code = attributes.get("versionCode")
    version_code_major = attributes.get("versionCodeMajor")
    try:
        if isinstance(version_code, str):
            version_code = int(version_code, 0 if version_code.lower().startswith("0x") else 10)
        if isinstance(version_code_major, str):
            version_code_major = int(
                version_code_major,
                0 if version_code_major.lower().startswith("0x") else 10,
            )
        if version_code is not None:
            version_code = int(version_code)
        if version_code_major is not None:
            version_code_major = int(version_code_major)
    except (TypeError, ValueError) as error:
        raise ManifestParseError("manifest versionCode is not an integer") from error

    if version_code is not None and not 0 <= version_code <= 0xFFFFFFFF:
        raise ManifestParseError("manifest versionCode is outside the unsigned 32-bit range")
    if version_code_major is not None and not 0 <= version_code_major <= 0xFFFFFFFF:
        raise ManifestParseError("manifest versionCodeMajor is outside the unsigned 32-bit range")

    if version_code is not None and version_code_major is not None:
        combined_version_code = (version_code_major << 32) | version_code
    else:
        combined_version_code = version_code

    version_name = attributes.get("versionName")
    version_name_resource = (
        version_name.get("resource_id") if isinstance(version_name, dict) else None
    )
    split_name = attributes.get("split")
    return {
        "package_name": package_name.strip(),
        "version_name": version_name if isinstance(version_name, str) else None,
        "version_name_status": (
            "unresolved_resource" if version_name_resource is not None
            else "resolved" if isinstance(version_name, str)
            else "not_set"
        ),
        "version_name_resource_id": version_name_resource,
        "version_code": combined_version_code,
        "split_name": split_name if isinstance(split_name, str) else None,
    }


def _parse_text_manifest(data: bytes) -> dict[str, Any]:
    try:
        root = ET.fromstring(data)
    except ET.ParseError as error:
        raise ManifestParseError(f"invalid text AndroidManifest.xml: {error}") from error
    if root.tag.rsplit("}", 1)[-1] != "manifest":
        raise ManifestParseError("AndroidManifest.xml root element is not <manifest>")

    attributes: dict[str, Any] = {"package": root.attrib.get("package")}
    for name in ("versionCode", "versionCodeMajor", "versionName"):
        attributes[name] = root.attrib.get(ANDROID_NS + name)
    attributes["split"] = root.attrib.get("split")
    return _normalize_manifest_attributes(attributes)


def _parse_binary_manifest(data: bytes) -> dict[str, Any]:
    """Read package/version attributes from Android's binary XML format."""
    if len(data) < 8:
        raise ManifestParseError("binary AndroidManifest.xml is truncated")
    document_type = _read_uint(data, 0, 2)
    document_header_size = _read_uint(data, 2, 2)
    document_size = _read_uint(data, 4, 4)
    if document_type != RES_XML_TYPE or document_header_size < 8:
        raise ManifestParseError("AndroidManifest.xml is not an Android binary XML document")
    if document_size < document_header_size or document_size > len(data):
        raise ManifestParseError("binary XML document size is invalid")

    strings: list[str] = []
    manifest_attributes: dict[str, Any] | None = None
    offset = document_header_size
    while offset < document_size:
        if offset + 8 > document_size:
            raise ManifestParseError("truncated binary XML chunk header")

        chunk_type = _read_uint(data, offset, 2)
        chunk_header_size = _read_uint(data, offset + 2, 2)
        chunk_size = _read_uint(data, offset + 4, 4)
        if chunk_header_size < 8 or chunk_size < chunk_header_size:
            raise ManifestParseError("invalid binary XML chunk size")
        chunk_end = offset + chunk_size
        if chunk_end > document_size:
            raise ManifestParseError("binary XML chunk exceeds document size")

        if chunk_type == RES_STRING_POOL_TYPE:
            strings = _parse_string_pool(data, offset, chunk_size)
        elif chunk_type == RES_XML_START_ELEMENT_TYPE:
            if chunk_header_size < 16 or chunk_size < 36:
                raise ManifestParseError("start-element chunk is too small")
            element_name = _string_at(strings, _read_uint(data, offset + 20, 4))
            if element_name == "manifest":
                if manifest_attributes is not None:
                    raise ManifestParseError("multiple <manifest> elements found")
                attribute_start = _read_uint(data, offset + 24, 2)
                attribute_size = _read_uint(data, offset + 26, 2)
                attribute_count = _read_uint(data, offset + 28, 2)
                if attribute_size < 20 or attribute_count > 4096:
                    raise ManifestParseError("invalid manifest attribute table")
                attributes_offset = offset + 16 + attribute_start
                attributes_end = attributes_offset + attribute_size * attribute_count
                if attributes_offset < offset + chunk_header_size or attributes_end > chunk_end:
                    raise ManifestParseError("manifest attributes exceed their chunk")

                values: dict[str, Any] = {}
                for index in range(attribute_count):
                    attr_offset = attributes_offset + index * attribute_size
                    namespace_index = _read_uint(data, attr_offset, 4)
                    name_index = _read_uint(data, attr_offset + 4, 4)
                    raw_index = _read_uint(data, attr_offset + 8, 4)
                    namespace = _string_at(strings, namespace_index)
                    name = _string_at(strings, name_index)
                    if name is None:
                        continue

                    # Package/split are unqualified; version attributes must use Android's namespace.
                    expected_namespace = (
                        None if name in ("package", "split")
                        else "http://schemas.android.com/apk/res/android"
                    )
                    if name not in ("package", "split", "versionCode", "versionCodeMajor", "versionName"):
                        continue
                    if (
                        namespace != expected_namespace
                        and not (
                            name in ("versionCode", "versionCodeMajor", "versionName")
                            and namespace is None
                        )
                    ):
                        continue

                    raw_value = _string_at(strings, raw_index)
                    typed_value = _typed_attribute_value(data, attr_offset, strings)
                    # Typed resource references take precedence over a raw textual reference.
                    values[name] = (
                        typed_value if isinstance(typed_value, dict)
                        else raw_value if raw_value is not None
                        else typed_value
                    )
                manifest_attributes = values

        offset = chunk_end

    if manifest_attributes is None:
        raise ManifestParseError("binary AndroidManifest.xml has no <manifest> element")
    return _normalize_manifest_attributes(manifest_attributes)


def parse_android_manifest(data: bytes) -> dict[str, Any]:
    """Parse a binary APK manifest or a text XML fixture into stable identity fields."""
    stripped = data.lstrip()
    if stripped.startswith(b"<"):
        return _parse_text_manifest(data)
    return _parse_binary_manifest(data)


def inspect_elf(data: bytes, abi: str) -> dict[str, Any]:
    """Return ELF metadata and report ABI mismatches without loading the binary."""
    result: dict[str, Any] = {
        "elf_valid": False,
        "elf_class": None,
        "elf_class_name": None,
        "endianness": None,
        "machine": None,
        "machine_name": None,
        "abi_compatible": False,
        "issues": [],
    }

    if len(data) < 16 or data[:4] != b"\x7fELF":
        result["issues"].append("not a valid ELF identification or it is truncated")
        return result

    elf_class = data[4]
    encoding = data[5]
    if elf_class not in (1, 2):
        result["issues"].append(f"unsupported ELF class value: {elf_class}")
        return result
    if encoding not in (1, 2):
        result["issues"].append(f"unsupported ELF data encoding: {encoding}")
        return result

    minimum_header_size = 52 if elf_class == 1 else 64
    if len(data) < minimum_header_size:
        result["issues"].append(
            f"truncated ELF header: expected at least {minimum_header_size} bytes"
        )
        return result
    if data[6] != 1:
        result["issues"].append(f"unsupported ELF identification version: {data[6]}")
        return result

    byte_order = "little" if encoding == 1 else "big"
    elf_version = int.from_bytes(data[20:24], byteorder=byte_order)
    if elf_version != 1:
        result["issues"].append(f"unsupported ELF header version: {elf_version}")
        return result
    machine = int.from_bytes(data[18:20], byteorder=byte_order)
    expected = ABI_LAYOUTS.get(abi)

    result.update({
        "elf_valid": True,
        "elf_class": elf_class,
        "elf_class_name": "ELF32" if elf_class == 1 else "ELF64",
        "endianness": byte_order,
        "machine": machine,
        "machine_name": ELF_MACHINE_NAMES.get(machine, f"unknown ({machine})"),
    })

    if expected is None:
        result["issues"].append(f"unsupported Android ABI directory: {abi}")
    else:
        compatible = (
            elf_class == expected["elf_class"]
            and machine == expected["machine"]
            and byte_order == "little"
        )
        result["abi_compatible"] = compatible
        if not compatible:
            result["issues"].append(
                f"ELF does not match {abi}: expected {expected['machine_name']} "
                f"ELF{32 if expected['elf_class'] == 1 else 64} little-endian"
            )

    return result


def find_packaged_libraries(apk_path: Path) -> list[dict[str, Any]]:
    """Read supported .so entries from an APK; no files are extracted to disk."""
    records: list[dict[str, Any]] = []
    with zipfile.ZipFile(apk_path, "r") as archive:
        for info in archive.infolist():
            if info.is_dir():
                continue
            parts = PurePosixPath(info.filename).parts
            if len(parts) < 3 or parts[-3] != "lib":
                continue

            abi = parts[-2]
            library_name = parts[-1]
            if library_name not in LIBRARY_NAMES:
                continue

            digest = hashlib.sha256()
            header = b""
            file_size = 0
            # Stream large native libraries so the auditor has bounded memory use.
            with archive.open(info, "r") as native_library:
                while chunk := native_library.read(1024 * 1024):
                    if not header:
                        header = chunk[:64]
                    digest.update(chunk)
                    file_size += len(chunk)

            elf = inspect_elf(header, abi)
            records.append({
                "apk": str(apk_path),
                "archive_path": info.filename,
                "abi": abi,
                "library": library_name,
                "file_size": file_size,
                "sha256": digest.hexdigest(),
                **elf,
            })

    return records


def read_apk_manifest(apk_path: Path) -> dict[str, Any]:
    """Read AndroidManifest.xml from an APK without extracting the file."""
    with zipfile.ZipFile(apk_path, "r") as archive:
        try:
            info = archive.getinfo("AndroidManifest.xml")
        except KeyError as error:
            raise ManifestParseError("AndroidManifest.xml is missing") from error
        if info.file_size > MAX_MANIFEST_SIZE:
            raise ManifestParseError(
                f"AndroidManifest.xml exceeds the {MAX_MANIFEST_SIZE}-byte size limit"
            )
        # Read at most one byte beyond the limit to defend against inconsistent ZIP metadata.
        with archive.open(info, "r") as manifest_file:
            data = manifest_file.read(MAX_MANIFEST_SIZE + 1)
        if len(data) > MAX_MANIFEST_SIZE:
            raise ManifestParseError(
                f"AndroidManifest.xml exceeds the {MAX_MANIFEST_SIZE}-byte size limit"
            )
    return parse_android_manifest(data)


def audit_apks(apk_paths: list[Path]) -> dict[str, Any]:
    """Combine manifest identity and native fingerprints across base/split APKs."""
    records: list[dict[str, Any]] = []
    manifests: list[dict[str, Any]] = []
    input_errors: list[str] = []

    for apk_path in apk_paths:
        if not apk_path.is_file():
            input_errors.append(f"input file does not exist or is not a file: {apk_path}")
            continue
        try:
            manifest = read_apk_manifest(apk_path)
            manifests.append({"apk": str(apk_path), **manifest})
        except (OSError, zipfile.BadZipFile, RuntimeError, ManifestParseError) as error:
            input_errors.append(f"could not read manifest from {apk_path}: {error}")
        try:
            records.extend(find_packaged_libraries(apk_path))
        except (OSError, zipfile.BadZipFile, RuntimeError) as error:
            input_errors.append(f"could not read native libraries from {apk_path}: {error}")

    if len(manifests) != len(apk_paths):
        input_errors.append("every supplied APK must contain a valid AndroidManifest.xml")

    identity_errors: list[str] = []
    identity: dict[str, Any] | None = None
    if manifests:
        identity = {
            "package_name": manifests[0]["package_name"],
            "version_name": manifests[0]["version_name"],
            "version_code": manifests[0]["version_code"],
        }
        for manifest in manifests[1:]:
            for field in ("package_name", "version_name", "version_code"):
                actual = manifest[field]
                expected = identity[field]
                if expected is None and actual is not None:
                    identity[field] = actual
                elif actual is not None and expected is not None and actual != expected:
                    identity_errors.append(
                        f"APK manifest {field} mismatch: expected {expected!r}, "
                        f"found {actual!r} in {manifest['apk']}"
                    )

    conflicts: list[str] = []
    hashes_by_key: dict[tuple[str, str], set[str]] = {}
    for record in records:
        key = (record["abi"], record["library"])
        hashes_by_key.setdefault(key, set()).add(record["sha256"])
    for (abi, library), hashes in sorted(hashes_by_key.items()):
        if len(hashes) > 1:
            conflicts.append(
                f"conflicting {library} binaries found for {abi}: "
                + ", ".join(sorted(hashes))
            )

    game_libraries = [record for record in records if record["library"] == "libGTASA.so"]
    if not game_libraries:
        input_errors.append("no libGTASA.so was found under lib/<abi>/ in the supplied APK set")

    record_issues = [
        f"{record['apk']}!/{record['archive_path']}: {issue}"
        for record in records
        for issue in record["issues"]
    ]
    issues = input_errors + identity_errors + conflicts + record_issues

    return {
        "schema_version": 3,
        "ok": not issues,
        "inputs": [str(path) for path in apk_paths],
        "manifest_identity": identity,
        "apk_manifests": manifests,
        "libraries": records,
        "issues": issues,
        "notes": [
            "Manifest package/version fields are read from the supplied APK set; split APK identity is cross-checked.",
            "APK manifest identity is not a signature or publisher verification. Validate signing certificates separately.",
            "SHA-256 values identify the packaged bytes; they do not establish game-version compatibility.",
            "An ABI match checks ELF class, machine type, and little-endian encoding only.",
            "No APK or native library is extracted, executed, or modified.",
            "Review the exact application ID, client version, ABI, game-library hash, and binary layouts before allowlisting.",
        ],
    }


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(
        description="Audit Android APK manifests and libGTASA.so/libsamp.so fingerprints."
    )
    parser.add_argument(
        "apks",
        nargs="+",
        type=Path,
        help="APK or split-APK files that together make up one client installation",
    )
    args = parser.parse_args(argv)

    report = audit_apks(args.apks)
    print(json.dumps(report, indent=2, sort_keys=True))
    return 0 if report["ok"] else 1


if __name__ == "__main__":
    sys.exit(main())
