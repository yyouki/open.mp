#!/usr/bin/env python3
"""Audit native Android libraries packaged in APK files without extracting them."""

from __future__ import annotations

import argparse
import hashlib
import json
import sys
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


def audit_apks(apk_paths: list[Path]) -> dict[str, Any]:
    """Combine APK/split-APK evidence and detect conflicting copies per ABI."""
    records: list[dict[str, Any]] = []
    input_errors: list[str] = []

    for apk_path in apk_paths:
        if not apk_path.is_file():
            input_errors.append(f"input file does not exist or is not a file: {apk_path}")
            continue
        try:
            records.extend(find_packaged_libraries(apk_path))
        except (OSError, zipfile.BadZipFile, RuntimeError) as error:
            input_errors.append(f"could not read {apk_path}: {error}")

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
    issues = input_errors + conflicts + record_issues

    return {
        "schema_version": 1,
        "ok": not issues,
        "inputs": [str(path) for path in apk_paths],
        "libraries": records,
        "issues": issues,
        "notes": [
            "SHA-256 values identify the packaged bytes; they do not establish game-version compatibility.",
            "An ABI match checks ELF class, machine type, and little-endian encoding only.",
            "No APK or native library is extracted, executed, or modified.",
            "Review each exact application ID, client version, ABI, and game-library hash before allowlisting it.",
        ],
    }


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(
        description="Audit libGTASA.so and libsamp.so fingerprints in APK/split-APK files."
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
