#!/usr/bin/env python3
"""Audit the SAMP-Mobile RakNet RPC prerequisites against open.mp's wire IDs.

This is a source compatibility check. It intentionally reports the missing
client registration of extension RPCs as PENDING rather than claiming that
SAMP-Mobile already supports the extension.
"""

from __future__ import annotations

import argparse
import re
import sys
from pathlib import Path


EXPECTED_RPC_TYPES = {
    "VehicleModelRequest": 220,
    "ClientSupportsCustomVehicleModels": 221,
    "ServerSupportsCustomVehicleModels": 222,
    "RequestVehicleDFF": 223,
    "RequestVehicleTXD": 224,
    "VehicleModelUrl": 225,
    "FinishVehicleDownload": 226,
    "VehicleDownloadCompleted": 227,
}
CUSTOM_RPC_IDS = set(EXPECTED_RPC_TYPES.values())
STANDARD_ARTWORK_RPC_IDS = {179, 181, 182, 183, 184, 185}

if CUSTOM_RPC_IDS & STANDARD_ARTWORK_RPC_IDS:
    raise RuntimeError("custom vehicle RPC IDs must not overlap native SA-MP/0.3.DL artwork IDs")


class AuditError(RuntimeError):
    """Raised when a required protocol invariant has drifted."""


def read_text(root: Path, relative_path: str) -> str:
    try:
        return (root / relative_path).read_text(encoding="utf-8")
    except OSError as error:
        raise AuditError(f"cannot read {relative_path}: {error}") from error


def extract_function(source: str, signature: str, label: str) -> str:
    match = re.search(signature, source)
    if match is None:
        raise AuditError(f"missing function: {label}")
    opening = source.find("{", match.end())
    if opening < 0:
        raise AuditError(f"missing function body: {label}")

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
                return source[opening + 1 : index]
            index += 1
        else:
            index += 1

    raise AuditError(f"unterminated function body: {label}")


def _require(text: str, token: str, label: str) -> None:
    if token not in text:
        raise AuditError(f"{label}: missing {token!r}")


def audit_interoperability(samp_mobile_root: Path, openmp_root: Path, profile: str) -> list[str]:
    """Compare the exact server RPC IDs with the client RakNet registration path."""
    custommodels = read_text(openmp_root, "Shared/NetCode/custommodels.hpp")
    samprpc = read_text(
        samp_mobile_root,
        "app/src/main/cpp/samp/vendor/raknet/SAMP/SAMPRPC.cpp",
    )
    rpc_map = read_text(
        samp_mobile_root,
        "app/src/main/cpp/samp/vendor/raknet/RPCMap.cpp",
    )
    rakpeer = read_text(
        samp_mobile_root,
        "app/src/main/cpp/samp/vendor/raknet/RakPeer.cpp",
    )
    netgame = read_text(samp_mobile_root, "app/src/main/cpp/samp/net/netgame.cpp")
    netrpc = read_text(samp_mobile_root, "app/src/main/cpp/samp/net/netrpc.cpp")
    client_interface = read_text(
        samp_mobile_root,
        "app/src/main/cpp/samp/vendor/raknet/RakClientInterface.h",
    )

    # Verify the server's authoritative NetworkPacketBase IDs.
    declared_ids: dict[str, int] = {}
    for name in EXPECTED_RPC_TYPES:
        match = re.search(
            rf"\bstruct\s+{re.escape(name)}\s*:\s*"
            rf"NetworkPacketBase\s*<\s*(\d+)\s*,\s*NetworkPacketType::RPC\b",
            custommodels,
        )
        if match is None:
            raise AuditError(f"open.mp custommodels.hpp: missing RPC packet {name}")
        declared_ids[name] = int(match.group(1))
        expected = EXPECTED_RPC_TYPES[name]
        if declared_ids[name] != expected:
            raise AuditError(
                f"open.mp custommodels.hpp: {name} must use RPC {expected}, "
                f"found {declared_ids[name]}"
            )

    if set(declared_ids.values()) != CUSTOM_RPC_IDS:
        raise AuditError("open.mp custommodels.hpp: custom RPC IDs are not exactly 220-227")

    # The extension range must not collide with a standard SAMP-Mobile RPC declaration.
    standard_declarations = {
        int(value)
        for value in re.findall(r"^\s*int\s+\w+\s*=\s*(\d+)\s*;", samprpc, re.MULTILINE)
    }
    collisions = sorted(standard_declarations & CUSTOM_RPC_IDS)
    if collisions:
        raise AuditError(
            f"SAMP-Mobile SAMPRPC.cpp: custom RPC IDs collide with standard declarations: {collisions}"
        )

    # Confirm that incoming numeric RPC IDs resolve through the local function map.
    handle_rpc = extract_function(
        rakpeer,
        r"\bbool\s+RakPeer::HandleRPCPacket\s*\(",
        "RakPeer::HandleRPCPacket",
    )
    _require(handle_rpc, "incomingBitStream.Read((char*)&uniqueIdentifier, 1)", "HandleRPCPacket")
    _require(handle_rpc, "rpcMap.GetIndexFromFunctionName(uniqueIdentifier)", "HandleRPCPacket")
    _require(handle_rpc, "node->staticFunctionPointer( &rpcParms )", "HandleRPCPacket")

    local_rpc_lookup = extract_function(
        rpc_map,
        r"\bRPCIndex\s+RPCMap::GetIndexFromFunctionName\s*\(",
        "RPCMap::GetIndexFromFunctionName",
    )
    _require(
        local_rpc_lookup,
        "(int *)rpcSet[index]->uniqueIdentifier == uniqueIdentifier",
        "RPCMap::GetIndexFromFunctionName",
    )
    local_rpc_registration = extract_function(
        rpc_map,
        r"\bvoid\s+RPCMap::AddIdentifierWithFunction\s*\(",
        "RPCMap::AddIdentifierWithFunction",
    )
    _require(
        local_rpc_registration,
        "node->uniqueIdentifier = *uniqueIdentifier",
        "RPCMap::AddIdentifierWithFunction",
    )

    # The live outbound path writes the numeric RPC ID directly as one byte.
    # Do not audit the old HandleBufferedRPC mapping implementation: it is commented out.
    send_rpc = extract_function(
        rakpeer,
        r"\bbool\s+RakPeer::RPC\s*\(\s*int\s*\*\s*uniqueID\s*,\s*const\s+char\s*\*data",
        "RakPeer::RPC",
    )
    compact_send_rpc = re.sub(r"\s+", "", send_rpc)
    _require(compact_send_rpc, "if(*uniqueID>256)", "RakPeer::RPC")
    _require(
        compact_send_rpc,
        "outgoingBitStream.Write((BYTE)(*uniqueID));",
        "RakPeer::RPC numeric ID serialization",
    )
    _require(
        compact_send_rpc,
        "outgoingBitStream.WriteCompressed(bitLength);",
        "RakPeer::RPC payload bit count",
    )
    _require(
        compact_send_rpc,
        "outgoingBitStream.WriteBits((constunsignedchar*)data,bitLength,false);",
        "RakPeer::RPC payload serialization",
    )
    _require(
        compact_send_rpc,
        "Send(&outgoingBitStream,priority,reliability,orderingChannel,remoteSystemList[sendList[sendListIndex]].playerId,false);",
        "RakPeer::RPC transport send",
    )

    # Preserve RakClientInterface's RPC serializer rather than sending raw data with Send().
    if re.search(
        r"virtual\s+bool\s+RPC\s*\(\s*int\s*\*\s*uniqueID\s*,\s*RakNet::BitStream\s*\*",
        client_interface,
    ) is None:
        raise AuditError(
            "RakClientInterface.h: BitStream RPC overload is missing"
        )

    # The existing stock vehicle RPC remains part of normal client registration.
    register_body = extract_function(
        netrpc,
        r"\bvoid\s+RegisterRPCs\s*\(\s*RakClientInterface\s*\*pRakClient\s*\)",
        "RegisterRPCs",
    )
    unregister_body = extract_function(
        netrpc,
        r"\bvoid\s+UnregisterRPCs\s*\(\s*RakClientInterface\s*\*pRakClient\s*\)",
        "UnregisterRPCs",
    )
    _require(
        register_body,
        "RegisterAsRemoteProcedureCall(&RPC_WorldVehicleAdd, WorldVehicleAdd)",
        "RegisterRPCs",
    )
    _require(unregister_body, "UnregisterAsRemoteProcedureCall(&RPC_WorldVehicleAdd)", "UnregisterRPCs")

    constructor = extract_function(
        netgame,
        r"\bCNetGame::CNetGame\s*\(",
        "CNetGame constructor",
    )
    destructor = extract_function(
        netgame,
        r"\bCNetGame\s*::~\s*CNetGame\s*\(",
        "CNetGame destructor",
    )
    _require(constructor, "RegisterRPCs(m_pRakClient)", "CNetGame constructor")
    _require_in_order = (
        "m_pRakClient->Disconnect(0)",
        "UnregisterRPCs(m_pRakClient)",
        "UnregisterScriptRPCs(m_pRakClient)",
        "RakNetworkFactory::DestroyRakClientInterface(m_pRakClient)",
        "UninitializePools()",
    )
    cursor = -1
    for token in _require_in_order:
        pos = destructor.find(token, cursor + 1)
        if pos < 0:
            raise AuditError(f"CNetGame destructor: expected ordered operation {token!r}")
        cursor = pos

    # All-or-none registration prevents half-working extension RPC negotiation.
    client_declarations = {
        int(value): name
        for name, value in re.findall(
            r"^\s*int\s+([A-Za-z_]\w*)\s*=\s*(22[0-7])\s*;",
            samprpc,
            re.MULTILINE,
        )
    }
    present_ids = set(client_declarations)
    if present_ids and present_ids != CUSTOM_RPC_IDS:
        missing = sorted(CUSTOM_RPC_IDS - present_ids)
        raise AuditError(
            f"{profile}: partial client registration of extension RPCs; missing IDs {missing}"
        )

    if present_ids:
        for rpc_id, name in client_declarations.items():
            _require(
                register_body,
                f"RegisterAsRemoteProcedureCall(&{name},",
                f"RegisterRPCs for RPC {rpc_id}",
            )
            _require(
                unregister_body,
                f"UnregisterAsRemoteProcedureCall(&{name})",
                f"UnregisterRPCs for RPC {rpc_id}",
            )
        extension_state = (
            f"{profile}: client declares, registers, and unregisters all RPCs 220-227"
        )
    else:
        extension_state = (
            f"{profile}: PENDING — SAMP-Mobile has no registered handlers for RPCs 220-227; "
            "RakPeer will reject these IDs before the ABI v3 pre-handler hook"
        )

    return [
        f"{profile}: open.mp server RPC IDs 220-227 match the extension contract",
        f"{profile}: no collision with standard SAMP-Mobile RPC declarations",
        f"{profile}: incoming RPC dispatch uses the local RPC map before stock callbacks",
        f"{profile}: outbound RPCs serialize direct one-byte numeric IDs",
        f"{profile}: outbound RPC dispatch does not depend on ID_RPC_MAPPING",
        f"{profile}: RakClientInterface exposes the typed BitStream RPC send path",
        f"{profile}: stock RPC 164 registration and teardown remain present",
        extension_state,
        (
            f"{profile}: source-only audit; it does not prove installed APK identity, "
            "runtime acceptance, or native model rendering"
        ),
    ]

def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--samp-mobile-root", required=True, type=Path)
    parser.add_argument("--openmp-root", required=True, type=Path)
    parser.add_argument("--profile", required=True)
    args = parser.parse_args()

    try:
        results = audit_interoperability(args.samp_mobile_root, args.openmp_root, args.profile)
    except AuditError as error:
        print(f"FAIL: {error}", file=sys.stderr)
        return 1

    for result in results:
        prefix = "PENDING" if "PENDING" in result else "PASS"
        print(f"{prefix}: {result}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
