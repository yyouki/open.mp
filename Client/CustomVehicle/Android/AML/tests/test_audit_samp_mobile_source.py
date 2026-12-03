import sys
import tempfile
import unittest
from pathlib import Path

# Import the audit tool from its sibling tools directory.
sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))

from audit_samp_mobile_source import (\n    AuditError,\n    _find_cpp_call_sites,\n    _mask_cpp_comments_and_literals,\n    audit_source_tree,\n    extract_function,\n)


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
void runFrame()
{
    MainLoop();
}
// MainLoop(); pNetGame->Process();
const char* decoy = "MainLoop(); pNetGame->Process();";
""",
            "app/src/main/cpp/samp/game/game.cpp": r"""
void CGame::Process()
{
    MainLoop();
    ProcessMainThreadTasks();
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
            self.assertEqual(len(audit_source_tree(root, "fixture")), 8)

    def test_changed_vehicle_rpc_id_fails_closed(self) -> None:
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            self._write_fixture(root)
            path = root / "app/src/main/cpp/samp/vendor/raknet/SAMP/SAMPRPC.cpp"
            path.write_text("int RPC_WorldVehicleAdd = 165;\n", encoding="utf-8")
            with self.assertRaises(AuditError):
                audit_source_tree(root, "fixture")

    def test_missing_packed_vehicle_layout_fails_closed(self) -> None:
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            self._write_fixture(root)
            path = root / "app/src/main/cpp/samp/net/vehiclepool.h"
            path.write_text(path.read_text(encoding="utf-8").replace(
                "#pragma pack(push, 1)", "#pragma pack(push, 4)"
            ), encoding="utf-8")
            with self.assertRaises(AuditError):
                audit_source_tree(root, "fixture")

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
                audit_source_tree(root, "fixture")

    def test_function_extractor_ignores_braces_in_comments_and_strings(self) -> None:
        source = 'void sample() { const char* s = "}"; /* } */ if (true) { } }'
        body = extract_function(source, r"void\s+sample\s*\(\s*\)", "sample")
        self.assertIn('const char* s = "}";', body)


    def test_call_site_scan_ignores_comments_and_literals(self) -> None:
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            self._write_fixture(root)
            main_loop_calls = _find_cpp_call_sites(
                root, r"\bMainLoop\s*\(\s*\)\s*;"
            )
            network_calls = _find_cpp_call_sites(
                root, r"\bpNetGame\s*->\s*Process\s*\(\s*\)\s*;"
            )
            self.assertEqual(len(main_loop_calls), 1)
            self.assertEqual(main_loop_calls[0][0], "app/src/main/cpp/samp/game/game.cpp")
            self.assertEqual(len(network_calls), 1)
            self.assertEqual(network_calls[0][0], "app/src/main/cpp/samp/main.cpp")

    def test_no_explicit_mainloop_caller_is_reported_as_pending(self) -> None:
        with tempfile.TemporaryDirectory() as temporary:
            root = Path(temporary)
            self._write_fixture(root)
            path = root / "app/src/main/cpp/samp/game/game.cpp"
            path.write_text(
                "void CGame::Process() { ProcessMainThreadTasks(); }\n",
                encoding="utf-8",
            )
            results = audit_source_tree(root, "fixture")
            self.assertIn("PENDING:", results[-2])

    def test_comment_and_literal_mask_preserves_newlines(self) -> None:
        source = 'MainLoop(); // MainLoop();\nconst char* text = "MainLoop();";'
        masked = _mask_cpp_comments_and_literals(source)
        self.assertIn("MainLoop();", masked)
        self.assertEqual(masked.count("\n"), source.count("\n"))
        self.assertEqual(masked.count("MainLoop();"), 1)


if __name__ == "__main__":
    unittest.main()
