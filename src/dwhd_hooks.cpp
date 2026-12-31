#include "dwhd_hooks.h"
#include "dwhd_addrs.h"
#include "dwhd_renderer.h"
#include "dwhd_audio.h"
#include "dwhd_dsound.h"
#include "dwhd_multiplayer.h"
#include "dwhd_watchdog.h"
#include <string.h>
#include <ctype.h>
#include <math.h>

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
static uint8_t* g_trampolinePuppetPlay = nullptr;
static uint8_t* g_trampolineTrackMove = nullptr;
static uint8_t* g_trampolineCogSendEx = nullptr;
static uint8_t* g_trampolineFreezePlayer = nullptr;
static uint8_t* g_trampolineUnfreezePlayer = nullptr;
static uint8_t* g_trampolineLoadPlr = nullptr;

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
// Sith Engine Physics Stabilization (OpenJKDF2 1/15s Slope Fix) & Co-op Hooks
// =========================================================================
static float     g_slopeMinDt      = 0.0001f;
static float     g_slopeCanonDt    = 1.0f / 15.0f; // OpenJKDF2 CANONICAL_PHYS_TICKRATE for DroidWorks
static float     g_slopeCanonHz    = 15.0f;
static uintptr_t g_slopeReturnAddr = 0;

// In sithPhysics_UpdateAttachedThingPhysics (EN 0x0045C0B4, FR 0x0045BE94):
// Scales the surface-normal velocity projection v109 by (dt * 15.0) when dt < 1/15s,
// fixing the classic 60 FPS slope-climbing drag bug identically to OpenJKDF2 dw-decomp!
static __declspec(naked) void Hook_SlopePhysicsCave() {
    __asm {
        push eax
        fld  dword ptr [esp + 0x94]
        fcom dword ptr [g_slopeMinDt]
        fnstsw ax
        and  ah, 0x45
        jnz  skip_scale
        fcom dword ptr [g_slopeCanonDt]
        fnstsw ax
        and  ah, 0x45
        cmp  ah, 0x01
        jne  skip_scale
        fmul dword ptr [g_slopeCanonHz]
        fmulp st(1), st(0)
        jmp  done_scale
    skip_scale:
        fstp st(0)
    done_scale:
        pop  eax
        fld  dword ptr [esp + 0x34]
        fld  dword ptr [esp + 0x38]
        jmp  dword ptr [g_slopeReturnAddr]
    }
}

static bool InstallSlopePhysicsPatch(uintptr_t addr) {
    static const uint8_t kExpected[8] = { 0xD9, 0x44, 0x24, 0x34, 0xD9, 0x44, 0x24, 0x38 };
    uint8_t* p = (uint8_t*)addr;
    if (memcmp(p, kExpected, 8) != 0) return false;
    g_slopeReturnAddr = addr + 8;
    DWORD oldProt = 0;
    if (!VirtualProtect(p, 8, PAGE_EXECUTE_READWRITE, &oldProt)) return false;
    int32_t rel = (int32_t)((uintptr_t)&Hook_SlopePhysicsCave - (addr + 5));
    p[0] = 0xE9;
    memcpy(p + 1, &rel, 4);
    p[5] = 0x90;
    p[6] = 0x90;
    p[7] = 0x90;
    DWORD dummy = 0;
    VirtualProtect(p, 8, oldProt, &dummy);
    FlushInstructionCache(GetCurrentProcess(), p, 8);
    return true;
}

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

// =========================================================================
// Keyboard + Mouse Camera Look Mode (toggled via '²' / scan code 0x29)
// Uses Raw Input (WM_INPUT) -> ZERO Windows mouse acceleration!
// Horizontal mouse -> droid/camera yaw (lookOrientation +0x88)
// Vertical mouse   -> camera pitch (actorParams.headPYR.x +0x15C)
// While active: Left Click -> S (arm), Z/W -> Forward (UP), S -> Backward (DOWN)
// =========================================================================
static volatile LONG g_mouseLookActive = 0;
static volatile LONG g_mouseDeltaX = 0;
static volatile LONG g_mouseDeltaY = 0;
static volatile LONG g_mouseLmbDown = 0;
static volatile LONG g_mouseRmbDown = 0;
static volatile LONG g_mouseMmbDown = 0;
static volatile LONG g_mouseLmbLatch = 0;
static volatile LONG g_mouseMmbLatch = 0;
static bool          g_rawInputRegistered = false;
static HWND          g_mouseLookHwnd = nullptr;
static volatile bool g_diNeedReleaseMove = false;

static bool GetWindowScreenCenter(HWND hwnd, POINT& outCenter, RECT& outScreenRect) {
    if (!hwnd || !IsWindow(hwnd)) return false;
    RECT cr = {};
    if (!GetClientRect(hwnd, &cr)) return false;
    POINT tl = { cr.left, cr.top };
    POINT br = { cr.right, cr.bottom };
    ClientToScreen(hwnd, &tl);
    ClientToScreen(hwnd, &br);
    outScreenRect.left = tl.x;
    outScreenRect.top = tl.y;
    outScreenRect.right = br.x;
    outScreenRect.bottom = br.y;
    outCenter.x = (tl.x + br.x) / 2;
    outCenter.y = (tl.y + br.y) / 2;
    return (br.x > tl.x && br.y > tl.y);
}

void Controls_DisableMouseLook() {
    if (InterlockedExchange(&g_mouseLookActive, 0) != 0) {
        HWND hwnd = g_mouseLookHwnd;
        g_mouseLookHwnd = nullptr;
        ClipCursor(nullptr);
        InterlockedExchange(&g_mouseDeltaX, 0);
        InterlockedExchange(&g_mouseDeltaY, 0);
        InterlockedExchange(&g_mouseLmbDown, 0);
        InterlockedExchange(&g_mouseRmbDown, 0);
        InterlockedExchange(&g_mouseMmbDown, 0);
        InterlockedExchange(&g_mouseLmbLatch, 0);
        InterlockedExchange(&g_mouseMmbLatch, 0);
        g_diNeedReleaseMove = true;
        // Restore the game's 2D cursor to screen center so it is immediately usable in menus
        POINT center = {};
        RECT scrRc = {};
        if (hwnd && GetWindowScreenCenter(hwnd, center, scrRc)) {
            SetCursorPos(center.x, center.y);
        }
        SetGameCursorPos2D(320, 240);
        MP_ShowToast(g_isFrenchExe ? "Mode Souris + Clavier DESACTIVE" : "Mouse + Keyboard mode OFF");
    }
}

void Controls_ToggleMouseLook(HWND hwnd) {
    if (g_mouseLookActive) {
        Controls_DisableMouseLook();
        return;
    }
    // Only engage mouse look while inside a 3D mission (not in 2D Workshop/menus)
    uint8_t* world = *(uint8_t**)g_addr.sithWorld_pCurWorld;
    uint8_t* localPlayer = *(uint8_t**)g_addr.sithPlayer_pLocal;
    if (!world || !localPlayer) {
        MP_ShowToast(g_isFrenchExe
                         ? "Mode Souris + Clavier disponible en mission 3D uniquement."
                         : "Mouse + Keyboard mode is only available inside 3D missions.");
        return;
    }
    if (!g_rawInputRegistered && hwnd) {
        RAWINPUTDEVICE rid = {};
        rid.usUsagePage = 0x01; // HID_USAGE_PAGE_GENERIC
        rid.usUsage     = 0x02; // HID_USAGE_GENERIC_MOUSE
        rid.dwFlags     = 0;
        rid.hwndTarget  = hwnd;
        if (RegisterRawInputDevices(&rid, 1, sizeof(rid))) {
            g_rawInputRegistered = true;
        }
    }
    POINT center = {};
    RECT scrRc = {};
    if (GetWindowScreenCenter(hwnd, center, scrRc)) {
        g_mouseLookHwnd = hwnd;
        InterlockedExchange(&g_mouseDeltaX, 0);
        InterlockedExchange(&g_mouseDeltaY, 0);
        InterlockedExchange(&g_mouseLmbDown, 0);
        InterlockedExchange(&g_mouseRmbDown, 0);
        InterlockedExchange(&g_mouseMmbDown, 0);
        InterlockedExchange(&g_mouseLmbLatch, 0);
        InterlockedExchange(&g_mouseMmbLatch, 0);
        // Park the game's internal 2D software cursor at bottom-right (639,479) so it is hidden off-screen
        SetGameCursorPos2D(639, 479);
        SetCursor(nullptr);
        InterlockedExchange(&g_mouseLookActive, 1);
        ClipCursor(&scrRc);
        SetCursorPos(center.x, center.y);
        MP_ShowToast(g_isFrenchExe
                         ? "Mode Souris+Clavier ACTIVE (ZQSD, ClicG=Bras, ClicD=Special, ² quitter)"
                         : "Mouse+Keyboard ON (WASD, LClick=Arm, RClick=Special, ` to exit)");
    }
}

bool Controls_IsMouseLookActive() {
    return g_mouseLookActive != 0;
}

void Controls_SetMouseLeftButton(bool down) {
    InterlockedExchange(&g_mouseLmbDown, down ? 1 : 0);
    if (down) InterlockedExchange(&g_mouseLmbLatch, 1);
}

void Controls_SetMouseRightButton(bool down) {
    InterlockedExchange(&g_mouseRmbDown, down ? 1 : 0);
}

void Controls_SetMouseMiddleButton(bool down) {
    InterlockedExchange(&g_mouseMmbDown, down ? 1 : 0);
    if (down) InterlockedExchange(&g_mouseMmbLatch, 1);
}

void Controls_OnRawInput(LPARAM lParam) {
    if (!g_mouseLookActive) return;
    UINT sz = 0;
    if (GetRawInputData((HRAWINPUT)lParam, RID_INPUT, nullptr, &sz, sizeof(RAWINPUTHEADER)) != 0 || sz == 0 || sz > 256) {
        return;
    }
    BYTE buf[256];
    if (GetRawInputData((HRAWINPUT)lParam, RID_INPUT, buf, &sz, sizeof(RAWINPUTHEADER)) == sz) {
        const RAWINPUT* ri = (const RAWINPUT*)buf;
        if (ri->header.dwType == RIM_TYPEMOUSE && !(ri->data.mouse.usFlags & MOUSE_MOVE_ABSOLUTE)) {
            LONG dx = ri->data.mouse.lLastX;
            LONG dy = ri->data.mouse.lLastY;
            if (dx != 0) InterlockedExchangeAdd(&g_mouseDeltaX, dx);
            if (dy != 0) InterlockedExchangeAdd(&g_mouseDeltaY, dy);
        }
    }
}

void Controls_OnMouseMove(HWND hwnd) {
    if (!g_mouseLookActive) return;
    POINT center = {};
    RECT scrRc = {};
    if (!GetWindowScreenCenter(hwnd, center, scrRc)) return;
    // Keep cursor pinned at center so it never hits screen edges; if Raw Input failed, fall back to delta
    if (!g_rawInputRegistered) {
        POINT cur = {};
        if (GetCursorPos(&cur)) {
            LONG dx = cur.x - center.x;
            LONG dy = cur.y - center.y;
            if (dx != 0) InterlockedExchangeAdd(&g_mouseDeltaX, dx);
            if (dy != 0) InterlockedExchangeAdd(&g_mouseDeltaY, dy);
        }
    }
    SetCursorPos(center.x, center.y);
}

static void Controls_OnGameTick() {
    if (!g_mouseLookActive) return;
    uint8_t* world = *(uint8_t**)g_addr.sithWorld_pCurWorld;
    uint8_t* localPlayer = *(uint8_t**)g_addr.sithPlayer_pLocal;
    if (!world || !localPlayer) {
        Controls_DisableMouseLook();
        return;
    }

    LONG dx = InterlockedExchange(&g_mouseDeltaX, 0);
    LONG dy = InterlockedExchange(&g_mouseDeltaY, 0);
    if (dx == 0 && dy == 0) return;

    // Raw hardware counts (zero Windows acceleration) with comfortable reduced horizontal sensitivity
    const float sensYaw   = 0.08f; // degrees per raw count (left/right)
    const float sensPitch = 0.09f; // degrees per raw count (up/down)
    __try {
        // Horizontal mouse -> rotate droid/camera yaw (lookOrientation at +0x88: rvec, lvec, uvec)
        if (dx != 0) {
            float rad = (float)dx * sensYaw * (3.14159265f / 180.0f);
            float c = cosf(rad);
            float s = sinf(rad);
            float* m = (float*)(localPlayer + 0x88); // m[0..2]=rvec, m[3..5]=lvec, m[6..8]=uvec
            float rx = m[0], ry = m[1], rz = m[2];
            float lx = m[3], ly = m[4], lz = m[5];
            m[0] =  c * rx - s * lx;
            m[1] =  c * ry - s * ly;
            m[2] =  c * rz - s * lz;
            m[3] =  s * rx + c * lx;
            m[4] =  s * ry + c * ly;
            m[5] =  s * rz + c * lz;
            // Re-normalize rvec & lvec to prevent floating-point drift
            float rLen = sqrtf(m[0]*m[0] + m[1]*m[1] + m[2]*m[2]);
            if (rLen > 1e-5f) { m[0] /= rLen; m[1] /= rLen; m[2] /= rLen; }
            float lLen = sqrtf(m[3]*m[3] + m[4]*m[4] + m[5]*m[5]);
            if (lLen > 1e-5f) { m[3] /= lLen; m[4] /= lLen; m[5] /= lLen; }
        }

        // Vertical mouse -> adjust camera/head pitch (actorParams.headPYR.x at +0x15C)
        if (dy != 0) {
            float& pitch = *(float*)(localPlayer + 0x15C);
            float minP = *(float*)(localPlayer + 0x174);
            float maxP = *(float*)(localPlayer + 0x178);
            if (!isfinite(minP) || minP >= -1.0f || minP < -89.0f) minP = -65.0f;
            if (!isfinite(maxP) || maxP <=  1.0f || maxP >  89.0f) maxP =  65.0f;
            if (!isfinite(pitch)) pitch = 0.0f;
            pitch -= (float)dy * sensPitch; // mouse UP (dy < 0) looks UP (+pitch)
            if (pitch < minP) pitch = minP;
            if (pitch > maxP) pitch = maxP;
        }
    } __except(EXCEPTION_EXECUTE_HANDLER) {
    }
}

// =========================================================================
// DirectInput Keyboard Remap Hook (active ONLY while '²' Mouselook is ON)
// Hooks BOTH GetDeviceState (slot 9) AND GetDeviceData (slot 10, buffered)!
// Maps Z/W (DIK_W 0x11) -> Forward (DIK_UP 0xC8),
//      S   (DIK_S 0x1F) -> Backward (DIK_DOWN 0xD0),
//      Left Mouse Click -> Arm Action (DIK_S 0x1F),
//      Right Mouse Click -> Special Head Function (DIK_H 0x23)
// =========================================================================
struct DW_DIDEVICEOBJECTDATA {
    DWORD dwOfs;
    DWORD dwData;
    DWORD dwTimeStamp;
    DWORD dwSequence;
};

static const GUID kGUID_SysKeyboard = {
    0x6F1D2B61, 0xD5A0, 0x11CF, { 0xBF, 0xC7, 0x44, 0x45, 0x53, 0x54, 0x00, 0x00 }
};

typedef HRESULT (WINAPI *PFN_DirectInputCreateA)(HINSTANCE, DWORD, void**, void*);
typedef HRESULT (STDMETHODCALLTYPE *PFN_DICreateDevice)(void* self, const GUID* rguid, void** ppDev, void* pUnk);
typedef HRESULT (STDMETHODCALLTYPE *PFN_DIGetDeviceState)(void* self, DWORD cbData, LPVOID lpvData);
typedef HRESULT (STDMETHODCALLTYPE *PFN_DIGetDeviceData)(void* self, DWORD cbObjectData, LPVOID rgdod, LPDWORD pdwInOut, DWORD dwFlags);

static PFN_DirectInputCreateA g_origDirectInputCreateA = nullptr;
static PFN_DICreateDevice     g_origDICreateDevice     = nullptr;
static PFN_DIGetDeviceState   g_origDIGetDeviceState   = nullptr;
static PFN_DIGetDeviceData    g_origDIGetDeviceData    = nullptr;
static void*                  g_diKeyboardDev          = nullptr;
static bool                   g_diSentLmb              = false;
static bool                   g_diSentMmb              = false;
static DWORD                  g_diSynthSeq             = 0x7F000000u;

static bool PatchVtableSlot(void* comObj, int slotIdx, void* newFn, void** outOrig) {
    if (!comObj) return false;
    void** vtbl = *(void***)comObj;
    if (!vtbl) return false;
    if (vtbl[slotIdx] == newFn) return true;
    DWORD oldProt = 0;
    if (!VirtualProtect(&vtbl[slotIdx], sizeof(void*), PAGE_EXECUTE_READWRITE, &oldProt)) return false;
    if (outOrig && !*outOrig) *outOrig = vtbl[slotIdx];
    vtbl[slotIdx] = newFn;
    DWORD dummy = 0;
    VirtualProtect(&vtbl[slotIdx], sizeof(void*), oldProt, &dummy);
    return true;
}

static HRESULT STDMETHODCALLTYPE Hook_DIGetDeviceState(void* self, DWORD cbData, LPVOID lpvData) {
    HRESULT hr = g_origDIGetDeviceState ? g_origDIGetDeviceState(self, cbData, lpvData) : E_FAIL;
    if (SUCCEEDED(hr) && cbData == 256 && lpvData && g_mouseLookActive) {
        uint8_t* keys = (uint8_t*)lpvData;
        bool zDown   = (keys[0x11] & 0x80) != 0; // DIK_W ('Z' on AZERTY, 'W' on QWERTY)
        bool sDown   = (keys[0x1F] & 0x80) != 0; // DIK_S ('S')
        bool qDown   = (keys[0x1E] & 0x80) != 0; // DIK_A ('Q' on AZERTY, 'A' on QWERTY)
        bool dDown   = (keys[0x20] & 0x80) != 0; // DIK_D ('D')
        bool lmbDown = (g_mouseLmbDown != 0);
        bool mmbDown = (g_mouseMmbDown != 0);

        if (zDown) keys[0xC8] |= 0x80;           // DIK_UP (Forward)
        if (sDown) keys[0xD0] |= 0x80;           // DIK_DOWN (Backward)
        if (qDown) keys[0x4F] |= 0x80;           // DIK_NUMPAD1 (Strafe Left)
        if (dDown) keys[0x51] |= 0x80;           // DIK_NUMPAD3 (Strafe Right)
        keys[0x11] = 0;                          // Suppress raw W/Z
        keys[0x1F] = 0;                          // Suppress raw S (arm mapped to 0x49)
        keys[0x1E] = 0;                          // Suppress raw A/Q (left arm mapped to 0x47)
        keys[0x20] = 0;                          // Suppress raw D (prevents CENTER resetting camera pitch!)
        if (lmbDown) keys[0x49] |= 0x80;         // Left Click -> DIK_NUMPAD9 (Droid Arm 1/auto)
        if (mmbDown) keys[0x47] |= 0x80;         // Middle Click -> DIK_NUMPAD7 (Droid Arm 2)
    }
    return hr;
}

static HRESULT STDMETHODCALLTYPE Hook_DIGetDeviceData(void* self, DWORD cbObjectData, LPVOID rgdod, LPDWORD pdwInOut, DWORD dwFlags) {
    DWORD maxOut = pdwInOut ? *pdwInOut : 0;
    HRESULT hr = g_origDIGetDeviceData ? g_origDIGetDeviceData(self, cbObjectData, rgdod, pdwInOut, dwFlags) : E_FAIL;
    if (SUCCEEDED(hr) && self == g_diKeyboardDev && rgdod && pdwInOut && cbObjectData >= sizeof(DW_DIDEVICEOBJECTDATA)) {
        static bool s_loggedData = false;
        if (!s_loggedData) {
            s_loggedData = true;
            DWHD_Log("DirectInput: Keyboard GetDeviceData active (cb=%u)", (unsigned)cbObjectData);
        }
        uint8_t* base = (uint8_t*)rgdod;
        DWORD count = *pdwInOut;
        bool isPeek = (dwFlags & 0x00000001u) != 0; // DIGDD_PEEK

        if (g_mouseLookActive) {
            for (DWORD i = 0; i < count; ++i) {
                DW_DIDEVICEOBJECTDATA* ev = (DW_DIDEVICEOBJECTDATA*)(base + i * cbObjectData);
                if (ev->dwOfs == 0x11) {
                    ev->dwOfs = 0xC8; // Z/W -> DIK_UP (Forward)
                } else if (ev->dwOfs == 0x1F) {
                    ev->dwOfs = 0xD0; // S   -> DIK_DOWN (Backward)
                } else if (ev->dwOfs == 0x1E) {
                    ev->dwOfs = 0x4F; // Q/A -> DIK_NUMPAD1 (Strafe Left)
                } else if (ev->dwOfs == 0x20) {
                    ev->dwOfs = 0x51; // D   -> DIK_NUMPAD3 (Strafe Right, avoids CENTER pitch reset!)
                }
            }
        }

        if (!isPeek) {
            DWORD nowMs = GetTickCount();
            auto pushEv = [&](DWORD ofs, bool down) {
                if (count < maxOut) {
                    DW_DIDEVICEOBJECTDATA* ev = (DW_DIDEVICEOBJECTDATA*)(base + count * cbObjectData);
                    memset(ev, 0, cbObjectData);
                    ev->dwOfs = ofs;
                    ev->dwData = down ? 0x80u : 0x00u;
                    ev->dwTimeStamp = nowMs;
                    ev->dwSequence = ++g_diSynthSeq;
                    count++;
                    return true;
                }
                return false;
            };

            // Left Click -> DIK_NUMPAD9 (0x49 = SELECT2 = Droid Arm; conflict-free with S backward!).
            // Latch guarantees even <16ms rapid taps always emit key-down then key-up across ticks.
            bool lmbLatched = (g_mouseLookActive && InterlockedExchange(&g_mouseLmbLatch, 0) != 0);
            bool wantLmb = (g_mouseLookActive && g_mouseLmbDown != 0) || (!g_diSentLmb && lmbLatched);
            if (wantLmb != g_diSentLmb) {
                if (pushEv(0x49, wantLmb)) g_diSentLmb = wantLmb;
            }

            // Middle Click -> DIK_NUMPAD7 (0x47 = SELECT1 = Secondary Left Arm)
            bool mmbLatched = (g_mouseLookActive && InterlockedExchange(&g_mouseMmbLatch, 0) != 0);
            bool wantMmb = (g_mouseLookActive && g_mouseMmbDown != 0) || (!g_diSentMmb && mmbLatched);
            if (wantMmb != g_diSentMmb) {
                if (pushEv(0x47, wantMmb)) g_diSentMmb = wantMmb;
            }

            if (!g_mouseLookActive && g_diNeedReleaseMove && count + 4 <= maxOut) {
                pushEv(0xC8, false); // DIK_UP up
                pushEv(0xD0, false); // DIK_DOWN up
                pushEv(0x4F, false); // DIK_NUMPAD1 up
                pushEv(0x51, false); // DIK_NUMPAD3 up
                g_diNeedReleaseMove = false;
            }
            *pdwInOut = count;
        }
    }
    return hr;
}

static HRESULT STDMETHODCALLTYPE Hook_DICreateDevice(void* self, const GUID* rguid, void** ppDev, void* pUnk) {
    HRESULT hr = g_origDICreateDevice ? g_origDICreateDevice(self, rguid, ppDev, pUnk) : E_FAIL;
    if (SUCCEEDED(hr) && ppDev && *ppDev) {
        bool isKbd = (rguid && memcmp(rguid, &kGUID_SysKeyboard, sizeof(GUID)) == 0);
        if (isKbd) {
            g_diKeyboardDev = *ppDev;
            DWHD_Log("DirectInput: Hooked Keyboard device %p (GetDeviceState + GetDeviceData)", *ppDev);
        }
        PatchVtableSlot(*ppDev, 9,  (void*)&Hook_DIGetDeviceState, (void**)&g_origDIGetDeviceState);
        PatchVtableSlot(*ppDev, 10, (void*)&Hook_DIGetDeviceData,  (void**)&g_origDIGetDeviceData);
    }
    return hr;
}

static HRESULT WINAPI Hook_DirectInputCreateA(HINSTANCE hInst, DWORD dwVer, void** ppDI, void* pUnk) {
    HRESULT hr = g_origDirectInputCreateA ? g_origDirectInputCreateA(hInst, dwVer, ppDI, pUnk) : E_FAIL;
    if (SUCCEEDED(hr) && ppDI && *ppDI) {
        PatchVtableSlot(*ppDI, 3, (void*)&Hook_DICreateDevice, (void**)&g_origDICreateDevice);
    }
    return hr;
}

static int __cdecl Hook_sithMain_Tick() {
    Watchdog_Beat("sithMain_Tick");
    Watchdog_CountTick();
    Notify3DGameplayTick();
    int res = 0;
    if (g_trampolineMainTick) {
        res = ((int(__cdecl*)())g_trampolineMainTick)();
    }
    Controls_OnGameTick();
    MP_OnGameTick();
    return res;
}

static void __cdecl Hook_sithPlayer_Close() {
    DWHD_Log("sithPlayer_Close called (unloading mission)");
    Watchdog_Beat("sithPlayer_Close");
    Controls_DisableMouseLook();
    Notify3DGameplayUnload();
    MP_OnLevelUnload();
    if (g_trampolinePlayerClose) {
        ((void(__cdecl*)())g_trampolinePlayerClose)();
    }
}

// Co-op v2 Trampoline Callers & Hooks (Droid Animations, Doors/Elevators, COG Triggers)
int CallOrig_PuppetPlayMode(void* thing, int subMode, int callback) {
    if (g_trampolinePuppetPlay) {
        return ((int(__cdecl*)(void*, int, int))g_trampolinePuppetPlay)(thing, subMode, callback);
    }
    if (g_addr.fnPuppetPlayMode) {
        return ((int(__cdecl*)(void*, int, int))g_addr.fnPuppetPlayMode)(thing, subMode, callback);
    }
    return -1;
}

void CallOrig_TrackMoveToFrame(void* thing, int goalFrame, float speed) {
    if (g_trampolineTrackMove) {
        ((void(__cdecl*)(void*, int, float))g_trampolineTrackMove)(thing, goalFrame, speed);
    } else if (g_addr.fnTrackMoveToFrame) {
        ((void(__cdecl*)(void*, int, float))g_addr.fnTrackMoveToFrame)(thing, goalFrame, speed);
    }
}

float CallOrig_CogSendMessageEx(void* cog, int msgId, int senderType, int senderIdx,
                                int sourceType, int sourceIdx, int linkId,
                                float p0, float p1, float p2, float p3) {
    if (g_trampolineCogSendEx) {
        return ((float(__cdecl*)(void*, int, int, int, int, int, int, float, float, float, float))g_trampolineCogSendEx)(
            cog, msgId, senderType, senderIdx, sourceType, sourceIdx, linkId, p0, p1, p2, p3);
    }
    if (g_addr.fnCogSendMessageEx) {
        return ((float(__cdecl*)(void*, int, int, int, int, int, int, float, float, float, float))g_addr.fnCogSendMessageEx)(
            cog, msgId, senderType, senderIdx, sourceType, sourceIdx, linkId, p0, p1, p2, p3);
    }
    return 0.0f;
}

static int __cdecl Hook_sithPuppet_PlayMode(void* thing, int subMode, int callback) {
    int res = CallOrig_PuppetPlayMode(thing, subMode, callback);
    if (res >= 0) {
        MP_OnLocalPuppetPlayMode(thing, subMode);
    }
    return res;
}

static void __cdecl Hook_sithTrackThing_MoveToFrame(void* thing, int goalFrame, float speed) {
    CallOrig_TrackMoveToFrame(thing, goalFrame, speed);
    MP_OnLocalDoorMove(thing, goalFrame, speed);
}

static float __cdecl Hook_sithCog_SendMessageEx(void* cog, int msgId, int senderType, int senderIdx,
                                                int sourceType, int sourceIdx, int linkId,
                                                float p0, float p1, float p2, float p3) {
    float res = CallOrig_CogSendMessageEx(cog, msgId, senderType, senderIdx, sourceType, sourceIdx, linkId, p0, p1, p2, p3);
    MP_OnLocalCogMessage(cog, msgId, senderType, senderIdx, sourceType, sourceIdx, linkId, p0, p1, p2, p3);
    return res;
}

static int __cdecl Hook_dwCog_FreezePlayer() {
    if (MP_ShouldSuppressRemoteFreeze()) {
        return 0;
    }
    return g_trampolineFreezePlayer ? ((int(__cdecl*)())g_trampolineFreezePlayer)() : 0;
}

static int __cdecl Hook_dwCog_UnfreezePlayer() {
    if (MP_ConsumeSuppressedRemoteUnfreeze()) {
        return 0;
    }
    return g_trampolineUnfreezePlayer ? ((int(__cdecl*)())g_trampolineUnfreezePlayer)() : 0;
}

// =========================================================================
// Bidirectional In-Game Sound / Music Options Persistence (.plr <-> INI)
// Fixes the 1998 DroidWorks bug where dw_settingMusicVol (50) and
// dw_settingSoundVol (60) reset at boot and were never saved on Options exit.
// =========================================================================
static bool  g_audioEngineBootApplied = false;
static int   g_lastEngineMusVol = -1;
static int   g_lastEngineSfxVol = -1;
static bool  g_plrVolumeSavePending = false;
static DWORD g_plrVolumeChangeMs = 0;

static void ApplyVolumesToEngine(int musVol, int sfxVol) {
    if (musVol < 0) musVol = 0; if (musVol > 100) musVol = 100;
    if (sfxVol < 0) sfxVol = 0; if (sfxVol > 100) sfxVol = 100;
    __try {
        if (g_addr.dwSettingMusicVol) *(uint32_t*)g_addr.dwSettingMusicVol = (uint32_t)musVol;
        if (g_addr.dwSettingSoundVol) *(uint32_t*)g_addr.dwSettingSoundVol = (uint32_t)sfxVol;
        if (g_addr.fnUpdateMusicVol) {
            ((void(__cdecl*)(float))g_addr.fnUpdateMusicVol)((float)musVol * 0.01f);
        }
        if (g_addr.dwSound_pManager && g_addr.fnSetMenuVol) {
            void* pMgr = *(void**)g_addr.dwSound_pManager;
            if (pMgr) {
                typedef void (__fastcall *PFN_SetMenuVol)(void* self, void* edx, float vol);
                ((PFN_SetMenuVol)g_addr.fnSetMenuVol)(pMgr, nullptr, (float)sfxVol * 0.01f);
            }
        }
        g_lastEngineMusVol = musVol;
        g_lastEngineSfxVol = sfxVol;
    } __except(EXCEPTION_EXECUTE_HANDLER) {
    }
}

void Audio_FlushProfileSave() {
    if (!g_plrVolumeSavePending) return;
    g_plrVolumeSavePending = false;
    if (!g_addr.fnSavePlr) return;
    __try {
        // dwPlayer_SavePlr safely returns immediately if dwPlayer_name.length == 0
        ((void(__cdecl*)())g_addr.fnSavePlr)();
    } __except(EXCEPTION_EXECUTE_HANDLER) {
    }
}

void Audio_SyncEngineVolumes() {
    if (!g_addr.dwSettingMusicVol || !g_addr.dwSettingSoundVol) return;
    __try {
        void* pMgr = g_addr.dwSound_pManager ? *(void**)g_addr.dwSound_pManager : nullptr;
        if (!g_audioEngineBootApplied) {
            if (!pMgr) return; // Wait until dwSound_Startup has created the sound manager
            g_audioEngineBootApplied = true;
            ApplyVolumesToEngine(g_cfg.musicVolume, g_cfg.soundVolume);
            DWHD_Log("AudioSync: Applied saved volumes to engine (Music=%d%%, Sound=%d%%)",
                     g_cfg.musicVolume, g_cfg.soundVolume);
            return;
        }

        int curMus = (int)*(uint32_t*)g_addr.dwSettingMusicVol;
        int curSfx = (int)*(uint32_t*)g_addr.dwSettingSoundVol;
        if (curMus < 0 || curMus > 100 || curSfx < 0 || curSfx > 100) return;

        if (curMus != g_lastEngineMusVol || curSfx != g_lastEngineSfxVol) {
            g_lastEngineMusVol = curMus;
            g_lastEngineSfxVol = curSfx;
            DWHD_SaveAudioConfig(curMus, curSfx);
            g_plrVolumeSavePending = true;
            g_plrVolumeChangeMs = GetTickCount();
            DWHD_Log("AudioSync: Saved in-game volume slider change -> Music=%d%%, Sound=%d%%", curMus, curSfx);
        } else if (g_plrVolumeSavePending && (GetTickCount() - g_plrVolumeChangeMs) >= 600) {
            Audio_FlushProfileSave();
        }
    } __except(EXCEPTION_EXECUTE_HANDLER) {
    }
}

static void __cdecl Hook_dwPlayer_LoadPlr(const char* pName) {
    if (g_trampolineLoadPlr) {
        ((void(__cdecl*)(const char*))g_trampolineLoadPlr)(pName);
    }
    __try {
        int plrMus = g_addr.dwSettingMusicVol ? (int)*(uint32_t*)g_addr.dwSettingMusicVol : 50;
        int plrSfx = g_addr.dwSettingSoundVol ? (int)*(uint32_t*)g_addr.dwSettingSoundVol : 60;
        if (g_cfg.volumeSavedInIni) {
            // Keep the user's global/launcher/in-game volume instead of letting an old .plr reset to 50/60
            ApplyVolumesToEngine(g_cfg.musicVolume, g_cfg.soundVolume);
            if (plrMus != g_cfg.musicVolume || plrSfx != g_cfg.soundVolume) {
                g_plrVolumeSavePending = true;
                g_plrVolumeChangeMs = GetTickCount();
            }
        } else {
            // First time running without saved INI volumes: adopt custom .plr volumes into INI
            g_lastEngineMusVol = plrMus;
            g_lastEngineSfxVol = plrSfx;
            DWHD_SaveAudioConfig(plrMus, plrSfx);
        }
    } __except(EXCEPTION_EXECUTE_HANDLER) {
    }
}

// =========================================================================
// Zero-Copy Language File Redirector & Unified FR/EN Save Redirector
// Redirects dw*.gob and Movie\*.san -> Lang\FR\ or Lang\EN\ cleanly,
// and redirects FR's "Joueur\" saves -> shared "Player\" so FR & EN share
// 100% of profiles (.plr), droid blueprints (.drd), and screenshots!
// =========================================================================
typedef HANDLE (WINAPI *PFN_CreateFileA)(LPCSTR, DWORD, DWORD, LPSECURITY_ATTRIBUTES, DWORD, DWORD, HANDLE);
typedef HANDLE (WINAPI *PFN_FindFirstFileA)(LPCSTR, LPWIN32_FIND_DATAA);
typedef BOOL   (WINAPI *PFN_CreateDirectoryA)(LPCSTR, LPSECURITY_ATTRIBUTES);
typedef BOOL   (WINAPI *PFN_RemoveDirectoryA)(LPCSTR);
typedef BOOL   (WINAPI *PFN_DeleteFileA)(LPCSTR);

static PFN_CreateFileA      g_origCreateFileA = nullptr;
static PFN_FindFirstFileA   g_origFindFirstFileA = nullptr;
static PFN_CreateDirectoryA g_origCreateDirectoryA = nullptr;
static PFN_RemoveDirectoryA g_origRemoveDirectoryA = nullptr;
static PFN_DeleteFileA      g_origDeleteFileA = nullptr;

static bool EndsWithCI(const char* s, const char* suf) {
    size_t sl = strlen(s), fl = strlen(suf);
    if (fl > sl) return false;
    return _stricmp(s + (sl - fl), suf) == 0;
}

static bool IsSlash(char c) { return c == '\\' || c == '/'; }

// Redirects any FR "Joueur" save directory path to shared "Player" directory.
static bool RedirectJoueurToPlayer(LPCSTR inPath, char* outBuf, size_t outSize) {
    if (!inPath || !inPath[0]) return false;

    const char* p = inPath;
    size_t prefixLen = 0;

    size_t gdLen = strlen(g_gameDir);
    if (gdLen > 0 && _strnicmp(p, g_gameDir, gdLen) == 0 && IsSlash(p[gdLen])) {
        prefixLen = gdLen + 1;
        p += prefixLen;
    } else if (p[0] == '.' && IsSlash(p[1])) {
        prefixLen = 2;
        p += 2;
    }

    // Match "Joueur" followed by end-of-string or path separator
    if (_strnicmp(p, "Joueur", 6) == 0 && (p[6] == '\0' || IsSlash(p[6]))) {
        if (prefixLen >= outSize) return false;
        if (prefixLen > 0) memcpy(outBuf, inPath, prefixLen);
        int n = _snprintf_s(outBuf + prefixLen, outSize - prefixLen, _TRUNCATE, "Player%s", p + 6);
        return n > 0;
    }
    return false;
}

static HANDLE WINAPI Hook_CreateFileA(LPCSTR lpFileName, DWORD dwDesiredAccess, DWORD dwShareMode,
                                      LPSECURITY_ATTRIBUTES lpSec, DWORD dwDisp, DWORD dwFlags, HANDLE hTmpl) {
    char saveBuf[MAX_PATH];
    if (RedirectJoueurToPlayer(lpFileName, saveBuf, sizeof(saveBuf))) {
        return g_origCreateFileA ? g_origCreateFileA(saveBuf, dwDesiredAccess, dwShareMode, lpSec, dwDisp, dwFlags, hTmpl)
                                 : INVALID_HANDLE_VALUE;
    }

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

static HANDLE WINAPI Hook_FindFirstFileA(LPCSTR lpFileName, LPWIN32_FIND_DATAA lpFindFileData) {
    char saveBuf[MAX_PATH];
    if (RedirectJoueurToPlayer(lpFileName, saveBuf, sizeof(saveBuf))) {
        return g_origFindFirstFileA ? g_origFindFirstFileA(saveBuf, lpFindFileData) : INVALID_HANDLE_VALUE;
    }
    return g_origFindFirstFileA ? g_origFindFirstFileA(lpFileName, lpFindFileData) : INVALID_HANDLE_VALUE;
}

static BOOL WINAPI Hook_CreateDirectoryA(LPCSTR lpPathName, LPSECURITY_ATTRIBUTES lpSec) {
    char saveBuf[MAX_PATH];
    if (RedirectJoueurToPlayer(lpPathName, saveBuf, sizeof(saveBuf))) {
        return g_origCreateDirectoryA ? g_origCreateDirectoryA(saveBuf, lpSec) : FALSE;
    }
    return g_origCreateDirectoryA ? g_origCreateDirectoryA(lpPathName, lpSec) : FALSE;
}

static BOOL WINAPI Hook_RemoveDirectoryA(LPCSTR lpPathName) {
    char saveBuf[MAX_PATH];
    if (RedirectJoueurToPlayer(lpPathName, saveBuf, sizeof(saveBuf))) {
        return g_origRemoveDirectoryA ? g_origRemoveDirectoryA(saveBuf) : FALSE;
    }
    return g_origRemoveDirectoryA ? g_origRemoveDirectoryA(lpPathName) : FALSE;
}

static BOOL WINAPI Hook_DeleteFileA(LPCSTR lpFileName) {
    char saveBuf[MAX_PATH];
    if (RedirectJoueurToPlayer(lpFileName, saveBuf, sizeof(saveBuf))) {
        return g_origDeleteFileA ? g_origDeleteFileA(saveBuf) : FALSE;
    }
    return g_origDeleteFileA ? g_origDeleteFileA(lpFileName) : FALSE;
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
            const char* baseDir = g_langDir[0] ? g_langDir : g_gameDir;
            char cdTest[MAX_PATH];
            snprintf(cdTest, sizeof(cdTest), "%s\\dwCD.gob", baseDir);
            if (GetFileAttributesA(cdTest) != INVALID_FILE_ATTRIBUTES) {
                snprintf(outStr, sizeof(outStr), "%s\\", baseDir);
            } else {
                // Classic install without dwCD.gob copied yet: check if any mounted CD/ISO drive has dwCD.gob
                bool foundDrive = false;
                DWORD drives = GetLogicalDrives();
                for (int d = 0; d < 26; ++d) {
                    if (!(drives & (1u << d))) continue;
                    char probe[MAX_PATH];
                    snprintf(probe, sizeof(probe), "%c:\\dwCD.gob", 'A' + d);
                    if (GetFileAttributesA(probe) != INVALID_FILE_ATTRIBUTES) {
                        snprintf(outStr, sizeof(outStr), "%c:\\", 'A' + d);
                        foundDrive = true;
                        break;
                    }
                    snprintf(probe, sizeof(probe), "%c:\\DroidWorks\\dwCD.gob", 'A' + d);
                    if (GetFileAttributesA(probe) != INVALID_FILE_ATTRIBUTES) {
                        snprintf(outStr, sizeof(outStr), "%c:\\DroidWorks\\", 'A' + d);
                        foundDrive = true;
                        break;
                    }
                }
                if (!foundDrive) {
                    snprintf(outStr, sizeof(outStr), "%s\\", baseDir);
                }
            }
        } else if (_stricmp(valName, "InstallPath") == 0 ||
                   _stricmp(valName, "InstallType") == 0) {
            snprintf(outStr, sizeof(outStr), "%s\\", g_gameDir);
        } else if (_stricmp(valName, "Executable") == 0) {
            char selfExe[MAX_PATH] = {};
            if (GetModuleFileNameA(nullptr, selfExe, MAX_PATH) > 0) {
                snprintf(outStr, sizeof(outStr), "%s", selfExe);
            } else {
                snprintf(outStr, sizeof(outStr), "%s\\DroidWorks.exe", g_gameDir);
            }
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
        bool ok2 = g_trampolineFlush ? WriteJump5(g_addr.rdCache_Flush, (uintptr_t)&Hook_rdCache_Flush) : false;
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
        bool okSlope = false;
        if (g_cfg.fixSlopes && g_addr.sithPhysics_SlopeProj) {
            okSlope = InstallSlopePhysicsPatch(g_addr.sithPhysics_SlopeProj);
        }

        // Co-op v2 hooks (droid animations, smooth doors/elevators, COG switch/puzzle triggers)
        bool okPuppet = false, okTrack = false, okCog = false;
        const uint8_t* sigPuppet = (const uint8_t*)g_addr.fnPuppetPlayMode;
        const uint8_t* sigTrack  = (const uint8_t*)g_addr.fnTrackMoveToFrame;
        const uint8_t* sigCog    = (const uint8_t*)g_addr.fnCogSendMessageEx;

        if (sigPuppet && sigPuppet[0] == 0x53 && sigPuppet[1] == 0x55 && sigPuppet[2] == 0x56 &&
            sigPuppet[3] == 0x57 && sigPuppet[4] == 0x8B && sigPuppet[5] == 0x7C) {
            g_trampolinePuppetPlay = BuildTrampoline(g_addr.fnPuppetPlayMode, 8);
            if (g_trampolinePuppetPlay) okPuppet = WriteJump5(g_addr.fnPuppetPlayMode, (uintptr_t)&Hook_sithPuppet_PlayMode);
        }
        if (sigTrack && sigTrack[0] == 0x8B && sigTrack[1] == 0x44 && sigTrack[2] == 0x24 &&
            sigTrack[3] == 0x08 && sigTrack[4] == 0x56 && sigTrack[5] == 0x8B) {
            g_trampolineTrackMove = BuildTrampoline(g_addr.fnTrackMoveToFrame, 9);
            if (g_trampolineTrackMove) okTrack = WriteJump5(g_addr.fnTrackMoveToFrame, (uintptr_t)&Hook_sithTrackThing_MoveToFrame);
        }
        if (sigCog && sigCog[0] == 0x53 && sigCog[1] == 0x55 && sigCog[2] == 0x56 &&
            sigCog[3] == 0x8B && sigCog[4] == 0x74 && sigCog[5] == 0x24 && sigCog[6] == 0x10) {
            g_trampolineCogSendEx = BuildTrampoline(g_addr.fnCogSendMessageEx, 7);
            if (g_trampolineCogSendEx) okCog = WriteJump5(g_addr.fnCogSendMessageEx, (uintptr_t)&Hook_sithCog_SendMessageEx);
        }

        bool okFreeze = false;
        const uint8_t* sigFrz   = (const uint8_t*)g_addr.fnCogFreezePlayer;
        const uint8_t* sigUnfrz = (const uint8_t*)g_addr.fnCogUnfreezePlayer;
        if (sigFrz && sigFrz[0] == 0xA1 && sigFrz[5] == 0x40 &&
            sigUnfrz && sigUnfrz[0] == 0xA1 && sigUnfrz[5] == 0x83) {
            g_trampolineFreezePlayer   = BuildTrampoline(g_addr.fnCogFreezePlayer, 5);
            g_trampolineUnfreezePlayer = BuildTrampoline(g_addr.fnCogUnfreezePlayer, 5);
            if (g_trampolineFreezePlayer && g_trampolineUnfreezePlayer) {
                okFreeze = WriteJump5(g_addr.fnCogFreezePlayer,   (uintptr_t)&Hook_dwCog_FreezePlayer) &&
                           WriteJump5(g_addr.fnCogUnfreezePlayer, (uintptr_t)&Hook_dwCog_UnfreezePlayer);
            }
        }

        bool okLoadPlr = false;
        const uint8_t* sigLoadPlr = (const uint8_t*)g_addr.fnLoadPlr;
        if (sigLoadPlr && sigLoadPlr[0] == 0x6A && sigLoadPlr[1] == 0xFF && sigLoadPlr[2] == 0x68) {
            g_trampolineLoadPlr = BuildTrampoline(g_addr.fnLoadPlr, 7);
            if (g_trampolineLoadPlr) {
                okLoadPlr = WriteJump5(g_addr.fnLoadPlr, (uintptr_t)&Hook_dwPlayer_LoadPlr);
            }
        }

        DWHD_Log("Sith gameplay hooks installed: mainTick=%d playerClose=%d timeTick=%d slope15Hz=%d loadPlr=%d coopV2(pup=%d trk=%d cog=%d frz=%d) (FixSlopes=%d)",
                 (int)okTick, (int)okClose, (int)okTime, (int)okSlope, (int)okLoadPlr, (int)okPuppet, (int)okTrack, (int)okCog, (int)okFreeze, (int)g_cfg.fixSlopes);
    } else {
        DWHD_Log("WARNING: Executable signature mismatch [%s] at 0x%08lX/0x%08lX! Skipping 3D hooks.",
                 g_addr.versionTag, (unsigned long)g_addr.rdCache_Flush, (unsigned long)g_addr.rdAdvanceFrame);
    }

    // Dynamic PE IAT hooks (work on both EN & FR!)
    bool r1 = PatchIATByName("ADVAPI32.dll", "RegOpenKeyExA",    (void*)&Hook_RegOpenKeyExA,    (void**)&g_origRegOpenKeyExA);
    bool r2 = PatchIATByName("ADVAPI32.dll", "RegQueryValueExA", (void*)&Hook_RegQueryValueExA, (void**)&g_origRegQueryValueExA);
    bool r3 = PatchIATByName("ADVAPI32.dll", "RegCloseKey",      (void*)&Hook_RegCloseKey,      (void**)&g_origRegCloseKey);
    bool f1 = PatchIATByName("KERNEL32.dll", "CreateFileA",      (void*)&Hook_CreateFileA,      (void**)&g_origCreateFileA);
    bool f2 = PatchIATByName("KERNEL32.dll", "FindFirstFileA",   (void*)&Hook_FindFirstFileA,   (void**)&g_origFindFirstFileA);
    bool f3 = PatchIATByName("KERNEL32.dll", "CreateDirectoryA", (void*)&Hook_CreateDirectoryA, (void**)&g_origCreateDirectoryA);
    bool f4 = PatchIATByName("KERNEL32.dll", "RemoveDirectoryA", (void*)&Hook_RemoveDirectoryA, (void**)&g_origRemoveDirectoryA);
    bool f5 = PatchIATByName("KERNEL32.dll", "DeleteFileA",      (void*)&Hook_DeleteFileA,      (void**)&g_origDeleteFileA);
    DWHD_Log("No-CD, Language & Unified Save IAT hooks installed: reg=%d/%d/%d fs=%d/%d/%d/%d/%d (Joueur->Player)",
             (int)r1, (int)r2, (int)r3, (int)f1, (int)f2, (int)f3, (int)f4, (int)f5);

    AudioInit();
    bool a1 = PatchIATByName("WINMM.dll", "mciSendCommandA", (void*)&Hook_mciSendCommandA, nullptr);
    bool a2 = PatchIATByName("WINMM.dll", "auxGetNumDevs",   (void*)&Hook_auxGetNumDevs,   nullptr);
    bool a3 = PatchIATByName("WINMM.dll", "auxGetDevCapsA",  (void*)&Hook_auxGetDevCapsA,  nullptr);
    bool a4 = PatchIATByName("WINMM.dll", "auxGetVolume",    (void*)&Hook_auxGetVolume,    nullptr);
    bool a5 = PatchIATByName("WINMM.dll", "auxSetVolume",    (void*)&Hook_auxSetVolume,    nullptr);
    bool ds = PatchIATByName("DSOUND.dll", "DirectSoundCreate", (void*)&Hook_DirectSoundCreate, nullptr);
    bool di = PatchIATByName("DINPUT.dll", "DirectInputCreateA", (void*)&Hook_DirectInputCreateA, (void**)&g_origDirectInputCreateA);
    DWHD_Log("CD-Audio, DirectSound & DirectInput IAT hooks installed: mci/aux=%d/%d/%d/%d/%d dsound=%d dinput=%d",
             (int)a1, (int)a2, (int)a3, (int)a4, (int)a5, (int)ds, (int)di);
}

} // namespace DWHD
