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
""",
            "app/src/main/cpp/samp/game/game.cpp": r"""
void CGame::Process()
{
    MainLoop();
}
void CGame::InjectHooks()
{
    CHook::Redirect("_ZN5CGame7ProcessEv", &CGame::Process);
}
""",
            "app/src/main/cpp/samp/game/hooks.cpp": r"""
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
class ExecutorThread extends Thread
{
    private final void guardedRun()
    {
        while (running)
        {
            GameNative.implOnDrawFrame(f);
        }
    }
    public void run()
    {
        guardedRun();
    }
}
""",
        }
        for relative, content in files.items():
            path = root / relative
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_text(content, encoding="utf-8")

    def test_pinned_source_contract_passes(self) -> None:
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            self._write_fixture(root)
            self.assertEqual(len(audit_source_tree(root, "GTA-2.11")), 9)

    def test_gta_210_process_redirect_contract_passes(self) -> None:
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            self._write_fixture(root)
            self.assertEqual(len(audit_source_tree(root, "GTA-2.10")), 9)

    def test_gta_210_missing_process_redirect_fails_closed(self) -> None:
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            self._write_fixture(root)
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
