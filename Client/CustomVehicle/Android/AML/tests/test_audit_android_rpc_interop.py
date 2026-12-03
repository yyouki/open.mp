import sys
import tempfile
import unittest
from pathlib import Path

# Import the audit tool from its sibling tools directory.
sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))

from audit_android_rpc_interop import AuditError, audit_interoperability


class AndroidRpcInteropAuditTests(unittest.TestCase):
    def _write_sources(self, root: Path) -> tuple[Path, Path]:
        samp = root / "samp-mobile"
        openmp = root / "openmp"

        files = {
            samp / "app/src/main/cpp/samp/vendor/raknet/SAMP/SAMPRPC.cpp": """
int RPC_WorldVehicleAdd = 164;
""",
            samp / "app/src/main/cpp/samp/vendor/raknet/RPCMap.cpp": """
RPCIndex RPCMap::GetIndexFromFunctionName(int *uniqueIdentifier)
{
    for (unsigned index = 0; index < rpcSet.Size(); ++index)
        if (rpcSet[index] && (int *)rpcSet[index]->uniqueIdentifier == uniqueIdentifier)
            return (RPCIndex)index;
    return UNDEFINED_RPC_INDEX;
}
void RPCMap::AddIdentifierWithFunction(int *uniqueIdentifier, void *functionPointer, bool isPointerToMember)
{
    node->uniqueIdentifier = *uniqueIdentifier;
}
void RPCMap::AddIdentifierAtIndex(RPCIndex insertionIndex)
{
    node->uniqueIdentifier = insertionIndex;
    rpcSet.Replace(node, 0, insertionIndex);
}
""",
            samp / "app/src/main/cpp/samp/vendor/raknet/RakPeer.cpp": """
bool RakPeer::HandleRPCPacket(const char *data, int length, PlayerID playerId)
{
    incomingBitStream.Read((char*)&uniqueIdentifier, 1);
    rpcIndex = rpcMap.GetIndexFromFunctionName(uniqueIdentifier);
    node->staticFunctionPointer( &rpcParms );
    return true;
}
bool RakPeer::RPC(int* uniqueID, const char *data, unsigned int bitLength, PacketPriority priority, PacketReliability reliability, char orderingChannel, PlayerID playerId, bool broadcast, bool shiftTimestamp, NetworkID networkID, RakNet::BitStream *replyFromTarget)
{
    if (*uniqueID > 256) return false;
    outgoingBitStream.Write((unsigned char) ID_RPC);
    outgoingBitStream.Write((BYTE)(*uniqueID));
    outgoingBitStream.WriteCompressed(bitLength);
    outgoingBitStream.WriteBits((const unsigned char *) data, bitLength, false);
    Send(&outgoingBitStream, priority, reliability, orderingChannel, remoteSystemList[sendList[sendListIndex]].playerId, false);
    return true;
}
void RakPeer::ProcessMapping(char *data)
{
    if ((unsigned char) data[0] == ID_RPC_MAPPING) {
        inBitStream.ReadCompressed(index);
        remoteSystem->rpcMap.AddIdentifierAtIndex(index);
    }
}
""",
            samp / "app/src/main/cpp/samp/vendor/raknet/RakClientInterface.h": """
virtual bool RPC( int* uniqueID, RakNet::BitStream *bitStream, PacketPriority priority, PacketReliability reliability, char orderingChannel, bool shiftTimestamp, NetworkID networkID, RakNet::BitStream *replyFromTarget )=0;
""",
            samp / "app/src/main/cpp/samp/net/netrpc.cpp": """
void RegisterRPCs(RakClientInterface *pRakClient)
{
    pRakClient->RegisterAsRemoteProcedureCall(&RPC_WorldVehicleAdd, WorldVehicleAdd);
}
void UnregisterRPCs(RakClientInterface *pRakClient)
{
    pRakClient->UnregisterAsRemoteProcedureCall(&RPC_WorldVehicleAdd);
}
""",
            samp / "app/src/main/cpp/samp/net/netgame.cpp": """
CNetGame::CNetGame(const char* host)
{
    RegisterRPCs(m_pRakClient);
}
CNetGame::~CNetGame()
{
    m_pRakClient->Disconnect(0);
    UnregisterRPCs(m_pRakClient);
    UnregisterScriptRPCs(m_pRakClient);
    RakNetworkFactory::DestroyRakClientInterface(m_pRakClient);
    UninitializePools();
}
""",
            openmp / "Shared/NetCode/custommodels.hpp": """
struct VehicleModelRequest : NetworkPacketBase<220, NetworkPacketType::RPC, OrderingChannel_SyncRPC> {};
struct ClientSupportsCustomVehicleModels : NetworkPacketBase<221, NetworkPacketType::RPC, OrderingChannel_SyncRPC> {};
struct ServerSupportsCustomVehicleModels : NetworkPacketBase<222, NetworkPacketType::RPC, OrderingChannel_SyncRPC> {};
struct RequestVehicleDFF : NetworkPacketBase<223, NetworkPacketType::RPC, OrderingChannel_SyncRPC> {};
struct RequestVehicleTXD : NetworkPacketBase<224, NetworkPacketType::RPC, OrderingChannel_SyncRPC> {};
struct VehicleModelUrl : NetworkPacketBase<225, NetworkPacketType::RPC, OrderingChannel_SyncRPC> {};
struct FinishVehicleDownload : NetworkPacketBase<226, NetworkPacketType::RPC, OrderingChannel_SyncRPC> {};
struct VehicleDownloadCompleted : NetworkPacketBase<227, NetworkPacketType::RPC, OrderingChannel_SyncRPC> {};
""",
        }
        for path, contents in files.items():
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_text(contents, encoding="utf-8")
        return samp, openmp

    def test_server_ids_and_client_prerequisites_pass_with_pending_extension(self) -> None:
        with tempfile.TemporaryDirectory() as temporary:
            samp, openmp = self._write_sources(Path(temporary))
            result = audit_interoperability(samp, openmp, "fixture")
            self.assertEqual(len(result), 9)
            self.assertTrue(any("PENDING" in line for line in result))

    def test_server_rpc_id_drift_fails(self) -> None:
        with tempfile.TemporaryDirectory() as temporary:
            samp, openmp = self._write_sources(Path(temporary))
            path = openmp / "Shared/NetCode/custommodels.hpp"
            path.write_text(
                path.read_text(encoding="utf-8").replace(
                    "VehicleModelRequest : NetworkPacketBase<220",
                    "VehicleModelRequest : NetworkPacketBase<219",
                ),
                encoding="utf-8",
            )
            with self.assertRaises(AuditError):
                audit_interoperability(samp, openmp, "fixture")

    def test_custom_rpc_collision_fails(self) -> None:
        with tempfile.TemporaryDirectory() as temporary:
            samp, openmp = self._write_sources(Path(temporary))
            path = samp / "app/src/main/cpp/samp/vendor/raknet/SAMP/SAMPRPC.cpp"
            path.write_text(
                path.read_text(encoding="utf-8") + "\nint RPC_Unexpected = 224;\n",
                encoding="utf-8",
            )
            with self.assertRaises(AuditError):
                audit_interoperability(samp, openmp, "fixture")

    def test_partial_client_registration_fails(self) -> None:
        with tempfile.TemporaryDirectory() as temporary:
            samp, openmp = self._write_sources(Path(temporary))
            declarations = samp / "app/src/main/cpp/samp/vendor/raknet/SAMP/SAMPRPC.cpp"
            declarations.write_text(
                declarations.read_text(encoding="utf-8")
                + "\nint RPC_CustomVehicleRequest = 220;\n",
                encoding="utf-8",
            )
            with self.assertRaises(AuditError):
                audit_interoperability(samp, openmp, "fixture")


if __name__ == "__main__":
    unittest.main()
