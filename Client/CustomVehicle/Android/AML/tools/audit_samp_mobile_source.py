#!/usr/bin/env python3
"""Static source audit for pinned SAMP-Mobile Android client candidates."""

from __future__ import annotations

import argparse
import re
import sys
from pathlib import Path
from typing import Iterable


class AuditError(RuntimeError):
    """Raised when a required source invariant is missing or has drifted."""


def _matching_brace(source: str, opening: int) -> int:
    """Find a C++ block's closing brace while skipping comments and literals."""
    depth = 0
    state = "code"
    index = opening

    while index < len(source):
        char = source[index]
        following = source[index + 1] if index + 1 < len(source) else ""

        if state == "line_comment":
            if char == "\n":
                state = "code"
            index += 1
            continue
        if state == "block_comment":
            if char == "*" and following == "/":
                state = "code"
                index += 2
            else:
                index += 1
            continue
        if state in ("string", "character"):
            terminator = '"' if state == "string" else "'"
            if char == "\\":
                index += 2
            elif char == terminator:
                state = "code"
                index += 1
            else:
                index += 1
            continue

        if char == "/" and following == "/":
            state = "line_comment"
            index += 2
        elif char == "/" and following == "*":
            state = "block_comment"
            index += 2
        elif char == '"':
            state = "string"
            index += 1
        elif char == "'":
            state = "character"
            index += 1
        elif char == "{":
            depth += 1
            index += 1
        elif char == "}":
            depth -= 1
            if depth == 0:
                return index
            index += 1
        else:
            index += 1

    raise AuditError("unterminated C++ block while extracting function")


def extract_function(source: str, signature: str, label: str) -> str:
    """Extract a function body identified by a stable signature regex."""
    match = re.search(signature, source)
    if match is None:
        raise AuditError(f"missing function: {label}")
    opening = source.find("{", match.end())
    if opening < 0:
        raise AuditError(f"missing function body: {label}")
    closing = _matching_brace(source, opening)
    return source[opening + 1 : closing]


def _read(root: Path, relative_path: str) -> str:
    try:
        return (root / relative_path).read_text(encoding="utf-8")
    except OSError as error:
        raise AuditError(f"cannot read {relative_path}: {error}") from error


def _require_in_order(text: str, tokens: Iterable[str], label: str) -> None:
    cursor = -1
    for token in tokens:
        position = text.find(token, cursor + 1)
        if position < 0:
            raise AuditError(f"{label}: missing or out-of-order token {token!r}")
        cursor = position


def _mask_cpp_comments_and_literals(source: str) -> str:
    """Mask comments and string/character literals while preserving line numbers."""
    output = list(source)
    state = "code"
    index = 0

    while index < len(source):
        char = source[index]
        following = source[index + 1] if index + 1 < len(source) else ""

        if state == "line_comment":
            if char == "\n":
                state = "code"
            else:
                output[index] = " "
            index += 1
            continue

        if state == "block_comment":
            if char == "*" and following == "/":
                output[index] = " "
                output[index + 1] = " "
                state = "code"
                index += 2
            else:
                if char != "\n":
                    output[index] = " "
                index += 1
            continue

        if state in ("string", "character"):
            terminator = '"' if state == "string" else "'"
            if char == "\\":
                output[index] = " "
                if index + 1 < len(source):
                    if source[index + 1] != "\n":
                        output[index + 1] = " "
                    index += 2
                else:
                    index += 1
            elif char == terminator:
                output[index] = " "
                state = "code"
                index += 1
            else:
                if char != "\n":
                    output[index] = " "
                index += 1
            continue

        if char == "/" and following == "/":
            output[index] = " "
            output[index + 1] = " "
            state = "line_comment"
            index += 2
        elif char == "/" and following == "*":
            output[index] = " "
            output[index + 1] = " "
            state = "block_comment"
            index += 2
        elif char == '"':
            output[index] = " "
            state = "string"
            index += 1
        elif char == "'":
            output[index] = " "
            state = "character"
            index += 1
        else:
            index += 1

    return "".join(output)


def _find_cpp_call_sites(
    source_root: Path,
    pattern: str,
) -> list[tuple[str, int]]:
    """Find source-level C++ call sites, excluding comments and literals."""
    cpp_root = source_root / "app/src/main/cpp"
    if not cpp_root.is_dir():
        raise AuditError(f"missing C++ source directory: {cpp_root}")

    matches: list[tuple[str, int]] = []
    for path in sorted(cpp_root.rglob("*.cpp")):
        try:
            # Source files may contain legacy non-UTF-8 comments; call-site tokens are ASCII.
            original = path.read_text(encoding="utf-8", errors="replace")
        except OSError as error:
            raise AuditError(f"cannot read C++ source {path}: {error}") from error

        code = _mask_cpp_comments_and_literals(original)
        for match in re.finditer(pattern, code):
            line_number = code.count("\n", 0, match.start()) + 1
            matches.append((path.relative_to(source_root).as_posix(), line_number))
    return matches


def _format_call_sites(sites: list[tuple[str, int]]) -> str:
    return ", ".join(f"{path}:{line}" for path, line in sites) if sites else "none"


def audit_source_tree(source_root: Path, profile: str) -> list[str]:
    """Verify source facts used by the Android ABI v3 integration plan."""
    rakpeer = _read(
        source_root,
        "app/src/main/cpp/samp/vendor/raknet/RakPeer.cpp",
    )
    netgame = _read(source_root, "app/src/main/cpp/samp/net/netgame.cpp")
    vehiclepool = _read(source_root, "app/src/main/cpp/samp/net/vehiclepool.h")
    samprpc = _read(
        source_root,
        "app/src/main/cpp/samp/vendor/raknet/SAMP/SAMPRPC.cpp",
    )

    receive_body = extract_function(
        rakpeer,
        r"\bPacket\s*\*\s*RakPeer::Receive\s*\(\s*void\s*\)",
        "RakPeer::Receive",
    )
    if "ReceiveIgnoreRPC()" not in receive_body or "HandleRPCPacket(" not in receive_body:
        raise AuditError("RakPeer::Receive: expected ReceiveIgnoreRPC -> HandleRPCPacket path")

    rpc_body = extract_function(
        rakpeer,
        r"\bbool\s+RakPeer::HandleRPCPacket\s*\(",
        "RakPeer::HandleRPCPacket",
    )
    compact_rpc = re.sub(r"\s+", "", rpc_body)
    callback = "node->staticFunctionPointer(&rpcParms);"
    callback_positions = [
        match.start() for match in re.finditer(re.escape(callback), compact_rpc)
    ]
    if len(callback_positions) < 2:
        raise AuditError(
            "RakPeer::HandleRPCPacket: expected both zero-data and payload stock callbacks"
        )
    if re.search(
        r"if\s*\(\s*rpcParms\.numberOfBitsOfData\s*==\s*0\s*\)",
        rpc_body,
    ) is None:
        raise AuditError(
            "RakPeer::HandleRPCPacket: zero-payload RPC callback branch has changed"
        )
    input_assignment = compact_rpc.find("rpcParms.input=userData;")
    if input_assignment < 0 or input_assignment >= callback_positions[-1]:
        raise AuditError(
            "RakPeer::HandleRPCPacket: payload must be assigned before the stock callback"
        )
    if "rpcParms.numberOfBitsOfData" not in compact_rpc:
        raise AuditError("RakPeer::HandleRPCPacket: RPC bit count is no longer populated")

    if re.search(r"\bRPC_WorldVehicleAdd\s*=\s*164\s*;", samprpc) is None:
        raise AuditError("SAMPRPC.cpp: RPC_WorldVehicleAdd is not declared as 164")

    vehicle_match = re.search(
        r"typedef\s+struct\s+_NEW_VEHICLE\s*\{(?P<body>.*?)\}\s*NEW_VEHICLE\s*;",
        vehiclepool,
        flags=re.DOTALL,
    )
    if vehicle_match is None:
        raise AuditError("vehiclepool.h: packed NEW_VEHICLE declaration is missing")
    before_struct = vehiclepool[: vehicle_match.start()]
    last_pack_push = before_struct.rfind("#pragma pack(push")
    last_pack_pop = before_struct.rfind("#pragma pack(pop)")
    if last_pack_push < last_pack_pop:
        raise AuditError("vehiclepool.h: NEW_VEHICLE is not inside a packed region")
    active_pack_directive = before_struct[last_pack_push:].splitlines()[0].strip()
    if active_pack_directive != "#pragma pack(push, 1)":
        raise AuditError(
            "vehiclepool.h: NEW_VEHICLE must use #pragma pack(push, 1), "
            f"found {active_pack_directive!r}"
        )

    struct_body = vehicle_match.group("body")
    field_matches = re.findall(
        r"^\s*([A-Za-z_]\w*)\s+([A-Za-z_]\w*)"
        r"(?:\s*\[\s*(\d+)\s*\])?\s*;",
        struct_body,
        flags=re.MULTILINE,
    )
    expected_declarations = [
        ("VEHICLEID", "VehicleID", ""),
        ("int", "iVehicleType", ""),
        ("CVector", "vecPos", ""),
        ("float", "fRotation", ""),
        ("uint8_t", "byteInteriorColor1", ""),
        ("uint8_t", "byteInreriorColor2", ""),
        ("float", "fHealth", ""),
        ("uint8_t", "byteInterior", ""),
        ("uint32_t", "dwDoorDamageStatus", ""),
        ("uint32_t", "dwPanelDamageStatus", ""),
        ("uint8_t", "byteLightDamageStatus", ""),
        ("uint8_t", "byteTireDamageStatus", ""),
        ("uint8_t", "byteAddSiren", ""),
        ("uint8_t", "byteModSlots", "14"),
        ("uint8_t", "bytePaintJob", ""),
        ("int", "iBodyColor1", ""),
        ("int", "iBodyColor2", ""),
    ]
    if field_matches != expected_declarations:
        raise AuditError(
            "vehiclepool.h: NEW_VEHICLE declarations changed: "
            f"expected {expected_declarations}, found {field_matches}"
        )

    # These exact types have fixed widths in the audited Android NDK ABIs.
    field_widths = {
        "VEHICLEID": 2,
        "int": 4,
        "CVector": 12,
        "float": 4,
        "uint8_t": 1,
        "uint32_t": 4,
    }
    computed_size = sum(
        field_widths[field_type] * (int(array_size) if array_size else 1)
        for field_type, _name, array_size in field_matches
    )
    if computed_size != 63:
        raise AuditError(
            f"vehiclepool.h: NEW_VEHICLE must be 63 bytes, computed {computed_size}"
        )

    destructor = extract_function(
        netgame,
        r"\bCNetGame\s*::~\s*CNetGame\s*\(",
        "CNetGame::~CNetGame",
    )
    _require_in_order(
        destructor,
        (
            "m_pRakClient->Disconnect(0)",
            "UnregisterRPCs(m_pRakClient)",
            "UnregisterScriptRPCs(m_pRakClient)",
            "RakNetworkFactory::DestroyRakClientInterface(m_pRakClient)",
            "UninitializePools()",
        ),
        "CNetGame::~CNetGame",
    )

    process_body = extract_function(
        netgame,
        r"\bvoid\s+CNetGame::Process\s*\(\s*\)",
        "CNetGame::Process",
    )
    if "UpdateNetwork()" not in process_body:
        raise AuditError("CNetGame::Process: UpdateNetwork call site is missing")

    update_body = extract_function(
        netgame,
        r"\bvoid\s+CNetGame::UpdateNetwork\s*\(\s*\)",
        "CNetGame::UpdateNetwork",
    )
    if "m_pRakClient->Receive()" not in update_body:
        raise AuditError("CNetGame::UpdateNetwork: RakClient Receive call site is missing")

    # Trace the explicit C++ call graph instead of inferring it from method names.
    game_cpp = _read(source_root, "app/src/main/cpp/samp/game/game.cpp")
    game_process_body = extract_function(
        game_cpp,
        r"\bvoid\s+CGame::Process\s*\(\s*\)",
        "CGame::Process",
    )
    main_loop_definitions = _find_cpp_call_sites(
        source_root,
        r"\bMainLoop\s*\(\s*\)\s*\{",
    )
    main_loop_calls = _find_cpp_call_sites(
        source_root,
        r"\bMainLoop\s*\(\s*\)\s*;",
    )
    network_process_calls = _find_cpp_call_sites(
        source_root,
        r"\bpNetGame\s*->\s*Process\s*\(\s*\)\s*;",
    )

    if not main_loop_definitions:
        raise AuditError("C++ source tree: MainLoop definition was not found")
    if not network_process_calls:
        raise AuditError("C++ source tree: no explicit pNetGame->Process() call was found")

    process_calls_main_loop = re.search(
        r"\bMainLoop\s*\(\s*\)\s*;",
        _mask_cpp_comments_and_literals(game_process_body),
    ) is not None
    if process_calls_main_loop and not any(
        path.endswith("app/src/main/cpp/samp/game/game.cpp")
        for path, _line in main_loop_calls
    ):
        raise AuditError(
            "CGame::Process contains MainLoop() but call-site scan did not locate it"
        )

    call_graph_status = (
        f"{profile}: MainLoop definitions: {_format_call_sites(main_loop_definitions)}; "
        f"explicit callers: {_format_call_sites(main_loop_calls)}; "
        f"pNetGame->Process sites: {_format_call_sites(network_process_calls)}"
    )
    if not main_loop_calls:
        call_graph_status += (
            "; PENDING: no explicit C++ MainLoop() caller; verify the real frame "
            "entry at runtime before enabling game-thread callbacks"
        )
    if not process_calls_main_loop:
        call_graph_status += (
            "; CGame::Process does not directly call MainLoop() in this revision"
        )

    return [
        f"{profile}: RakPeer::Receive -> HandleRPCPacket path confirmed",
        f"{profile}: pre-stock-handler payload seam confirmed",
        f"{profile}: zero-payload RPC callback branch confirmed (required by RPC 227)",
        f"{profile}: RPC_WorldVehicleAdd = 164 confirmed",
        f"{profile}: packed NEW_VEHICLE field order confirmed",
        f"{profile}: CNetGame network and teardown order confirmed",
        call_graph_status,
        (
            f"{profile}: source-only audit; APK fingerprints, runtime thread "
            "identity, and native model behavior remain unverified"
        ),
    ]


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--source-root", required=True, type=Path)
    parser.add_argument("--profile", required=True)
    args = parser.parse_args()
    try:
        results = audit_source_tree(args.source_root, args.profile)
    except AuditError as error:
        print(f"FAIL: {error}", file=sys.stderr)
        return 1
    for result in results:
        prefix = "PENDING" if "PENDING:" in result else "PASS"
        print(f"{prefix}: {result}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
