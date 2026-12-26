#include "dwhd_hooks.h"
#include "dwhd_addrs.h"
#include "dwhd_renderer.h"
#include "dwhd_audio.h"
#include "dwhd_dsound.h"
#include "dwhd_multiplayer.h"
#include "dwhd_watchdog.h"
#include <string.h>
#include <ctype.h>

namespace DWHD {

static bool g_hd3dRuntimeEnabled = true;

bool IsHD3DRuntimeEnabled() { return g_hd3dRuntimeEnabled; }
void SetHD3DRuntimeEnabled(bool en) { g_hd3dRuntimeEnabled = en; }

// =========================================================================
// Trampolines & Dynamic PE IAT Patcher (works on BOTH EN v1.0 & FR v1.01!)
// =========================================================================
static uint8_t* g_trampolineFlush = nullptr;
static uint8_t* g_trampolineMainTick = nullptr;
static uint8_t* g_trampolinePlayerClose = nullptr;
static uint8_t* g_trampolineTimeTick = nullptr;

static uint8_t* BuildTrampoline(uintptr_t targetAddr, size_t stealBytes) {
    uint8_t* mem = (uint8_t*)VirtualAlloc(nullptr, 32, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
    if (!mem) return nullptr;
    memcpy(mem, (const void*)targetAddr, stealBytes);
    mem[stealBytes] = 0xE9;
    int32_t relBack = (int32_t)((targetAddr + stealBytes) - ((uintptr_t)mem + stealBytes + 5));
    memcpy(mem + stealBytes + 1, &relBack, 4);
    FlushInstructionCache(GetCurrentProcess(), mem, 32);
    return mem;
}

static bool WriteJump5(uintptr_t fromAddr, uintptr_t toAddr) {
    DWORD oldProt = 0;
    if (!VirtualProtect((void*)fromAddr, 5, PAGE_EXECUTE_READWRITE, &oldProt)) {
        return false;
    }
    uint8_t* p = (uint8_t*)fromAddr;
    int32_t rel = (int32_t)(toAddr - (fromAddr + 5));
    p[0] = 0xE9;
    memcpy(p + 1, &rel, 4);
    DWORD dummy = 0;
    VirtualProtect((void*)fromAddr, 5, oldProt, &dummy);
    FlushInstructionCache(GetCurrentProcess(), (void*)fromAddr, 5);
    return true;
}

static bool PatchIATByName(const char* dllName, const char* funcName, void* newFn, void** outOrig) {
    HMODULE hMod = GetModuleHandleA(nullptr);
    if (!hMod) return false;
    uint8_t* base = (uint8_t*)hMod;
    const IMAGE_DOS_HEADER* dos = (const IMAGE_DOS_HEADER*)base;
    if (dos->e_magic != IMAGE_DOS_SIGNATURE) return false;
    const IMAGE_NT_HEADERS32* nt = (const IMAGE_NT_HEADERS32*)(base + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE) return false;

    DWORD impRva = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT].VirtualAddress;
    if (!impRva) return false;

    const IMAGE_IMPORT_DESCRIPTOR* desc = (const IMAGE_IMPORT_DESCRIPTOR*)(base + impRva);
    for (; desc->Name; ++desc) {
        const char* curDll = (const char*)(base + desc->Name);
        if (_stricmp(curDll, dllName) != 0) continue;

        const IMAGE_THUNK_DATA32* origThunk = (const IMAGE_THUNK_DATA32*)(base + (desc->OriginalFirstThunk ? desc->OriginalFirstThunk : desc->FirstThunk));
        IMAGE_THUNK_DATA32* iatThunk = (IMAGE_THUNK_DATA32*)(base + desc->FirstThunk);

        for (; origThunk->u1.AddressOfData; ++origThunk, ++iatThunk) {
            if (origThunk->u1.Ordinal & IMAGE_ORDINAL_FLAG32) continue;
            const IMAGE_IMPORT_BY_NAME* ibn = (const IMAGE_IMPORT_BY_NAME*)(base + origThunk->u1.AddressOfData);
            if (strcmp((const char*)ibn->Name, funcName) == 0) {
                DWORD oldProt = 0;
                if (!VirtualProtect(&iatThunk->u1.Function, sizeof(DWORD), PAGE_READWRITE, &oldProt)) {
                    return false;
                }
                if (outOrig) *outOrig = (void*)(uintptr_t)iatThunk->u1.Function;
                iatThunk->u1.Function = (DWORD)(uintptr_t)newFn;
                DWORD dummy = 0;
                VirtualProtect(&iatThunk->u1.Function, sizeof(DWORD), oldProt, &dummy);
                return true;
            }
        }
    }
    return false;
}

// =========================================================================
// 3D Engine Hook Callbacks
// =========================================================================
static int g_advLogCount = 0;

static void __cdecl Hook_rdAdvanceFrame() {
    Watchdog_Beat("rdAdvanceFrame");
    Watchdog_Count3DPass();

    ((void(__cdecl*)())g_addr.rdResetCache)();
    (*(uint32_t*)g_addr.rdFrameCount)++;

    int x0 = 0, y0 = 0, x1 = 639, y1 = 479;
    int targetType = 0;
    uintptr_t vbufAddr = 0;
    uintptr_t pixAddr = 0;
    uint8_t* cam = *(uint8_t**)g_addr.rdCurCamera;
    if (cam) {
        RDCanvas* canvas = *(RDCanvas**)(cam + 4);
        if (canvas) {
            vbufAddr = (uintptr_t)canvas->vbuf;
            if (canvas->vbuf) {
                pixAddr = (uintptr_t)canvas->vbuf->surface_lock_alloc;
                if (vbufAddr == g_addr.vbufBack || pixAddr == (uintptr_t)GetBackBuffer2D()) {
                    targetType = 0;
                } else if (vbufAddr == g_addr.vbufPrimary || pixAddr == (uintptr_t)GetPrimaryBuffer2D()) {
                    targetType = 1;
                } else if (canvas->vbuf->width == 640 && canvas->vbuf->height == 480) {
                    targetType = 0;
                } else {
                    targetType = 2;
                }
            }
            if (canvas->flags & 1) {
                x0 = canvas->xStart;
                y0 = canvas->yStart;
                x1 = canvas->xEnd;
                y1 = canvas->yEnd;
            } else if (canvas->vbuf && canvas->vbuf->width > 0 && canvas->vbuf->height > 0) {
                x0 = 0;
                y0 = 0;
                x1 = (int)canvas->vbuf->width - 1;
                y1 = (int)canvas->vbuf->height - 1;
            }
        }
    }

    if (g_advLogCount < 8) {
        g_advLogCount++;
        DWHD_Log("rdAdvanceFrame #%d: vp=(%d,%d)-(%d,%d) vbuf=0x%08lX pix=0x%08lX targetType=%d",
                 g_advLogCount, x0, y0, x1, y1, (unsigned long)vbufAddr, (unsigned long)pixAddr, targetType);
    }

    if (g_hd3dRuntimeEnabled && IsD3D11Ready() && targetType != 2) {
        On3DAdvanceFrame(x0, y0, x1, y1, targetType);
    } else {
        On3DAdvanceFrame(x0, y0, x1, y1, 2);
        ((void(__cdecl*)())g_addr.rdClearZbuf)();
    }
}

static void __cdecl Hook_rdCache_Flush() {
    Watchdog_Beat("rdCache_Flush");
    if (IsCurrent3DPassHD()) {
        uint32_t count = *(uint32_t*)g_addr.rdNumFaces;
        if (count > 0) {
            const RDProcEntry* faces = (const RDProcEntry*)g_addr.rdProcFaces;
            uint32_t opts = *(uint32_t*)g_addr.rdRenderOpts;
            int maxGeo = *(int*)g_addr.rdMaxGeo;
            int maxLight = *(int*)g_addr.rdMaxLight;
            int maxTex = *(int*)g_addr.rdMaxTex;

            On3DFlushFaces(faces, count, opts, maxGeo, maxLight, maxTex);

            *(uint32_t*)g_addr.rdTotalFaces += count;
            ((void(__cdecl*)())g_addr.rdCache_Reset)();
        }
        return;
    }

    if (g_trampolineFlush) {
        ((void(__cdecl*)())g_trampolineFlush)();
    }
}

static void __cdecl Hook_rdFinishFrame() {
    Watchdog_Beat("rdFinishFrame");
    ((void(__cdecl*)())g_addr.rdCache_Flush)();
    if (IsCurrent3DPassHD()) {
        On3DFinishFrame();
    }
    ((void(__cdecl*)())g_addr.rdPostFinish)();
}

// =========================================================================
// Sith Engine Physics Stabilization (FixSlopes) & Co-op Multiplayer Hooks
// =========================================================================
static void __cdecl Hook_sithTime_Tick() {
    if (g_trampolineTimeTick) {
        ((void(__cdecl*)())g_trampolineTimeTick)();
    }
    if (g_cfg.fixSlopes) {
        uint32_t& dMs = *(uint32_t*)g_addr.sithTime_deltaMs;
        float& dSec   = *(float*)g_addr.sithTime_deltaSec;
        float& invSec = *(float*)g_addr.sithTime_invDelta;
        if (dMs > 50u) {
            dMs = 50u;
            dSec = 0.05f;
            invSec = 20.0f;
        }
    }
}

static int __cdecl Hook_sithMain_Tick() {
    Watchdog_Beat("sithMain_Tick");
    Watchdog_CountTick();
    Notify3DGameplayTick();
    int res = 0;
    if (g_trampolineMainTick) {
        res = ((int(__cdecl*)())g_trampolineMainTick)();
    }
    MP_OnGameTick();
    return res;
}

static void __cdecl Hook_sithPlayer_Close() {
    DWHD_Log("sithPlayer_Close called (unloading mission)");
    Watchdog_Beat("sithPlayer_Close");
    Notify3DGameplayUnload();
    MP_OnLevelUnload();
    if (g_trampolinePlayerClose) {
        ((void(__cdecl*)())g_trampolinePlayerClose)();
    }
}

// =========================================================================
// Zero-Copy Language File Redirector (CreateFileA IAT Hook)
// Redirects dw*.gob and Movie\*.san -> Lang\FR\ or Lang\EN\ cleanly,
// while keeping Player\ saves and Music\ shared in root g_gameDir!
// =========================================================================
typedef HANDLE (WINAPI *PFN_CreateFileA)(LPCSTR, DWORD, DWORD, LPSECURITY_ATTRIBUTES, DWORD, DWORD, HANDLE);
static PFN_CreateFileA g_origCreateFileA = nullptr;

static bool EndsWithCI(const char* s, const char* suf) {
    size_t sl = strlen(s), fl = strlen(suf);
    if (fl > sl) return false;
    return _stricmp(s + (sl - fl), suf) == 0;
}

static HANDLE WINAPI Hook_CreateFileA(LPCSTR lpFileName, DWORD dwDesiredAccess, DWORD dwShareMode,
                                      LPSECURITY_ATTRIBUTES lpSec, DWORD dwDisp, DWORD dwFlags, HANDLE hTmpl) {
    if (g_langDir[0] && lpFileName && !(dwDesiredAccess & GENERIC_WRITE)) {
        // Normalize check: is it opening a .gob or .san file (either relative or under g_gameDir)?
        if (EndsWithCI(lpFileName, ".gob") || EndsWithCI(lpFileName, ".san")) {
            // Avoid double-redirecting paths already inside Lang directory
            if (!strstr(lpFileName, "\\Lang\\") && !strstr(lpFileName, "/Lang/")) {
                const char* rel = lpFileName;
                size_t gdLen = strlen(g_gameDir);
                if (gdLen > 0 && _strnicmp(lpFileName, g_gameDir, gdLen) == 0 &&
                    (lpFileName[gdLen] == '\\' || lpFileName[gdLen] == '/')) {
                    rel = lpFileName + gdLen + 1;
                } else if (rel[0] == '.' && (rel[1] == '\\' || rel[1] == '/')) {
                    rel += 2;
                }

                // Extract either "Movie\xxx.san" or bare filename "dwXX.gob"
                char redirected[MAX_PATH];
                if (EndsWithCI(rel, ".san")) {
                    const char* slash = strrchr(rel, '\\');
                    const char* fslash = strrchr(rel, '/');
                    if (fslash && (!slash || fslash > slash)) slash = fslash;
                    const char* fname = slash ? slash + 1 : rel;
                    _snprintf_s(redirected, sizeof(redirected), _TRUNCATE, "%s\\Movie\\%s", g_langDir, fname);
                } else {
                    const char* slash = strrchr(rel, '\\');
                    const char* fslash = strrchr(rel, '/');
                    if (fslash && (!slash || fslash > slash)) slash = fslash;
                    const char* fname = slash ? slash + 1 : rel;
                    _snprintf_s(redirected, sizeof(redirected), _TRUNCATE, "%s\\%s", g_langDir, fname);
                }

                if (GetFileAttributesA(redirected) != INVALID_FILE_ATTRIBUTES) {
                    return g_origCreateFileA(redirected, dwDesiredAccess, dwShareMode, lpSec, dwDisp, dwFlags, hTmpl);
                }
            }
        }
    }
    return g_origCreateFileA ? g_origCreateFileA(lpFileName, dwDesiredAccess, dwShareMode, lpSec, dwDisp, dwFlags, hTmpl)
                             : INVALID_HANDLE_VALUE;
}

// =========================================================================
// Registry / No-CD Portable IAT Hooks
// =========================================================================
static const HKEY FAKE_REG_KEY = (HKEY)(uintptr_t)0xDEAD0001u;

typedef LONG (WINAPI *PFN_RegOpenKeyExA)(HKEY, LPCSTR, DWORD, REGSAM, PHKEY);
typedef LONG (WINAPI *PFN_RegQueryValueExA)(HKEY, LPCSTR, LPDWORD, LPDWORD, LPBYTE, LPDWORD);
typedef LONG (WINAPI *PFN_RegCloseKey)(HKEY);

static PFN_RegOpenKeyExA    g_origRegOpenKeyExA = nullptr;
static PFN_RegQueryValueExA g_origRegQueryValueExA = nullptr;
static PFN_RegCloseKey      g_origRegCloseKey = nullptr;

static bool ContainsCaseInsensitive(const char* haystack, const char* needle) {
    if (!haystack || !needle) return false;
    size_t nlen = strlen(needle);
    if (nlen == 0) return true;
    for (const char* p = haystack; *p; ++p) {
        size_t i = 0;
        while (i < nlen && p[i] && tolower((unsigned char)p[i]) == tolower((unsigned char)needle[i])) {
            ++i;
        }
        if (i == nlen) return true;
    }
    return false;
}

static LONG WINAPI Hook_RegOpenKeyExA(HKEY hKey, LPCSTR lpSubKey, DWORD ulOptions, REGSAM samDesired, PHKEY phkResult) {
    if (lpSubKey && (ContainsCaseInsensitive(lpSubKey, "DroidWorks") || ContainsCaseInsensitive(lpSubKey, "Lucas Learning"))) {
        DWHD_Log("NoCD RegOpenKeyExA('%s', sam=0x%X) -> FAKE_REG_KEY", lpSubKey, (unsigned)samDesired);
        if (phkResult) *phkResult = FAKE_REG_KEY;
        return ERROR_SUCCESS;
    }
    return g_origRegOpenKeyExA ? g_origRegOpenKeyExA(hKey, lpSubKey, ulOptions, samDesired, phkResult) : ERROR_FILE_NOT_FOUND;
}

static LONG WINAPI Hook_RegQueryValueExA(HKEY hKey, LPCSTR lpValueName, LPDWORD lpReserved, LPDWORD lpType, LPBYTE lpData, LPDWORD lpcbData) {
    if (hKey == FAKE_REG_KEY) {
        const char* valName = lpValueName ? lpValueName : "(default)";
        char outStr[MAX_PATH + 4];

        if (_stricmp(valName, "SourcePath") == 0 ||
            _stricmp(valName, "CD Path") == 0 ||
            _stricmp(valName, "CDPath") == 0) {
            snprintf(outStr, sizeof(outStr), "%s\\", g_langDir[0] ? g_langDir : g_gameDir);
        } else if (_stricmp(valName, "InstallPath") == 0 ||
                   _stricmp(valName, "InstallType") == 0) {
            snprintf(outStr, sizeof(outStr), "%s\\", g_gameDir);
        } else if (_stricmp(valName, "Executable") == 0) {
            snprintf(outStr, sizeof(outStr), "%s\\%s", g_gameDir, g_isFrenchExe ? "DroidWorks_FR.exe" : "DroidWorks.exe");
        } else {
            DWHD_Log("NoCD RegQueryValueExA('%s') -> ERROR_FILE_NOT_FOUND", valName);
            return ERROR_FILE_NOT_FOUND;
        }

        DWORD needed = (DWORD)strlen(outStr) + 1;
        if (lpType) *lpType = REG_SZ;
        if (!lpData) {
            if (lpcbData) *lpcbData = needed;
            return ERROR_SUCCESS;
        }
        if (lpcbData && *lpcbData < needed) {
            *lpcbData = needed;
            return ERROR_MORE_DATA;
        }
        memcpy(lpData, outStr, needed);
        if (lpcbData) *lpcbData = needed;
        DWHD_Log("NoCD RegQueryValueExA('%s') -> '%s'", valName, outStr);
        return ERROR_SUCCESS;
    }
    return g_origRegQueryValueExA ? g_origRegQueryValueExA(hKey, lpValueName, lpReserved, lpType, lpData, lpcbData) : ERROR_FILE_NOT_FOUND;
}

static LONG WINAPI Hook_RegCloseKey(HKEY hKey) {
    if (hKey == FAKE_REG_KEY) {
        return ERROR_SUCCESS;
    }
    return g_origRegCloseKey ? g_origRegCloseKey(hKey) : ERROR_SUCCESS;
}

// =========================================================================
// Master Installer
// =========================================================================
static bool g_hooksInstalled = false;

void InstallEngineHooks() {
    if (g_hooksInstalled) return;
    g_hooksInstalled = true;

    g_hd3dRuntimeEnabled = g_cfg.enableHD3D;

    const uint8_t* sigFlush = (const uint8_t*)g_addr.rdCache_Flush;
    const uint8_t* sigAdv   = (const uint8_t*)g_addr.rdAdvanceFrame;
    if (sigFlush[0] == 0xA1 && sigAdv[0] == 0xE8 && sigAdv[1] == 0x2B && sigAdv[2] == 0x00) {
        g_trampolineFlush = BuildTrampoline(g_addr.rdCache_Flush, 5);

        bool ok1 = WriteJump5(g_addr.rdAdvanceFrame, (uintptr_t)&Hook_rdAdvanceFrame);
        bool ok2 = WriteJump5(g_addr.rdCache_Flush,  (uintptr_t)&Hook_rdCache_Flush);
        bool ok3 = WriteJump5(g_addr.rdFinishFrame,  (uintptr_t)&Hook_rdFinishFrame);

        bool ok4 = false;
        uint8_t* pD3DSkip = (uint8_t*)g_addr.stdDisplay_D3DSkip;
        if (pD3DSkip[0] == 0x74 && pD3DSkip[1] == 0x7C) {
            DWORD oldProt = 0;
            if (VirtualProtect(pD3DSkip, 2, PAGE_EXECUTE_READWRITE, &oldProt)) {
                pD3DSkip[0] = 0xEB;
                DWORD dummy = 0;
                VirtualProtect(pD3DSkip, 2, oldProt, &dummy);
                FlushInstructionCache(GetCurrentProcess(), pD3DSkip, 2);
                ok4 = true;
            }
        }

        DWHD_Log("3D engine hooks installed [%s]: adv=%d flush=%d fin=%d skipD3D1=%d (HD3D=%d)",
                 g_addr.versionTag, (int)ok1, (int)ok2, (int)ok3, (int)ok4, (int)g_hd3dRuntimeEnabled);

        bool okTick = false, okClose = false, okTime = false;
        const uint8_t* sigTick  = (const uint8_t*)g_addr.sithMain_Tick;
        const uint8_t* sigClose = (const uint8_t*)g_addr.sithPlayer_Close;
        const uint8_t* sigTime  = (const uint8_t*)g_addr.sithTime_Tick;

        if (sigTick[0] == 0xF6 && sigTick[1] == 0x05 && sigTick[6] == 0x08) {
            g_trampolineMainTick = BuildTrampoline(g_addr.sithMain_Tick, 7);
            if (g_trampolineMainTick) okTick = WriteJump5(g_addr.sithMain_Tick, (uintptr_t)&Hook_sithMain_Tick);
        }
        if (sigClose[0] == 0xA1) {
            g_trampolinePlayerClose = BuildTrampoline(g_addr.sithPlayer_Close, 5);
            if (g_trampolinePlayerClose) okClose = WriteJump5(g_addr.sithPlayer_Close, (uintptr_t)&Hook_sithPlayer_Close);
        }
        if (sigTime[0] == 0x55 && sigTime[1] == 0x8B && sigTime[2] == 0xEC && sigTime[3] == 0x83 && sigTime[4] == 0xEC && sigTime[5] == 0x0C) {
            g_trampolineTimeTick = BuildTrampoline(g_addr.sithTime_Tick, 6);
            if (g_trampolineTimeTick) okTime = WriteJump5(g_addr.sithTime_Tick, (uintptr_t)&Hook_sithTime_Tick);
        }
        DWHD_Log("Sith gameplay hooks installed: mainTick=%d playerClose=%d timeTick=%d (FixSlopes=%d)",
                 (int)okTick, (int)okClose, (int)okTime, (int)g_cfg.fixSlopes);
    } else {
        DWHD_Log("WARNING: Executable signature mismatch [%s] at 0x%08lX/0x%08lX! Skipping 3D hooks.",
                 g_addr.versionTag, (unsigned long)g_addr.rdCache_Flush, (unsigned long)g_addr.rdAdvanceFrame);
    }

    // Dynamic PE IAT hooks (work on both EN & FR!)
    bool r1 = PatchIATByName("ADVAPI32.dll", "RegOpenKeyExA",    (void*)&Hook_RegOpenKeyExA,    (void**)&g_origRegOpenKeyExA);
    bool r2 = PatchIATByName("ADVAPI32.dll", "RegQueryValueExA", (void*)&Hook_RegQueryValueExA, (void**)&g_origRegQueryValueExA);
    bool r3 = PatchIATByName("ADVAPI32.dll", "RegCloseKey",      (void*)&Hook_RegCloseKey,      (void**)&g_origRegCloseKey);
    bool f1 = PatchIATByName("KERNEL32.dll", "CreateFileA",      (void*)&Hook_CreateFileA,      (void**)&g_origCreateFileA);
    DWHD_Log("No-CD & Language IAT hooks installed: reg=%d/%d/%d createFile=%d", (int)r1, (int)r2, (int)r3, (int)f1);

    AudioInit();
    bool a1 = PatchIATByName("WINMM.dll", "mciSendCommandA", (void*)&Hook_mciSendCommandA, nullptr);
    bool a2 = PatchIATByName("WINMM.dll", "auxGetNumDevs",   (void*)&Hook_auxGetNumDevs,   nullptr);
    bool a3 = PatchIATByName("WINMM.dll", "auxGetDevCapsA",  (void*)&Hook_auxGetDevCapsA,  nullptr);
    bool a4 = PatchIATByName("WINMM.dll", "auxGetVolume",    (void*)&Hook_auxGetVolume,    nullptr);
    bool a5 = PatchIATByName("WINMM.dll", "auxSetVolume",    (void*)&Hook_auxSetVolume,    nullptr);
    bool ds = PatchIATByName("DSOUND.dll", "DirectSoundCreate", (void*)&Hook_DirectSoundCreate, nullptr);
    DWHD_Log("CD-Audio & Zero-Freeze DirectSound IAT hooks installed: mci/aux=%d/%d/%d/%d/%d dsound=%d",
             (int)a1, (int)a2, (int)a3, (int)a4, (int)a5, (int)ds);
}

} // namespace DWHD
