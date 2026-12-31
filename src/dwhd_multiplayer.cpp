#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#define _WINSOCK_DEPRECATED_NO_WARNINGS
#include <winsock2.h>
#include <ws2tcpip.h>
#include "dwhd_multiplayer.h"
#include "dwhd_addrs.h"
#include "dwhd_hooks.h"
#ifndef DWHD_MP_HEADLESS_TEST
#include "dwhd_steam.h"
#include "dwhd_purrnet.h"
#endif
#include <math.h>
#include <string.h>
#include <stdio.h>
#include <ctype.h>
#include <algorithm>
#include <vector>

#pragma comment(lib, "ws2_32.lib")

namespace DWHD {

// =========================================================================
// Exact Sith Engine Addresses (auto-selected for EN v1.0 & FR v1.01 via g_addr)
// =========================================================================
#ifndef DWHD_MP_HEADLESS_TEST
#define ADDR_SITH_CUR_WORLD        (g_addr.sithWorld_pCurWorld)
#define ADDR_SITH_LOCAL_PLAYER     (g_addr.sithPlayer_pLocal)
#define ADDR_SITH_DELTA_SECONDS    (g_addr.sithTime_deltaSec)

#define FN_THING_SPAWN_IN_SECTOR   (g_addr.fnSpawnInSector)
#define FN_THING_LEAVE_SECTOR      (g_addr.fnLeaveSector)
#define FN_THING_ENTER_SECTOR      (g_addr.fnEnterSector)
#define FN_THING_SET_POS_AND_ROT   (g_addr.fnSetPosAndRot)
#define FN_THING_DESTROY           (g_addr.fnDestroyThing)
#define FN_CONSOLE_PRINT           (g_addr.fnConsolePrint)
#endif

static constexpr size_t SITH_THING_STRIDE   = 0x2B0;
static constexpr size_t SITH_SECTOR_STRIDE  = 0x98;
static constexpr size_t SITH_COG_STRIDE     = 0x14C4; // 5316 bytes (verified via sithCogExec_PopCog)

struct RdVec3 {
    float x, y, z;
};

struct RdMat34 {
    RdVec3 rvec;
    RdVec3 lvec;
    RdVec3 uvec;
    RdVec3 scale;
};

// Direct field accessors for raw Sith structs (matching exact disassembly offsets)
static inline uint32_t& ThingFlags(uint8_t* t)      { return *(uint32_t*)(t + 0x00); }
static inline int32_t&  ThingIdx(uint8_t* t)        { return *(int32_t*)(t + 0x04); }
static inline int32_t&  ThingType(uint8_t* t)       { return *(int32_t*)(t + 0x0C); }
static inline int32_t&  ThingMoveType(uint8_t* t)   { return *(int32_t*)(t + 0x10); }
static inline int32_t&  ThingControlType(uint8_t* t){ return *(int32_t*)(t + 0x14); }
static inline uint32_t& ThingCollide(uint8_t* t)    { return *(uint32_t*)(t + 0x28); }
static inline float&    ThingMoveSize(uint8_t* t)   { return *(float*)(t + 0x2C); }
static inline float&    ThingCollideSize(uint8_t* t){ return *(float*)(t + 0x30); }
static inline uint32_t& ThingAttachFlags(uint8_t* t){ return *(uint32_t*)(t + 0x34); }
static inline uint8_t*& ThingSector(uint8_t* t)     { return *(uint8_t**)(t + 0x5C); }
static inline void*&    ThingCreateThing(uint8_t* t){ return *(void**)(t + 0x7C); }
static inline RdMat34&  ThingLookMat(uint8_t* t)    { return *(RdMat34*)(t + 0x88); }
static inline RdVec3&   ThingPos(uint8_t* t)        { return *(RdVec3*)(t + 0xB8); }
static inline int32_t&  ThingRdType(uint8_t* t)     { return *(int32_t*)(t + 0xC4); }
static inline void*&    ThingRdPuppet(uint8_t* t)   { return *(void**)(t + 0xD8); }
static inline void*&    ThingAnimClass(uint8_t* t)  { return *(void**)(t + 0x128); }
static inline uint8_t*& ThingSithPuppet(uint8_t* t) { return *(uint8_t**)(t + 0x12C); }
static inline uint32_t& ThingPhysFlags(uint8_t* t)  { return *(uint32_t*)(t + 0x1D0); }
static inline uint32_t& ThingTrackFrames(uint8_t* t){ return *(uint32_t*)(t + 0x1D4); }
static inline RdVec3&   ThingVel(uint8_t* t)        { return *(RdVec3*)(t + 0x1D4); }
static inline void*&    ThingClassCog(uint8_t* t)   { return *(void**)(t + 0x29C); }
static inline void*&    ThingCaptureCog(uint8_t* t) { return *(void**)(t + 0x2A0); }

static inline const char* WorldMapName(const uint8_t* w) { return (const char*)(w + 0x04); }
static inline uint32_t    WorldNumSectors(const uint8_t* w) { return *(const uint32_t*)(w + 0x4C); }
static inline uint8_t*    WorldSectors(const uint8_t* w)    { return *(uint8_t* const*)(w + 0x50); }
static inline int32_t     WorldMaxThingIdx(const uint8_t* w){ return *(const int32_t*)(w + 0xC0); }
static inline uint8_t*    WorldThings(const uint8_t* w)     { return *(uint8_t* const*)(w + 0xC4); }
static inline uint32_t    WorldNumCogs(const uint8_t* w)    { return *(const uint32_t*)(w + 0x150); }
static inline uint8_t*    WorldCogs(const uint8_t* w)       { return *(uint8_t* const*)(w + 0x158); }
static inline int32_t     CogIdx(const uint8_t* c)          { return *(const int32_t*)(c + 0x08); }
static inline int32_t     SectorId(const uint8_t* s)        { return *(const int32_t*)(s + 0x00); }

// =========================================================================
// Internal State
// =========================================================================
struct TrackedObjState {
    float   pos[3];
    float   lookMat[9];
    int32_t sectorId;
    bool    initialized;
    DWORD   lastRemoteApplyMs;
};

static bool         g_wsaReady = false;
static SOCKET       g_sock = INVALID_SOCKET;
static MPMode       g_mode = MPMode::Off;
static bool         g_hudEnabled = true;
static uint32_t     g_txSeq = 0;

static bool         g_hasPeerAddr = false;
static bool         g_peerIsSteam = false;
static bool         g_peerIsPurrNet = false;
static uint64_t     g_peerSteamId = 0;
static sockaddr_in  g_peerAddr = {};
static char         g_peerIPStr[32] = "";
static char         g_peerName[24] = "2eme joueur";

static bool         g_connected = false;
static DWORD        g_byeQuarantineUntilMs = 0; // ignore stray in-flight STATE packets right after a BYE
static DWORD        g_lastRxMs = 0;
static DWORD        g_lastStateTxMs = 0;
static DWORD        g_lastObjTxMs = 0;
static DWORD        g_lastGoalTxMs = 0;
static DWORD        g_lastPushTxMs = 0;
static DWORD        g_lastDiscoverTxMs = 0;
static DWORD        g_lastEchoPeerTs = 0;
static int          g_pingMs = 0;

// Local mission tracking
static uint8_t*     g_trackedWorld = nullptr;
static uint8_t*     g_trackedLocalPlayer = nullptr;
static char         g_localLevelName[32] = "";
static uint32_t     g_localLevelHash = 0;
static bool         g_localInMission = false;

// Remote peer state & smooth interpolation
static bool         g_remoteInMission = false;
static char         g_remoteLevelName[32] = "";
static uint32_t     g_remoteLevelHash = 0;
static int32_t      g_remoteSectorId = -1;
static float        g_remoteTargetPos[3] = {0, 0, 0};
static float        g_remoteTargetMat[9] = {1,0,0, 0,1,0, 0,0,1};
static float        g_remoteTargetVel[3] = {0, 0, 0};
static float        g_remoteCurPos[3] = {0, 0, 0};
static float        g_remoteCurMat[9] = {1,0,0, 0,1,0, 0,0,1};
static bool         g_remotePoseValid = false;
static DWORD        g_remotePoseRxMs = 0;

// Spawned remote droid thing in current sithWorld (ALWAYS cleared on level unload!)
static uint8_t*     g_remoteThing = nullptr;

// Custom 3D droid blueprint sync state (real parts, colors, heads, arms, legs!)
struct DWListNode { DWListNode* pNext; DWListNode* pPrev; void* pData; };
struct DWList     { DWListNode* pSentinel; };
struct DWString   { uint32_t length; uint32_t capacity; char* pBuffer; };

static uint8_t      g_localDroidData[MP_DROID_MAX_BYTES];
static uint32_t     g_localDroidSize = 0;
static uint32_t     g_localDroidHash = 0;
static DWORD        g_lastDroidTxMs = 0;

static uint8_t      g_remoteDroidData[MP_DROID_MAX_BYTES];
static uint32_t     g_remoteDroidRxMask = 0;
static uint32_t     g_remoteDroidSize = 0;
static uint32_t     g_remoteDroidHash = 0;
static bool         g_remoteDroidReady = false;
static uint32_t     g_remoteDroidAppliedHash = 0;

static DWList       g_remotePartNodes = { nullptr };
static uint8_t      g_remoteStatsBuf[0x4AC];
static bool         g_remoteStatsValid = false;

// Co-op v2 state: puppet animations, smooth MoveToFrame doors, COG events
static uint8_t      g_localAnimMajor = 0;
static uint8_t      g_localAnimSub = 0;
static uint16_t     g_localAnimSeq = 0;
static DWORD        g_localActionHoldUntilMs = 0; // prevents stand/walk from overwriting arm action (S) before sync
static uint8_t      g_remoteAnimMajor = 0;
static uint8_t      g_remoteAnimSub = 0;
static uint16_t     g_remoteAnimSeq = 0;
static uint16_t     g_remoteAppliedAnimSeq = 0;
static int16_t      g_remotePeerLocalThingIdx = -1;
static uint32_t     g_doorMovesRx = 0;
static uint32_t     g_cogEventsRx = 0;
static bool         g_applyingRemoteDoor = false;
static bool         g_applyingRemoteCog = false;
static int          g_suppressedRemoteFreezes = 0;
static DWORD        g_suppressedRemoteFreezeMs = 0;

struct DedupKey {
    int32_t a, b, c;
    DWORD   ms;
};
static DedupKey     g_recentDoors[16] = {};
static int          g_recentDoorCursor = 0;
static DedupKey     g_recentCogs[16] = {};
static int          g_recentCogCursor = 0;

static bool IsRecentDuplicate(DedupKey* ring, int& cursor, int32_t a, int32_t b, int32_t c, DWORD now, DWORD windowMs) {
    for (int i = 0; i < 16; ++i) {
        if (ring[i].ms != 0 && (now - ring[i].ms) < windowMs &&
            ring[i].a == a && ring[i].b == b && ring[i].c == c) {
            return true;
        }
    }
    ring[cursor] = { a, b, c, now };
    cursor = (cursor + 1) & 15;
    return false;
}

// Dynamic object tracking cache
static std::vector<TrackedObjState> g_objCache;

// Pending teleport request from F8
static volatile LONG g_pendingTeleport = 0;

// Toast message for HUD banner
static char         g_toastMsg[96] = "";
static DWORD        g_toastExpireMs = 0;

// =========================================================================
// Helpers
// =========================================================================
uint32_t MP_HashLevelName(const char* name) {
    if (!name || !name[0]) return 0;
    uint32_t h = 2166136261u;
    for (const unsigned char* p = (const unsigned char*)name; *p; ++p) {
        unsigned char c = (unsigned char)tolower(*p);
        h ^= c;
        h *= 16777619u;
    }
    return h;
}

static void SetToast(const char* fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    _vsnprintf_s(g_toastMsg, sizeof(g_toastMsg), _TRUNCATE, fmt, ap);
    va_end(ap);
    g_toastExpireMs = GetTickCount() + 5000;
    DWHD_Log("MP: %s", g_toastMsg);
}

static void ConsoleNotify(const char* msg) {
#ifndef DWHD_MP_HEADLESS_TEST
    if (!g_localInMission || !msg || !msg[0]) return;
    __try {
        ((void(__cdecl*)(const char*))FN_CONSOLE_PRINT)(msg);
    } __except(EXCEPTION_EXECUTE_HANDLER) {
    }
#else
    (void)msg;
#endif
}

static void Normalize3(float v[3]) {
    float len = sqrtf(v[0]*v[0] + v[1]*v[1] + v[2]*v[2]);
    if (len > 1e-5f) {
        float inv = 1.0f / len;
        v[0] *= inv; v[1] *= inv; v[2] *= inv;
    }
}

static void Cross3(const float a[3], const float b[3], float out[3]) {
    out[0] = a[1]*b[2] - a[2]*b[1];
    out[1] = a[2]*b[0] - a[0]*b[2];
    out[2] = a[0]*b[1] - a[1]*b[0];
}

// Orthonormalize 3x3 lookOrientation (rvec, lvec, uvec) after lerp
static void OrthonormalizeMat3(float m[9]) {
    // lvec (forward) = m[3..5], uvec (up) = m[6..8], rvec (right) = lvec x uvec
    Normalize3(&m[3]);
    Normalize3(&m[6]);
    Cross3(&m[3], &m[6], &m[0]);
    float rlen = sqrtf(m[0]*m[0] + m[1]*m[1] + m[2]*m[2]);
    if (rlen < 1e-4f) {
        m[0] = 1; m[1] = 0; m[2] = 0;
        m[3] = 0; m[4] = 1; m[5] = 0;
        m[6] = 0; m[7] = 0; m[8] = 1;
        return;
    }
    Normalize3(&m[0]);
    Cross3(&m[0], &m[3], &m[6]); // uvec = rvec x lvec? Check handedness: if r=l x u then u = r x l (Wait: (l x u) x l = u!)
    // Actually standard right-hand: (l x u) x l = +u! Wait: in Sith engine rvec=X, lvec=Y(forward), uvec=Z(up) -> l x u = Y x Z = +X = rvec, and r x l = X x Y = +Z = uvec! Exact!
    Normalize3(&m[6]);
}

static bool IsFinite3(const float v[3]) {
    return isfinite(v[0]) && isfinite(v[1]) && isfinite(v[2]) &&
           fabsf(v[0]) < 10000.0f && fabsf(v[1]) < 10000.0f && fabsf(v[2]) < 10000.0f;
}

static bool IsFinite9(const float m[9]) {
    return IsFinite3(&m[0]) && IsFinite3(&m[3]) && IsFinite3(&m[6]);
}

template <size_t DstN, size_t SrcN>
static void CopyFixedStr(char (&dst)[DstN], const char (&src)[SrcN]) {
    size_t maxLen = (DstN - 1 < SrcN) ? (DstN - 1) : SrcN;
    size_t len = 0;
    while (len < maxLen && src[len] != '\0') {
        ++len;
    }
    if (len > 0) memcpy(dst, src, len);
    dst[len] = '\0';
}

static float DistSq3(const float a[3], const float b[3]) {
    float dx = a[0] - b[0];
    float dy = a[1] - b[1];
    float dz = a[2] - b[2];
    return dx*dx + dy*dy + dz*dz;
}

static void CloseSocket() {
    if (g_sock != INVALID_SOCKET) {
        closesocket(g_sock);
        g_sock = INVALID_SOCKET;
    }
}

static void SendRawPacket(const void* data, int len, const sockaddr_in& to) {
    if (!data || len <= 0) return;
#ifndef DWHD_MP_HEADLESS_TEST
    if (g_peerIsPurrNet && (&to == &g_peerAddr)) {
        PurrNet_Send(data, len);
        return;
    }
    if (g_peerIsSteam && g_peerSteamId != 0 && (&to == &g_peerAddr)) {
        Steam_SendP2P(g_peerSteamId, data, len, false);
        return;
    }
#endif
    if (g_sock == INVALID_SOCKET) return;
    sendto(g_sock, (const char*)data, len, 0, (const sockaddr*)&to, sizeof(to));
}

static void SendByePacket() {
    if (!g_hasPeerAddr) return;
    MPPacketHeader hdr = {};
    hdr.magic = MP_MAGIC;
    hdr.version = MP_PROTO_VER;
    hdr.type = MP_PKT_BYE;
    hdr.seq = ++g_txSeq;
    hdr.timestampMs = GetTickCount();
    SendRawPacket(&hdr, sizeof(hdr), g_peerAddr);
}

static bool EnsureWinsock() {
    if (g_wsaReady) return true;
    WSADATA wsa = {};
    if (WSAStartup(MAKEWORD(2, 2), &wsa) == 0) {
        g_wsaReady = true;
        return true;
    }
    DWHD_Log("MP: WSAStartup failed (%d)", WSAGetLastError());
    return false;
}

static bool OpenUdpSocket(bool bindPort, int port) {
    CloseSocket();
    if (!EnsureWinsock()) return false;

    SOCKET s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (s == INVALID_SOCKET) {
        DWHD_Log("MP: socket() failed (%d)", WSAGetLastError());
        return false;
    }

    // Non-blocking mode
    u_long nb = 1;
    ioctlsocket(s, FIONBIO, &nb);

    // Enable LAN broadcast for zero-config auto-discovery
    BOOL bcast = TRUE;
    setsockopt(s, SOL_SOCKET, SO_BROADCAST, (const char*)&bcast, sizeof(bcast));

    BOOL reuse = TRUE;
    setsockopt(s, SOL_SOCKET, SO_REUSEADDR, (const char*)&reuse, sizeof(reuse));

    sockaddr_in addr = {};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = INADDR_ANY;
    addr.sin_port = htons(bindPort ? (u_short)port : 0);

    if (bind(s, (const sockaddr*)&addr, sizeof(addr)) == SOCKET_ERROR) {
        DWHD_Log("MP: bind(port=%d) failed (%d)", bindPort ? port : 0, WSAGetLastError());
        closesocket(s);
        return false;
    }

    g_sock = s;
    return true;
}

// =========================================================================
// Safe Sith Engine Remote Droid Management
// =========================================================================
static uint32_t HashBytesFNV(const uint8_t* data, uint32_t len) {
    uint32_t h = 2166136261u;
    for (uint32_t i = 0; i < len; ++i) {
        h ^= data[i];
        h *= 16777619u;
    }
    return h;
}

static void* GameHeapAlloc(size_t bytes) {
#ifndef DWHD_MP_HEADLESS_TEST
    void* pHS = *(void**)g_addr.dwMain_pHS;
    if (!pHS) return nullptr;
    typedef void* (__cdecl *PFN_Alloc)(size_t);
    PFN_Alloc fn = *(PFN_Alloc*)((uint8_t*)pHS + 0x20);
    return fn ? fn(bytes) : nullptr;
#else
    (void)bytes; return nullptr;
#endif
}

static void CallThiscallBuildStats(void* statsBuf, void* pRoot) {
#ifndef DWHD_MP_HEADLESS_TEST
    typedef void* (__fastcall *PFN_Build)(void* self, void* dummyEdx, void* root);
    ((PFN_Build)g_addr.fnDroidStatsBuild)(statsBuf, nullptr, pRoot);
#else
    (void)statsBuf; (void)pRoot;
#endif
}

static void CallThiscallFreeStats(void* statsBuf) {
#ifndef DWHD_MP_HEADLESS_TEST
    typedef void (__fastcall *PFN_Free)(void* self, void* dummyEdx);
    ((PFN_Free)g_addr.fnDroidStatsFree)(statsBuf, nullptr);
#else
    (void)statsBuf;
#endif
}

static void CallThiscallListFreeOwned(DWList* list) {
#ifndef DWHD_MP_HEADLESS_TEST
    typedef void (__fastcall *PFN_FreeOwned)(void* self, void* dummyEdx);
    ((PFN_FreeOwned)g_addr.fnListFreeOwned)(list, nullptr);
#else
    (void)list;
#endif
}

// Temporarily detaches Sith mission-world asset loaders/unloaders so workshop
// droid parts (parts\3do\*.3do, *.mat, *.key) load & free cleanly from dwHD.gob/dwCD.gob
// even while a 3D mission world is open (mirrors dwSith_Startup / dwGuiInGame_StartMission).
struct SavedAssetLoaders {
    void *mL, *mU, *modL, *modU, *kL, *kU;
    bool active;
};

static SavedAssetLoaders DetachRawAssetLoaders() {
    SavedAssetLoaders s = {};
#ifndef DWHD_MP_HEADLESS_TEST
    typedef void* (__cdecl *PFN_Reg)(void*);
    if (g_addr.fnRegMatLoader && g_addr.fnRegModLoader && g_addr.fnRegKeyLoader) {
        s.mL   = ((PFN_Reg)g_addr.fnRegMatLoader)(nullptr);
        s.mU   = ((PFN_Reg)g_addr.fnRegMatUnloader)(nullptr);
        s.modL = ((PFN_Reg)g_addr.fnRegModLoader)(nullptr);
        s.modU = ((PFN_Reg)g_addr.fnRegModUnloader)(nullptr);
        s.kL   = ((PFN_Reg)g_addr.fnRegKeyLoader)(nullptr);
        s.kU   = ((PFN_Reg)g_addr.fnRegKeyUnloader)(nullptr);
        s.active = true;
    }
#endif
    return s;
}

static void RestoreRawAssetLoaders(const SavedAssetLoaders& s) {
#ifndef DWHD_MP_HEADLESS_TEST
    typedef void* (__cdecl *PFN_Reg)(void*);
    if (s.active) {
        ((PFN_Reg)g_addr.fnRegMatLoader)(s.mL);
        ((PFN_Reg)g_addr.fnRegMatUnloader)(s.mU);
        ((PFN_Reg)g_addr.fnRegModLoader)(s.modL);
        ((PFN_Reg)g_addr.fnRegModUnloader)(s.modU);
        ((PFN_Reg)g_addr.fnRegKeyLoader)(s.kL);
        ((PFN_Reg)g_addr.fnRegKeyUnloader)(s.kU);
    }
#else
    (void)s;
#endif
}

static DWORD g_lastFreeExcCode = 0;
static uintptr_t g_lastFreeExcAddr = 0;

static int RecordFreeException(EXCEPTION_POINTERS* ep) {
    if (ep && ep->ExceptionRecord) {
        g_lastFreeExcCode = ep->ExceptionRecord->ExceptionCode;
        g_lastFreeExcAddr = (uintptr_t)ep->ExceptionRecord->ExceptionAddress;
    } else {
        g_lastFreeExcCode = 0;
        g_lastFreeExcAddr = 0;
    }
    return EXCEPTION_EXECUTE_HANDLER;
}

static void FreeRemoteCustomModelSafe() {
#ifndef DWHD_MP_HEADLESS_TEST
    SavedAssetLoaders savedL = DetachRawAssetLoaders();
    int step = 0;
    g_lastFreeExcCode = 0;
    g_lastFreeExcAddr = 0;
    __try {
        if (g_remoteStatsValid) {
            step = 1;
            CallThiscallFreeStats(g_remoteStatsBuf);
            g_remoteStatsValid = false;
        }
        if (g_remotePartNodes.pSentinel) {
            step = 2;
            // Free only if sentinel is valid and linked into itself
            DWListNode* s = g_remotePartNodes.pSentinel;
            if (s->pNext && s->pPrev) {
                CallThiscallListFreeOwned(&g_remotePartNodes);
            }
            g_remotePartNodes.pSentinel = nullptr;
        }
    } __except(RecordFreeException(GetExceptionInformation())) {
        DWHD_Log("MP: Exception freeing remote custom droid model at step=%d code=0x%08lX addr=0x%08lX (safely caught)",
                 step, (unsigned long)g_lastFreeExcCode, (unsigned long)g_lastFreeExcAddr);
        g_remoteStatsValid = false;
        g_remotePartNodes.pSentinel = nullptr;
    }
    RestoreRawAssetLoaders(savedL);
#endif
    g_remoteDroidAppliedHash = 0;
}

static bool ApplyRemoteCustomDroidModelSafe() {
#ifndef DWHD_MP_HEADLESS_TEST
    if (!g_remoteThing || !g_remoteDroidReady || g_remoteDroidSize == 0) return false;
    if (g_remoteDroidAppliedHash == g_remoteDroidHash) return g_remoteStatsValid;
    if (!g_addr.fnLoadDroidFromFile || !g_addr.fnDroidStatsBuild || !g_addr.fnRdThingSetModel3) return false;

    // Mark attempted immediately so a bad blueprint NEVER spams or crashes repeatedly every tick
    g_remoteDroidAppliedHash = g_remoteDroidHash;

    char tmpPath[MAX_PATH];
    _snprintf_s(tmpPath, sizeof(tmpPath), _TRUNCATE, "%s\\_dwmp_remote.drd", g_gameDir);
    FILE* f = nullptr;
    if (fopen_s(&f, tmpPath, "wb") != 0 || !f) return false;
    fwrite(g_remoteDroidData, 1, g_remoteDroidSize, f);
    fclose(f);

    // IMPORTANT: Build the new custom droid into TEMPORARY locals FIRST!
    // NEVER call fnRdThingFreeEntry on g_remoteThing until the new model is 100% built & validated.
    // That guarantees g_remoteThing can NEVER be left with a NULL/dangling model (crash @ 0x00482FB3).
    DWList newNodes = { nullptr };
    static uint8_t newStatsBuf[0x4AC];
    bool newStatsBuilt = false;
    int step = 0;
    SavedAssetLoaders savedL = DetachRawAssetLoaders();

    __try {
        if (ThingType(g_remoteThing) == 0 || (ThingFlags(g_remoteThing) & 2)) {
            DeleteFileA(tmpPath);
            RestoreRawAssetLoaders(savedL);
            return false;
        }

        // 1. Allocate sentinel node on the game's own heap
        step = 1;
        DWListNode* sentinel = (DWListNode*)GameHeapAlloc(sizeof(DWListNode));
        if (!sentinel) {
            DeleteFileA(tmpPath);
            RestoreRawAssetLoaders(savedL);
            return false;
        }
        sentinel->pNext = sentinel;
        sentinel->pPrev = sentinel;
        sentinel->pData = nullptr;
        newNodes.pSentinel = sentinel;

        // 2. Load .drd blueprint (pass NULL for pNameOut, matching dwGuiQuickView.cpp:120)
        step = 2;
        typedef int (__cdecl *PFN_LoadDroid)(const char*, DWString*, DWList*);
        int ok = ((PFN_LoadDroid)g_addr.fnLoadDroidFromFile)(tmpPath, nullptr, &newNodes);
        DeleteFileA(tmpPath);
        if (!ok) {
            DWHD_Log("MP: LoadDroidFromFile returned 0 for remote blueprint (keeping safe fallback model)");
            CallThiscallListFreeOwned(&newNodes);
            RestoreRawAssetLoaders(savedL);
            return false;
        }

        // 3. Locate root part node (partType == 0x0B at offset +0x88)
        step = 3;
        void* pRoot = nullptr;
        for (DWListNode* n = sentinel->pNext; n && n != sentinel; n = n->pNext) {
            if (n->pData && *(int32_t*)((uint8_t*)n->pData + 0x88) == 0x0B) {
                pRoot = n->pData;
                break;
            }
        }
        if (!pRoot) {
            DWHD_Log("MP: Remote blueprint has no root node (keeping safe fallback model)");
            CallThiscallListFreeOwned(&newNodes);
            RestoreRawAssetLoaders(savedL);
            return false;
        }

        // 4. Bake merged 3D model + puppet class into temp buffer
        step = 4;
        memset(newStatsBuf, 0, sizeof(newStatsBuf));
        CallThiscallBuildStats(newStatsBuf, pRoot);
        newStatsBuilt = true;

        // 32-bit DroidWorks rdModel3 layout (verified from dwDroidStats::Build @ 0x0040EF70):
        //   +0x20: numGeosets, +0x28: geosets[0].meshes, +0x54: numHierarchyNodes, +0x58: hierarchyNodes
        void*   pNewModel  = newStatsBuf + 0x68;
        void*   meshesPtr  = *(void**)((uint8_t*)pNewModel + 0x28);
        int32_t numHNodes  = *(int32_t*)((uint8_t*)pNewModel + 0x54);
        void*   hNodesPtr  = *(void**)((uint8_t*)pNewModel + 0x58);
        if (!meshesPtr || numHNodes <= 0 || !hNodesPtr) {
            DWHD_Log("MP: Baked remote model invalid (meshes=0x%p hnodes=%d ptr=0x%p), keeping fallback",
                     meshesPtr, numHNodes, hNodesPtr);
            CallThiscallFreeStats(newStatsBuf);
            CallThiscallListFreeOwned(&newNodes);
            RestoreRawAssetLoaders(savedL);
            return false;
        }

        float sx = *(float*)(newStatsBuf + 0xF8);
        float sy = *(float*)(newStatsBuf + 0xFC);
        float sz = *(float*)(newStatsBuf + 0x100);
        float radius = sqrtf(sx * sx + sy * sy + sz * sz) * 0.5f;
        if (isfinite(radius) && radius > 0.05f && radius < 20.0f) {
            // Exact 32-bit rdModel3.radius offset is +0x5C (= newStatsBuf + 0xC4; NOT +0x38 which is aGeos[2].aMeshes!)
            *(float*)((uint8_t*)pNewModel + 0x5C) = radius;
        }

        // Replicate dwGuiInGame::StartMission's exact z-rebase (DroidWorks.exe @ 0x0041FF10..0x004200DC):
        // The peer's transmitted ThingPos.z is centered at floorZ + newHeight, so we MUST rebase
        // model.insertOffset.z (+0xE8), aHierarchyNodes[0].pos.z (+0x74), eyeOffset.z (+0xF4),
        // and all 24 merged rdKeyframe root joint entries (+0x44C..0x4AC) by dz = newHeight - insertOffset.z,
        // otherwise tall legged droids float or sink relative to wheeled droids!
        uint32_t capFlags = *(uint32_t*)(newStatsBuf + 0x30);
        float half = sz;
        if ((capFlags & 0x80000u) == 0) {
            if (half < sx) half = sx;
            if (half < sy) half = sy;
        } else {
            if (sx < half) half = sx;
            if (sy < half) half = sy;
        }
        float newHeight = half * 0.5f;
        if (!isfinite(newHeight) || newHeight < 0.05f) newHeight = 0.05f;

        float& insertOffZ = *(float*)(newStatsBuf + 0xE8);
        float dz = newHeight - insertOffZ;
        if (isfinite(dz) && fabsf(dz) > 1e-5f && fabsf(dz) < 10.0f) {
            insertOffZ = newHeight;
            *(float*)((uint8_t*)hNodesPtr + 0x74) -= dz; // aHierarchyNodes[0].pos.z
            *(float*)(newStatsBuf + 0xF4) -= dz;         // eyeOffset.z
            for (int ki = 0; ki < 24; ++ki) {
                uint8_t* pKf = *(uint8_t**)(newStatsBuf + 0x44C + ki * 4);
                if (!pKf) continue;
                uint8_t* pJoint = *(uint8_t**)(pKf + 0x3C); // pKf->aNodes (root joint 0)
                if (!pJoint) continue;
                uint32_t numEntries = *(uint32_t*)(pJoint + 0x24);
                uint8_t* aEntries   = *(uint8_t**)(pJoint + 0x28);
                if (numEntries == 0) {
                    uint8_t* scratch = (uint8_t*)GameHeapAlloc(0x38);
                    if (scratch) {
                        memset(scratch, 0, 0x38);
                        *(uint8_t**)(pJoint + 0x28) = scratch;
                        *(uint32_t*)(pJoint + 0x24) = 1;
                        numEntries = 1;
                        aEntries = scratch;
                    }
                }
                if (aEntries && numEntries <= 4096) {
                    for (uint32_t ei = 0; ei < numEntries; ++ei) {
                        *(float*)(aEntries + ei * 0x38 + 0x10) -= dz; // rdAnimEntry.pos.z
                    }
                }
            }
        }

        // 5. Commit atomically: ONLY NOW detach the old model and swap in the verified new model!
        // Keep raw asset loaders detached while freeing the previous custom model.
        step = 5;
        FreeRemoteCustomModelSafe();
        RestoreRawAssetLoaders(savedL);
        savedL.active = false;

        ((void(__cdecl*)(void*))g_addr.fnRdThingFreeEntry)(g_remoteThing + 0xC4);

        memcpy(g_remoteStatsBuf, newStatsBuf, sizeof(g_remoteStatsBuf));
        g_remoteStatsValid = true;
        g_remotePartNodes = newNodes;
        newNodes.pSentinel = nullptr;
        newStatsBuilt = false;

        void* pModel = g_remoteStatsBuf + 0x68;
        ((void(__cdecl*)(void*, void*))g_addr.fnRdThingSetModel3)(g_remoteThing + 0xC4, pModel);
        ThingAnimClass(g_remoteThing) = g_remoteStatsBuf + 0x104;

        // Match the remote droid's REAL hitbox (moveSize +0x2C / collideSize +0x30) to its own
        // custom .drd blueprint dimensions instead of inheriting localPlayer's (e.g. tall legged vs small wheeled)!
        float horizR = 0.45f * std::max(fabsf(sx), fabsf(sy));
        if (!isfinite(horizR) || horizR < 0.04f) horizR = 0.08f;
        if (horizR > 0.30f) horizR = 0.30f;
        ThingMoveSize(g_remoteThing)    = horizR;
        ThingCollideSize(g_remoteThing) = horizR;

        if (!ThingSithPuppet(g_remoteThing)) {
            void* pPuppet = GameHeapAlloc(0x24);
            if (pPuppet) {
                memset(pPuppet, 0, 0x24);
                ThingSithPuppet(g_remoteThing) = (uint8_t*)pPuppet;
            }
        } else {
            memset(ThingSithPuppet(g_remoteThing), 0, 0x24);
        }
        if (ThingSithPuppet(g_remoteThing)) {
            // Match sithPuppet_New: otherTrack (+0x14) = -1, currentTrack (+0x1C) = -1
            *(int32_t*)(ThingSithPuppet(g_remoteThing) + 0x14) = -1;
            *(int32_t*)(ThingSithPuppet(g_remoteThing) + 0x1C) = -1;
        }
        if (!ThingRdPuppet(g_remoteThing)) {
            ((void(__cdecl*)(void*))g_addr.fnRdPuppetNew)(g_remoteThing + 0xC4);
        }
        // Force immediate replay of current stand/walk animation so the droid NEVER stays in T-pose!
        g_remoteAppliedAnimSeq = (uint16_t)(g_remoteAnimSeq - 1);

        g_remoteDroidAppliedHash = g_remoteDroidHash;
        DWHD_Log("MP: Applied 2eme joueur's REAL custom 3D droid! (hash=0x%08X, %u bytes, hnodes=%d)",
                 g_remoteDroidHash, g_remoteDroidSize, numHNodes);
        return true;
    } __except(EXCEPTION_EXECUTE_HANDLER) {
        DeleteFileA(tmpPath);
        DWHD_Log("MP: Exception in ApplyRemoteCustomDroidModelSafe at step=%d (fallback kept, no crash!)", step);
        // Clean up only the temp objects if they were created (g_remoteThing untouched unless step==5)
        __try {
            if (newStatsBuilt) CallThiscallFreeStats(newStatsBuf);
            if (newNodes.pSentinel) CallThiscallListFreeOwned(&newNodes);
        } __except(EXCEPTION_EXECUTE_HANDLER) {}
        RestoreRawAssetLoaders(savedL);
        return false;
    }
#else
    return false;
#endif
}

static void BroadcastLocalDroidIfNeeded(DWORD now) {
#ifndef DWHD_MP_HEADLESS_TEST
    if (!g_connected || !g_hasPeerAddr || !g_localInMission) return;
    if (!g_addr.fnSaveDroidToFile || !g_addr.dwCore_pWorkspaceNodes) return;
    if (g_localDroidSize > 0 && (now - g_lastDroidTxMs) < 3000) return;
    g_lastDroidTxMs = now;

    if (g_localDroidSize == 0) {
        char tmpPath[MAX_PATH];
        _snprintf_s(tmpPath, sizeof(tmpPath), _TRUNCATE, "%s\\_dwmp_local.drd", g_gameDir);
        __try {
            DWListNode* wsSentinel = *(DWListNode**)g_addr.dwCore_pWorkspaceNodes;
            if (!wsSentinel) return;
            DWList wsList = { wsSentinel };
            char nameBuf[32] = "CoopDroid";
            DWString dName = { (uint32_t)strlen(nameBuf), sizeof(nameBuf), nameBuf };
            typedef int (__cdecl *PFN_SaveDroid)(const char*, DWString*, DWList*);
            int ok = ((PFN_SaveDroid)g_addr.fnSaveDroidToFile)(tmpPath, &dName, &wsList);
            if (!ok) return;
        } __except(EXCEPTION_EXECUTE_HANDLER) {
            return;
        }

        FILE* f = nullptr;
        if (fopen_s(&f, tmpPath, "rb") == 0 && f) {
            size_t got = fread(g_localDroidData, 1, MP_DROID_MAX_BYTES, f);
            fclose(f);
            DeleteFileA(tmpPath);
            if (got > 16 && got < MP_DROID_MAX_BYTES) {
                g_localDroidSize = (uint32_t)got;
                g_localDroidHash = HashBytesFNV(g_localDroidData, g_localDroidSize);
                DWHD_Log("MP: Captured local custom droid blueprint (%u bytes, hash=0x%08X)",
                         g_localDroidSize, g_localDroidHash);
            }
        } else {
            DeleteFileA(tmpPath);
        }
    }

    if (g_localDroidSize == 0) return;

    uint32_t off = 0;
    while (off < g_localDroidSize) {
        uint32_t chunk = g_localDroidSize - off;
        if (chunk > MP_DROID_CHUNK_SZ) chunk = MP_DROID_CHUNK_SZ;
        MPDroidDataPacket pkt = {};
        pkt.hdr.magic = MP_MAGIC;
        pkt.hdr.version = MP_PROTO_VER;
        pkt.hdr.type = MP_PKT_DROID_DATA;
        pkt.hdr.seq = ++g_txSeq;
        pkt.hdr.timestampMs = now;
        pkt.hdr.echoTimestampMs = g_lastEchoPeerTs;
        pkt.blueprintHash = g_localDroidHash;
        pkt.totalSize = (uint16_t)g_localDroidSize;
        pkt.offset = (uint16_t)off;
        pkt.chunkSize = (uint16_t)chunk;
        memcpy(pkt.data, g_localDroidData + off, chunk);
        int bytes = (int)(offsetof(MPDroidDataPacket, data) + chunk);
        SendRawPacket(&pkt, bytes, g_peerAddr);
        off += chunk;
    }
#else
    (void)now;
#endif
}

static void HandleRemoteDroidChunk(const MPDroidDataPacket& pkt) {
    if (pkt.totalSize == 0 || pkt.totalSize > MP_DROID_MAX_BYTES) return;
    if (pkt.chunkSize == 0 || pkt.chunkSize > MP_DROID_CHUNK_SZ) return;
    if ((uint32_t)pkt.offset + pkt.chunkSize > pkt.totalSize) return;
    uint32_t chunkIdx = pkt.offset / MP_DROID_CHUNK_SZ;
    if (chunkIdx >= 16) return;

    if (pkt.blueprintHash != g_remoteDroidHash || pkt.totalSize != g_remoteDroidSize) {
        memset(g_remoteDroidData, 0, sizeof(g_remoteDroidData));
        g_remoteDroidHash = pkt.blueprintHash;
        g_remoteDroidSize = pkt.totalSize;
        g_remoteDroidRxMask = 0;
        g_remoteDroidReady = false;
    }

    if (g_remoteDroidReady) return;

    memcpy(g_remoteDroidData + pkt.offset, pkt.data, pkt.chunkSize);
    g_remoteDroidRxMask |= (1u << chunkIdx);

    uint32_t totalChunks = (pkt.totalSize + MP_DROID_CHUNK_SZ - 1) / MP_DROID_CHUNK_SZ;
    uint32_t fullMask = (totalChunks >= 32) ? 0xFFFFFFFFu : ((1u << totalChunks) - 1u);
    if ((g_remoteDroidRxMask & fullMask) == fullMask) {
        if (HashBytesFNV(g_remoteDroidData, g_remoteDroidSize) == g_remoteDroidHash) {
            g_remoteDroidReady = true;
            DWHD_Log("MP: Received complete 2eme joueur droid blueprint (%u bytes, hash=0x%08X)",
                     g_remoteDroidSize, g_remoteDroidHash);
        } else {
            g_remoteDroidRxMask = 0;
        }
    }
}

static void DestroyRemoteDroidSafe() {
#ifndef DWHD_MP_HEADLESS_TEST
    if (g_remoteThing) {
        uint8_t* world = *(uint8_t**)ADDR_SITH_CUR_WORLD;
        if (world && world == g_trackedWorld) {
            __try {
                if (ThingType(g_remoteThing) != 0) {
                    // Detach custom baked model/puppet class before destroying the thing
                    if (g_remoteStatsValid) {
                        ((void(__cdecl*)(void*))g_addr.fnRdThingFreeEntry)(g_remoteThing + 0xC4);
                        ThingAnimClass(g_remoteThing) = nullptr;
                    }
                    ((void(__cdecl*)(void*))FN_THING_DESTROY)(g_remoteThing);
                }
            } __except(EXCEPTION_EXECUTE_HANDLER) {
                DWHD_Log("MP: Exception while destroying remote droid (safely caught)");
            }
        }
    }
#endif
    g_remoteThing = nullptr;
    g_remotePoseValid = false;
    FreeRemoteCustomModelSafe();
}

static bool SpawnRemoteDroidSafe(uint8_t* world, uint8_t* localPlayer) {
#ifndef DWHD_MP_HEADLESS_TEST
    if (!world || !localPlayer) return false;
    if (g_remoteThing) return true;

    __try {
        uint8_t* targetSector = ThingSector(localPlayer);
        uint32_t numSectors = WorldNumSectors(world);
        uint8_t* sectors = WorldSectors(world);
        if (sectors && g_remoteSectorId >= 0 && (uint32_t)g_remoteSectorId < numSectors) {
            targetSector = sectors + (size_t)g_remoteSectorId * SITH_SECTOR_STRIDE;
        }
        if (!targetSector) return false;

        RdVec3 pos = { g_remoteTargetPos[0], g_remoteTargetPos[1], g_remoteTargetPos[2] };
        if (!IsFinite3(g_remoteTargetPos)) {
            pos = ThingPos(localPlayer);
            pos.x += 0.6f;
        }
        RdMat34 rot = ThingLookMat(localPlayer);
        if (g_remotePoseValid) {
            memcpy(&rot.rvec, &g_remoteTargetMat[0], 9 * sizeof(float));
            rot.scale = {0, 0, 0};
        }

        // CRITICAL SAFETY: temporarily detach localPlayer's class_cog / capture_cog / createThing
        // so spawning a visual clone NEVER triggers player class-COG scripts or child spawns!
        void* savedClassCog   = ThingClassCog(localPlayer);
        void* savedCaptureCog = ThingCaptureCog(localPlayer);
        void* savedCreate     = ThingCreateThing(localPlayer);
        ThingClassCog(localPlayer)   = nullptr;
        ThingCaptureCog(localPlayer) = nullptr;
        ThingCreateThing(localPlayer)= nullptr;

        typedef uint8_t* (__cdecl *PFN_Spawn)(void* tmpl, const RdVec3* pos, const RdMat34* rot, void* sector, void* prevThing);
        uint8_t* spawned = ((PFN_Spawn)FN_THING_SPAWN_IN_SECTOR)(localPlayer, &pos, &rot, targetSector, nullptr);

        // Immediately restore localPlayer's pointers!
        ThingClassCog(localPlayer)   = savedClassCog;
        ThingCaptureCog(localPlayer) = savedCaptureCog;
        ThingCreateThing(localPlayer)= savedCreate;

        if (!spawned) {
            DWHD_Log("MP: sithThing_SpawnThingInSector returned NULL");
            return false;
        }

        // Configure remote droid as pure network-driven visual actor
        ThingFlags(spawned)       = (ThingFlags(spawned) | 0x100u) & ~0x20002u;
        ThingType(spawned)        = 2; // SITH_THING_ACTOR (renders 3D droid model, never interferes with local player)
        ThingMoveType(spawned)    = 0; // SITH_MT_NONE (driven smoothly by 60 FPS network interpolation)
        ThingControlType(spawned) = 0; // No local AI or input
        ThingMoveSize(spawned)    = 0.10f; // Compact fallback until remote .drd blueprint sets exact hitbox
        ThingCollideSize(spawned) = 0.10f;
        ThingAttachFlags(spawned) = 0;
        ThingPhysFlags(spawned)   = 0;
        ThingClassCog(spawned)    = nullptr;
        ThingCaptureCog(spawned)  = nullptr;

        g_remoteThing = spawned;
        g_remoteCurPos[0] = pos.x; g_remoteCurPos[1] = pos.y; g_remoteCurPos[2] = pos.z;
        memcpy(g_remoteCurMat, &rot.rvec, 9 * sizeof(float));

        DWHD_Log("MP: Spawned 2eme joueur's 3D droid! thing=0x%p idx=%d sector=%d",
                 spawned, ThingIdx(spawned), SectorId(targetSector));
        char msg[80];
        _snprintf_s(msg, sizeof(msg), _TRUNCATE, "[CO-OP] %s a rejoint la mission!", g_peerName);
        ConsoleNotify(msg);
        return true;
    } __except(EXCEPTION_EXECUTE_HANDLER) {
        DWHD_Log("MP: Exception in SpawnRemoteDroidSafe (safely caught)");
        g_remoteThing = nullptr;
        return false;
    }
#else
    (void)world; (void)localPlayer;
    return false;
#endif
}

static void UpdateRemoteDroidTransform(uint8_t* world, float dt) {
#ifndef DWHD_MP_HEADLESS_TEST
    if (!g_remoteThing || !world || !g_remotePoseValid) return;

    __try {
        if (ThingType(g_remoteThing) == 0 || (ThingFlags(g_remoteThing) & 2)) {
            g_remoteThing = nullptr;
            return;
        }

        // Extrapolate slightly using peer velocity (up to 80ms) for crisp responsiveness
        DWORD ageMs = GetTickCount() - g_remotePoseRxMs;
        float leadSec = (ageMs < 80) ? (ageMs * 0.001f) : 0.08f;
        float goalPos[3] = {
            g_remoteTargetPos[0] + g_remoteTargetVel[0] * leadSec,
            g_remoteTargetPos[1] + g_remoteTargetVel[1] * leadSec,
            g_remoteTargetPos[2] + g_remoteTargetVel[2] * leadSec
        };

        float dSq = DistSq3(g_remoteCurPos, goalPos);
        if (dSq > 16.0f) {
            // Large teleport jump -> snap immediately
            memcpy(g_remoteCurPos, goalPos, sizeof(g_remoteCurPos));
            memcpy(g_remoteCurMat, g_remoteTargetMat, sizeof(g_remoteCurMat));
        } else {
            float alpha = 1.0f - expf(-22.0f * std::max(0.004f, std::min(dt, 0.05f)));
            for (int i = 0; i < 3; ++i) {
                g_remoteCurPos[i] += (goalPos[i] - g_remoteCurPos[i]) * alpha;
            }
            for (int i = 0; i < 9; ++i) {
                g_remoteCurMat[i] += (g_remoteTargetMat[i] - g_remoteCurMat[i]) * alpha;
            }
            OrthonormalizeMat3(g_remoteCurMat);
        }

        // Update sector if changed
        uint32_t numSectors = WorldNumSectors(world);
        uint8_t* sectors = WorldSectors(world);
        if (sectors && g_remoteSectorId >= 0 && (uint32_t)g_remoteSectorId < numSectors) {
            uint8_t* wantSector = sectors + (size_t)g_remoteSectorId * SITH_SECTOR_STRIDE;
            if (ThingSector(g_remoteThing) != wantSector) {
                if (ThingSector(g_remoteThing)) {
                    ((void(__cdecl*)(void*))FN_THING_LEAVE_SECTOR)(g_remoteThing);
                }
                ((void(__cdecl*)(void*, void*, int, int))FN_THING_ENTER_SECTOR)(g_remoteThing, wantSector, 1, 0);
            }
        }

        RdVec3 pos = { g_remoteCurPos[0], g_remoteCurPos[1], g_remoteCurPos[2] };
        RdMat34 rot = {};
        memcpy(&rot.rvec, g_remoteCurMat, 9 * sizeof(float));
        ((void(__cdecl*)(void*, const RdVec3*, const RdMat34*))FN_THING_SET_POS_AND_ROT)(g_remoteThing, &pos, &rot);

        // Co-op v2: replay remote droid's puppet animations (walking legs, spinning wheels, tools!)
        if (g_remoteAnimSeq != g_remoteAppliedAnimSeq && g_remoteAnimSub < 44) {
            g_remoteAppliedAnimSeq = g_remoteAnimSeq;
            if (ThingAnimClass(g_remoteThing) && ThingRdPuppet(g_remoteThing) && ThingSithPuppet(g_remoteThing)) {
                uint8_t* rPup = ThingSithPuppet(g_remoteThing);
                *(int32_t*)(rPup + 0x08) = (int32_t)g_remoteAnimMajor;
                *(int32_t*)(rPup + 0x0C) = (int32_t)g_remoteAnimSub;
                int trk = CallOrig_PuppetPlayMode(g_remoteThing, (int)g_remoteAnimSub, 0);
                // Track locomotion loops in currentTrack (+0x1C) so transitioning WALK -> STAND
                // cleanly removes the previous looping track!
                if (trk >= 0 && g_remoteAnimSub != 9 && g_remoteAnimSub != 10) {
                    *(int32_t*)(rPup + 0x1C) = trk;
                }
            }
        }
    } __except(EXCEPTION_EXECUTE_HANDLER) {
        DWHD_Log("MP: Exception in UpdateRemoteDroidTransform (safely caught)");
        g_remoteThing = nullptr;
    }
#else
    (void)world; (void)dt;
#endif
}

// =========================================================================
// Shared Co-op Mission Objectives (bins 1..9) & Key Collectibles (bins 32..36)
// Keeps private bins (10..12 droid caps, 15..18 consumables, 20..21 battery) untouched!
// =========================================================================
static const int kSharedGoalBins[MP_SHARED_GOAL_BINS] = {
    1, 2, 3, 4, 5, 6, 7, 8, 9,   // objective1..objective8 + advisory
    32, 33, 34, 35, 36           // phrik nugget, data disk, crystal 1/2/3
};

static void RefreshLocalHudInventory() {
#ifndef DWHD_MP_HEADLESS_TEST
    if (!g_addr.fnWidgetDispatch) return;
    struct DWWidgetMsg { uint32_t code; void* pSender; uint32_t param; void* pTarget; };
    DWWidgetMsg msg = { 0x1F4Bu, nullptr, 0u, nullptr };
    typedef void (__fastcall *PFN_Dispatch)(void* msgECX, void* dummyEDX, void* pOverride);
    ((PFN_Dispatch)g_addr.fnWidgetDispatch)(&msg, nullptr, nullptr);
#endif
}

static void BroadcastObjectivesIfNeeded(uint8_t* localPlayer, DWORD now) {
#ifndef DWHD_MP_HEADLESS_TEST
    if (!g_connected || !g_hasPeerAddr || !g_localInMission || !g_remoteInMission) return;
    if (g_localLevelHash == 0 || g_localLevelHash != g_remoteLevelHash || !localPlayer) return;
    if (!g_addr.fnInvGet) return;
    if ((now - g_lastGoalTxMs) < 250) return; // 4 Hz reliable state sync (immune to packet drops!)
    g_lastGoalTxMs = now;

    __try {
        typedef float (__cdecl *PFN_InvGet)(void*, int);
        PFN_InvGet fnGet = (PFN_InvGet)g_addr.fnInvGet;

        MPObjectiveSyncPacket pkt = {};
        pkt.hdr.magic = MP_MAGIC;
        pkt.hdr.version = MP_PROTO_VER;
        pkt.hdr.type = MP_PKT_OBJ_GOALS;
        pkt.hdr.seq = ++g_txSeq;
        pkt.hdr.timestampMs = now;
        pkt.hdr.echoTimestampMs = g_lastEchoPeerTs;
        pkt.levelHash = g_localLevelHash;

        bool anyNonZero = false;
        for (uint32_t i = 0; i < MP_SHARED_GOAL_BINS; ++i) {
            float v = fnGet(localPlayer, kSharedGoalBins[i]);
            if (isfinite(v) && v > 0.0f) {
                pkt.values[i] = v;
                anyNonZero = true;
            }
        }
        if (anyNonZero) {
            SendRawPacket(&pkt, sizeof(pkt), g_peerAddr);
        }
    } __except(EXCEPTION_EXECUTE_HANDLER) {
    }
#else
    (void)localPlayer; (void)now;
#endif
}

static void ApplyRemoteObjectiveSync(const MPObjectiveSyncPacket& pkt) {
#ifndef DWHD_MP_HEADLESS_TEST
    if (!g_localInMission || pkt.levelHash == 0 || pkt.levelHash != g_localLevelHash) return;
    if (!g_addr.fnInvGet || !g_addr.fnInvSet) return;

    uint8_t* world = *(uint8_t**)ADDR_SITH_CUR_WORLD;
    uint8_t* localPlayer = *(uint8_t**)ADDR_SITH_LOCAL_PLAYER;
    if (!world || world != g_trackedWorld || !localPlayer) return;

    __try {
        typedef float (__cdecl *PFN_InvGet)(void*, int);
        typedef void  (__cdecl *PFN_InvSet)(void*, int, float);
        typedef void  (__cdecl *PFN_InvAvail)(void*, int, int);
        PFN_InvGet   fnGet   = (PFN_InvGet)g_addr.fnInvGet;
        PFN_InvSet   fnSet   = (PFN_InvSet)g_addr.fnInvSet;
        PFN_InvAvail fnAvail = (PFN_InvAvail)g_addr.fnInvSetAvail;

        bool anyUpdated = false;
        int  firstUpdatedBin = -1;
        for (uint32_t i = 0; i < MP_SHARED_GOAL_BINS; ++i) {
            float remVal = pkt.values[i];
            if (!isfinite(remVal) || remVal <= 0.0f || remVal > 10000.0f) continue;

            int bin = kSharedGoalBins[i];
            float curVal = fnGet(localPlayer, bin);
            if (!isfinite(curVal)) curVal = 0.0f;

            if (remVal > curVal + 0.001f) {
                fnSet(localPlayer, bin, remVal);
                if (bin >= 32 && fnAvail) {
                    fnAvail(localPlayer, bin, 1);
                }
                anyUpdated = true;
                if (firstUpdatedBin < 0) firstUpdatedBin = bin;
                DWHD_Log("MP: Synced shared Co-op objective/item bin=%d (%.1f -> %.1f) from %s!",
                         bin, curVal, remVal, g_peerName);
            }
        }

        if (anyUpdated) {
            RefreshLocalHudInventory();
            SetToast("Objectif valide en Co-op par %s!", g_peerName);
            char msg[80];
            _snprintf_s(msg, sizeof(msg), _TRUNCATE, "[CO-OP] Objectif valide par %s!", g_peerName);
            ConsoleNotify(msg);
        }
    } __except(EXCEPTION_EXECUTE_HANDLER) {
        DWHD_Log("MP: Exception in ApplyRemoteObjectiveSync (safely caught)");
    }
#else
    (void)pkt;
#endif
}

// =========================================================================
// Dynamic World Object Sync (Crates, Blocks, Doors, Moving Platforms)
// =========================================================================
static bool IsSyncableDynamicThing(uint8_t* t, uint8_t* localPlayer) {
    if (!t || t == localPlayer || t == g_remoteThing) return false;
    int32_t type = ThingType(t);
    if (type == 0) return false;
    if (ThingFlags(t) & 2) return false; // deleted
    int32_t mt = ThingMoveType(t);
    // Sync physics objects (1: pushable crates/blocks) and path movers (2: doors/elevators/platforms)
    return (mt == 1 || mt == 2);
}

static void BroadcastDynamicObjectsIfNeeded(uint8_t* world, uint8_t* localPlayer, DWORD now) {
#ifndef DWHD_MP_HEADLESS_TEST
    if (!g_cfg.mpSyncObjects || !g_connected || !g_hasPeerAddr) return;
    if (!g_localInMission || !g_remoteInMission || g_localLevelHash != g_remoteLevelHash) return;
    if ((now - g_lastObjTxMs) < 50) return; // 20 Hz
    g_lastObjTxMs = now;

    __try {
        int32_t maxIdx = WorldMaxThingIdx(world);
        uint8_t* things = WorldThings(world);
        if (!things || maxIdx < 0 || maxIdx > 2048) return;

        if ((int32_t)g_objCache.size() <= maxIdx) {
            g_objCache.resize((size_t)maxIdx + 1);
            for (auto& c : g_objCache) { memset(&c, 0, sizeof(c)); }
        }

        const float lp[3] = { ThingPos(localPlayer).x, ThingPos(localPlayer).y, ThingPos(localPlayer).z };
        MPObjDeltaPacket pkt = {};
        pkt.hdr.magic = MP_MAGIC;
        pkt.hdr.version = MP_PROTO_VER;
        pkt.hdr.type = MP_PKT_OBJ_DELTA;
        pkt.hdr.seq = ++g_txSeq;
        pkt.hdr.timestampMs = now;
        pkt.hdr.echoTimestampMs = g_lastEchoPeerTs;
        pkt.levelHash = g_localLevelHash;
        pkt.count = 0;

        for (int32_t i = 0; i <= maxIdx; ++i) {
            uint8_t* t = things + (size_t)i * SITH_THING_STRIDE;
            if (!IsSyncableDynamicThing(t, localPlayer)) continue;

            TrackedObjState& cache = g_objCache[i];
            // Don't re-broadcast an object we just received remotely within 150ms
            if ((now - cache.lastRemoteApplyMs) < 150) continue;

            RdVec3 pos = ThingPos(t);
            RdMat34& lm = ThingLookMat(t);
            uint8_t* sec = ThingSector(t);
            int32_t sid = sec ? SectorId(sec) : -1;

            float curPos[3] = { pos.x, pos.y, pos.z };
            if (!cache.initialized) {
                memcpy(cache.pos, curPos, sizeof(curPos));
                memcpy(cache.lookMat, &lm.rvec, 9 * sizeof(float));
                cache.sectorId = sid;
                cache.initialized = true;
                continue;
            }

            // Did this object move meaningfully?
            float movedSq = DistSq3(curPos, cache.pos);
            float rotDiff = fabsf(lm.lvec.x - cache.lookMat[3]) + fabsf(lm.lvec.y - cache.lookMat[4]) + fabsf(lm.lvec.z - cache.lookMat[5]);
            if (movedSq < 0.0004f && rotDiff < 0.01f && sid == cache.sectorId) continue;

            // Proximity authority: Host owns everything by default, EXCEPT when Client is clearly closer to a physics crate!
            float dLocalSq = DistSq3(curPos, lp);
            float dRemoteSq = g_remotePoseValid ? DistSq3(curPos, g_remoteTargetPos) : 99999.0f;
            bool shouldSend = false;
            if (g_mode == MPMode::Host) {
                shouldSend = (ThingMoveType(t) == 2) || (dLocalSq <= dRemoteSq + 0.5f);
            } else if (g_mode == MPMode::Client) {
                shouldSend = (ThingMoveType(t) == 1) && (dLocalSq < dRemoteSq - 0.1f) && (dLocalSq < 16.0f);
            }

            memcpy(cache.pos, curPos, sizeof(curPos));
            memcpy(cache.lookMat, &lm.rvec, 9 * sizeof(float));
            cache.sectorId = sid;

            if (shouldSend && pkt.count < MP_MAX_SYNC_OBJ) {
                MPSyncObjEntry& e = pkt.entries[pkt.count++];
                e.thingIdx = (int16_t)i;
                e.sectorId = (int16_t)sid;
                memcpy(e.pos, curPos, sizeof(curPos));
                memcpy(e.lookMat, &lm.rvec, 9 * sizeof(float));
                RdVec3 vel = ThingVel(t);
                e.vel[0] = vel.x; e.vel[1] = vel.y; e.vel[2] = vel.z;
            }
        }

        if (pkt.count > 0) {
            int bytes = (int)(offsetof(MPObjDeltaPacket, entries) + pkt.count * sizeof(MPSyncObjEntry));
            SendRawPacket(&pkt, bytes, g_peerAddr);
        }
    } __except(EXCEPTION_EXECUTE_HANDLER) {
    }
#else
    (void)world; (void)localPlayer; (void)now;
#endif
}

static void ApplyRemoteObjDelta(const MPObjDeltaPacket& pkt, DWORD now) {
#ifndef DWHD_MP_HEADLESS_TEST
    if (!g_cfg.mpSyncObjects || !g_localInMission) return;
    if (pkt.levelHash != g_localLevelHash || pkt.count == 0 || pkt.count > MP_MAX_SYNC_OBJ) return;

    uint8_t* world = *(uint8_t**)ADDR_SITH_CUR_WORLD;
    uint8_t* localPlayer = *(uint8_t**)ADDR_SITH_LOCAL_PLAYER;
    if (!world || world != g_trackedWorld || !localPlayer) return;

    __try {
        int32_t maxIdx = WorldMaxThingIdx(world);
        uint8_t* things = WorldThings(world);
        uint32_t numSectors = WorldNumSectors(world);
        uint8_t* sectors = WorldSectors(world);
        if (!things || maxIdx < 0) return;

        if ((int32_t)g_objCache.size() <= maxIdx) {
            g_objCache.resize((size_t)maxIdx + 1);
            for (auto& c : g_objCache) { memset(&c, 0, sizeof(c)); }
        }

        for (uint8_t k = 0; k < pkt.count; ++k) {
            const MPSyncObjEntry& e = pkt.entries[k];
            if (e.thingIdx < 0 || e.thingIdx > maxIdx) continue;
            if (!IsFinite3(e.pos) || !IsFinite9(e.lookMat)) continue;

            uint8_t* t = things + (size_t)e.thingIdx * SITH_THING_STRIDE;
            if (!IsSyncableDynamicThing(t, localPlayer)) continue;

            if (sectors && e.sectorId >= 0 && (uint32_t)e.sectorId < numSectors) {
                uint8_t* wantSec = sectors + (size_t)e.sectorId * SITH_SECTOR_STRIDE;
                if (ThingSector(t) != wantSec) {
                    if (ThingSector(t)) {
                        ((void(__cdecl*)(void*))FN_THING_LEAVE_SECTOR)(t);
                    }
                    ((void(__cdecl*)(void*, void*, int, int))FN_THING_ENTER_SECTOR)(t, wantSec, 1, 0);
                }
            }

            RdVec3 pos = { e.pos[0], e.pos[1], e.pos[2] };
            RdMat34 rot = {};
            memcpy(&rot.rvec, e.lookMat, 9 * sizeof(float));
            ((void(__cdecl*)(void*, const RdVec3*, const RdMat34*))FN_THING_SET_POS_AND_ROT)(t, &pos, &rot);
            if (ThingMoveType(t) == 1 && IsFinite3(e.vel)) {
                ThingVel(t) = { e.vel[0], e.vel[1], e.vel[2] };
            }

            TrackedObjState& cache = g_objCache[e.thingIdx];
            memcpy(cache.pos, e.pos, sizeof(e.pos));
            memcpy(cache.lookMat, e.lookMat, 9 * sizeof(float));
            cache.sectorId = e.sectorId;
            cache.initialized = true;
            cache.lastRemoteApplyMs = now;
        }
    } __except(EXCEPTION_EXECUTE_HANDLER) {
    }
#else
    (void)pkt; (void)now;
#endif
}

static void ApplyRemoteDoorMove(const MPDoorMovePacket& pkt, DWORD now) {
    g_doorMovesRx++;
#ifndef DWHD_MP_HEADLESS_TEST
    if (!g_cfg.mpSyncObjects || !g_localInMission) return;
    if (pkt.levelHash != g_localLevelHash) return;
    if (!isfinite(pkt.speed) || pkt.speed <= 0.0f || pkt.speed > 200.0f) return;

    uint8_t* world = *(uint8_t**)ADDR_SITH_CUR_WORLD;
    if (!world || world != g_trackedWorld) return;

    __try {
        int32_t maxIdx = WorldMaxThingIdx(world);
        uint8_t* things = WorldThings(world);
        if (!things || pkt.thingIdx < 0 || pkt.thingIdx > maxIdx) return;

        uint8_t* t = things + (size_t)pkt.thingIdx * SITH_THING_STRIDE;
        if (ThingType(t) == 0 || (ThingFlags(t) & 2) || ThingMoveType(t) != 2) return;
        if (pkt.goalFrame < 0 || (uint32_t)pkt.goalFrame >= ThingTrackFrames(t)) return;

        // Suppress echo back to peer
        IsRecentDuplicate(g_recentDoors, g_recentDoorCursor, pkt.thingIdx, pkt.goalFrame, 0, now, 120);
        g_applyingRemoteDoor = true;
        CallOrig_TrackMoveToFrame(t, pkt.goalFrame, pkt.speed);
        g_applyingRemoteDoor = false;
    } __except(EXCEPTION_EXECUTE_HANDLER) {
        g_applyingRemoteDoor = false;
    }
#else
    (void)pkt; (void)now;
#endif
}

static void ApplyRemoteCogEvent(const MPCogEventPacket& pkt, DWORD now) {
    g_cogEventsRx++;
#ifndef DWHD_MP_HEADLESS_TEST
    if (!g_cfg.mpSyncObjects || !g_localInMission) return;
    if (pkt.levelHash != g_localLevelHash) return;
    if (pkt.cogIdx < 0 || (pkt.cogIdx & 0x8000)) return; // mission-world COGs only

    uint8_t* world = *(uint8_t**)ADDR_SITH_CUR_WORLD;
    if (!world || world != g_trackedWorld) return;

    __try {
        uint32_t numCogs = WorldNumCogs(world);
        uint8_t* cogs = WorldCogs(world);
        if (!cogs || (uint32_t)pkt.cogIdx >= numCogs) return;

        uint8_t* cog = cogs + (size_t)pkt.cogIdx * SITH_COG_STRIDE;
        int32_t srcIdx = pkt.sourceIdx;
        // Remap remote peer's local player thing index to their spawned remote droid (or local player)
        if (pkt.sourceType == 3 && srcIdx == g_remotePeerLocalThingIdx) {
            if (g_remoteThing) {
                srcIdx = ThingIdx(g_remoteThing);
            } else if (g_trackedLocalPlayer) {
                srcIdx = ThingIdx(g_trackedLocalPlayer);
            }
        }

        IsRecentDuplicate(g_recentCogs, g_recentCogCursor, pkt.cogIdx, pkt.msgId, pkt.senderIdx, now, 120);
        g_applyingRemoteCog = true;
        CallOrig_CogSendMessageEx(cog, pkt.msgId, pkt.senderType, pkt.senderIdx,
                                  pkt.sourceType, srcIdx, pkt.linkId,
                                  pkt.params[0], pkt.params[1], pkt.params[2], pkt.params[3]);
        g_applyingRemoteCog = false;
    } __except(EXCEPTION_EXECUTE_HANDLER) {
        g_applyingRemoteCog = false;
    }
#else
    (void)pkt; (void)now;
#endif
}

bool MP_ShouldSuppressRemoteFreeze() {
    if (g_applyingRemoteCog) {
        g_suppressedRemoteFreezes++;
        g_suppressedRemoteFreezeMs = GetTickCount();
        DWHD_Log("MP: Suppressed dwFreezePlayer() from 2eme joueur's COG (local player stays free to move! pending=%d)",
                 g_suppressedRemoteFreezes);
        return true;
    }
    return false;
}

bool MP_ConsumeSuppressedRemoteUnfreeze() {
    if (g_suppressedRemoteFreezes > 0) {
        if ((GetTickCount() - g_suppressedRemoteFreezeMs) > 5000) {
            g_suppressedRemoteFreezes = 0;
            return false;
        }
        g_suppressedRemoteFreezes--;
        return true;
    }
    return false;
}

void MP_OnLocalPuppetPlayMode(void* thing, int subMode) {
#ifndef DWHD_MP_HEADLESS_TEST
    if (g_mode == MPMode::Off || !g_localInMission || !thing || thing != g_trackedLocalPlayer) return;
    if (subMode < 0 || subMode >= 44) return;
    __try {
        uint8_t* t = (uint8_t*)thing;
        uint8_t major = 0;
        if (ThingSithPuppet(t)) {
            int32_t m = *(int32_t*)(ThingSithPuppet(t) + 0x08);
            if (m >= 0 && m < 16) major = (uint8_t)m;
        }

        DWORD now = GetTickCount();
        // Tool arm reach (S key: subModes 9 & 10) and other one-shot actions (>= 7)
        // must ALWAYS fire (even when repeated) and be transmitted immediately!
        bool isAction = (subMode >= 7);
        if (isAction) {
            g_localAnimMajor = major;
            g_localAnimSub = (uint8_t)subMode;
            g_localAnimSeq++;
            g_localActionHoldUntilMs = now + 180;

            if (g_connected && g_hasPeerAddr) {
                MPPuppetAnimPacket pkt = {};
                pkt.hdr.magic = MP_MAGIC;
                pkt.hdr.version = MP_PROTO_VER;
                pkt.hdr.type = MP_PKT_PUPPET_ANIM;
                pkt.hdr.seq = ++g_txSeq;
                pkt.hdr.timestampMs = now;
                pkt.hdr.echoTimestampMs = g_lastEchoPeerTs;
                pkt.levelHash = g_localLevelHash;
                pkt.majorMode = major;
                pkt.subMode = (uint8_t)subMode;
                pkt.animSeq = g_localAnimSeq;
                SendRawPacket(&pkt, sizeof(pkt), g_peerAddr);
            }
            return;
        }

        // Don't let locomotion (stand/walk) immediately overwrite a fresh arm action in PLAYER_STATE
        if (g_localActionHoldUntilMs && (int32_t)(g_localActionHoldUntilMs - now) > 0) {
            return;
        }

        if (major != g_localAnimMajor || (uint8_t)subMode != g_localAnimSub) {
            g_localAnimMajor = major;
            g_localAnimSub = (uint8_t)subMode;
            g_localAnimSeq++;
        }
    } __except(EXCEPTION_EXECUTE_HANDLER) {
    }
#else
    (void)thing; (void)subMode;
#endif
}

void MP_OnLocalDoorMove(void* thing, int goalFrame, float speed) {
#ifndef DWHD_MP_HEADLESS_TEST
    if (g_applyingRemoteDoor || !g_cfg.mpSyncObjects || !g_connected || !g_hasPeerAddr) return;
    if (!g_localInMission || !g_remoteInMission || g_localLevelHash != g_remoteLevelHash || !thing) return;
    __try {
        uint8_t* t = (uint8_t*)thing;
        if (ThingMoveType(t) != 2) return;
        int32_t tidx = ThingIdx(t);
        DWORD now = GetTickCount();
        if (IsRecentDuplicate(g_recentDoors, g_recentDoorCursor, tidx, goalFrame, 0, now, 80)) return;

        MPDoorMovePacket pkt = {};
        pkt.hdr.magic = MP_MAGIC;
        pkt.hdr.version = MP_PROTO_VER;
        pkt.hdr.type = MP_PKT_DOOR_MOVE;
        pkt.hdr.seq = ++g_txSeq;
        pkt.hdr.timestampMs = now;
        pkt.hdr.echoTimestampMs = g_lastEchoPeerTs;
        pkt.levelHash = g_localLevelHash;
        pkt.thingIdx = tidx;
        pkt.goalFrame = goalFrame;
        pkt.speed = speed;
        SendRawPacket(&pkt, sizeof(pkt), g_peerAddr);
    } __except(EXCEPTION_EXECUTE_HANDLER) {
    }
#else
    (void)thing; (void)goalFrame; (void)speed;
#endif
}

static bool IsSyncableCogMsg(int msgId) {
    // Sync interactive switches/doors (ACTIVATED=1), hit targets (DAMAGED=4), and mission puzzle USER0..7 (25..32)
    return (msgId == 1 || msgId == 4 || (msgId >= 25 && msgId <= 32));
}

void MP_OnLocalCogMessage(void* cog, int msgId, int senderType, int senderIdx,
                          int sourceType, int sourceIdx, int linkId,
                          float p0, float p1, float p2, float p3) {
#ifndef DWHD_MP_HEADLESS_TEST
    if (g_applyingRemoteCog || !g_cfg.mpSyncObjects || !g_connected || !g_hasPeerAddr) return;
    if (!g_localInMission || !g_remoteInMission || g_localLevelHash != g_remoteLevelHash || !cog) return;
    if (!IsSyncableCogMsg(msgId)) return;

    __try {
        int32_t cidx = CogIdx((const uint8_t*)cog);
        if (cidx < 0 || (cidx & 0x8000)) return; // only mission-world COGs
        DWORD now = GetTickCount();
        if (IsRecentDuplicate(g_recentCogs, g_recentCogCursor, cidx, msgId, senderIdx, now, 80)) return;

        MPCogEventPacket pkt = {};
        pkt.hdr.magic = MP_MAGIC;
        pkt.hdr.version = MP_PROTO_VER;
        pkt.hdr.type = MP_PKT_COG_EVENT;
        pkt.hdr.seq = ++g_txSeq;
        pkt.hdr.timestampMs = now;
        pkt.hdr.echoTimestampMs = g_lastEchoPeerTs;
        pkt.levelHash = g_localLevelHash;
        pkt.cogIdx = cidx;
        pkt.msgId = msgId;
        pkt.senderType = senderType;
        pkt.senderIdx = senderIdx;
        pkt.sourceType = sourceType;
        pkt.sourceIdx = sourceIdx;
        pkt.linkId = linkId;
        pkt.params[0] = p0; pkt.params[1] = p1; pkt.params[2] = p2; pkt.params[3] = p3;
        SendRawPacket(&pkt, sizeof(pkt), g_peerAddr);
    } __except(EXCEPTION_EXECUTE_HANDLER) {
    }
#else
    (void)cog; (void)msgId; (void)senderType; (void)senderIdx;
    (void)sourceType; (void)sourceIdx; (void)linkId;
    (void)p0; (void)p1; (void)p2; (void)p3;
#endif
}

// =========================================================================
// UDP Networking Poll (Works both in Menus and in 3D Missions!)
// =========================================================================
static void SetPeerAddress(const sockaddr_in& from) {
    g_peerIsSteam = false;
    g_peerIsPurrNet = false;
    g_peerSteamId = 0;
    g_peerAddr = from;
    g_hasPeerAddr = true;
    const char* ip = inet_ntoa(from.sin_addr);
    if (ip) strncpy_s(g_peerIPStr, ip, _TRUNCATE);
}

#ifndef DWHD_MP_HEADLESS_TEST
static void SetPeerSteam(uint64_t steamId) {
    g_peerIsSteam = true;
    g_peerIsPurrNet = false;
    g_peerSteamId = steamId;
    g_hasPeerAddr = true;
    strncpy_s(g_peerIPStr, "Steam P2P", _TRUNCATE);
}

static void SetPeerPurrNet() {
    g_peerIsSteam = false;
    g_peerIsPurrNet = true;
    g_peerSteamId = 0;
    g_hasPeerAddr = true;
    strncpy_s(g_peerIPStr, "PurrNet", _TRUNCATE);
}

static void SendHelloPacketPurrNet(MPPacketType type, DWORD now) {
    MPDiscoverPacket pkt = {};
    pkt.hdr.magic = MP_MAGIC;
    pkt.hdr.version = MP_PROTO_VER;
    pkt.hdr.type = (uint8_t)type;
    pkt.hdr.seq = ++g_txSeq;
    pkt.hdr.timestampMs = now;
    pkt.hdr.echoTimestampMs = g_lastEchoPeerTs;
    strncpy_s(pkt.playerName, g_cfg.mpPlayerName, _TRUNCATE);
    strncpy_s(pkt.levelName, g_localLevelName, _TRUNCATE);
    PurrNet_Send(&pkt, sizeof(pkt));
}

static void SendHelloPacketSteam(MPPacketType type, uint64_t steamId, DWORD now) {
    MPDiscoverPacket pkt = {};
    pkt.hdr.magic = MP_MAGIC;
    pkt.hdr.version = MP_PROTO_VER;
    pkt.hdr.type = (uint8_t)type;
    pkt.hdr.seq = ++g_txSeq;
    pkt.hdr.timestampMs = now;
    pkt.hdr.echoTimestampMs = g_lastEchoPeerTs;
    strncpy_s(pkt.playerName, g_cfg.mpPlayerName, _TRUNCATE);
    strncpy_s(pkt.levelName, g_localLevelName, _TRUNCATE);
    Steam_SendP2P(steamId, &pkt, sizeof(pkt), true);
}
#endif

static void SendHelloPacket(MPPacketType type, const sockaddr_in& to, DWORD now) {
    MPDiscoverPacket pkt = {};
    pkt.hdr.magic = MP_MAGIC;
    pkt.hdr.version = MP_PROTO_VER;
    pkt.hdr.type = (uint8_t)type;
    pkt.hdr.seq = ++g_txSeq;
    pkt.hdr.timestampMs = now;
    pkt.hdr.echoTimestampMs = g_lastEchoPeerTs;
    strncpy_s(pkt.playerName, g_cfg.mpPlayerName, _TRUNCATE);
    strncpy_s(pkt.levelName, g_localLevelName, _TRUNCATE);
    SendRawPacket(&pkt, sizeof(pkt), to);
}

static void SendPlayerStatePacket(DWORD now) {
    if (!g_hasPeerAddr) return;
    if (!g_peerIsSteam && !g_peerIsPurrNet && g_sock == INVALID_SOCKET) return;

    MPPlayerStatePacket pkt = {};
    pkt.hdr.magic = MP_MAGIC;
    pkt.hdr.version = MP_PROTO_VER;
    pkt.hdr.type = MP_PKT_PLAYER_STATE;
    pkt.hdr.seq = ++g_txSeq;
    pkt.hdr.timestampMs = now;
    pkt.hdr.echoTimestampMs = g_lastEchoPeerTs;
    pkt.levelHash = g_localLevelHash;
    strncpy_s(pkt.levelName, g_localLevelName, _TRUNCATE);
    strncpy_s(pkt.playerName, g_cfg.mpPlayerName, _TRUNCATE);
    pkt.inMission = g_localInMission ? 1 : 0;
    pkt.animMajor = g_localAnimMajor;
    pkt.animSub = g_localAnimSub;
    pkt.animSeq = g_localAnimSeq;
    pkt.localThingIdx = -1;
    pkt.sectorId = -1;

#ifndef DWHD_MP_HEADLESS_TEST
    if (g_localInMission && g_trackedLocalPlayer) {
        __try {
            RdVec3 pos = ThingPos(g_trackedLocalPlayer);
            RdMat34& lm = ThingLookMat(g_trackedLocalPlayer);
            RdVec3 vel = ThingVel(g_trackedLocalPlayer);
            uint8_t* sec = ThingSector(g_trackedLocalPlayer);
            pkt.localThingIdx = (int16_t)ThingIdx(g_trackedLocalPlayer);
            pkt.pos[0] = pos.x; pkt.pos[1] = pos.y; pkt.pos[2] = pos.z;
            memcpy(pkt.lookMat, &lm.rvec, 9 * sizeof(float));
            pkt.vel[0] = vel.x; pkt.vel[1] = vel.y; pkt.vel[2] = vel.z;
            pkt.sectorId = sec ? SectorId(sec) : -1;
        } __except(EXCEPTION_EXECUTE_HANDLER) {
            pkt.inMission = 0;
        }
    }
#endif

    SendRawPacket(&pkt, sizeof(pkt), g_peerAddr);
}

static void HandleIncomingPacket(const uint8_t* buf, int n, int transportKind, uint64_t steamId, const sockaddr_in& from, DWORD now) {
    if (n < (int)sizeof(MPPacketHeader)) return;

    const MPPacketHeader* hdr = (const MPPacketHeader*)buf;
    if (hdr->magic != MP_MAGIC || hdr->version != MP_PROTO_VER) return;

    g_lastEchoPeerTs = hdr->timestampMs;
    if (hdr->echoTimestampMs != 0 && (int32_t)(now - hdr->echoTimestampMs) >= 0) {
        DWORD rtt = now - hdr->echoTimestampMs;
        if (rtt < 5000) {
            g_pingMs = (g_pingMs == 0) ? (int)rtt : (g_pingMs * 3 + (int)rtt) / 4;
        }
    }

    auto bindPeer = [&]() {
#ifndef DWHD_MP_HEADLESS_TEST
        if (transportKind == 1) { SetPeerSteam(steamId); return; }
        if (transportKind == 2) { SetPeerPurrNet(); return; }
#endif
        SetPeerAddress(from);
    };
    auto replyHello = [&](MPPacketType t) {
#ifndef DWHD_MP_HEADLESS_TEST
        if (transportKind == 1) { SendHelloPacketSteam(t, steamId, now); return; }
        if (transportKind == 2) { SendHelloPacketPurrNet(t, now); return; }
#endif
        SendHelloPacket(t, from, now);
    };

    switch (hdr->type) {
        case MP_PKT_DISCOVER: {
            if (g_mode == MPMode::Host && n >= (int)sizeof(MPDiscoverPacket)) {
                const MPDiscoverPacket* dp = (const MPDiscoverPacket*)buf;
                if (dp->playerName[0]) CopyFixedStr(g_peerName, dp->playerName);
                replyHello(MP_PKT_DISCOVER_ACK);
            }
            break;
        }
        case MP_PKT_DISCOVER_ACK: {
            if (g_mode == MPMode::Client && !g_connected && n >= (int)sizeof(MPDiscoverPacket)) {
                const MPDiscoverPacket* dp = (const MPDiscoverPacket*)buf;
                bindPeer();
                if (dp->playerName[0]) CopyFixedStr(g_peerName, dp->playerName);
                replyHello(MP_PKT_HELLO);
                SetToast("Hote trouve (%s - %s)!", g_peerName, g_peerIPStr);
            }
            break;
        }
        case MP_PKT_HELLO: {
            if (n >= (int)sizeof(MPDiscoverPacket)) {
                const MPDiscoverPacket* dp = (const MPDiscoverPacket*)buf;
                bool wasConnected = g_connected;
                g_byeQuarantineUntilMs = 0; // explicit (re)join handshake
                bindPeer();
                if (dp->playerName[0]) CopyFixedStr(g_peerName, dp->playerName);
                g_connected = true;
                g_lastRxMs = now;
                replyHello(MP_PKT_HELLO_ACK);
                if (!wasConnected) {
                    SetToast("%s est connecte (%s)!", g_peerName, g_peerIPStr);
                }
            }
            break;
        }
        case MP_PKT_HELLO_ACK: {
            if (n >= (int)sizeof(MPDiscoverPacket)) {
                const MPDiscoverPacket* dp = (const MPDiscoverPacket*)buf;
                bool wasConnected = g_connected;
                bindPeer();
                if (dp->playerName[0]) CopyFixedStr(g_peerName, dp->playerName);
                g_connected = true;
                g_lastRxMs = now;
                if (!wasConnected) {
                    SetToast("Connecte a %s (%s)!", g_peerName, g_peerIPStr);
                }
            }
            break;
        }
        case MP_PKT_PLAYER_STATE: {
            if (n >= (int)sizeof(MPPlayerStatePacket)) {
                const MPPlayerStatePacket* ps = (const MPPlayerStatePacket*)buf;
                bool wasConnected = g_connected;
                if (!wasConnected && g_byeQuarantineUntilMs && (int32_t)(g_byeQuarantineUntilMs - now) > 0) break;
                if (g_mode == MPMode::Host || !g_hasPeerAddr) {
                    bindPeer();
                }
                g_connected = true;
                g_lastRxMs = now;
                if (ps->playerName[0]) CopyFixedStr(g_peerName, ps->playerName);
                g_remoteInMission = (ps->inMission != 0);
                g_remoteLevelHash = ps->levelHash;
                CopyFixedStr(g_remoteLevelName, ps->levelName);

                if (g_remoteInMission && IsFinite3(ps->pos) && IsFinite9(ps->lookMat)) {
                    memcpy(g_remoteTargetPos, ps->pos, sizeof(g_remoteTargetPos));
                    memcpy(g_remoteTargetMat, ps->lookMat, sizeof(g_remoteTargetMat));
                    OrthonormalizeMat3(g_remoteTargetMat);
                    if (IsFinite3(ps->vel)) {
                        memcpy(g_remoteTargetVel, ps->vel, sizeof(g_remoteTargetVel));
                    } else {
                        g_remoteTargetVel[0] = g_remoteTargetVel[1] = g_remoteTargetVel[2] = 0.0f;
                    }
                    g_remoteSectorId = ps->sectorId;
                    g_remoteAnimMajor = ps->animMajor;
                    g_remoteAnimSub = ps->animSub;
                    g_remoteAnimSeq = ps->animSeq;
                    g_remotePeerLocalThingIdx = ps->localThingIdx;
                    g_remotePoseRxMs = now;
                    if (!g_remotePoseValid) {
                        memcpy(g_remoteCurPos, g_remoteTargetPos, sizeof(g_remoteCurPos));
                        memcpy(g_remoteCurMat, g_remoteTargetMat, sizeof(g_remoteCurMat));
                        g_remotePoseValid = true;
                    }
                }
                if (!wasConnected) {
                    SetToast("Connecte a %s (%s)!", g_peerName, g_peerIPStr);
                }
            }
            break;
        }
        case MP_PKT_OBJ_DELTA: {
            if (n >= (int)offsetof(MPObjDeltaPacket, entries)) {
                const MPObjDeltaPacket* op = (const MPObjDeltaPacket*)buf;
                if (op->count <= MP_MAX_SYNC_OBJ &&
                    n >= (int)(offsetof(MPObjDeltaPacket, entries) + (size_t)op->count * sizeof(MPSyncObjEntry))) {
                    g_lastRxMs = now;
                    ApplyRemoteObjDelta(*op, now);
                }
            }
            break;
        }
        case MP_PKT_DOOR_MOVE: {
            if (n >= (int)sizeof(MPDoorMovePacket)) {
                const MPDoorMovePacket* dm = (const MPDoorMovePacket*)buf;
                g_lastRxMs = now;
                ApplyRemoteDoorMove(*dm, now);
            }
            break;
        }
        case MP_PKT_COG_EVENT: {
            if (n >= (int)sizeof(MPCogEventPacket)) {
                const MPCogEventPacket* ce = (const MPCogEventPacket*)buf;
                g_lastRxMs = now;
                ApplyRemoteCogEvent(*ce, now);
            }
            break;
        }
        case MP_PKT_DROID_DATA: {
            if (n >= (int)offsetof(MPDroidDataPacket, data)) {
                const MPDroidDataPacket* dd = (const MPDroidDataPacket*)buf;
                if (dd->chunkSize > 0 && dd->chunkSize <= MP_DROID_CHUNK_SZ &&
                    n >= (int)(offsetof(MPDroidDataPacket, data) + dd->chunkSize)) {
                    g_lastRxMs = now;
                    HandleRemoteDroidChunk(*dd);
                }
            }
            break;
        }
        case MP_PKT_OBJ_GOALS: {
            if (n >= (int)sizeof(MPObjectiveSyncPacket)) {
                const MPObjectiveSyncPacket* gs = (const MPObjectiveSyncPacket*)buf;
                g_lastRxMs = now;
                ApplyRemoteObjectiveSync(*gs);
            }
            break;
        }
        case MP_PKT_PUPPET_ANIM: {
            if (n >= (int)sizeof(MPPuppetAnimPacket)) {
                const MPPuppetAnimPacket* pa = (const MPPuppetAnimPacket*)buf;
                g_lastRxMs = now;
                if (pa->levelHash == g_localLevelHash && pa->subMode < 44) {
                    g_remoteAnimMajor = pa->majorMode;
                    g_remoteAnimSub = pa->subMode;
                    g_remoteAnimSeq = pa->animSeq;
#ifndef DWHD_MP_HEADLESS_TEST
                    if (g_remoteThing && g_remoteAnimSeq != g_remoteAppliedAnimSeq) {
                        g_remoteAppliedAnimSeq = g_remoteAnimSeq;
                        __try {
                            if (ThingAnimClass(g_remoteThing) && ThingRdPuppet(g_remoteThing) && ThingSithPuppet(g_remoteThing)) {
                                *(int32_t*)(ThingSithPuppet(g_remoteThing) + 0x08) = (int32_t)g_remoteAnimMajor;
                                CallOrig_PuppetPlayMode(g_remoteThing, (int)g_remoteAnimSub, 0);
                            }
                        } __except(EXCEPTION_EXECUTE_HANDLER) {
                        }
                    }
#endif
                }
            }
            break;
        }
        case MP_PKT_PUSH: {
            if (n >= (int)sizeof(MPPushPacket)) {
                const MPPushPacket* pp = (const MPPushPacket*)buf;
                g_lastRxMs = now;
#ifndef DWHD_MP_HEADLESS_TEST
                if (g_localInMission && g_trackedLocalPlayer && pp->levelHash == g_localLevelHash &&
                    IsFinite3(pp->impulse)) {
                    __try {
                        float ix = std::max(-0.45f, std::min(0.45f, pp->impulse[0]));
                        float iy = std::max(-0.45f, std::min(0.45f, pp->impulse[1]));
                        float iz = std::max(-0.10f, std::min(0.20f, pp->impulse[2]));
                        RdVec3& vel = ThingVel(g_trackedLocalPlayer);
                        vel.x = std::max(-1.8f, std::min(1.8f, vel.x + ix));
                        vel.y = std::max(-1.8f, std::min(1.8f, vel.y + iy));
                        vel.z = std::max(-1.8f, std::min(1.8f, vel.z + iz));
                    } __except(EXCEPTION_EXECUTE_HANDLER) {
                    }
                }
#endif
            }
            break;
        }
        case MP_PKT_BYE: {
            if (g_connected) {
                SetToast("%s s'est deconnecte.", g_peerName);
                ConsoleNotify("[CO-OP] Votre coequipier s'est deconnecte.");
            }
            g_connected = false;
            g_remoteInMission = false;
            g_pingMs = 0;
            g_byeQuarantineUntilMs = now + 1500;
            DestroyRemoteDroidSafe();
            break;
        }
    }
}

static void PumpIncomingPackets(DWORD now) {
    uint8_t buf[1400];
    if (g_sock != INVALID_SOCKET) {
        for (int iter = 0; iter < 64; ++iter) {
            sockaddr_in from = {};
            int fromLen = sizeof(from);
            int n = recvfrom(g_sock, (char*)buf, sizeof(buf), 0, (sockaddr*)&from, &fromLen);
            if (n <= 0) break;
            HandleIncomingPacket(buf, n, 0, 0, from, now);
        }
    }
#ifndef DWHD_MP_HEADLESS_TEST
    if (Steam_IsActive()) {
        sockaddr_in dummy = {};
        for (int iter = 0; iter < 64; ++iter) {
            uint64_t senderId = 0;
            int n = Steam_ReadP2P(buf, sizeof(buf), senderId);
            if (n <= 0) break;
            HandleIncomingPacket(buf, n, 1, senderId, dummy, now);
        }
    }
    if (PurrNet_IsRunning() || _stricmp(g_cfg.mpTransport, "purrnet") == 0) {
        char purrEvt[128];
        if (PurrNet_PopStatusEvent(purrEvt, sizeof(purrEvt))) {
            SetToast("%s", purrEvt);
        }
    }
    if (PurrNet_IsRunning()) {
        sockaddr_in dummy = {};
        for (int iter = 0; iter < 64; ++iter) {
            int n = PurrNet_PopPacket(buf, sizeof(buf));
            if (n <= 0) break;
            HandleIncomingPacket(buf, n, 2, 0, dummy, now);
        }
    }
#endif
}

void MP_PollNetworkOnly() {
#ifndef DWHD_MP_HEADLESS_TEST
    if (Steam_IsActive()) {
        Steam_RunCallbacks();
        uint64_t invitedHost = Steam_ConsumePendingJoinHost();
        if (invitedHost != 0) {
            // Auto-switch to Client and connect directly to the Steam friend who invited us!
            if (g_mode != MPMode::Client) {
                g_mode = MPMode::Client;
                g_hudEnabled = true;
            }
            SetPeerSteam(invitedHost);
            SendHelloPacketSteam(MP_PKT_HELLO, invitedHost, GetTickCount());
            SetToast("Invitation Steam acceptee -> connexion a l'hote...");
        }
    }
#endif
    if (g_mode == MPMode::Off) return;
    if (g_sock == INVALID_SOCKET
#ifndef DWHD_MP_HEADLESS_TEST
        && !Steam_IsActive() && !PurrNet_IsRunning()
#endif
    ) return;
    DWORD now = GetTickCount();

    PumpIncomingPackets(now);

    // Timeout check (4 seconds without packets)
    if (g_connected && (now - g_lastRxMs) > 4000) {
        g_connected = false;
        g_remoteInMission = false;
        g_pingMs = 0;
        DestroyRemoteDroidSafe();
        SetToast("Connexion perdue avec %s (reconnexion auto...)", g_peerName);
    }

    // Client discovery / connection keepalive
    if (g_mode == MPMode::Client && !g_connected) {
        if ((now - g_lastDiscoverTxMs) >= 500) {
            g_lastDiscoverTxMs = now;
#ifndef DWHD_MP_HEADLESS_TEST
            if (PurrNet_IsAuthenticated()) {
                SetPeerPurrNet();
                SendHelloPacketPurrNet(MP_PKT_HELLO, now);
            } else
#endif
            if (_stricmp(g_cfg.mpHostIP, "auto") == 0 || g_cfg.mpHostIP[0] == 0) {
                // LAN broadcast auto-discovery!
                sockaddr_in bcast = {};
                bcast.sin_family = AF_INET;
                bcast.sin_addr.s_addr = INADDR_BROADCAST;
                bcast.sin_port = htons((u_short)g_cfg.mpPort);
                SendHelloPacket(MP_PKT_DISCOVER, bcast, now);
                // Also probe localhost (127.0.0.1) in case testing 2 instances on 1 PC!
                bcast.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
                SendHelloPacket(MP_PKT_DISCOVER, bcast, now);
#ifndef DWHD_MP_HEADLESS_TEST
                if (Steam_IsActive()) {
                    MPDiscoverPacket dp = {};
                    dp.hdr.magic = MP_MAGIC;
                    dp.hdr.version = MP_PROTO_VER;
                    dp.hdr.type = MP_PKT_DISCOVER;
                    dp.hdr.seq = ++g_txSeq;
                    dp.hdr.timestampMs = now;
                    dp.hdr.echoTimestampMs = g_lastEchoPeerTs;
                    strncpy_s(dp.playerName, g_cfg.mpPlayerName, _TRUNCATE);
                    strncpy_s(dp.levelName, g_localLevelName, _TRUNCATE);
                    Steam_SendToSpacewarFriends(&dp, sizeof(dp));
                }
#endif
            } else if (g_hasPeerAddr) {
                SendHelloPacket(MP_PKT_HELLO, g_peerAddr, now);
            }
        }
    }

    // Send state heartbeat (60 Hz in mission, 5 Hz in menus/workshop)
    DWORD sendInterval = g_localInMission ? 16 : 200;
    if (g_hasPeerAddr && (now - g_lastStateTxMs) >= sendInterval) {
        g_lastStateTxMs = now;
        SendPlayerStatePacket(now);
    }
}

// =========================================================================
// Main-Thread Sith Game Tick Integration
// =========================================================================
void MP_OnLevelUnload() {
    // Called right BEFORE sithPlayer_Close frees level/player pointers -> ZERO dangling pointers!
    g_remoteThing = nullptr;
    FreeRemoteCustomModelSafe();
    g_localDroidSize = 0;
    g_localDroidHash = 0;
    g_lastDroidTxMs = 0;
    g_trackedWorld = nullptr;
    g_trackedLocalPlayer = nullptr;
    g_localInMission = false;
    g_localLevelName[0] = 0;
    g_localLevelHash = 0;
    g_objCache.clear();
    g_localAnimMajor = 0;
    g_localAnimSub = 0;
    g_remoteAppliedAnimSeq = 0;
    g_suppressedRemoteFreezes = 0;
    memset(g_recentDoors, 0, sizeof(g_recentDoors));
    memset(g_recentCogs, 0, sizeof(g_recentCogs));
}

void MP_OnGameTick() {
#ifndef DWHD_MP_HEADLESS_TEST
    if (g_mode == MPMode::Off) {
        if (Steam_IsActive()) {
            MP_PollNetworkOnly(); // Keep Steam invite/join callbacks alive even in Solo!
        }
        if (g_mode == MPMode::Off) return;
    }

    uint8_t* world = *(uint8_t**)ADDR_SITH_CUR_WORLD;
    uint8_t* localPlayer = *(uint8_t**)ADDR_SITH_LOCAL_PLAYER;

    // Detect mission entry / change / exit cleanly
    if (world != g_trackedWorld || localPlayer != g_trackedLocalPlayer) {
        g_remoteThing = nullptr; // Old world's thing array is gone or changed
        g_objCache.clear();
        g_trackedWorld = world;
        g_trackedLocalPlayer = localPlayer;
        g_localInMission = (world != nullptr && localPlayer != nullptr);
        g_localLevelName[0] = 0;
        g_localLevelHash = 0;

        if (g_localInMission) {
            __try {
                const char* rawName = WorldMapName(world);
                if (rawName && rawName[0]) {
                    strncpy_s(g_localLevelName, rawName, _TRUNCATE);
                    g_localLevelHash = MP_HashLevelName(g_localLevelName);
                    DWHD_Log("MP: Entered mission '%s' (hash=0x%08X)", g_localLevelName, g_localLevelHash);
                }
            } __except(EXCEPTION_EXECUTE_HANDLER) {
                g_localInMission = false;
            }
        }
    }

    // Poll live locomotion animation (STAND/WALK/RUN/WALKBACK/TURN) from localPlayer->puppet->currentAnimation (+0x0C),
    // since sithPuppet_UpdateThingMove updates it directly without calling sithPuppet_PlayMode!
    if (g_localInMission && localPlayer) {
        DWORD nowTick = GetTickCount();
        if (!g_localActionHoldUntilMs || (int32_t)(g_localActionHoldUntilMs - nowTick) <= 0) {
            __try {
                uint8_t* lPup = ThingSithPuppet(localPlayer);
                if (lPup) {
                    int32_t major   = *(int32_t*)(lPup + 0x08);
                    int32_t curAnim = *(int32_t*)(lPup + 0x0C);
                    if (major >= 0 && major < 16 && curAnim >= 0 && curAnim < 44) {
                        if ((uint8_t)major != g_localAnimMajor || (uint8_t)curAnim != g_localAnimSub) {
                            g_localAnimMajor = (uint8_t)major;
                            g_localAnimSub   = (uint8_t)curAnim;
                            g_localAnimSeq++;
                        }
                    }
                }
            } __except(EXCEPTION_EXECUTE_HANDLER) {
            }
        }
    }

    // Poll UDP receive/send
    MP_PollNetworkOnly();

    // Handle pending F8 teleport to 2nd player
    if (InterlockedExchange(&g_pendingTeleport, 0) != 0) {
        if (g_localInMission && g_connected && g_remoteInMission &&
            g_localLevelHash != 0 && g_localLevelHash == g_remoteLevelHash && g_remotePoseValid) {
            __try {
                uint32_t numSectors = WorldNumSectors(world);
                uint8_t* sectors = WorldSectors(world);
                if (sectors && g_remoteSectorId >= 0 && (uint32_t)g_remoteSectorId < numSectors) {
                    uint8_t* destSec = sectors + (size_t)g_remoteSectorId * SITH_SECTOR_STRIDE;
                    if (ThingSector(localPlayer) != destSec) {
                        if (ThingSector(localPlayer)) {
                            ((void(__cdecl*)(void*))FN_THING_LEAVE_SECTOR)(localPlayer);
                        }
                        ((void(__cdecl*)(void*, void*, int, int))FN_THING_ENTER_SECTOR)(localPlayer, destSec, 1, 0);
                    }
                }
                // Place 0.45 units behind 2nd player's forward vector so droids don't overlap!
                RdVec3 tpPos = {
                    g_remoteTargetPos[0] - g_remoteTargetMat[3] * 0.45f,
                    g_remoteTargetPos[1] - g_remoteTargetMat[4] * 0.45f,
                    g_remoteTargetPos[2] + 0.05f
                };
                RdMat34 rot = ThingLookMat(localPlayer);
                ((void(__cdecl*)(void*, const RdVec3*, const RdMat34*))FN_THING_SET_POS_AND_ROT)(localPlayer, &tpPos, &rot);
                ThingVel(localPlayer) = { 0.0f, 0.0f, 0.0f };
                SetToast("Teleporte pres de %s!", g_peerName);
                ConsoleNotify("[CO-OP] Teleporte vers votre coequipier!");
            } __except(EXCEPTION_EXECUTE_HANDLER) {
                DWHD_Log("MP: Exception during teleport (safely caught)");
            }
        } else {
            SetToast("Teleport impossible: les 2 joueurs doivent etre dans la meme mission.");
        }
    }

    // Spawn or update 2nd player's 3D droid when both peers are in the same mission!
    bool sameMission = g_connected && g_localInMission && g_remoteInMission &&
                       g_localLevelHash != 0 && g_localLevelHash == g_remoteLevelHash;

    if (sameMission) {
        if (!g_remoteThing && g_remotePoseValid) {
            SpawnRemoteDroidSafe(world, localPlayer);
        }
        if (g_remoteThing && g_remoteDroidReady && g_remoteDroidAppliedHash != g_remoteDroidHash) {
            ApplyRemoteCustomDroidModelSafe();
        }
        if (g_remoteThing) {
            float dt = *(float*)ADDR_SITH_DELTA_SECONDS;
            if (!isfinite(dt) || dt <= 0.0f || dt > 0.1f) dt = 0.01667f;
            UpdateRemoteDroidTransform(world, dt);

            // Co-op droid-to-droid pushing (works consistently on flat ground AND slopes!)
            DWORD nowPush = GetTickCount();
            if (g_hasPeerAddr && (nowPush - g_lastPushTxMs) >= 33) {
                __try {
                    RdVec3 lPos = ThingPos(localPlayer);
                    RdVec3 lVel = ThingVel(localPlayer);
                    float dx = g_remoteCurPos[0] - lPos.x;
                    float dy = g_remoteCurPos[1] - lPos.y;
                    float dz = g_remoteCurPos[2] - lPos.z;
                    float distXY = sqrtf(dx * dx + dy * dy);
                    float rLocal  = ThingCollideSize(localPlayer);
                    float rRemote = ThingCollideSize(g_remoteThing);
                    if (!isfinite(rLocal)  || rLocal  < 0.05f || rLocal  > 0.5f) rLocal  = 0.15f;
                    if (!isfinite(rRemote) || rRemote < 0.05f || rRemote > 0.5f) rRemote = 0.15f;
                    float touchDist = rLocal + rRemote + 0.08f;

                    if (distXY > 0.005f && distXY < touchDist && fabsf(dz) < 0.45f) {
                        float nx = dx / distXY;
                        float ny = dy / distXY;
                        float approachSpeed = lVel.x * nx + lVel.y * ny;
                        if (approachSpeed > 0.04f) {
                            g_lastPushTxMs = nowPush;
                            float mag = std::min(0.32f, approachSpeed * 0.55f);
                            MPPushPacket pp = {};
                            pp.hdr.magic = MP_MAGIC;
                            pp.hdr.version = MP_PROTO_VER;
                            pp.hdr.type = MP_PKT_PUSH;
                            pp.hdr.seq = ++g_txSeq;
                            pp.hdr.timestampMs = nowPush;
                            pp.hdr.echoTimestampMs = g_lastEchoPeerTs;
                            pp.levelHash = g_localLevelHash;
                            pp.impulse[0] = nx * mag;
                            pp.impulse[1] = ny * mag;
                            pp.impulse[2] = (lVel.z > 0.02f) ? std::min(0.10f, lVel.z * 0.4f) : 0.0f;
                            SendRawPacket(&pp, sizeof(pp), g_peerAddr);
                        }
                    }
                } __except(EXCEPTION_EXECUTE_HANDLER) {
                }
            }
        }
        BroadcastLocalDroidIfNeeded(GetTickCount());
        BroadcastObjectivesIfNeeded(localPlayer, GetTickCount());
        BroadcastDynamicObjectsIfNeeded(world, localPlayer, GetTickCount());
    } else {
        if (g_remoteThing) {
            DestroyRemoteDroidSafe();
        }
    }
#endif
}

// =========================================================================
// Public Mode Controls & Hotkeys (F5 / F6 / F8 / F9)
// =========================================================================
static void StopMultiplayer(bool showToast) {
    if (g_mode != MPMode::Off) {
        SendByePacket();
    }
    DestroyRemoteDroidSafe();
    CloseSocket();
#ifndef DWHD_MP_HEADLESS_TEST
    PurrNet_Stop();
    Steam_SetHostingRichPresence(false);
#endif
    g_mode = MPMode::Off;
    g_connected = false;
    g_hasPeerAddr = false;
    g_peerIsSteam = false;
    g_peerIsPurrNet = false;
    g_peerSteamId = 0;
    g_remoteInMission = false;
    g_remotePoseValid = false;
    g_pingMs = 0;
    g_peerIPStr[0] = 0;
    if (showToast) {
        SetToast("Mode Multijoueur desactive (Solo).");
    }
}

static bool StartHost() {
    StopMultiplayer(false);
#ifndef DWHD_MP_HEADLESS_TEST
    if (_stricmp(g_cfg.mpTransport, "purrnet") == 0) {
        g_mode = MPMode::Host;
        g_hudEnabled = true;
        PurrNet_StartHost(g_cfg.mpPurrServer, g_cfg.mpPurrRegion, g_cfg.mpPurrRoom);
        SetToast("PurrNet Relay : creation salon '%s' (%s)...", g_cfg.mpPurrRoom, g_cfg.mpPurrRegion);
        return true;
    }
#endif
    if (!OpenUdpSocket(true, g_cfg.mpPort)) {
        SetToast("Erreur: impossible d'ouvrir le port UDP %d!", g_cfg.mpPort);
        return false;
    }
    g_mode = MPMode::Host;
    g_hudEnabled = true;
#ifndef DWHD_MP_HEADLESS_TEST
    if (Steam_IsActive()) {
        Steam_SetHostingRichPresence(true);
        SetToast("Hebergement CO-OP actif (Steam + UDP %d) - Invitez vos amis sur Steam!", g_cfg.mpPort);
        return true;
    }
#endif
    SetToast("Hebergement CO-OP actif (UDP %d) - En attente du 2eme joueur...", g_cfg.mpPort);
    return true;
}

static bool StartClient() {
    StopMultiplayer(false);
#ifndef DWHD_MP_HEADLESS_TEST
    if (_stricmp(g_cfg.mpTransport, "purrnet") == 0) {
        g_mode = MPMode::Client;
        g_hudEnabled = true;
        g_lastDiscoverTxMs = 0;
        PurrNet_StartClient(g_cfg.mpPurrServer, g_cfg.mpPurrRoom);
        SetToast("PurrNet Relay : connexion au salon '%s'...", g_cfg.mpPurrRoom);
        return true;
    }
#endif
    if (!OpenUdpSocket(false, 0)) {
        SetToast("Erreur: impossible de creer la socket UDP!");
        return false;
    }
    g_mode = MPMode::Client;
    g_hudEnabled = true;
    g_lastDiscoverTxMs = 0;

    if (_stricmp(g_cfg.mpHostIP, "auto") != 0 && g_cfg.mpHostIP[0] != 0) {
        unsigned long ip = inet_addr(g_cfg.mpHostIP);
        if (ip == INADDR_NONE) {
            hostent* he = gethostbyname(g_cfg.mpHostIP);
            if (he && he->h_addr_list[0]) {
                ip = *(unsigned long*)he->h_addr_list[0];
            }
        }
        if (ip != INADDR_NONE) {
            sockaddr_in addr = {};
            addr.sin_family = AF_INET;
            addr.sin_addr.s_addr = ip;
            addr.sin_port = htons((u_short)g_cfg.mpPort);
            SetPeerAddress(addr);
            SendHelloPacket(MP_PKT_HELLO, g_peerAddr, GetTickCount());
            SetToast("Connexion CO-OP vers %s:%d...", g_peerIPStr, g_cfg.mpPort);
            return true;
        }
    }

#ifndef DWHD_MP_HEADLESS_TEST
    if (Steam_IsActive()) {
        SetToast("Steam P2P : recherche de l'hote (connexion en 3-5s)...");
        return true;
    }
#endif
    SetToast("Recherche automatique de l'hote sur le reseau local (LAN)...");
    return true;
}

void MP_Init() {
    g_hudEnabled = g_cfg.mpShowHud;
    if (_stricmp(g_cfg.mpMode, "host") == 0) {
        StartHost();
    } else if (_stricmp(g_cfg.mpMode, "join") == 0 || _stricmp(g_cfg.mpMode, "client") == 0) {
        StartClient();
    }
}

void MP_Shutdown() {
    StopMultiplayer(false);
#ifndef DWHD_MP_HEADLESS_TEST
    Steam_Shutdown();
#endif
    if (g_wsaReady) {
        WSACleanup();
        g_wsaReady = false;
    }
}

void MP_ToggleHost() {
    if (g_mode == MPMode::Host) {
        StopMultiplayer(true);
    } else {
        StartHost();
    }
}

void MP_ToggleJoin() {
    if (g_mode == MPMode::Client) {
        StopMultiplayer(true);
    } else {
        StartClient();
    }
}

void MP_TeleportToPeer() {
    if (g_mode == MPMode::Off) {
        SetToast("Activez d'abord le Co-op (F5 Heberger ou F6 Rejoindre).");
        return;
    }
    InterlockedExchange(&g_pendingTeleport, 1);
}

void MP_ToggleHud() {
    g_hudEnabled = !g_hudEnabled;
    SetToast(g_hudEnabled ? "HUD Multijoueur affiche (F9)." : "HUD Multijoueur masque (F9).");
}

void MP_ShowToast(const char* msg) {
    if (msg && msg[0]) SetToast("%s", msg);
}

void MP_GetHudSnapshot(MPHudSnapshot& out) {
    memset(&out, 0, sizeof(out));
    DWORD now = GetTickCount();
    bool hasToast = (g_toastMsg[0] != 0 && (int32_t)(g_toastExpireMs - now) > 0);

    out.mode = g_mode;
    out.visible = (g_mode != MPMode::Off && g_hudEnabled) || hasToast;
    out.connected = g_connected;
    out.localInMission = g_localInMission;
    out.remoteInMission = g_remoteInMission;
    out.sameLevel = (g_localLevelHash != 0 && g_localLevelHash == g_remoteLevelHash);
    out.pingMs = g_pingMs;
    out.port = g_cfg.mpPort;
    strncpy_s(out.peerName, g_peerName, _TRUNCATE);
    strncpy_s(out.peerIP, g_peerIPStr, _TRUNCATE);
    strncpy_s(out.localLevel, g_localLevelName, _TRUNCATE);
    strncpy_s(out.remoteLevel, g_remoteLevelName, _TRUNCATE);
    if (hasToast) {
        strncpy_s(out.toastMsg, g_toastMsg, _TRUNCATE);
        out.toastExpireMs = g_toastExpireMs;
    }
    out.doorMovesRx = g_doorMovesRx;
    out.cogEventsRx = g_cogEventsRx;
    out.remoteAnimSeq = g_remoteAnimSeq;
    out.remoteAnimSub = g_remoteAnimSub;
}

} // namespace DWHD
