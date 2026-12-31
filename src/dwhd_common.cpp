#include "dwhd_common.h"
#include "dwhd_addrs.h"
#include <string.h>
#include <stdlib.h>
#include <share.h>

DWHDConfig g_cfg;
char g_gameDir[MAX_PATH] = {0};
char g_langDir[MAX_PATH] = {0};

namespace DWHD {
    EngineAddrs g_addr = ADDRS_EN_V10;
    bool        g_isFrenchExe = false;
}

static CRITICAL_SECTION g_logCs;
static volatile LONG g_logCsState = 0; // 0=uninit, 1=initializing, 2=ready
static FILE* g_logFile = nullptr;

static void EnsureLogCs() {
    if (g_logCsState == 2) return;
    if (InterlockedCompareExchange(&g_logCsState, 1, 0) == 0) {
        InitializeCriticalSection(&g_logCs);
        InterlockedExchange(&g_logCsState, 2);
    } else {
        while (g_logCsState != 2) {
            Sleep(0);
        }
    }
}

static void TrimInPlace(char* s) {
    if (!s || !s[0]) return;
    char* start = s;
    while (*start == ' ' || *start == '\t' || *start == '\r' || *start == '\n') ++start;
    size_t len = strlen(start);
    while (len > 0 && (start[len - 1] == ' ' || start[len - 1] == '\t' ||
                       start[len - 1] == '\r' || start[len - 1] == '\n')) {
        --len;
    }
    if (start != s && len > 0) memmove(s, start, len);
    s[len] = '\0';
}

void DWHD_Log(const char* fmt, ...) {
    if (!g_cfg.debugLog) return;
    EnsureLogCs();
    EnterCriticalSection(&g_logCs);
    if (!g_logFile && g_gameDir[0]) {
        char path[MAX_PATH];
        _snprintf_s(path, sizeof(path), _TRUNCATE, "%s\\DroidWorksHD.log", g_gameDir);
        g_logFile = _fsopen(path, "a", _SH_DENYNO);
        if (g_logFile) {
            fprintf(g_logFile, "\n================ DroidWorks HD Session Start ================\n");
        }
    }
    if (g_logFile) {
        DWORD t = GetTickCount();
        fprintf(g_logFile, "[%08lu] ", (unsigned long)t);
        va_list ap;
        va_start(ap, fmt);
        vfprintf(g_logFile, fmt, ap);
        va_end(ap);
        fprintf(g_logFile, "\n");
        fflush(g_logFile);
    }
    LeaveCriticalSection(&g_logCs);
}

static LONG WINAPI DWHD_CrashFilter(EXCEPTION_POINTERS* ep) {
    DWHD_Log("!!! UNHANDLED EXCEPTION: code=0x%08lX addr=0x%08lX",
             ep->ExceptionRecord->ExceptionCode,
             (unsigned long)ep->ExceptionRecord->ExceptionAddress);
    if (ep->ContextRecord) {
        CONTEXT* c = ep->ContextRecord;
        DWHD_Log("    EAX=%08lX EBX=%08lX ECX=%08lX EDX=%08lX ESI=%08lX EDI=%08lX EBP=%08lX ESP=%08lX EIP=%08lX",
                 c->Eax, c->Ebx, c->Ecx, c->Edx, c->Esi, c->Edi, c->Ebp, c->Esp, c->Eip);
    }
    return EXCEPTION_CONTINUE_SEARCH;
}

void DWHD_InstallCrashHandler() {
    SetUnhandledExceptionFilter(DWHD_CrashFilter);
}

static void DetectHostExecutable() {
    HMODULE hExe = GetModuleHandleA(nullptr);
    if (!hExe) return;
    const uint8_t* base = (const uint8_t*)hExe;
    __try {
        const IMAGE_DOS_HEADER* dos = (const IMAGE_DOS_HEADER*)base;
        if (dos->e_magic == IMAGE_DOS_SIGNATURE) {
            const IMAGE_NT_HEADERS32* nt = (const IMAGE_NT_HEADERS32*)(base + dos->e_lfanew);
            if (nt->Signature == IMAGE_NT_SIGNATURE) {
                uint32_t ts = nt->FileHeader.TimeDateStamp;
                if (ts == DWHD::ADDRS_FR_V101.peTimestamp) {
                    DWHD::g_addr = DWHD::ADDRS_FR_V101;
                    DWHD::g_isFrenchExe = true;
                } else {
                    DWHD::g_addr = DWHD::ADDRS_EN_V10;
                    DWHD::g_isFrenchExe = false;
                }
            }
        }
    } __except(EXCEPTION_EXECUTE_HANDLER) {
    }
}

static bool DirExists(const char* p) {
    DWORD a = GetFileAttributesA(p);
    return (a != INVALID_FILE_ATTRIBUTES) && ((a & FILE_ATTRIBUTE_DIRECTORY) != 0);
}

void DWHD_InitPathsAndConfig(HMODULE hMod) {
    EnsureLogCs();
    DetectHostExecutable();

    char modPath[MAX_PATH] = {0};
    GetModuleFileNameA(hMod, modPath, MAX_PATH);
    char* slash = strrchr(modPath, '\\');
    if (slash) *slash = 0;
    strncpy_s(g_gameDir, modPath, _TRUNCATE);

    char iniPath[MAX_PATH];
    _snprintf_s(iniPath, sizeof(iniPath), _TRUNCATE, "%s\\DroidWorksHD.ini", g_gameDir);

    g_cfg.width          = GetPrivateProfileIntA("Display", "Width", 1920, iniPath);
    g_cfg.height         = GetPrivateProfileIntA("Display", "Height", 1080, iniPath);
    g_cfg.targetFps      = GetPrivateProfileIntA("Display", "TargetFPS", 60, iniPath);
    g_cfg.windowed       = GetPrivateProfileIntA("Display", "Windowed", 0, iniPath) != 0;
    g_cfg.stretch2D      = GetPrivateProfileIntA("Display", "Stretch2D", 0, iniPath) != 0;
    g_cfg.enableHD3D     = GetPrivateProfileIntA("Renderer", "EnableHD3D", 1, iniPath) != 0;
    g_cfg.widescreen3D   = GetPrivateProfileIntA("Renderer", "Widescreen3D", 0, iniPath) != 0;
    g_cfg.linearFilter3D = GetPrivateProfileIntA("Renderer", "LinearFilter3D", 1, iniPath) != 0;
    g_cfg.msaaSamples    = GetPrivateProfileIntA("Renderer", "MSAA", 4, iniPath);
    g_cfg.vsync          = GetPrivateProfileIntA("Display", "VSync", 1, iniPath) != 0;
    g_cfg.fixSlopes      = GetPrivateProfileIntA("Gameplay", "FixSlopes", 1, iniPath) != 0;
    g_cfg.debugLog       = GetPrivateProfileIntA("Debug", "Log", 1, iniPath) != 0;
    int rawMus = GetPrivateProfileIntA("Audio", "MusicVolume", -1, iniPath);
    int rawSfx = GetPrivateProfileIntA("Audio", "SoundVolume", -1, iniPath);
    g_cfg.volumeSavedInIni = (GetPrivateProfileIntA("Audio", "VolumeSaved", 0, iniPath) != 0) ||
                             (rawMus >= 0) || (rawSfx >= 0);
    g_cfg.musicVolume    = (rawMus >= 0) ? rawMus : 85;
    g_cfg.soundVolume    = (rawSfx >= 0) ? rawSfx : 85;
    if (g_cfg.musicVolume < 0) g_cfg.musicVolume = 0;
    if (g_cfg.musicVolume > 100) g_cfg.musicVolume = 100;
    if (g_cfg.soundVolume < 0) g_cfg.soundVolume = 0;
    if (g_cfg.soundVolume > 100) g_cfg.soundVolume = 100;
    GetPrivateProfileStringA("Gameplay", "Language", "auto", g_cfg.language, sizeof(g_cfg.language), iniPath);

    // Multiplayer config
    GetPrivateProfileStringA("Multiplayer", "Mode", "off", g_cfg.mpMode, sizeof(g_cfg.mpMode), iniPath);
    GetPrivateProfileStringA("Multiplayer", "HostIP", "auto", g_cfg.mpHostIP, sizeof(g_cfg.mpHostIP), iniPath);
    g_cfg.mpPort         = GetPrivateProfileIntA("Multiplayer", "Port", 27960, iniPath);
    GetPrivateProfileStringA("Multiplayer", "PlayerName", "Joueur", g_cfg.mpPlayerName, sizeof(g_cfg.mpPlayerName), iniPath);
    g_cfg.mpShowHud      = GetPrivateProfileIntA("Multiplayer", "ShowHUD", 1, iniPath) != 0;
    g_cfg.mpSyncObjects  = GetPrivateProfileIntA("Multiplayer", "SyncObjects", 1, iniPath) != 0;
    GetPrivateProfileStringA("Multiplayer", "UseSteamSpacewar", "ask", g_cfg.mpUseSteam, sizeof(g_cfg.mpUseSteam), iniPath);
    GetPrivateProfileStringA("Multiplayer", "Transport", "udp", g_cfg.mpTransport, sizeof(g_cfg.mpTransport), iniPath);
    GetPrivateProfileStringA("Multiplayer", "PurrNetRoom", "DroidWorks-Coop", g_cfg.mpPurrRoom, sizeof(g_cfg.mpPurrRoom), iniPath);
    GetPrivateProfileStringA("Multiplayer", "PurrNetRegion", "france", g_cfg.mpPurrRegion, sizeof(g_cfg.mpPurrRegion), iniPath);
    GetPrivateProfileStringA("Multiplayer", "PurrNetServer", "https://purrtransport.purrservers.com", g_cfg.mpPurrServer, sizeof(g_cfg.mpPurrServer), iniPath);

    TrimInPlace(g_cfg.mpMode);
    TrimInPlace(g_cfg.mpHostIP);
    TrimInPlace(g_cfg.mpPlayerName);
    TrimInPlace(g_cfg.mpTransport);
    TrimInPlace(g_cfg.mpPurrRoom);
    TrimInPlace(g_cfg.mpPurrRegion);
    TrimInPlace(g_cfg.mpPurrServer);

    if (g_cfg.width < 640) g_cfg.width = 1920;
    if (g_cfg.height < 480) g_cfg.height = 1080;
    if (g_cfg.targetFps < 30 || g_cfg.targetFps > 240) g_cfg.targetFps = 60;
    if (g_cfg.mpPort < 1024 || g_cfg.mpPort > 65535) g_cfg.mpPort = 27960;
    if (g_cfg.msaaSamples != 1 && g_cfg.msaaSamples != 2 && g_cfg.msaaSamples != 4 && g_cfg.msaaSamples != 8) {
        g_cfg.msaaSamples = 4;
    }

    // Resolve language asset directory (Lang\FR or Lang\EN) matching the launched EXE!
    const char* langSub = DWHD::g_isFrenchExe ? "FR" : "EN";
    if (_stricmp(g_cfg.language, "fr") == 0) langSub = "FR";
    else if (_stricmp(g_cfg.language, "en") == 0) langSub = "EN";
    // Executable always takes priority if explicitly launched as DroidWorks_FR.exe vs DroidWorks.exe
    if (DWHD::g_isFrenchExe) langSub = "FR";

    char candLang[MAX_PATH];
    _snprintf_s(candLang, sizeof(candLang), _TRUNCATE, "%s\\Lang\\%s", g_gameDir, langSub);
    if (DirExists(candLang)) {
        strncpy_s(g_langDir, candLang, _TRUNCATE);
    } else {
        g_langDir[0] = 0;
    }

    // Keep working directory at root so Player\ saves and Music\ remain shared across languages
    SetCurrentDirectoryA(g_gameDir);
    DWHD_Log("Initialized DroidWorksHD [%s] in '%s' (langDir='%s', %dx%d @ %dfps, HD3D=%d, MSAA=%d, FixSlopes=%d, MP=%s:%d)",
             DWHD::g_addr.versionTag, g_gameDir, g_langDir[0] ? g_langDir : "(root)",
             g_cfg.width, g_cfg.height, g_cfg.targetFps,
             (int)g_cfg.enableHD3D, g_cfg.msaaSamples, (int)g_cfg.fixSlopes,
             g_cfg.mpMode, g_cfg.mpPort);
}

void DWHD_SaveAudioConfig(int musicVol, int soundVol) {
    if (musicVol < 0) musicVol = 0;
    if (musicVol > 100) musicVol = 100;
    if (soundVol < 0) soundVol = 0;
    if (soundVol > 100) soundVol = 100;
    g_cfg.musicVolume = musicVol;
    g_cfg.soundVolume = soundVol;
    g_cfg.volumeSavedInIni = true;
    if (!g_gameDir[0]) return;
    char iniPath[MAX_PATH];
    _snprintf_s(iniPath, sizeof(iniPath), _TRUNCATE, "%s\\DroidWorksHD.ini", g_gameDir);
    char buf[16];
    _snprintf_s(buf, sizeof(buf), _TRUNCATE, "%d", musicVol);
    WritePrivateProfileStringA("Audio", "MusicVolume", buf, iniPath);
    _snprintf_s(buf, sizeof(buf), _TRUNCATE, "%d", soundVol);
    WritePrivateProfileStringA("Audio", "SoundVolume", buf, iniPath);
    WritePrivateProfileStringA("Audio", "VolumeSaved", "1", iniPath);
}

void DWHD_Get2DRect(int& outX, int& outY, int& outW, int& outH) {
    if (g_cfg.stretch2D) {
        outX = 0; outY = 0; outW = g_cfg.width; outH = g_cfg.height;
        return;
    }
    double targetAspect = (double)g_cfg.width / (double)g_cfg.height;
    const double srcAspect = 4.0 / 3.0;
    if (targetAspect >= srcAspect) {
        outH = g_cfg.height;
        outW = (int)(outH * srcAspect + 0.5);
        outX = (g_cfg.width - outW) / 2;
        outY = 0;
    } else {
        outW = g_cfg.width;
        outH = (int)(outW / srcAspect + 0.5);
        outX = 0;
        outY = (g_cfg.height - outH) / 2;
    }
}
