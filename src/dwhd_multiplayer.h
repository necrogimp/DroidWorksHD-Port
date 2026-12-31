#pragma once
#include "dwhd_common.h"

namespace DWHD {

// =========================================================================
// DroidWorks HD Co-op Multiplayer Protocol (UDP, v2)
// =========================================================================
static constexpr uint32_t MP_MAGIC        = 0x504D5744u; // "DWMP"
static constexpr uint16_t MP_PROTO_VER    = 2;
static constexpr uint32_t MP_MAX_SYNC_OBJ = 12;

enum MPPacketType : uint8_t {
    MP_PKT_DISCOVER     = 0x01, // Client LAN broadcast -> find Host
    MP_PKT_DISCOVER_ACK = 0x02, // Host -> Client reply with host name & level
    MP_PKT_HELLO        = 0x03, // Handshake / keepalive request
    MP_PKT_HELLO_ACK    = 0x04, // Handshake / keepalive reply
    MP_PKT_PLAYER_STATE = 0x10, // 60 Hz droid position, orientation, velocity, sector & puppet anim
    MP_PKT_OBJ_DELTA    = 0x20, // 20 Hz dynamic world objects (pushable crates/blocks)
    MP_PKT_DOOR_MOVE    = 0x22, // Smooth path-mover sync (sithTrackThing_MoveToFrame: doors/elevators)
    MP_PKT_COG_EVENT    = 0x24, // Interactive COG trigger sync (sithCog_SendMessageEx: switches/puzzles)
    MP_PKT_DROID_DATA   = 0x26, // Chunked .drd blueprint sync (real custom 3D droid appearance!)
    MP_PKT_OBJ_GOALS    = 0x28, // Shared Co-op mission objectives (bins 1..9) & key collectibles (bins 32..36)
    MP_PKT_PUPPET_ANIM  = 0x2A, // Instant one-shot puppet actions (tool arm reach S = subMode 9/10, etc.)
    MP_PKT_PUSH         = 0x2C, // Co-op droid-to-droid gentle push impulse (works on flat & slopes!)
    MP_PKT_BYE          = 0xFF  // Graceful disconnect
};

#pragma pack(push, 1)
struct MPPacketHeader {
    uint32_t magic;
    uint16_t version;
    uint8_t  type;
    uint8_t  flags;
    uint32_t seq;
    uint32_t timestampMs;
    uint32_t echoTimestampMs;
};

struct MPDiscoverPacket {
    MPPacketHeader hdr;
    char           playerName[16];
    char           levelName[32];
};

struct MPPlayerStatePacket {
    MPPacketHeader hdr;
    uint32_t       levelHash;
    char           levelName[32];
    char           playerName[16];
    uint8_t        inMission;
    uint8_t        animMajor;
    uint8_t        animSub;
    uint8_t        reserved;
    uint16_t       animSeq;
    int16_t        localThingIdx;
    int32_t        sectorId;
    float          pos[3];
    float          lookMat[9]; // rvec(3), lvec(3), uvec(3)
    float          vel[3];
};

struct MPDoorMovePacket {
    MPPacketHeader hdr;
    uint32_t       levelHash;
    int32_t        thingIdx;
    int32_t        goalFrame;
    float          speed;
};

struct MPCogEventPacket {
    MPPacketHeader hdr;
    uint32_t       levelHash;
    int32_t        cogIdx;
    int32_t        msgId;
    int32_t        senderType;
    int32_t        senderIdx;
    int32_t        sourceType;
    int32_t        sourceIdx;
    int32_t        linkId;
    float          params[4];
};

static constexpr uint32_t MP_DROID_MAX_BYTES = 4096;
static constexpr uint32_t MP_DROID_CHUNK_SZ  = 256;

struct MPDroidDataPacket {
    MPPacketHeader hdr;
    uint32_t       blueprintHash;
    uint16_t       totalSize;
    uint16_t       offset;
    uint16_t       chunkSize;
    uint16_t       reserved;
    uint8_t        data[MP_DROID_CHUNK_SZ];
};

static constexpr uint32_t MP_SHARED_GOAL_BINS = 14;

struct MPObjectiveSyncPacket {
    MPPacketHeader hdr;
    uint32_t       levelHash;
    float          values[MP_SHARED_GOAL_BINS]; // bins 1..9 (objectives/advisory) + 32..36 (nugget/data/crystals)
};

struct MPPuppetAnimPacket {
    MPPacketHeader hdr;
    uint32_t       levelHash;
    uint8_t        majorMode;
    uint8_t        subMode;
    uint16_t       animSeq;
};

struct MPPushPacket {
    MPPacketHeader hdr;
    uint32_t       levelHash;
    float          impulse[3];
};

struct MPSyncObjEntry {
    int16_t thingIdx;
    int16_t sectorId;
    float   pos[3];
    float   lookMat[9];
    float   vel[3];
};

struct MPObjDeltaPacket {
    MPPacketHeader hdr;
    uint32_t       levelHash;
    uint8_t        count;
    uint8_t        reserved[3];
    MPSyncObjEntry entries[MP_MAX_SYNC_OBJ];
};
#pragma pack(pop)

enum class MPMode {
    Off = 0,
    Host = 1,
    Client = 2
};

struct MPHudSnapshot {
    bool     visible;       // Should HUD banner be drawn?
    MPMode   mode;
    bool     connected;
    bool     sameLevel;
    bool     remoteInMission;
    bool     localInMission;
    int      pingMs;
    int      port;
    char     peerName[24];
    char     peerIP[32];
    char     localLevel[32];
    char     remoteLevel[32];
    char     toastMsg[96];  // Temporary status banner (e.g. F5/F6/F8 feedback)
    uint32_t toastExpireMs;
    uint32_t doorMovesRx;   // Co-op v2 telemetry (doors/elevators synced)
    uint32_t cogEventsRx;   // Co-op v2 telemetry (COG switches/triggers synced)
    uint16_t remoteAnimSeq; // Co-op v2 telemetry (remote droid puppet anim seq)
    uint8_t  remoteAnimSub;
    uint8_t  reservedHud;
};

// Lifecycle (called from dwhd_hooks / ddraw_main)
void MP_Init();
void MP_Shutdown();

// Called once per game tick on the main thread (from Hook_sithMain_Tick)
void MP_OnGameTick();

// Called on menu/2D frames when sithMain_Tick isn't running (keeps lobby/LAN discovery alive!)
void MP_PollNetworkOnly();

// Called right BEFORE sithPlayer_Close / level teardown to clear remote droid pointer safely
void MP_OnLevelUnload();

// Co-op v2 engine hook callbacks (called from dwhd_hooks on main thread)
void MP_OnLocalPuppetPlayMode(void* thing, int subMode);
void MP_OnLocalDoorMove(void* thing, int goalFrame, float speed);
void MP_OnLocalCogMessage(void* cog, int msgId, int senderType, int senderIdx,
                          int sourceType, int sourceIdx, int linkId,
                          float p0, float p1, float p2, float p3);
bool MP_ShouldSuppressRemoteFreeze();
bool MP_ConsumeSuppressedRemoteUnfreeze();

// Hotkey actions (called from DWHD_WndProc on main thread)
void MP_ToggleHost();      // F5
void MP_ToggleJoin();      // F6
void MP_TeleportToPeer();  // F8
void MP_ToggleHud();       // F9
void MP_ShowToast(const char* msg);

// Status snapshot for D3D11 HUD renderer
void MP_GetHudSnapshot(MPHudSnapshot& out);

// Helper hash for level names (exposed for unit tests)
uint32_t MP_HashLevelName(const char* name);

} // namespace DWHD
