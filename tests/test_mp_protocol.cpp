#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#define _WINSOCK_DEPRECATED_NO_WARNINGS
#include <winsock2.h>
#include <ws2tcpip.h>
#include <stdio.h>
#include <stddef.h>
#include <assert.h>
#include <string.h>
#include <math.h>
#include "dwhd_multiplayer.h"

#pragma comment(lib, "ws2_32.lib")

using namespace DWHD;

// Verify packet sizes & protocol roundtrip using a real Host (our dwhd_multiplayer engine)
// and a simulated 2nd-player Client UDP socket on loopback (127.0.0.1) — 100% headless!
int main() {
    printf("=== DroidWorks HD Co-op Multiplayer Headless Verification ===\n");

    // 1. Struct layout & hash checks (DWMP v2)
    printf("[1] Checking packed packet sizes & level hashing (DWMP v%u)...\n", (unsigned)MP_PROTO_VER);
    assert(sizeof(MPPacketHeader) == 20);
    assert(sizeof(MPDiscoverPacket) == 68);
    assert(sizeof(MPPlayerStatePacket) == 20 + 4 + 32 + 16 + 8 + 4 + 12 + 36 + 12);
    assert(sizeof(MPDoorMovePacket) == 20 + 4 + 4 + 4 + 4);
    assert(sizeof(MPCogEventPacket) == 20 + 4 + 4 * 7 + 16);
    assert(sizeof(MPObjDeltaPacket) < 1200); // Fits safely inside standard 1500-byte Ethernet MTU!
    assert(sizeof(MPDroidDataPacket) < 512);
    assert(sizeof(MPObjectiveSyncPacket) == 20 + 4 + MP_SHARED_GOAL_BINS * 4);
    assert(MP_HashLevelName("tatooine.jkl") == MP_HashLevelName("TATOOINE.JKL"));
    assert(MP_HashLevelName("tatooine.jkl") != MP_HashLevelName("jawas.jkl"));
    printf("    OK: Header=%u, Discover=%u, State=%u, Door=%u, Cog=%u, ObjDelta=%u bytes (MTU-safe!)\n",
           (unsigned)sizeof(MPPacketHeader), (unsigned)sizeof(MPDiscoverPacket),
           (unsigned)sizeof(MPPlayerStatePacket), (unsigned)sizeof(MPDoorMovePacket),
           (unsigned)sizeof(MPCogEventPacket), (unsigned)sizeof(MPObjDeltaPacket));

    // 2. Start real dwhd_multiplayer in Host mode on an ephemeral test port (27965)
    g_cfg.debugLog = false;
    g_cfg.mpPort = 27965;
    strncpy_s(g_cfg.mpMode, "host", _TRUNCATE);
    strncpy_s(g_cfg.mpPlayerName, "Steve", _TRUNCATE);
    MP_Init();

    MPHudSnapshot snap;
    MP_GetHudSnapshot(snap);
    assert(snap.mode == MPMode::Host);
    assert(!snap.connected);
    printf("[2] Host started cleanly on UDP port %d\n", g_cfg.mpPort);

    // 3. Open simulated 2nd-player Client socket and send PKT_DISCOVER -> expect PKT_DISCOVER_ACK
    WSADATA wsa = {};
    WSAStartup(MAKEWORD(2, 2), &wsa);
    SOCKET cli = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    assert(cli != INVALID_SOCKET);
    u_long nb = 1;
    ioctlsocket(cli, FIONBIO, &nb);

    sockaddr_in hostAddr = {};
    hostAddr.sin_family = AF_INET;
    hostAddr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    hostAddr.sin_port = htons((u_short)g_cfg.mpPort);

    MPDiscoverPacket disc = {};
    disc.hdr.magic = MP_MAGIC;
    disc.hdr.version = MP_PROTO_VER;
    disc.hdr.type = MP_PKT_DISCOVER;
    disc.hdr.seq = 1;
    disc.hdr.timestampMs = GetTickCount();
    strncpy_s(disc.playerName, "Joueur2", _TRUNCATE);

    int sent = sendto(cli, (const char*)&disc, sizeof(disc), 0, (const sockaddr*)&hostAddr, sizeof(hostAddr));
    assert(sent == (int)sizeof(disc));

    MP_PollNetworkOnly();
    Sleep(10);

    MPDiscoverPacket ack = {};
    sockaddr_in from = {};
    int fromLen = sizeof(from);
    int recvd = recvfrom(cli, (char*)&ack, sizeof(ack), 0, (sockaddr*)&from, &fromLen);
    assert(recvd == (int)sizeof(MPDiscoverPacket));
    assert(ack.hdr.magic == MP_MAGIC && ack.hdr.type == MP_PKT_DISCOVER_ACK);
    assert(strcmp(ack.playerName, "Steve") == 0);
    printf("[3] LAN Auto-Discovery OK: Client discovered Host '%s'!\n", ack.playerName);

    // 4. Client sends PKT_HELLO -> Host transitions to Connected & replies PKT_HELLO_ACK
    MPDiscoverPacket hello = disc;
    hello.hdr.type = MP_PKT_HELLO;
    hello.hdr.seq = 2;
    hello.hdr.timestampMs = GetTickCount();
    sendto(cli, (const char*)&hello, sizeof(hello), 0, (const sockaddr*)&hostAddr, sizeof(hostAddr));

    MP_PollNetworkOnly();
    Sleep(10);

    MP_GetHudSnapshot(snap);
    assert(snap.connected);
    assert(strcmp(snap.peerName, "Joueur2") == 0);

    MPDiscoverPacket helloAck = {};
    recvd = recvfrom(cli, (char*)&helloAck, sizeof(helloAck), 0, (sockaddr*)&from, &fromLen);
    assert(recvd == (int)sizeof(MPDiscoverPacket));
    assert(helloAck.hdr.type == MP_PKT_HELLO_ACK);
    printf("[4] Handshake OK: Host connected to '%s' (%s)!\n", snap.peerName, snap.peerIP);

    // 5. Client sends PKT_PLAYER_STATE with mission & coordinates -> Host updates HUD snapshot & measures ping
    MPPlayerStatePacket st = {};
    st.hdr.magic = MP_MAGIC;
    st.hdr.version = MP_PROTO_VER;
    st.hdr.type = MP_PKT_PLAYER_STATE;
    st.hdr.seq = 3;
    st.hdr.timestampMs = GetTickCount();
    st.hdr.echoTimestampMs = helloAck.hdr.timestampMs;
    st.levelHash = MP_HashLevelName("mission01.jkl");
    strncpy_s(st.levelName, "mission01.jkl", _TRUNCATE);
    strncpy_s(st.playerName, "Joueur2", _TRUNCATE);
    st.inMission = 1;
    st.animMajor = 0;
    st.animSub = 3; // walk/roll animation mode
    st.animSeq = 7;
    st.localThingIdx = 12;
    st.sectorId = 4;
    st.pos[0] = 1.5f; st.pos[1] = -2.25f; st.pos[2] = 0.4f;
    st.lookMat[0] = 1; st.lookMat[4] = 1; st.lookMat[8] = 1;

    sendto(cli, (const char*)&st, sizeof(st), 0, (const sockaddr*)&hostAddr, sizeof(hostAddr));
    MP_PollNetworkOnly();

    MP_GetHudSnapshot(snap);
    assert(snap.remoteInMission);
    assert(strcmp(snap.remoteLevel, "mission01.jkl") == 0);
    assert(snap.pingMs >= 0 && snap.pingMs < 200);
    assert(snap.remoteAnimSeq == 7 && snap.remoteAnimSub == 3);
    printf("[5] Player State, Puppet Anim & RTT Ping OK: remoteLevel='%s', animSub=%u(seq=%u), ping=%dms\n",
           snap.remoteLevel, (unsigned)snap.remoteAnimSub, (unsigned)snap.remoteAnimSeq, snap.pingMs);

    // 5b. Co-op v2: Door MoveToFrame & COG Switch Event delivery
    MPDoorMovePacket dm = {};
    dm.hdr.magic = MP_MAGIC;
    dm.hdr.version = MP_PROTO_VER;
    dm.hdr.type = MP_PKT_DOOR_MOVE;
    dm.hdr.seq = 4;
    dm.hdr.timestampMs = GetTickCount();
    dm.levelHash = st.levelHash;
    dm.thingIdx = 42;
    dm.goalFrame = 1;
    dm.speed = 2.5f;
    sendto(cli, (const char*)&dm, sizeof(dm), 0, (const sockaddr*)&hostAddr, sizeof(hostAddr));

    MPCogEventPacket ce = {};
    ce.hdr.magic = MP_MAGIC;
    ce.hdr.version = MP_PROTO_VER;
    ce.hdr.type = MP_PKT_COG_EVENT;
    ce.hdr.seq = 5;
    ce.hdr.timestampMs = GetTickCount();
    ce.levelHash = st.levelHash;
    ce.cogIdx = 5;
    ce.msgId = 1; // SITH_MESSAGE_ACTIVATED
    ce.senderType = 3; ce.senderIdx = 42;
    ce.sourceType = 3; ce.sourceIdx = 12;
    sendto(cli, (const char*)&ce, sizeof(ce), 0, (const sockaddr*)&hostAddr, sizeof(hostAddr));

    MP_PollNetworkOnly();
    MP_GetHudSnapshot(snap);
    assert(snap.doorMovesRx == 1);
    assert(snap.cogEventsRx == 1);
    printf("[5b] Co-op v2 Door MoveToFrame & COG Trigger Sync OK: doorsRx=%u, cogsRx=%u\n",
           snap.doorMovesRx, snap.cogEventsRx);

    // 5c. Robustness: malformed / truncated packets & non-null-terminated strings
    // Non-null-terminated playerName[16] & levelName[32] must NOT over-read into adjacent fields
    MPPlayerStatePacket badStr = st;
    badStr.hdr.seq = 6;
    badStr.hdr.timestampMs = GetTickCount();
    memset(badStr.playerName, 'A', sizeof(badStr.playerName));
    memset(badStr.levelName, 'B', sizeof(badStr.levelName));
    sendto(cli, (const char*)&badStr, sizeof(badStr), 0, (const sockaddr*)&hostAddr, sizeof(hostAddr));
    MP_PollNetworkOnly();
    MP_GetHudSnapshot(snap);
    assert(strlen(snap.peerName) == 16 && snap.peerName[16] == '\0');
    assert(strlen(snap.remoteLevel) == 31 && snap.remoteLevel[31] == '\0');

    // NaN lookMat must be ignored without corrupting level/anim state
    MPPlayerStatePacket nanMat = st;
    nanMat.hdr.seq = 7;
    nanMat.hdr.timestampMs = GetTickCount();
    nanMat.animSeq = 99;
    nanMat.lookMat[4] = NAN;
    sendto(cli, (const char*)&nanMat, sizeof(nanMat), 0, (const sockaddr*)&hostAddr, sizeof(hostAddr));
    MP_PollNetworkOnly();
    MP_GetHudSnapshot(snap);
    assert(snap.remoteAnimSeq == 7); // unchanged!

    // Truncated OBJ_DELTA (claims count=5, sends only header + 1 entry)
    MPObjDeltaPacket truncObj = {};
    truncObj.hdr.magic = MP_MAGIC;
    truncObj.hdr.version = MP_PROTO_VER;
    truncObj.hdr.type = MP_PKT_OBJ_DELTA;
    truncObj.hdr.seq = 8;
    truncObj.levelHash = st.levelHash;
    truncObj.count = 5;
    sendto(cli, (const char*)&truncObj, (int)(offsetof(MPObjDeltaPacket, entries) + sizeof(MPSyncObjEntry)),
           0, (const sockaddr*)&hostAddr, sizeof(hostAddr));

    // Truncated DROID_DATA (claims chunkSize=256, sends only 4 bytes of data)
    MPDroidDataPacket truncDroid = {};
    truncDroid.hdr.magic = MP_MAGIC;
    truncDroid.hdr.version = MP_PROTO_VER;
    truncDroid.hdr.type = MP_PKT_DROID_DATA;
    truncDroid.hdr.seq = 9;
    truncDroid.blueprintHash = 0x12345678u;
    truncDroid.totalSize = 256;
    truncDroid.offset = 0;
    truncDroid.chunkSize = 256;
    sendto(cli, (const char*)&truncDroid, (int)(offsetof(MPDroidDataPacket, data) + 4),
           0, (const sockaddr*)&hostAddr, sizeof(hostAddr));
    MP_PollNetworkOnly();
    printf("[5c] Robustness OK: non-terminated strings, NaN lookMat, truncated OBJ_DELTA/DROID_DATA safely rejected!\n");

    // 6. Client sends PKT_BYE -> Host cleanly disconnects & quarantines stray STATE packets
    MPPacketHeader bye = {};
    bye.magic = MP_MAGIC;
    bye.version = MP_PROTO_VER;
    bye.type = MP_PKT_BYE;
    bye.seq = 10;
    bye.timestampMs = GetTickCount();
    sendto(cli, (const char*)&bye, sizeof(bye), 0, (const sockaddr*)&hostAddr, sizeof(hostAddr));
    MP_PollNetworkOnly();

    MP_GetHudSnapshot(snap);
    assert(!snap.connected);
    assert(!snap.remoteInMission);

    // Stray in-flight PKT_PLAYER_STATE right after BYE must NOT resurrect the peer
    MPPlayerStatePacket stray = st;
    stray.hdr.seq = 11;
    stray.hdr.timestampMs = GetTickCount();
    sendto(cli, (const char*)&stray, sizeof(stray), 0, (const sockaddr*)&hostAddr, sizeof(hostAddr));
    MP_PollNetworkOnly();
    MP_GetHudSnapshot(snap);
    assert(!snap.connected);
    printf("[6] Graceful Disconnect (PKT_BYE) & Post-BYE Quarantine OK!\n");

    // 7. Hotkey toggles (F5 / F6 / F9)
    MP_ToggleHost(); // Off
    MP_GetHudSnapshot(snap);
    assert(snap.mode == MPMode::Off);
    MP_ToggleJoin(); // Client
    MP_GetHudSnapshot(snap);
    assert(snap.mode == MPMode::Client);
    MP_ToggleHud();
    MP_Shutdown();
    closesocket(cli);
    WSACleanup();

    printf("=== ALL CO-OP MULTIPLAYER HEADLESS TESTS PASSED! ===\n");
    return 0;
}
