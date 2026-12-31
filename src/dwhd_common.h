#pragma once
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <stdint.h>
#include <stdio.h>
#include <stdarg.h>

struct DWHDConfig {
    int width = 1920;
    int height = 1080;
    int targetFps = 60;
    bool windowed = false;
    bool stretch2D = false;     // false = crisp 4:3 pillarboxed (1440x1080 in 1920x1080), true = fill 16:9
    bool enableHD3D = true;     // true = native 1080p D3D11 3D renderer via rdCache_Flush hook
    bool widescreen3D = false;  // false = 4:3 1440x1080 matches 2D HUD 1:1; true = 16:9 1920x1080
    bool linearFilter3D = true; // bilinear/anisotropic texture filtering in 3D
    int msaaSamples = 4;        // 4x MSAA for 3D
    bool vsync = true;
    bool fixSlopes = true;      // physics delta stabilization on slopes
    bool debugLog = true;
    int musicVolume = 85;       // 0..100
    int soundVolume = 85;       // 0..100
    bool volumeSavedInIni = false; // true once user or launcher explicitly saved volume
    char language[16] = "auto"; // "auto", "fr", "en" (resolved by executable / Lang\<FR|EN>)

    // Co-op Multiplayer settings ([Multiplayer] in DroidWorksHD.ini)
    char mpMode[16] = "off";         // "off", "host", or "join" (also toggleable live via F5/F6)
    char mpHostIP[64] = "auto";      // "auto" = LAN auto-discovery, or explicit IP (e.g. 192.168.1.42)
    int  mpPort = 27960;             // UDP port
    char mpPlayerName[24] = "Joueur";
    bool mpShowHud = true;           // F9 toggle
    bool mpSyncObjects = true;       // Sync pushable crates, doors, platforms
    char mpUseSteam[16] = "ask";     // "ask" (prompt at launch), "yes"/"1", "no"/"0"
    char mpTransport[16] = "udp";    // "udp" (LAN/IP), "purrnet" (PurrNet Relay), "steam" (Spacewar)
    char mpPurrRoom[64] = "DroidWorks-Coop";
    char mpPurrRegion[32] = "france";
    char mpPurrServer[128] = "https://purrtransport.purrservers.com";
};

extern DWHDConfig g_cfg;
extern char g_gameDir[MAX_PATH];
extern char g_langDir[MAX_PATH];     // e.g. D:\Star Wars DroidWorks HD\Lang\FR (or empty if flat install)

void DWHD_InitPathsAndConfig(HMODULE hMod);
void DWHD_SaveAudioConfig(int musicVol, int soundVol);
void DWHD_Log(const char* fmt, ...);
void DWHD_InstallCrashHandler();
void DWHD_Get2DRect(int& outX, int& outY, int& outW, int& outH);
