#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include "dwhd_steam.h"
#include "dwhd_common.h"
#include "dwhd_addrs.h"

namespace DWHD {

// =========================================================================
// Optional Steam Spacewar (AppID 480) Integration (Zero SDK Compile Deps)
// Dynamically loads 32-bit steam_api.dll ONLY when the user explicitly opts in.
// Never writes steam_appid.txt to disk; sets SteamAppId=480 in-process only.
// =========================================================================

static constexpr uint32_t SPACEWAR_APP_ID = 480u;
static constexpr int      STEAM_P2P_CHANNEL = 0;

// Steamworks flat C API function pointer types (32-bit cdecl)
typedef bool        (__cdecl *PFN_SteamAPI_Init)();
typedef int         (__cdecl *PFN_SteamAPI_InitFlat)(char* errMsg);
typedef void        (__cdecl *PFN_SteamAPI_Shutdown)();
typedef void        (__cdecl *PFN_SteamAPI_RunCallbacks)();
typedef void        (__cdecl *PFN_SteamAPI_RegisterCallback)(void* pCallback, int iCallback);
typedef void        (__cdecl *PFN_SteamAPI_UnregisterCallback)(void* pCallback);
typedef void*       (__cdecl *PFN_SteamInterface)();
typedef void*       (__cdecl *PFN_CreateInterface)(const char* ver);
typedef int32_t     (__cdecl *PFN_GetHSteam)();
typedef void*       (__cdecl *PFN_GetISteamIface)(void* pClient, int32_t hUser, int32_t hPipe, const char* ver);

typedef uint64_t    (__cdecl *PFN_GetSteamID)(void* self);
typedef const char* (__cdecl *PFN_GetPersonaName)(void* self);
typedef int         (__cdecl *PFN_GetFriendCount)(void* self, int flags);
typedef uint64_t    (__cdecl *PFN_GetFriendByIndex)(void* self, int idx, int flags);
typedef bool        (__cdecl *PFN_GetFriendGamePlayed)(void* self, uint64_t steamId, void* pGameInfo);
typedef bool        (__cdecl *PFN_SetRichPresence)(void* self, const char* key, const char* val);
typedef void        (__cdecl *PFN_ClearRichPresence)(void* self);

typedef bool        (__cdecl *PFN_SendP2PPacket)(void* self, uint64_t steamId, const void* pubData, uint32_t cubData, int eP2PSendType, int nChannel);
typedef bool        (__cdecl *PFN_IsP2PPacketAvailable)(void* self, uint32_t* pcubMsgSize, int nChannel);
typedef bool        (__cdecl *PFN_ReadP2PPacket)(void* self, void* pubDest, uint32_t cubDest, uint32_t* pcubMsgSize, uint64_t* psteamIDRemote, int nChannel);
typedef bool        (__cdecl *PFN_AcceptP2PSession)(void* self, uint64_t steamId);
typedef bool        (__cdecl *PFN_CloseP2PSession)(void* self, uint64_t steamId);

#pragma pack(push, 8)
struct SteamFriendGameInfo {
    uint64_t gameID;      // low 24 bits = AppID
    uint32_t gameIP;
    uint16_t gamePort;
    uint16_t queryPort;
    uint64_t steamIDLobby;
};

// GameRichPresenceJoinRequested_t (k_iSteamFriendsCallbacks + 37 = 337)
struct SteamRichPresenceJoinReq {
    uint64_t steamIDFriend;
    char     rgchConnect[256];
};
#pragma pack(pop)

// Minimal ABI-compatible CCallbackBase for 32-bit MSVC SteamAPI_RegisterCallback
struct SteamCallbackBase {
    virtual void Run(void* pvParam) = 0;
    virtual void Run(void* pvParam, bool bIOFailure, uint64_t hSteamAPICall) = 0;
    virtual int  GetCallbackSizeBytes() = 0;
    uint8_t m_nCallbackFlags = 0;
    int     m_iCallback = 0;
};

static volatile uint64_t g_pendingJoinHostId = 0;

struct JoinRequestedCallback final : public SteamCallbackBase {
    void Run(void* pvParam) override {
        if (!pvParam) return;
        const auto* ev = (const SteamRichPresenceJoinReq*)pvParam;
        uint64_t hostId = ev->steamIDFriend;
        const char* p = strstr(ev->rgchConnect, "+dwhd_join ");
        if (p) {
            uint64_t parsed = _strtoui64(p + 11, nullptr, 10);
            if (parsed != 0) hostId = parsed;
        }
        if (hostId != 0) {
            g_pendingJoinHostId = hostId;
            DWHD_Log("Steam: Friend Join/Invite received -> host SteamID=%llu", (unsigned long long)hostId);
        }
    }
    void Run(void* pvParam, bool, uint64_t) override { Run(pvParam); }
    int GetCallbackSizeBytes() override { return (int)sizeof(SteamRichPresenceJoinReq); }
};

static JoinRequestedCallback g_joinCallback;
static bool                  g_joinCallbackRegistered = false;

static bool     g_prompted = false;
static bool     g_steamActive = false;
static HMODULE  g_hSteamDll = nullptr;
static void*    g_pUser = nullptr;
static void*    g_pFriends = nullptr;
static void*    g_pNetworking = nullptr;
static uint64_t g_localSteamId = 0;
static char     g_personaName[32] = "";

static PFN_SteamAPI_Shutdown           fn_Shutdown = nullptr;
static PFN_SteamAPI_RunCallbacks       fn_RunCallbacks = nullptr;
static PFN_SteamAPI_RegisterCallback   fn_RegisterCallback = nullptr;
static PFN_SteamAPI_UnregisterCallback fn_UnregisterCallback = nullptr;
static PFN_GetSteamID                  fn_GetSteamID = nullptr;
static PFN_GetPersonaName              fn_GetPersonaName = nullptr;
static PFN_GetFriendCount              fn_GetFriendCount = nullptr;
static PFN_GetFriendByIndex            fn_GetFriendByIndex = nullptr;
static PFN_GetFriendGamePlayed         fn_GetFriendGamePlayed = nullptr;
static PFN_SetRichPresence             fn_SetRichPresence = nullptr;
static PFN_ClearRichPresence           fn_ClearRichPresence = nullptr;
static PFN_SendP2PPacket           fn_SendP2PPacket = nullptr;
static PFN_IsP2PPacketAvailable    fn_IsP2PPacketAvailable = nullptr;
static PFN_ReadP2PPacket           fn_ReadP2PPacket = nullptr;
static PFN_AcceptP2PSession        fn_AcceptP2PSession = nullptr;
static PFN_CloseP2PSession         fn_CloseP2PSession = nullptr;

static void* ResolveInterface(HMODULE dll, const char* const* names, int count) {
    for (int i = 0; i < count; ++i) {
        auto fn = (PFN_SteamInterface)GetProcAddress(dll, names[i]);
        if (fn) {
            void* iface = fn();
            if (iface) return iface;
        }
    }
    return nullptr;
}

static bool InitSteamSpacewar() {
    // Set AppID 480 in process environment only (no steam_appid.txt left on disk)
    SetEnvironmentVariableA("SteamAppId", "480");
    SetEnvironmentVariableA("SteamGameId", "480");

    char dllPath[MAX_PATH];
    _snprintf_s(dllPath, sizeof(dllPath), _TRUNCATE, "%s\\steam_api.dll", g_gameDir);
    g_hSteamDll = LoadLibraryA(dllPath);
    if (!g_hSteamDll) {
        g_hSteamDll = LoadLibraryA("steam_api.dll");
    }
    if (!g_hSteamDll) {
        DWHD_Log("Steam: steam_api.dll not found in '%s' (falling back to UDP)", g_gameDir);
        MessageBoxA(nullptr,
                    DWHD::g_isFrenchExe
                        ? "steam_api.dll (32-bit) est introuvable dans le dossier du jeu.\n\n"
                          "Placez steam_api.dll (version 32-bit du Steamworks SDK) a cote de DroidWorks.exe "
                          "pour utiliser le multijoueur via Steam Spacewar.\n\n"
                          "Le jeu va continuer en mode normal (Solo / UDP LAN)."
                        : "steam_api.dll (32-bit) was not found in the game folder.\n\n"
                          "Place 32-bit steam_api.dll (from the Steamworks SDK) next to DroidWorks.exe "
                          "to use Steam Spacewar multiplayer.\n\n"
                          "The game will continue in normal mode (Solo / UDP LAN).",
                    "DroidWorks HD - Steam Spacewar", MB_OK | MB_ICONWARNING);
        return false;
    }

    auto fnInit = (PFN_SteamAPI_Init)GetProcAddress(g_hSteamDll, "SteamAPI_Init");
    auto fnInitFlat = (PFN_SteamAPI_InitFlat)GetProcAddress(g_hSteamDll, "SteamAPI_InitFlat");
    fn_Shutdown = (PFN_SteamAPI_Shutdown)GetProcAddress(g_hSteamDll, "SteamAPI_Shutdown");
    fn_RunCallbacks = (PFN_SteamAPI_RunCallbacks)GetProcAddress(g_hSteamDll, "SteamAPI_RunCallbacks");

    bool initOk = false;
    if (fnInit) {
        initOk = fnInit();
    } else if (fnInitFlat) {
        char errBuf[1024] = {};
        initOk = (fnInitFlat(errBuf) == 0);
        if (!initOk && errBuf[0]) {
            DWHD_Log("Steam: SteamAPI_InitFlat failed: %s", errBuf);
        }
    }

    if (!initOk) {
        DWHD_Log("Steam: SteamAPI_Init failed (Steam client not running?)");
        FreeLibrary(g_hSteamDll);
        g_hSteamDll = nullptr;
        MessageBoxA(nullptr,
                    DWHD::g_isFrenchExe
                        ? "Impossible de se connecter a Steam (Spacewar).\n"
                          "Verifiez que le client Steam est lance et connecte.\n\n"
                          "Le jeu va continuer sans Steam (Solo / UDP LAN)."
                        : "Unable to connect to Steam (Spacewar).\n"
                          "Make sure the Steam client is running and logged in.\n\n"
                          "The game will continue without Steam (Solo / UDP LAN).",
                    "DroidWorks HD - Steam Spacewar", MB_OK | MB_ICONWARNING);
        return false;
    }

    const char* userNames[] = {
        "SteamAPI_SteamUser_v023", "SteamAPI_SteamUser_v021", "SteamAPI_SteamUser_v020", "SteamUser"
    };
    const char* friendsNames[] = {
        "SteamAPI_SteamFriends_v017", "SteamAPI_SteamFriends_v015", "SteamFriends"
    };
    const char* netNames[] = {
        "SteamAPI_SteamNetworking_v006", "SteamAPI_SteamNetworking_v005", "SteamNetworking"
    };

    g_pUser       = ResolveInterface(g_hSteamDll, userNames, 4);
    g_pFriends    = ResolveInterface(g_hSteamDll, friendsNames, 3);
    g_pNetworking = ResolveInterface(g_hSteamDll, netNames, 3);

    // Universal fallback via SteamClient() + GetHSteamUser/Pipe (works on ALL steam_api.dll versions 2014-2026!)
    if (!g_pUser || !g_pFriends || !g_pNetworking) {
        auto fnGetUser = (PFN_GetHSteam)GetProcAddress(g_hSteamDll, "SteamAPI_GetHSteamUser");
        auto fnGetPipe = (PFN_GetHSteam)GetProcAddress(g_hSteamDll, "SteamAPI_GetHSteamPipe");
        auto fnClient  = (PFN_SteamInterface)GetProcAddress(g_hSteamDll, "SteamClient");
        auto fnCreateI = (PFN_CreateInterface)GetProcAddress(g_hSteamDll, "SteamInternal_CreateInterface");

        void* pClient = fnClient ? fnClient() : nullptr;
        if (!pClient && fnCreateI) {
            const char* cliVers[] = { "SteamClient021", "SteamClient020", "SteamClient019", "SteamClient018", "SteamClient017" };
            for (int i = 0; i < 5 && !pClient; ++i) pClient = fnCreateI(cliVers[i]);
        }

        if (pClient && fnGetUser && fnGetPipe) {
            int32_t hUser = fnGetUser();
            int32_t hPipe = fnGetPipe();
            auto fnGetIUser    = (PFN_GetISteamIface)GetProcAddress(g_hSteamDll, "SteamAPI_ISteamClient_GetISteamUser");
            auto fnGetIFriends = (PFN_GetISteamIface)GetProcAddress(g_hSteamDll, "SteamAPI_ISteamClient_GetISteamFriends");
            auto fnGetINet     = (PFN_GetISteamIface)GetProcAddress(g_hSteamDll, "SteamAPI_ISteamClient_GetISteamNetworking");

            if (!g_pUser && fnGetIUser) {
                const char* vers[] = { "SteamUser023", "SteamUser021", "SteamUser020", "SteamUser019", "SteamUser018", "SteamUser017" };
                for (int i = 0; i < 6 && !g_pUser; ++i) g_pUser = fnGetIUser(pClient, hUser, hPipe, vers[i]);
            }
            if (!g_pFriends && fnGetIFriends) {
                const char* vers[] = { "SteamFriends017", "SteamFriends016", "SteamFriends015", "SteamFriends014" };
                for (int i = 0; i < 4 && !g_pFriends; ++i) g_pFriends = fnGetIFriends(pClient, hUser, hPipe, vers[i]);
            }
            if (!g_pNetworking && fnGetINet) {
                const char* vers[] = { "SteamNetworking006", "SteamNetworking005" };
                for (int i = 0; i < 2 && !g_pNetworking; ++i) g_pNetworking = fnGetINet(pClient, hUser, hPipe, vers[i]);
            }
        }
    }

    fn_RegisterCallback     = (PFN_SteamAPI_RegisterCallback)GetProcAddress(g_hSteamDll, "SteamAPI_RegisterCallback");
    fn_UnregisterCallback   = (PFN_SteamAPI_UnregisterCallback)GetProcAddress(g_hSteamDll, "SteamAPI_UnregisterCallback");
    fn_GetSteamID           = (PFN_GetSteamID)GetProcAddress(g_hSteamDll, "SteamAPI_ISteamUser_GetSteamID");
    fn_GetPersonaName       = (PFN_GetPersonaName)GetProcAddress(g_hSteamDll, "SteamAPI_ISteamFriends_GetPersonaName");
    fn_GetFriendCount       = (PFN_GetFriendCount)GetProcAddress(g_hSteamDll, "SteamAPI_ISteamFriends_GetFriendCount");
    fn_GetFriendByIndex     = (PFN_GetFriendByIndex)GetProcAddress(g_hSteamDll, "SteamAPI_ISteamFriends_GetFriendByIndex");
    fn_GetFriendGamePlayed  = (PFN_GetFriendGamePlayed)GetProcAddress(g_hSteamDll, "SteamAPI_ISteamFriends_GetFriendGamePlayed");
    fn_SetRichPresence      = (PFN_SetRichPresence)GetProcAddress(g_hSteamDll, "SteamAPI_ISteamFriends_SetRichPresence");
    fn_ClearRichPresence    = (PFN_ClearRichPresence)GetProcAddress(g_hSteamDll, "SteamAPI_ISteamFriends_ClearRichPresence");

    fn_SendP2PPacket        = (PFN_SendP2PPacket)GetProcAddress(g_hSteamDll, "SteamAPI_ISteamNetworking_SendP2PPacket");
    fn_IsP2PPacketAvailable = (PFN_IsP2PPacketAvailable)GetProcAddress(g_hSteamDll, "SteamAPI_ISteamNetworking_IsP2PPacketAvailable");
    fn_ReadP2PPacket        = (PFN_ReadP2PPacket)GetProcAddress(g_hSteamDll, "SteamAPI_ISteamNetworking_ReadP2PPacket");
    fn_AcceptP2PSession     = (PFN_AcceptP2PSession)GetProcAddress(g_hSteamDll, "SteamAPI_ISteamNetworking_AcceptP2PSessionWithUser");
    fn_CloseP2PSession      = (PFN_CloseP2PSession)GetProcAddress(g_hSteamDll, "SteamAPI_ISteamNetworking_CloseP2PSessionWithUser");

    if (g_pUser && fn_GetSteamID) {
        g_localSteamId = fn_GetSteamID(g_pUser);
    }

    if (fn_RegisterCallback && !g_joinCallbackRegistered) {
        fn_RegisterCallback(&g_joinCallback, 337); // GameRichPresenceJoinRequested_t
        g_joinCallbackRegistered = true;
    }

    // Check if launched directly with "+dwhd_join <steamId>" from Steam Join/Invite
    const char* cmdLine = GetCommandLineA();
    if (cmdLine) {
        const char* p = strstr(cmdLine, "+dwhd_join ");
        if (p) {
            uint64_t parsed = _strtoui64(p + 11, nullptr, 10);
            if (parsed != 0) g_pendingJoinHostId = parsed;
        }
    }

    if (g_pFriends && fn_GetPersonaName) {
        const char* name = fn_GetPersonaName(g_pFriends);
        if (name && name[0]) {
            strncpy_s(g_personaName, name, _TRUNCATE);
            if (_stricmp(g_cfg.mpPlayerName, "Joueur") == 0 ||
                _stricmp(g_cfg.mpPlayerName, "Joueur1") == 0 ||
                _stricmp(g_cfg.mpPlayerName, "Player1") == 0 ||
                g_cfg.mpPlayerName[0] == 0) {
                strncpy_s(g_cfg.mpPlayerName, g_personaName, _TRUNCATE);
            }
        }
    }

    g_steamActive = true;
    DWHD_Log("Steam: Spacewar (AppID %u) initialized! persona='%s' friends=%p net=%p",
             SPACEWAR_APP_ID, g_personaName, g_pFriends, g_pNetworking);
    return true;
}

void Steam_PromptAndInitIfRequested() {
    if (g_prompted) return;
    g_prompted = true;

    // 1. Respect explicit choice passed by DroidWorksLauncher.exe (no double prompt!)
    char envChoice[16] = {};
    DWORD envLen = GetEnvironmentVariableA("DWHD_STEAM_CHOICE", envChoice, sizeof(envChoice));
    if (envLen > 0) {
        if (envChoice[0] == '1') {
            InitSteamSpacewar();
        } else {
            DWHD_Log("Steam: Disabled via launcher choice (Steam untouched)");
        }
        return;
    }

    // 2. Skip Steam if Transport=purrnet or UseSteamSpacewar is explicitly disabled
    if (_stricmp(g_cfg.mpTransport, "purrnet") == 0) {
        DWHD_Log("Steam: Skipped (Transport=purrnet)");
        return;
    }
    if (_stricmp(g_cfg.mpUseSteam, "no") == 0 || strcmp(g_cfg.mpUseSteam, "0") == 0) {
        DWHD_Log("Steam: Disabled via DroidWorksHD.ini (UseSteamSpacewar=%s)", g_cfg.mpUseSteam);
        return;
    }
    if (_stricmp(g_cfg.mpUseSteam, "yes") == 0 || strcmp(g_cfg.mpUseSteam, "1") == 0) {
        InitSteamSpacewar();
        return;
    }

    // 3. Default ("ask"): prompt the user at game launch, defaulting to NO (MB_DEFBUTTON2)
    //    so pressing Enter quickly never pollutes Steam!
    int ans = MessageBoxA(
        nullptr,
        DWHD::g_isFrenchExe
            ? "Voulez-vous utiliser Steam (Spacewar) pour le multijoueur Co-op ?\n\n"
              "  - Oui : Active Steam (AppID 480) pour jouer avec vos amis Steam.\n"
              "  - Non : Lancer sans Steam (Solo ou LAN/IP direct, ne pollue pas Steam)."
            : "Do you want to use Steam (Spacewar) for Co-op multiplayer?\n\n"
              "  - Yes: Enables Steam (AppID 480) to play with Steam friends.\n"
              "  - No: Launch without Steam (Solo or direct LAN/IP, will not touch Steam).",
        "Star Wars: DroidWorks HD",
        MB_YESNO | MB_ICONQUESTION | MB_DEFBUTTON2 | MB_TOPMOST);

    if (ans == IDYES) {
        InitSteamSpacewar();
    } else {
        DWHD_Log("Steam: User declined Spacewar prompt (Steam untouched)");
    }
}

bool Steam_IsActive() {
    return g_steamActive;
}

void Steam_Shutdown() {
    if (g_steamActive) {
        Steam_SetHostingRichPresence(false);
        if (g_joinCallbackRegistered && fn_UnregisterCallback) {
            fn_UnregisterCallback(&g_joinCallback);
            g_joinCallbackRegistered = false;
        }
        if (fn_Shutdown) fn_Shutdown();
        g_steamActive = false;
    }
    if (g_hSteamDll) {
        FreeLibrary(g_hSteamDll);
        g_hSteamDll = nullptr;
    }
    g_pUser = nullptr;
    g_pFriends = nullptr;
    g_pNetworking = nullptr;
}

void Steam_RunCallbacks() {
    if (g_steamActive && fn_RunCallbacks) {
        fn_RunCallbacks();
    }
}

bool Steam_SendP2P(uint64_t remoteSteamId, const void* data, int len, bool reliable) {
    if (!g_steamActive || !g_pNetworking || !fn_SendP2PPacket || !remoteSteamId || !data || len <= 0) {
        return false;
    }
    if (fn_AcceptP2PSession) {
        fn_AcceptP2PSession(g_pNetworking, remoteSteamId);
    }
    // k_EP2PSendUnreliable = 0, k_EP2PSendReliable = 2
    int sendType = reliable ? 2 : 0;
    return fn_SendP2PPacket(g_pNetworking, remoteSteamId, data, (uint32_t)len, sendType, STEAM_P2P_CHANNEL);
}

int Steam_ReadP2P(void* outBuf, int maxLen, uint64_t& outRemoteSteamId) {
    outRemoteSteamId = 0;
    if (!g_steamActive || !g_pNetworking || !fn_IsP2PPacketAvailable || !fn_ReadP2PPacket) {
        return 0;
    }
    uint32_t avail = 0;
    if (!fn_IsP2PPacketAvailable(g_pNetworking, &avail, STEAM_P2P_CHANNEL) || avail == 0) {
        return 0;
    }
    uint32_t readBytes = 0;
    uint64_t sender = 0;
    if (!fn_ReadP2PPacket(g_pNetworking, outBuf, (uint32_t)maxLen, &readBytes, &sender, STEAM_P2P_CHANNEL)) {
        return 0;
    }
    if (sender && fn_AcceptP2PSession) {
        fn_AcceptP2PSession(g_pNetworking, sender);
    }
    outRemoteSteamId = sender;
    return (int)readBytes;
}

int Steam_SendToSpacewarFriends(const void* data, int len) {
    if (!g_steamActive || !g_pFriends || !fn_GetFriendCount || !fn_GetFriendByIndex || !fn_GetFriendGamePlayed) {
        return 0;
    }
    int sent = 0;
    const int k_EFriendFlagImmediate = 0x04;
    int count = fn_GetFriendCount(g_pFriends, k_EFriendFlagImmediate);
    for (int i = 0; i < count && i < 256; ++i) {
        uint64_t fid = fn_GetFriendByIndex(g_pFriends, i, k_EFriendFlagImmediate);
        if (!fid) continue;
        SteamFriendGameInfo gi = {};
        if (fn_GetFriendGamePlayed(g_pFriends, fid, &gi)) {
            uint32_t appId = (uint32_t)(gi.gameID & 0xFFFFFFu);
            if (appId == SPACEWAR_APP_ID) {
                if (fn_AcceptP2PSession) fn_AcceptP2PSession(g_pNetworking, fid);
                if (Steam_SendP2P(fid, data, len, false)) {
                    ++sent;
                }
            }
        }
    }
    return sent;
}

const char* Steam_GetPersonaName() {
    return (g_steamActive && g_personaName[0]) ? g_personaName : nullptr;
}

void Steam_SetHostingRichPresence(bool hosting) {
    if (!g_steamActive || !g_pFriends) return;
    if (hosting && g_localSteamId != 0 && fn_SetRichPresence) {
        char connectStr[64];
        _snprintf_s(connectStr, sizeof(connectStr), _TRUNCATE,
                    "+dwhd_join %llu", (unsigned long long)g_localSteamId);
        fn_SetRichPresence(g_pFriends, "status", "DroidWorks HD Co-op");
        fn_SetRichPresence(g_pFriends, "connect", connectStr);
        DWHD_Log("Steam: Rich Presence enabled ('%s') -> Invite/Join active in Friends list!", connectStr);
    } else if (fn_ClearRichPresence) {
        fn_ClearRichPresence(g_pFriends);
    }
}

uint64_t Steam_ConsumePendingJoinHost() {
    uint64_t id = g_pendingJoinHostId;
    if (id != 0) g_pendingJoinHostId = 0;
    return id;
}

} // namespace DWHD
