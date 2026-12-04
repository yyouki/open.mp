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


def extract_block(source: str, opening: int, label: str) -> str:
    """Extract a brace-delimited block, excluding its outer braces."""
    if opening < 0 or opening >= len(source) or source[opening] != "{":
        raise AuditError(f"missing opening brace: {label}")
    closing = _matching_brace(source, opening)
    return source[opening + 1 : closing]


def extract_function(source: str, signature: str, label: str) -> str:
    """Extract a function body identified by a stable signature regex."""
    match = re.search(signature, source)
    if match is None:
        raise AuditError(f"missing function: {label}")
    opening = source.find("{", match.end())
    return extract_block(source, opening, label)


def extract_class(source: str, signature: str, label: str) -> str:
    """Extract a class body identified by a stable class-signature regex."""
    match = re.search(signature, source)
    if match is None:
        raise AuditError(f"missing class: {label}")
    opening = source.find("{", match.end())
    return extract_block(source, opening, label)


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


def _strip_cpp_comments(source: str) -> str:
    """Remove C++ comments while preserving string and character literals."""
    return re.sub(r"/\*.*?\*/|//[^\n]*", "", source, flags=re.DOTALL)


def _has_direct_call(body: str, function_name: str) -> bool:
    """Check for a direct zero-argument call while ignoring C++ comments."""
    code_only = _strip_cpp_comments(body)
    pattern = rf"\b{re.escape(function_name)}\s*\(\s*\)\s*;"
    return re.search(pattern, code_only) is not None


def _strip_cpp_comments_and_literals(source: str) -> str:
    """Remove C++ comments and literals while preserving source line numbers."""
    token_pattern = re.compile(
        r"""//[^\n]*|/\*.*?\*/|"(?:\\.|[^"\\])*"|'(?:\\.|[^'\\])*'""",
        flags=re.DOTALL,
    )
    return token_pattern.sub(
        lambda match: "\n" * match.group(0).count("\n"),
        source,
    )


def _find_start_game_calls(source_root: Path) -> list[str]:
    """Find direct StartGame() call expressions in non-vendored SAMP C++."""
    source_dir = source_root / "app/src/main/cpp/samp"
    if not source_dir.is_dir():
        raise AuditError(f"missing SAMP source directory: {source_dir}")

    call_pattern = re.compile(r"\bStartGame\s*\(\s*\)\s*;")
    call_sites: list[str] = []
    for path in sorted(source_dir.rglob("*.cpp")):
        if "vendor" in path.parts:
            continue
        relative_path = path.relative_to(source_root).as_posix()
        # Source files may contain legacy non-UTF-8 comments; preserve ASCII identifiers.
        source = path.read_text(encoding="utf-8", errors="replace")
        source = _strip_cpp_comments_and_literals(source)
        for match in call_pattern.finditer(source):
            line_number = source.count("\n", 0, match.start()) + 1
            call_sites.append(f"{relative_path}:{line_number}")
    return call_sites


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
    main_cpp = _read(source_root, "app/src/main/cpp/samp/main.cpp")
    game_cpp = _read(source_root, "app/src/main/cpp/samp/game/game.cpp")
    game_hooks = _read(source_root, "app/src/main/cpp/samp/game/hooks.cpp")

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

    main_loop_body = extract_function(
        main_cpp,
        r"\bvoid\s+MainLoop\s*\(\s*\)",
        "MainLoop",
    )
    if "pNetGame->Process()" not in main_loop_body:
        raise AuditError("MainLoop: CNetGame::Process call site is missing")

    jni_onload = extract_function(
        main_cpp,
        r"\bjint\s+JNI_OnLoad\s*\(",
        "JNI_OnLoad",
    )
    if "InstallSpecialHooks();" not in jni_onload:
        raise AuditError("JNI_OnLoad: InstallSpecialHooks call site is missing")

    install_special_hooks = extract_function(
        game_hooks,
        r"\bvoid\s+InstallSpecialHooks\s*\(\s*\)",
        "InstallSpecialHooks",
    )
    if "InjectHooks();" not in install_special_hooks:
        raise AuditError(
            "InstallSpecialHooks: InjectHooks call site is missing"
        )

    inject_hooks = extract_function(
        game_hooks,
        r"\bvoid\s+InjectHooks\s*\(\s*\)",
        "InjectHooks",
    )
    if "CGame::InjectHooks();" not in inject_hooks:
        raise AuditError("InjectHooks: CGame::InjectHooks call site is missing")

    normalized_profile = profile.strip().upper()
    if normalized_profile == "GTA-2.10":
        game_process = extract_function(
            game_cpp,
            r"\bvoid\s+CGame::Process\s*\(\s*\)",
            "CGame::Process",
        )
        if "MainLoop();" not in game_process:
            raise AuditError("CGame::Process: MainLoop call site is missing")

        inject_game_hooks = extract_function(
            game_cpp,
            r"\bvoid\s+CGame::InjectHooks\s*\(\s*\)",
            "CGame::InjectHooks",
        )
        compact_inject = re.sub(r"\s+", "", _strip_cpp_comments(inject_game_hooks))
        if (
            'CHook::Redirect("_ZN5CGame7ProcessEv",&CGame::Process);'
            not in compact_inject
        ):
            raise AuditError(
                "CGame::InjectHooks: engine Process redirect is missing"
            )
        frame_loop_result = (
            f"{profile}: JNI_OnLoad -> InstallSpecialHooks -> InjectHooks -> "
            "CGame::InjectHooks -> MainLoop source path confirmed"
        )
    elif normalized_profile == "GTA-2.11":
        render_hook = extract_function(
            game_hooks,
            r"\bvoid\s+Render2dStuff_hook\s*\(\s*\)",
            "Render2dStuff_hook",
        )
        _require_in_order(
            render_hook,
            ("Render2dStuff();", "MainLoop();"),
            "Render2dStuff_hook",
        )

        hook_installer = extract_function(
            game_hooks,
            r"\bvoid\s+InstallHooks\s*\(\s*\)",
            "InstallHooks",
        )
        compact_installer = re.sub(r"\s+", "", _strip_cpp_comments(hook_installer))
        if (
            'CHook::InlineHook("_Z13Render2dStuffv",&Render2dStuff_hook,&Render2dStuff);'
            not in compact_installer
        ):
            raise AuditError(
                "InstallHooks: Render2dStuff hook registration is missing"
            )

        game_process = extract_function(
            game_cpp,
            r"\bvoid\s+CGame::Process\s*\(\s*\)",
            "CGame::Process",
        )
        start_game_body = extract_function(
            game_cpp,
            r"\bvoid\s+CGame::StartGame\s*\(\s*\)",
            "CGame::StartGame",
        )
        if not _has_direct_call(start_game_body, "InstallHooks"):
            raise AuditError(
                "CGame::StartGame: InstallHooks call site is missing"
            )
        start_game_calls = _find_start_game_calls(source_root)

        inject_game_hooks = extract_function(
            game_cpp,
            r"\bvoid\s+CGame::InjectHooks\s*\(\s*\)",
            "CGame::InjectHooks",
        )
        compact_inject = re.sub(r"\s+", "", _strip_cpp_comments(inject_game_hooks))
        if (
            'CHook::Redirect("_ZN5CGame7ProcessEv",&CGame::Process);'
            not in compact_inject
        ):
            raise AuditError(
                "CGame::InjectHooks: engine Process redirect is missing"
            )

        # Main menu update is hooked during JNI startup. Its callback enters SAMP,
        # which starts CGame and installs the existing Render2d frame hook.
        compact_special = re.sub(r"\s+", "", _strip_cpp_comments(install_special_hooks))
        if (
            'CHook::InlineHook("_ZN14MainMenuScreen6UpdateEf",&MainMenuScreen__Update_hook,&MainMenuScreen__Update);'
            not in compact_special
        ):
            raise AuditError(
                "InstallSpecialHooks: MainMenuScreen::Update hook registration is missing"
            )

        _require_in_order(
            jni_onload,
            ("InstallSpecialHooks();", "pGame = new CGame();"),
            "JNI_OnLoad",
        )

        main_menu_update = extract_function(
            game_hooks,
            r"\bunsigned\s+int\s+MainMenuScreen__Update_hook\s*\(",
            "MainMenuScreen__Update_hook",
        )
        _require_in_order(
            main_menu_update,
            ("MainMenuScreen__Update(thiz, a2);", "MainMenu_OnStartSAMP();"),
            "MainMenuScreen__Update_hook",
        )

        main_menu_start = extract_function(
            game_hooks,
            r"\bvoid\s+MainMenu_OnStartSAMP\s*\(\s*\)",
            "MainMenu_OnStartSAMP",
        )
        _require_in_order(
            main_menu_start,
            ("if(g_bPlaySAMP) return;", "pGame->StartGame();", "g_bPlaySAMP = true;"),
            "MainMenu_OnStartSAMP",
        )
        if not any(site.startswith("app/src/main/cpp/samp/game/hooks.cpp:") for site in start_game_calls):
            raise AuditError(
                "MainMenu_OnStartSAMP: direct pGame->StartGame() callsite was not found"
            )

        game_thread = _read(
            source_root,
            "app/src/main/java/com/rockstargames/oswrapper/GameThread.java",
        )
        executor_thread = extract_class(
            game_thread,
            r"\bprivate\s+static\s+final\s+class\s+ExecutorThread\s+extends\s+Thread",
            "GameThread.ExecutorThread",
        )
        guarded_run = extract_function(
            executor_thread,
            r"\bprivate\s+final\s+void\s+guardedRun\s*\(\s*\)",
            "GameThread.ExecutorThread.guardedRun",
        )
        frame_loop = re.search(
            r"\bwhile\s*\(\s*!this\.exitRequested\.get\(\s*\)\s*\)\s*\{",
            guarded_run,
        )
        if frame_loop is None:
            raise AuditError(
                "GameThread.ExecutorThread.guardedRun: exit-controlled frame loop is missing"
            )
        loop_opening = guarded_run.find("{", frame_loop.start(), frame_loop.end())
        frame_loop_body = extract_block(
            guarded_run,
            loop_opening,
            "GameThread.ExecutorThread frame loop",
        )
        if "GameNative.implOnDrawFrame(f);" not in frame_loop_body:
            raise AuditError(
                "GameThread.ExecutorThread: native frame call must stay inside "
                "the exit-controlled loop"
            )

        thread_run = extract_function(
            executor_thread,
            r"\bpublic\s+void\s+run\s*\(\s*\)",
            "GameThread.ExecutorThread.run",
        )
        if "guardedRun();" not in thread_run:
            raise AuditError(
                "GameThread.ExecutorThread.run: guardedRun call is missing"
            )

        # The pinned JNI startup calls InstallSpecialHooks, but this function
        # currently calls InjectHooks only; InstallHooks is not wired there.
        install_wired = any(
            _has_direct_call(body, "InstallHooks")
            for body in (jni_onload, install_special_hooks, inject_hooks)
        )
        if "MainLoop();" in game_process:
            frame_loop_result = (
                f"{profile}: CGame::Process -> MainLoop path is present; "
                "runtime thread identity remains unverified"
            )
        elif install_wired:
            frame_loop_result = (
                f"{profile}: Render2dStuff hook is wired from the audited JNI "
                "startup path; runtime thread identity remains unverified"
            )
        else:
            frame_loop_result = (
                f"{profile}: JNI_OnLoad -> InstallSpecialHooks -> "
                "MainMenuScreen::Update hook -> MainMenu_OnStartSAMP -> "
                "CGame::StartGame -> InstallHooks -> Render2dStuff_hook -> "
                "MainLoop -> CNetGame::Process source path confirmed; "
                "runtime callback ordering and thread identity remain unverified"
            )
    else:
        raise AuditError(
            f"unsupported profile {profile!r}; expected GTA-2.10 or GTA-2.11"
        )

    return [
        f"{profile}: RakPeer::Receive -> HandleRPCPacket path confirmed",
        f"{profile}: pre-stock-handler payload seam confirmed",
        f"{profile}: zero-payload RPC callback branch confirmed (required by RPC 227)",
        f"{profile}: MainLoop -> CNetGame::Process function body confirmed",
        f"{profile}: JNI_OnLoad -> InstallSpecialHooks -> InjectHooks startup chain confirmed",
        frame_loop_result,
        f"{profile}: RPC_WorldVehicleAdd = 164 confirmed",
        f"{profile}: packed NEW_VEHICLE field order confirmed",
        f"{profile}: CNetGame network and teardown order confirmed",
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
        severity = "WARN" if "NOT confirmed" in result else "PASS"
        print(f"{severity}: {result}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
