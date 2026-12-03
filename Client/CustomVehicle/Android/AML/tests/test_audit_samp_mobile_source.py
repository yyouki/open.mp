import sys
import tempfile
import unittest
from pathlib import Path

# Import the audit tool from its sibling tools directory.
sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))

from audit_samp_mobile_source import AuditError, audit_source_tree, extract_function


class SampMobileSourceAuditTests(unittest.TestCase):
    def _write_fixture(self, root: Path) -> None:
        files = {
            "app/src/main/cpp/samp/vendor/raknet/RakPeer.cpp": r"""
Packet* RakPeer::Receive( void )
{
    Packet* packet = ReceiveIgnoreRPC();
    if (packet) HandleRPCPacket((char*)packet->data, packet->length, packet->playerId);
    return packet;
}
bool RakPeer::HandleRPCPacket(const char *data, int length, PlayerID playerId)
{
    if (rpcParms.numberOfBitsOfData == 0) {
        node->staticFunctionPointer(&rpcParms);
    } else {
        rpcParms.input = userData;
        node->staticFunctionPointer(&rpcParms);
    }
    return true;
}
""",
            "app/src/main/cpp/samp/net/netgame.cpp": r"""
CNetGame::~CNetGame()
{
    m_pRakClient->Disconnect(0);
    UnregisterRPCs(m_pRakClient);
    UnregisterScriptRPCs(m_pRakClient);
    RakNetworkFactory::DestroyRakClientInterface(m_pRakClient);
    UninitializePools();
}
void CNetGame::Process()
{
    UpdateNetwork();
}
void CNetGame::UpdateNetwork()
{
    while (m_pRakClient->Receive()) {}
}
""",
            "app/src/main/cpp/samp/net/vehiclepool.h": r"""
#pragma pack(push, 1)
typedef struct _NEW_VEHICLE
{
    VEHICLEID VehicleID;
    int iVehicleType;
    CVector vecPos;
    float fRotation;
    uint8_t byteInteriorColor1;
    uint8_t byteInreriorColor2;
    float fHealth;
    uint8_t byteInterior;
    uint32_t dwDoorDamageStatus;
    uint32_t dwPanelDamageStatus;
    uint8_t byteLightDamageStatus;
    uint8_t byteTireDamageStatus;
    uint8_t byteAddSiren;
    uint8_t byteModSlots[14];
    uint8_t bytePaintJob;
    int iBodyColor1;
    int iBodyColor2;
} NEW_VEHICLE;
#pragma pack(pop)
""",
            "app/src/main/cpp/samp/vendor/raknet/SAMP/SAMPRPC.cpp": (
                "int RPC_WorldVehicleAdd = 164;\n"
            ),
            "app/src/main/cpp/samp/main.cpp": r"""
void MainLoop()
{
    if (pNetGame) pNetGame->Process();
}
jint JNI_OnLoad(JavaVM* vm, void* reserved)
{
    InstallSpecialHooks();
    pGame = new CGame();
    return JNI_VERSION_1_6;
}
""",
            "app/src/main/cpp/samp/game/game.cpp": r"""
void CGame::Process()
{
    ProcessMainThreadTasks();
}
void CGame::StartGame()
{
    InstallHooks();
}
void CGame::InjectHooks()
{
    CHook::Redirect("_ZN5CGame7ProcessEv", &CGame::Process);
}
""",
            "app/src/main/cpp/samp/game/hooks.cpp": r"""
void InjectHooks()
{
    CGame::InjectHooks();
}
bool g_bPlaySAMP = false;
void MainMenu_OnStartSAMP()
{
    if(g_bPlaySAMP) return;
    pGame->StartGame();
    g_bPlaySAMP = true;
}
unsigned int (*MainMenuScreen__Update)(uintptr_t thiz, float a2);
unsigned int MainMenuScreen__Update_hook(uintptr_t thiz, float a2)
{
    unsigned int ret = MainMenuScreen__Update(thiz, a2);
    MainMenu_OnStartSAMP();
    return ret;
}
void InstallSpecialHooks()
{
    InjectHooks();
    CHook::InlineHook("_ZN14MainMenuScreen6UpdateEf", &MainMenuScreen__Update_hook, &MainMenuScreen__Update);
}
void Render2dStuff_hook()
{
    Render2dStuff();
    MainLoop();
}
void InstallHooks()
{
    CHook::InlineHook("_Z13Render2dStuffv", &Render2dStuff_hook, &Render2dStuff);
}
""",
            "app/src/main/java/com/rockstargames/oswrapper/GameThread.java": r"""
class Distractor
{
    private final void guardedRun()
    {
        GameNative.implOnDrawFrame(f);
    }
    public void run()
    {
        guardedRun();
    }
}
class GameThread
{
    private static final class ExecutorThread extends Thread
    {
        private AtomicBoolean exitRequested;
        private final void guardedRun()
        {
            while (!this.exitRequested.get())
            {
                processEvents();
                GameNative.implOnDrawFrame(f);
            }
        }
        public void run()
        {
            guardedRun();
        }
    }
}
""",
        }
        for relative, content in files.items():
            path = root / relative
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_text(content, encoding="utf-8")

    def _enable_cgame_process_mainloop(self, root: Path) -> None:
        path = root / "app/src/main/cpp/samp/game/game.cpp"
        source = path.read_text(encoding="utf-8")
        source = source.replace(
            "void CGame::Process()\n{\n    ProcessMainThreadTasks();",
            "void CGame::Process()\n{\n    MainLoop();\n    ProcessMainThreadTasks();",
        )
        path.write_text(source, encoding="utf-8")

    def test_pinned_source_contract_passes(self) -> None:
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            self._write_fixture(root)
            self.assertEqual(len(audit_source_tree(root, "GTA-2.11")), 10)
            results = audit_source_tree(root, "GTA-2.11")
            self.assertTrue(any(
                "MainMenuScreen::Update hook" in item
                and "CGame::StartGame -> InstallHooks" in item
                and "MainLoop -> CNetGame::Process source path confirmed" in item
                for item in results
            ))

    def test_gta_210_process_redirect_contract_passes(self) -> None:
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            self._write_fixture(root)
            self._enable_cgame_process_mainloop(root)
            self.assertEqual(len(audit_source_tree(root, "GTA-2.10")), 10)

    def test_gta_211_main_menu_startup_path_connects_render_hook(self) -> None:
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            self._write_fixture(root)
            results = audit_source_tree(root, "GTA-2.11")
            self.assertTrue(any(
                "JNI_OnLoad -> InstallSpecialHooks" in item
                and "MainMenu_OnStartSAMP" in item
                and "Render2dStuff_hook -> MainLoop" in item
                for item in results
            ))

    def test_gta_211_comment_only_hook_call_is_not_startup_wiring(self) -> None:
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            self._write_fixture(root)
            path = root / "app/src/main/cpp/samp/game/hooks.cpp"
            source = path.read_text(encoding="utf-8").replace(
                'CHook::InlineHook("_ZN14MainMenuScreen6UpdateEf", &MainMenuScreen__Update_hook, &MainMenuScreen__Update);',
                '// CHook::InlineHook("_ZN14MainMenuScreen6UpdateEf", &MainMenuScreen__Update_hook, &MainMenuScreen__Update);',
            ).replace(
                "void InstallSpecialHooks()\n{\n    InjectHooks();",
                "void InstallSpecialHooks()\n{\n    InjectHooks();\n    // InstallHooks();",
            )
            path.write_text(source, encoding="utf-8")
            with self.assertRaises(AuditError):
                audit_source_tree(root, "GTA-2.11")

    def test_gta_211_recognizes_hook_wired_from_startup(self) -> None:
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            self._write_fixture(root)
            path = root / "app/src/main/cpp/samp/game/hooks.cpp"
            path.write_text(path.read_text(encoding="utf-8").replace(
                "void InstallSpecialHooks()\n{\n    InjectHooks();",
                "void InstallSpecialHooks()\n{\n    InjectHooks();\n    InstallHooks();",
            ), encoding="utf-8")
            results = audit_source_tree(root, "GTA-2.11")
            self.assertTrue(any(
                "Render2dStuff hook is wired from the audited JNI startup path" in item
                for item in results
            ))

    def test_gta_211_alternate_cgame_process_route_is_recognized(self) -> None:
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            self._write_fixture(root)
            self._enable_cgame_process_mainloop(root)
            results = audit_source_tree(root, "GTA-2.11")
            self.assertTrue(any(
                "CGame::Process -> MainLoop path is present" in item
                for item in results
            ))

    def test_start_game_scanner_tolerates_legacy_source_encoding(self) -> None:
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            source_dir = root / "app/src/main/cpp/samp/game"
            source_dir.mkdir(parents=True, exist_ok=True)
            source = source_dir / "legacy.cpp"
            source.write_bytes(
                b"// legacy comment: \xff\n"
                b"void StartClient() { pGame->StartGame(); }\n"
            )
            from audit_samp_mobile_source import _find_start_game_calls

            self.assertEqual(
                _find_start_game_calls(root),
                ["app/src/main/cpp/samp/game/legacy.cpp:2"],
            )

    def test_main_menu_update_hook_registration_is_required(self) -> None:
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            self._write_fixture(root)
            path = root / "app/src/main/cpp/samp/game/hooks.cpp"
            path.write_text(
                path.read_text(encoding="utf-8").replace(
                    'CHook::InlineHook("_ZN14MainMenuScreen6UpdateEf", &MainMenuScreen__Update_hook, &MainMenuScreen__Update);',
                    "// menu hook registration removed",
                ),
                encoding="utf-8",
            )
            with self.assertRaises(AuditError):
                audit_source_tree(root, "GTA-2.11")

    def test_main_menu_update_hook_must_start_samp(self) -> None:
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            self._write_fixture(root)
            path = root / "app/src/main/cpp/samp/game/hooks.cpp"
            path.write_text(
                path.read_text(encoding="utf-8").replace(
                    "MainMenu_OnStartSAMP();",
                    "SkipSampStart();",
                ),
                encoding="utf-8",
            )
            with self.assertRaises(AuditError):
                audit_source_tree(root, "GTA-2.11")

    def test_jni_allocates_game_after_menu_hook_setup(self) -> None:
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            self._write_fixture(root)
            path = root / "app/src/main/cpp/samp/main.cpp"
            path.write_text(
                path.read_text(encoding="utf-8").replace(
                    "    InstallSpecialHooks();\n    pGame = new CGame();",
                    "    pGame = new CGame();\n    InstallSpecialHooks();",
                ),
                encoding="utf-8",
            )
            with self.assertRaises(AuditError):
                audit_source_tree(root, "GTA-2.11")

    def test_main_menu_start_game_callsite_is_required(self) -> None:
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            self._write_fixture(root)
            path = root / "app/src/main/cpp/samp/game/hooks.cpp"
            path.write_text(
                path.read_text(encoding="utf-8").replace(
                    "pGame->StartGame();",
                    "// pGame->StartGame();",
                ),
                encoding="utf-8",
            )
            with self.assertRaises(AuditError):
                audit_source_tree(root, "GTA-2.11")

    def test_direct_start_game_callsite_scanner_reports_extra_site(self) -> None:
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            self._write_fixture(root)
            path = root / "app/src/main/cpp/samp/game/startup.cpp"
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_text(
                "void StartClient() { pGame->StartGame(); }\n",
                encoding="utf-8",
            )
            from audit_samp_mobile_source import _find_start_game_calls

            self.assertIn(
                "app/src/main/cpp/samp/game/startup.cpp:1",
                _find_start_game_calls(root),
            )

    def test_commented_or_string_start_game_call_is_ignored(self) -> None:
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            self._write_fixture(root)
            path = root / "app/src/main/cpp/samp/game/startup.cpp"
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_text(
                '// pGame->StartGame();\n'
                'const char* text = "pGame->StartGame();";\n'
                'void StartClient() { /* pGame->StartGame(); */ }\n',
                encoding="utf-8",
            )
            from audit_samp_mobile_source import _find_start_game_calls

            sites = _find_start_game_calls(root)
            self.assertFalse(any("startup.cpp:" in item for item in sites))
            self.assertTrue(any("game/hooks.cpp:" in item for item in sites))

    def test_start_game_must_register_render_hook_installer(self) -> None:
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            self._write_fixture(root)
            path = root / "app/src/main/cpp/samp/game/game.cpp"
            source = path.read_text(encoding="utf-8")
            source = source.replace(
                "void CGame::StartGame()\n{\n    InstallHooks();",
                "void CGame::StartGame()\n{\n    ApplyGlobalPatches();",
            )
            path.write_text(source, encoding="utf-8")
            with self.assertRaises(AuditError):
                audit_source_tree(root, "GTA-2.11")

    def test_gta_211_frame_call_must_remain_inside_outer_loop(self) -> None:
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            self._write_fixture(root)
            path = root / "app/src/main/java/com/rockstargames/oswrapper/GameThread.java"
            source = path.read_text(encoding="utf-8")
            source = source.replace(
                "                GameNative.implOnDrawFrame(f);\n            }",
                "            }\n            GameNative.implOnDrawFrame(f);",
            )
            path.write_text(source, encoding="utf-8")
            with self.assertRaises(AuditError):
                audit_source_tree(root, "GTA-2.11")

    def test_gta_211_distractor_class_cannot_supply_executor_callback(self) -> None:
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            self._write_fixture(root)
            path = root / "app/src/main/java/com/rockstargames/oswrapper/GameThread.java"
            source = path.read_text(encoding="utf-8")
            executor_start = source.index("private static final class ExecutorThread")
            before_executor = source[:executor_start]
            executor = source[executor_start:]
            executor = executor.replace("GameNative.implOnDrawFrame(f);", "nativeFrameRemoved();")
            path.write_text(before_executor + executor, encoding="utf-8")
            with self.assertRaises(AuditError):
                audit_source_tree(root, "GTA-2.11")

    def test_gta_210_missing_process_redirect_fails_closed(self) -> None:
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            self._write_fixture(root)
            self._enable_cgame_process_mainloop(root)
            path = root / "app/src/main/cpp/samp/game/game.cpp"
            path.write_text(path.read_text(encoding="utf-8").replace(
                'CHook::Redirect("_ZN5CGame7ProcessEv", &CGame::Process);',
                "CHook::Redirect(unknown, unknown);",
            ), encoding="utf-8")
            with self.assertRaises(AuditError):
                audit_source_tree(root, "GTA-2.10")

    def test_gta_211_missing_render_loop_fails_closed(self) -> None:
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            self._write_fixture(root)
            path = root / "app/src/main/cpp/samp/game/hooks.cpp"
            path.write_text(path.read_text(encoding="utf-8").replace(
                "    MainLoop();", "    // MainLoop removed", 1
            ), encoding="utf-8")
            with self.assertRaises(AuditError):
                audit_source_tree(root, "GTA-2.11")

    def test_gta_211_missing_frame_runner_fails_closed(self) -> None:
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            self._write_fixture(root)
            path = root / "app/src/main/java/com/rockstargames/oswrapper/GameThread.java"
            path.write_text(path.read_text(encoding="utf-8").replace(
                "GameNative.implOnDrawFrame(f);", "nativeFrameRemoved();"
            ), encoding="utf-8")
            with self.assertRaises(AuditError):
                audit_source_tree(root, "GTA-2.11")

    def test_changed_vehicle_rpc_id_fails_closed(self) -> None:
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            self._write_fixture(root)
            path = root / "app/src/main/cpp/samp/vendor/raknet/SAMP/SAMPRPC.cpp"
            path.write_text("int RPC_WorldVehicleAdd = 165;\n", encoding="utf-8")
            with self.assertRaises(AuditError):
                audit_source_tree(root, "GTA-2.11")

    def test_missing_packed_vehicle_layout_fails_closed(self) -> None:
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            self._write_fixture(root)
            path = root / "app/src/main/cpp/samp/net/vehiclepool.h"
            path.write_text(path.read_text(encoding="utf-8").replace(
                "#pragma pack(push, 1)", "#pragma pack(push, 4)"
            ), encoding="utf-8")
            with self.assertRaises(AuditError):
                audit_source_tree(root, "GTA-2.11")

    def test_missing_zero_payload_rpc_branch_fails_closed(self) -> None:
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            self._write_fixture(root)
            path = root / "app/src/main/cpp/samp/vendor/raknet/RakPeer.cpp"
            path.write_text(path.read_text(encoding="utf-8").replace(
                "rpcParms.numberOfBitsOfData == 0",
                "rpcParms.numberOfBitsOfData != 0",
            ), encoding="utf-8")
            with self.assertRaises(AuditError):
                audit_source_tree(root, "GTA-2.11")

    def test_function_extractor_ignores_braces_in_comments_and_strings(self) -> None:
        source = 'void sample() { const char* s = "}"; /* } */ if (true) { } }'
        body = extract_function(source, r"void\s+sample\s*\(\s*\)", "sample")
        self.assertIn('const char* s = "}";', body)


if __name__ == "__main__":
    unittest.main()
