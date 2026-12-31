#include "dwhd_renderer.h"
#include "dwhd_hooks.h"
#include "dwhd_hud.h"
#include "dwhd_multiplayer.h"
#include "dwhd_watchdog.h"
#include <d3d11.h>
#include <dxgi.h>
#include <d3dcompiler.h>
#include <mmsystem.h>
#include <vector>
#include <unordered_map>
#include <algorithm>
#include <string>
#include <math.h>
#include <string.h>

#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "dxgi.lib")
#pragma comment(lib, "d3dcompiler.lib")

namespace DWHD {

static const int GAME_W = 640;
static const int GAME_H = 480;
static const uint8_t SENTINEL_BYTE = 0xFE;

// D3D11 Core
static HWND g_hwnd = nullptr;
static ID3D11Device* g_dev = nullptr;
static ID3D11DeviceContext* g_ctx = nullptr;
static IDXGISwapChain* g_swap = nullptr;
static ID3D11RenderTargetView* g_backRTV = nullptr;

// 2D Layer resources (640x480 8-bit)
static uint8_t g_frontBuf2D[GAME_W * GAME_H];  // Primary surface (single-buffered 2D menus & last flip)
static uint8_t g_backBuf2D[GAME_W * GAME_H];   // BackBuffer surface (Flip & 3D)
static uint8_t g_pre3DBuf2D[GAME_W * GAME_H];
static uint8_t g_overlayMask[GAME_W * GAME_H]; // 0 = show 3D, 255 = show 2D
static uint32_t g_paletteBGRA[256];            // 0xAARRGGBB (little endian B,G,R,A)
static bool g_paletteDirty = true;
static bool g_primaryDirty = false;
static DWORD g_lastFlipTick = 0;
static DWORD g_lastPrimaryPresentTick = 0;
static DWORD g_in3DPassStartTick = 0;
static DWORD g_last3DGameplayTick = 0;
static DWORD g_timerTicks = 0;
static uint64_t g_primaryPresentCount = 0;
static uint32_t g_presentFailCount = 0;
static DWORD g_lastPresentFailLogTick = 0;
static int g_deviceRecoverAttempts = 0;
static DWORD g_lastRecoverSuccessTick = 0;
static int g_gameplay3DLogCount = 0;

static ID3D11Texture2D* g_tex2DPre = nullptr;
static ID3D11ShaderResourceView* g_srv2DPre = nullptr;
static ID3D11Texture2D* g_tex2DPost = nullptr;
static ID3D11ShaderResourceView* g_srv2DPost = nullptr;
static ID3D11Texture2D* g_texMask = nullptr;
static ID3D11ShaderResourceView* g_srvMask = nullptr;
static ID3D11Texture2D* g_texPal = nullptr;
static ID3D11ShaderResourceView* g_srvPal = nullptr;

// 3D Native 1080p Render Target (MSAA + Resolve + Depth)
static int g_rt3DW = 1440;
static int g_rt3DH = 1080;
static int g_rt3DX = 240;
static int g_rt3DY = 0;
static int g_actualMSAA = 1;

static ID3D11Texture2D* g_tex3DMSAA = nullptr;
static ID3D11RenderTargetView* g_rtv3D = nullptr;
static ID3D11Texture2D* g_tex3DResolve = nullptr;
static ID3D11ShaderResourceView* g_srv3D = nullptr;
static ID3D11Texture2D* g_texDepth = nullptr;
static ID3D11DepthStencilView* g_dsv3D = nullptr;

// Shaders & States
static ID3D11VertexShader* g_vsQuad = nullptr;
static ID3D11PixelShader* g_ps2DPal = nullptr;
static ID3D11PixelShader* g_ps2DMask = nullptr;
static ID3D11PixelShader* g_psBlit3D = nullptr;

static ID3D11VertexShader* g_vs3D = nullptr;
static ID3D11VertexShader* g_vsClear3D = nullptr;
static ID3D11PixelShader* g_ps3DTex = nullptr;
static ID3D11PixelShader* g_ps3DSolid = nullptr;
static ID3D11PixelShader* g_psClear3D = nullptr;
static ID3D11DepthStencilState* g_dssClear = nullptr;
static ID3D11InputLayout* g_il3D = nullptr;

static ID3D11SamplerState* g_sampPoint = nullptr;
static ID3D11SamplerState* g_sampLinear = nullptr;
static ID3D11SamplerState* g_samp3D = nullptr;

static ID3D11RasterizerState* g_rsNoCull = nullptr;
static ID3D11RasterizerState* g_rsScissor = nullptr;
static ID3D11DepthStencilState* g_dssOff = nullptr;
static ID3D11DepthStencilState* g_dssOpaque = nullptr;
static ID3D11DepthStencilState* g_dssTrans = nullptr;
static ID3D11BlendState* g_bsOpaque = nullptr;
static ID3D11BlendState* g_bsAlpha = nullptr;

// Dynamic 3D Vertex Buffer
struct Vertex3D {
    float x, y, z, w;
    float u, v;
    float r, g, b, a;
};
static const size_t MAX_BATCH_VERTS = 65536;
static ID3D11Buffer* g_vb3D = nullptr;
static std::vector<Vertex3D> g_vtxScratch;
static std::vector<Vertex3D> g_wireScratch;

struct DrawCall3D {
    ID3D11ShaderResourceView* srv; // nullptr = solid
    uint32_t startVert;
    uint32_t numVerts;
    bool translucent;
    float zSort;
};
static std::vector<Vertex3D> g_transVerts;
static std::vector<DrawCall3D> g_transDraws;

// Texture Cache for 3D .mat textures
struct TexCacheKey {
    uintptr_t texPtr;
    uintptr_t cmapPtr;
    uintptr_t pixPtr;
    uint32_t w, h;
    bool alphaKey;
    bool operator==(const TexCacheKey& o) const {
        return texPtr == o.texPtr && cmapPtr == o.cmapPtr && pixPtr == o.pixPtr &&
               w == o.w && h == o.h && alphaKey == o.alphaKey;
    }
};
struct TexCacheHash {
    size_t operator()(const TexCacheKey& k) const {
        size_t h = (size_t)k.texPtr * 1315423911u;
        h ^= (size_t)k.cmapPtr + 0x9e3779b9u + (h << 6) + (h >> 2);
        h ^= (size_t)k.pixPtr + 0x9e3779b9u + (h << 6) + (h >> 2);
        h ^= (size_t)(k.w | (k.h << 16) | (k.alphaKey ? 0x80000000u : 0));
        return h;
    }
};
struct TexCacheEntry {
    ID3D11Texture2D* tex;
    ID3D11ShaderResourceView* srv;
    uint32_t w, h;
};
static std::unordered_map<TexCacheKey, TexCacheEntry, TexCacheHash> g_texCache;
static bool g_pendingTexCacheClear = false;

// Frame state
static bool g_has3DThisFrame = false;
static bool g_lastFlipHad3D = false;
static bool g_in3DPass = false;
static int  g_cur3DTargetType = 0; // 0=BackBuf, 1=Primary, 2=Offscreen(SW)
static int g_vpX0 = 0, g_vpY0 = 0, g_vpX1 = 639, g_vpY1 = 479;
static std::vector<RECT> g_3dViewports;
static uint32_t g_3DFacesThisFrame = 0;
static bool g_loggedFirst3D = false;

// Window subclassing
static WNDPROC g_origWndProc = nullptr;
static HWND g_subclassedHwnd = nullptr;

// Frame pacing & FPS telemetry
static LARGE_INTEGER g_qpcFreq = {};
static LARGE_INTEGER g_lastPresentQpc = {};
static double g_nextFrameTarget = 0.0;
static uint64_t g_frameCount = 0;
static double g_currentFps = 60.0;
static LARGE_INTEGER g_fpsWindowStart = {};
static uint64_t g_fpsWindowFrames = 0;
static bool g_timerPeriodActive = false;

// Screenshot request
static char g_screenshotPath[MAX_PATH] = {0};
static bool g_screenshotPending = false;
static uint32_t g_screenshotCounter = 0;

// ==================== HLSL SHADERS ====================
static const char* g_hlslSource = R"(
struct VSQuadOut {
    float4 pos : SV_Position;
    float2 uv  : TEXCOORD0;
};

VSQuadOut VSQuad(uint vid : SV_VertexID) {
    VSQuadOut o;
    float2 p = float2((vid == 1 || vid == 3) ? 1.0 : -1.0, (vid == 2 || vid == 3) ? -1.0 : 1.0);
    float2 t = float2((vid == 1 || vid == 3) ? 1.0 :  0.0, (vid == 2 || vid == 3) ?  1.0 : 0.0);
    o.pos = float4(p, 0.0, 1.0);
    o.uv  = t;
    return o;
}

Texture2D<float> g_idxTex : register(t0);
Texture2D<float4> g_palTex : register(t1);
Texture2D<float> g_maskTex : register(t2);
Texture2D<float4> g_colTex : register(t0);
SamplerState g_sampPoint : register(s0);
SamplerState g_sampLinear : register(s1);

float4 PS2DPal(VSQuadOut i) : SV_Target {
    // Sample palette index with nearest-neighbor (indexed color cannot be bilinearly blended!)
    // To keep 2D crisp at 1080p, do a 2x2 subpixel palette lookup bilinear blend for smooth edges!
    float2 texSize = float2(640.0, 480.0);
    float2 f = i.uv * texSize - 0.5;
    float2 fracF = frac(f);
    float2 base = (floor(f) + 0.5) / texSize;
    float2 dx = float2(1.0 / 640.0, 0.0);
    float2 dy = float2(0.0, 1.0 / 480.0);

    float i00 = g_idxTex.Sample(g_sampPoint, clamp(base, 0.0, 1.0));
    float i10 = g_idxTex.Sample(g_sampPoint, clamp(base + dx, 0.0, 1.0));
    float i01 = g_idxTex.Sample(g_sampPoint, clamp(base + dy, 0.0, 1.0));
    float i11 = g_idxTex.Sample(g_sampPoint, clamp(base + dx + dy, 0.0, 1.0));

    float4 c00 = g_palTex.Sample(g_sampPoint, float2((i00 * 255.0 + 0.5) / 256.0, 0.5));
    float4 c10 = g_palTex.Sample(g_sampPoint, float2((i10 * 255.0 + 0.5) / 256.0, 0.5));
    float4 c01 = g_palTex.Sample(g_sampPoint, float2((i01 * 255.0 + 0.5) / 256.0, 0.5));
    float4 c11 = g_palTex.Sample(g_sampPoint, float2((i11 * 255.0 + 0.5) / 256.0, 0.5));

    // Sharp bilinear weighting (crisp pixels, zero uneven scaling shimmer)
    float2 w = saturate((fracF - 0.5) * 2.25 + 0.5);
    float4 top = lerp(c00, c10, w.x);
    float4 bot = lerp(c01, c11, w.x);
    float4 col = lerp(top, bot, w.y);
    return float4(col.rgb, 1.0);
}

float4 PS2DMask(VSQuadOut i) : SV_Target {
    float mask = g_maskTex.Sample(g_sampPoint, i.uv);
    if (mask < 0.5) discard;
    float idx = g_idxTex.Sample(g_sampPoint, i.uv);
    float4 col = g_palTex.Sample(g_sampPoint, float2((idx * 255.0 + 0.5) / 256.0, 0.5));
    return float4(col.rgb, 1.0);
}

float4 PSBlit3D(VSQuadOut i) : SV_Target {
    return g_colTex.Sample(g_sampLinear, i.uv);
}

struct VS3DIn {
    float4 pos : POSITION;
    float2 uv  : TEXCOORD0;
    float4 col : COLOR0;
};

struct VS3DOut {
    float4 pos : SV_Position;
    float2 uv  : TEXCOORD0;
    float4 col : COLOR0;
};

VS3DOut VS3D(VS3DIn v) {
    VS3DOut o;
    o.pos = v.pos;
    o.uv  = v.uv;
    o.col = v.col;
    return o;
}

float4 PS3DTex(VS3DOut i) : SV_Target {
    float4 t = g_colTex.Sample(g_sampLinear, i.uv);
    clip(t.a - 0.5);
    return float4(t.rgb * i.col.rgb, i.col.a);
}

float4 PS3DSolid(VS3DOut i) : SV_Target {
    return i.col;
}

struct VSClearOut {
    float4 pos : SV_Position;
};

VSClearOut VSClear3D(uint vid : SV_VertexID) {
    VSClearOut o;
    float2 p = float2((vid == 1 || vid == 3) ? 1.0 : -1.0, (vid == 2 || vid == 3) ? -1.0 : 1.0);
    o.pos = float4(p, 1.0, 1.0); // z = 1.0 (far plane)
    return o;
}

float4 PSClear3D(VSClearOut i) : SV_Target {
    return float4(0.0, 0.0, 0.0, 0.0);
}
)";

static void SafeRelease(IUnknown* p) {
    if (p) p->Release();
}

static void SaveSwapChainBMP(const char* path) {
    if (!g_swap || !g_dev || !g_ctx) return;
    ID3D11Texture2D* backBuf = nullptr;
    if (FAILED(g_swap->GetBuffer(0, __uuidof(ID3D11Texture2D), (void**)&backBuf))) return;

    D3D11_TEXTURE2D_DESC desc = {};
    backBuf->GetDesc(&desc);
    desc.Usage = D3D11_USAGE_STAGING;
    desc.BindFlags = 0;
    desc.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
    desc.MiscFlags = 0;

    ID3D11Texture2D* staging = nullptr;
    if (SUCCEEDED(g_dev->CreateTexture2D(&desc, nullptr, &staging))) {
        g_ctx->CopyResource(staging, backBuf);
        D3D11_MAPPED_SUBRESOURCE mapped = {};
        if (SUCCEEDED(g_ctx->Map(staging, 0, D3D11_MAP_READ, 0, &mapped))) {
            int w = (int)desc.Width;
            int h = (int)desc.Height;
            int rowBytes = ((w * 3 + 3) & ~3);
            uint32_t imgSize = (uint32_t)(rowBytes * h);

            BITMAPFILEHEADER bfh = {};
            bfh.bfType = 0x4D42; // "BM"
            bfh.bfOffBits = sizeof(BITMAPFILEHEADER) + sizeof(BITMAPINFOHEADER);
            bfh.bfSize = bfh.bfOffBits + imgSize;

            BITMAPINFOHEADER bih = {};
            bih.biSize = sizeof(BITMAPINFOHEADER);
            bih.biWidth = w;
            bih.biHeight = h; // bottom-up
            bih.biPlanes = 1;
            bih.biBitCount = 24;
            bih.biCompression = BI_RGB;
            bih.biSizeImage = imgSize;

            char tmpPath[MAX_PATH + 8];
            _snprintf_s(tmpPath, sizeof(tmpPath), _TRUNCATE, "%s.tmp", path);
            FILE* f = nullptr;
            if (fopen_s(&f, tmpPath, "wb") == 0 && f) {
                fwrite(&bfh, sizeof(bfh), 1, f);
                fwrite(&bih, sizeof(bih), 1, f);
                std::vector<uint8_t> row(rowBytes, 0);
                for (int y = h - 1; y >= 0; --y) {
                    const uint8_t* src = (const uint8_t*)mapped.pData + y * mapped.RowPitch;
                    for (int x = 0; x < w; ++x) {
                        row[x * 3 + 0] = src[x * 4 + 0]; // B
                        row[x * 3 + 1] = src[x * 4 + 1]; // G
                        row[x * 3 + 2] = src[x * 4 + 2]; // R
                    }
                    fwrite(row.data(), 1, rowBytes, f);
                }
                fclose(f);
                MoveFileExA(tmpPath, path, MOVEFILE_REPLACE_EXISTING);
                DWHD_Log("Saved 1080p screenshot to '%s' (%dx%d)", path, w, h);
            }
            g_ctx->Unmap(staging, 0);
        }
        staging->Release();
    }
    backBuf->Release();
}

void RequestScreenshot(const char* outPath) {
    if (outPath && outPath[0]) {
        strncpy_s(g_screenshotPath, outPath, _TRUNCATE);
    } else {
        _snprintf_s(g_screenshotPath, sizeof(g_screenshotPath), _TRUNCATE,
                    "%s\\screenshot_%03u.bmp", g_gameDir, ++g_screenshotCounter);
    }
    g_screenshotPending = true;
}

// ==================== WINDOW SUBCLASS & MOUSE REMAPPING ====================
static LPARAM RemapMouseLParam(HWND hwnd, LPARAM lParam) {
    int mx = (int)(short)LOWORD(lParam);
    int my = (int)(short)HIWORD(lParam);

    RECT rc = {};
    GetClientRect(hwnd, &rc);
    int cw = rc.right - rc.left;
    int ch = rc.bottom - rc.top;
    if (cw <= 0 || ch <= 0) return lParam;

    int rx, ry, rw, rh;
    DWHD_Get2DRect(rx, ry, rw, rh);
    // Scale rx,ry,rw,rh if window client size differs from config size
    double sx = (double)cw / (double)g_cfg.width;
    double sy = (double)ch / (double)g_cfg.height;
    double bx = rx * sx;
    double by = ry * sy;
    double bw = rw * sx;
    double bh = rh * sy;
    if (bw < 1.0) bw = 1.0;
    if (bh < 1.0) bh = 1.0;

    int gx = (int)(((double)mx - bx) * (double)GAME_W / bw);
    int gy = (int)(((double)my - by) * (double)GAME_H / bh);
    if (gx < 0) gx = 0;
    if (gx >= GAME_W) gx = GAME_W - 1;
    if (gy < 0) gy = 0;
    if (gy >= GAME_H) gy = GAME_H - 1;

    return MAKELPARAM((WORD)gx, (WORD)gy);
}

static LRESULT CALLBACK DWHD_WndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    Watchdog_Beat("WndProc");
    switch (msg) {
        case WM_INPUT:
            if (Controls_IsMouseLookActive()) {
                Controls_OnRawInput(lParam);
                return 0;
            }
            break;

        case WM_MOUSEMOVE:
            if (Controls_IsMouseLookActive()) {
                Controls_OnMouseMove(hwnd);
                return 0;
            }
            lParam = RemapMouseLParam(hwnd, lParam);
            break;

        case WM_LBUTTONDOWN:
        case WM_LBUTTONDBLCLK:
            if (Controls_IsMouseLookActive()) {
                Controls_SetMouseLeftButton(true);
                return 0;
            }
            lParam = RemapMouseLParam(hwnd, lParam);
            break;

        case WM_LBUTTONUP:
            if (Controls_IsMouseLookActive()) {
                Controls_SetMouseLeftButton(false);
                return 0;
            }
            lParam = RemapMouseLParam(hwnd, lParam);
            break;

        case WM_RBUTTONDOWN:
        case WM_RBUTTONDBLCLK:
            if (Controls_IsMouseLookActive()) {
                Controls_SetMouseRightButton(true);
                // DroidWorks activates Head Special Options (Headlight / Night-Vision / Shield / Disguise)
                // via dwGuiInGame::OnKey on Win32 WM_CHAR ('h'), NOT via DirectInput!
                TriggerGameCharKey('h');
                return 0;
            }
            lParam = RemapMouseLParam(hwnd, lParam);
            break;

        case WM_RBUTTONUP:
            if (Controls_IsMouseLookActive()) {
                Controls_SetMouseRightButton(false);
                return 0;
            }
            lParam = RemapMouseLParam(hwnd, lParam);
            break;

        case WM_MBUTTONDOWN:
        case WM_MBUTTONDBLCLK:
            if (Controls_IsMouseLookActive()) {
                Controls_SetMouseMiddleButton(true);
                return 0;
            }
            lParam = RemapMouseLParam(hwnd, lParam);
            break;

        case WM_MBUTTONUP:
            if (Controls_IsMouseLookActive()) {
                Controls_SetMouseMiddleButton(false);
                return 0;
            }
            lParam = RemapMouseLParam(hwnd, lParam);
            break;

        case WM_KILLFOCUS:
            Controls_DisableMouseLook();
            break;

        case WM_KEYDOWN: {
            UINT scanCode = (UINT)((lParam >> 16) & 0xFF);
            bool isRepeat = (lParam & 0x40000000) != 0;
            if (scanCode == 0x29 && !isRepeat) { // '²' on AZERTY, '`' on QWERTY
                Controls_ToggleMouseLook(hwnd);
                MarkPrimaryDirty();
                return 0;
            }
            if (wParam == VK_ESCAPE && Controls_IsMouseLookActive()) {
                Controls_DisableMouseLook();
            }
            if (wParam == VK_F12) {
                RequestScreenshot(nullptr);
            } else if (wParam == VK_F11) {
                bool cur = IsHD3DRuntimeEnabled();
                SetHD3DRuntimeEnabled(!cur);
                DWHD_Log("Toggled HD3D -> %d", (int)!cur);
            } else if (wParam == VK_F5) {
                MP_ToggleHost();
                MarkPrimaryDirty();
                return 0;
            } else if (wParam == VK_F6) {
                MP_ToggleJoin();
                MarkPrimaryDirty();
                return 0;
            } else if (wParam == VK_F8) {
                MP_TeleportToPeer();
                MarkPrimaryDirty();
                return 0;
            } else if (wParam == VK_F9) {
                MP_ToggleHud();
                MarkPrimaryDirty();
                return 0;
            }
            break;
        }

        case WM_SETCURSOR:
            if (LOWORD(lParam) == HTCLIENT) {
                SetCursor(nullptr);
                return TRUE;
            }
            break;

        case WM_TIMER:
            if (wParam == 0xD00D) {
                g_timerTicks++;
                if ((g_timerTicks & 15) == 1) {
                    Audio_SyncEngineVolumes();
                }
                PresentPrimaryIfDirty(false);
                return 0;
            }
            break;

        case WM_DESTROY:
            // Tear down D3D11, audio & Co-op cleanly BEFORE ExitProcess acquires the DllMain
            // loader lock (releasing D3D11/DXGI inside DLL_PROCESS_DETACH deadlocks GPU drivers!).
            KillTimer(hwnd, 0xD00D);
            Audio_SyncEngineVolumes();
            Audio_FlushProfileSave();
            Watchdog_Stop();
            MP_Shutdown();
            ShutdownD3D11();
            break;

        case WM_ERASEBKGND:
            return 1;
    }
    return CallWindowProcA(g_origWndProc, hwnd, msg, wParam, lParam);
}

void SetGameCursorPos2D(int gx, int gy) {
    if (g_subclassedHwnd && g_origWndProc) {
        CallWindowProcA(g_origWndProc, g_subclassedHwnd, WM_MOUSEMOVE, 0,
                        MAKELPARAM((WORD)(short)gx, (WORD)(short)gy));
    }
}

void TriggerGameCharKey(char ch) {
    if (g_subclassedHwnd && g_origWndProc) {
        CallWindowProcA(g_origWndProc, g_subclassedHwnd, WM_CHAR, (WPARAM)(unsigned char)ch, 1);
    }
}

void SubclassGameWindow(HWND hwnd) {
    if (!hwnd || g_subclassedHwnd == hwnd) return;
    g_origWndProc = (WNDPROC)SetWindowLongA(hwnd, GWL_WNDPROC, (LONG)(uintptr_t)DWHD_WndProc);
    g_subclassedHwnd = hwnd;
    SetTimer(hwnd, 0xD00D, 16, nullptr);
    DWHD_Log("Subclassed game HWND=0x%08lX (origWndProc=0x%08lX)", (unsigned long)hwnd, (unsigned long)g_origWndProc);

    // Position window cleanly at 1920x1080 borderless fullscreen (or centered windowed)
    if (!g_cfg.windowed) {
        SetWindowLongA(hwnd, GWL_STYLE, WS_POPUP | WS_VISIBLE | WS_CLIPSIBLINGS | WS_CLIPCHILDREN);
        SetWindowLongA(hwnd, GWL_EXSTYLE, WS_EX_APPWINDOW);
        int scrW = GetSystemMetrics(SM_CXSCREEN);
        int scrH = GetSystemMetrics(SM_CYSCREEN);
        // Fit monitor or requested 1920x1080
        int winW = (scrW > 0) ? scrW : g_cfg.width;
        int winH = (scrH > 0) ? scrH : g_cfg.height;
        SetWindowPos(hwnd, HWND_TOP, 0, 0, winW, winH, SWP_FRAMECHANGED | SWP_SHOWWINDOW);
    } else {
        DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX | WS_VISIBLE;
        SetWindowLongA(hwnd, GWL_STYLE, style);
        RECT rc = {0, 0, g_cfg.width, g_cfg.height};
        AdjustWindowRect(&rc, style, FALSE);
        int w = rc.right - rc.left;
        int h = rc.bottom - rc.top;
        int x = std::max(0, (GetSystemMetrics(SM_CXSCREEN) - w) / 2);
        int y = std::max(0, (GetSystemMetrics(SM_CYSCREEN) - h) / 2);
        SetWindowPos(hwnd, HWND_TOP, x, y, w, h, SWP_FRAMECHANGED | SWP_SHOWWINDOW);
    }
    ShowWindow(hwnd, SW_SHOW);
    SetForegroundWindow(hwnd);
}

// ==================== D3D11 INIT & SHUTDOWN ====================
static bool CompileShader(const char* entry, const char* target, ID3DBlob** outBlob) {
    ID3DBlob* err = nullptr;
    HRESULT hr = D3DCompile(g_hlslSource, strlen(g_hlslSource), "dwhd.hlsl",
                            nullptr, nullptr, entry, target, D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, outBlob, &err);
    if (FAILED(hr)) {
        DWHD_Log("Shader compile error (%s/%s): %s", entry, target,
                 err ? (const char*)err->GetBufferPointer() : "unknown");
        SafeRelease(err);
        return false;
    }
    SafeRelease(err);
    return true;
}

static void SafeResolve3D() {
    if (!g_ctx || g_actualMSAA <= 1 || !g_tex3DResolve || !g_tex3DMSAA) return;
    // D3D11 rule: unbind BOTH RTV and SRV slots before ResolveSubresource to prevent
    // DXGI_ERROR_DRIVER_INTERNAL_ERROR (0x887A0020) on strict GPU drivers!
    ID3D11RenderTargetView* nullRTV = nullptr;
    g_ctx->OMSetRenderTargets(1, &nullRTV, nullptr);
    ID3D11ShaderResourceView* nullSrvs[3] = { nullptr, nullptr, nullptr };
    g_ctx->PSSetShaderResources(0, 3, nullSrvs);
    g_ctx->ResolveSubresource(g_tex3DResolve, 0, g_tex3DMSAA, 0, DXGI_FORMAT_B8G8R8A8_UNORM);
}

static void ShutdownD3D11Internal(bool forRecovery, bool skipFlush = false);

bool InitD3D11(HWND hwnd) {
    if (g_dev && g_hwnd == hwnd) return true;
    ShutdownD3D11Internal(true);

    g_hwnd = hwnd;
    SubclassGameWindow(hwnd);

    QueryPerformanceFrequency(&g_qpcFreq);
    QueryPerformanceCounter(&g_lastPresentQpc);
    g_fpsWindowStart = g_lastPresentQpc;
    g_nextFrameTarget = (double)g_lastPresentQpc.QuadPart;
    if (!g_timerPeriodActive) {
        timeBeginPeriod(1);
        g_timerPeriodActive = true;
    }

    DXGI_SWAP_CHAIN_DESC scd = {};
    scd.BufferCount = 2;
    scd.BufferDesc.Width = g_cfg.width;
    scd.BufferDesc.Height = g_cfg.height;
    scd.BufferDesc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    scd.BufferDesc.RefreshRate.Numerator = g_cfg.targetFps;
    scd.BufferDesc.RefreshRate.Denominator = 1;
    scd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    scd.OutputWindow = hwnd;
    scd.SampleDesc.Count = 1;
    scd.SampleDesc.Quality = 0;
    scd.Windowed = TRUE;
    scd.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;

    D3D_FEATURE_LEVEL flOut = D3D_FEATURE_LEVEL_11_0;
    D3D_FEATURE_LEVEL flReq[] = { D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_1, D3D_FEATURE_LEVEL_10_0 };

    HRESULT hr = D3D11CreateDeviceAndSwapChain(
        nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0,
        flReq, 3, D3D11_SDK_VERSION,
        &scd, &g_swap, &g_dev, &flOut, &g_ctx);
    if (FAILED(hr)) {
        DWHD_Log("Hardware D3D11CreateDeviceAndSwapChain failed (hr=0x%08lX), trying WARP", hr);
        hr = D3D11CreateDeviceAndSwapChain(
            nullptr, D3D_DRIVER_TYPE_WARP, nullptr, 0,
            flReq, 3, D3D11_SDK_VERSION,
            &scd, &g_swap, &g_dev, &flOut, &g_ctx);
        if (FAILED(hr)) {
            DWHD_Log("FATAL: D3D11CreateDeviceAndSwapChain failed completely (hr=0x%08lX)", hr);
            return false;
        }
    }

    // Disable DXGI Alt-Enter interference so our borderless window stays rock solid
    IDXGIDevice* dxgiDev = nullptr;
    if (SUCCEEDED(g_dev->QueryInterface(__uuidof(IDXGIDevice), (void**)&dxgiDev))) {
        IDXGIAdapter* adapter = nullptr;
        if (SUCCEEDED(dxgiDev->GetAdapter(&adapter))) {
            IDXGIFactory* factory = nullptr;
            if (SUCCEEDED(adapter->GetParent(__uuidof(IDXGIFactory), (void**)&factory))) {
                factory->MakeWindowAssociation(hwnd, DXGI_MWA_NO_ALT_ENTER | DXGI_MWA_NO_WINDOW_CHANGES);
                factory->Release();
            }
            adapter->Release();
        }
        dxgiDev->Release();
    }

    ID3D11Texture2D* bb = nullptr;
    hr = g_swap->GetBuffer(0, __uuidof(ID3D11Texture2D), (void**)&bb);
    if (FAILED(hr)) return false;
    hr = g_dev->CreateRenderTargetView(bb, nullptr, &g_backRTV);
    bb->Release();
    if (FAILED(hr)) return false;

    // 2D Textures (640x480 R8_UNORM + 256x1 BGRA Palette)
    D3D11_TEXTURE2D_DESC td = {};
    td.Width = GAME_W;
    td.Height = GAME_H;
    td.MipLevels = 1;
    td.ArraySize = 1;
    td.Format = DXGI_FORMAT_R8_UNORM;
    td.SampleDesc.Count = 1;
    td.Usage = D3D11_USAGE_DYNAMIC;
    td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    td.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;

    if (FAILED(g_dev->CreateTexture2D(&td, nullptr, &g_tex2DPre)) ||
        FAILED(g_dev->CreateShaderResourceView(g_tex2DPre, nullptr, &g_srv2DPre)) ||
        FAILED(g_dev->CreateTexture2D(&td, nullptr, &g_tex2DPost)) ||
        FAILED(g_dev->CreateShaderResourceView(g_tex2DPost, nullptr, &g_srv2DPost)) ||
        FAILED(g_dev->CreateTexture2D(&td, nullptr, &g_texMask)) ||
        FAILED(g_dev->CreateShaderResourceView(g_texMask, nullptr, &g_srvMask))) {
        DWHD_Log("Failed creating 2D textures");
        return false;
    }

    td.Width = 256;
    td.Height = 1;
    td.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    if (FAILED(g_dev->CreateTexture2D(&td, nullptr, &g_texPal)) ||
        FAILED(g_dev->CreateShaderResourceView(g_texPal, nullptr, &g_srvPal))) {
        return false;
    }

    // 3D Native 1080p Render Target (size matches 2D rect for 1:1 HUD alignment)
    DWHD_Get2DRect(g_rt3DX, g_rt3DY, g_rt3DW, g_rt3DH);
    g_actualMSAA = g_cfg.msaaSamples;

    // Intel 32-bit D3D11 driver (igd10um32xe.DLL) can hang or return DXGI_ERROR_DRIVER_INTERNAL_ERROR
    // (0x887A0020) when doing rapid 4x MSAA ResolveSubresource in the Workshop. Auto-clamp to 1x on Intel!
    if (g_actualMSAA > 1) {
        IDXGIDevice* qDev = nullptr;
        if (SUCCEEDED(g_dev->QueryInterface(__uuidof(IDXGIDevice), (void**)&qDev))) {
            IDXGIAdapter* adp = nullptr;
            if (SUCCEEDED(qDev->GetAdapter(&adp))) {
                DXGI_ADAPTER_DESC adesc = {};
                if (SUCCEEDED(adp->GetDesc(&adesc)) && adesc.VendorId == 0x8086) {
                    DWHD_Log("Intel GPU detected (0x%04X '%ls') -> clamping MSAA %dx -> 1x to prevent driver hang",
                             adesc.DeviceId, adesc.Description, g_actualMSAA);
                    g_actualMSAA = 1;
                }
                adp->Release();
            }
            qDev->Release();
        }
    }

    while (g_actualMSAA > 1) {
        UINT q = 0;
        if (SUCCEEDED(g_dev->CheckMultisampleQualityLevels(DXGI_FORMAT_B8G8R8A8_UNORM, g_actualMSAA, &q)) && q > 0) {
            break;
        }
        g_actualMSAA /= 2;
    }

    D3D11_TEXTURE2D_DESC rd = {};
    rd.Width = g_rt3DW;
    rd.Height = g_rt3DH;
    rd.MipLevels = 1;
    rd.ArraySize = 1;
    rd.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    rd.SampleDesc.Count = g_actualMSAA;
    rd.Usage = D3D11_USAGE_DEFAULT;
    rd.BindFlags = D3D11_BIND_RENDER_TARGET | (g_actualMSAA == 1 ? D3D11_BIND_SHADER_RESOURCE : 0);
    if (FAILED(g_dev->CreateTexture2D(&rd, nullptr, &g_tex3DMSAA)) ||
        FAILED(g_dev->CreateRenderTargetView(g_tex3DMSAA, nullptr, &g_rtv3D))) {
        DWHD_Log("Failed creating 3D RT (%dx%d MSAA=%d)", g_rt3DW, g_rt3DH, g_actualMSAA);
        return false;
    }

    if (g_actualMSAA > 1) {
        rd.SampleDesc.Count = 1;
        rd.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        if (FAILED(g_dev->CreateTexture2D(&rd, nullptr, &g_tex3DResolve)) ||
            FAILED(g_dev->CreateShaderResourceView(g_tex3DResolve, nullptr, &g_srv3D))) {
            return false;
        }
    } else {
        if (FAILED(g_dev->CreateShaderResourceView(g_tex3DMSAA, nullptr, &g_srv3D))) return false;
    }

    D3D11_TEXTURE2D_DESC dd = {};
    dd.Width = g_rt3DW;
    dd.Height = g_rt3DH;
    dd.MipLevels = 1;
    dd.ArraySize = 1;
    dd.Format = DXGI_FORMAT_D32_FLOAT;
    dd.SampleDesc.Count = g_actualMSAA;
    dd.Usage = D3D11_USAGE_DEFAULT;
    dd.BindFlags = D3D11_BIND_DEPTH_STENCIL;
    if (FAILED(g_dev->CreateTexture2D(&dd, nullptr, &g_texDepth)) ||
        FAILED(g_dev->CreateDepthStencilView(g_texDepth, nullptr, &g_dsv3D))) {
        return false;
    }

    // Compile Shaders
    ID3DBlob *bVSQ = nullptr, *bPSPal = nullptr, *bPSMask = nullptr, *bPSBlit = nullptr;
    ID3DBlob *bVS3D = nullptr, *bPSTex = nullptr, *bPSSolid = nullptr;
    ID3DBlob *bVSClear = nullptr, *bPSClear = nullptr;
    if (!CompileShader("VSQuad", "vs_4_0", &bVSQ) ||
        !CompileShader("PS2DPal", "ps_4_0", &bPSPal) ||
        !CompileShader("PS2DMask", "ps_4_0", &bPSMask) ||
        !CompileShader("PSBlit3D", "ps_4_0", &bPSBlit) ||
        !CompileShader("VS3D", "vs_4_0", &bVS3D) ||
        !CompileShader("PS3DTex", "ps_4_0", &bPSTex) ||
        !CompileShader("PS3DSolid", "ps_4_0", &bPSSolid) ||
        !CompileShader("VSClear3D", "vs_4_0", &bVSClear) ||
        !CompileShader("PSClear3D", "ps_4_0", &bPSClear)) {
        return false;
    }

    g_dev->CreateVertexShader(bVSQ->GetBufferPointer(), bVSQ->GetBufferSize(), nullptr, &g_vsQuad);
    g_dev->CreatePixelShader(bPSPal->GetBufferPointer(), bPSPal->GetBufferSize(), nullptr, &g_ps2DPal);
    g_dev->CreatePixelShader(bPSMask->GetBufferPointer(), bPSMask->GetBufferSize(), nullptr, &g_ps2DMask);
    g_dev->CreatePixelShader(bPSBlit->GetBufferPointer(), bPSBlit->GetBufferSize(), nullptr, &g_psBlit3D);
    g_dev->CreateVertexShader(bVS3D->GetBufferPointer(), bVS3D->GetBufferSize(), nullptr, &g_vs3D);
    g_dev->CreatePixelShader(bPSTex->GetBufferPointer(), bPSTex->GetBufferSize(), nullptr, &g_ps3DTex);
    g_dev->CreatePixelShader(bPSSolid->GetBufferPointer(), bPSSolid->GetBufferSize(), nullptr, &g_ps3DSolid);
    g_dev->CreateVertexShader(bVSClear->GetBufferPointer(), bVSClear->GetBufferSize(), nullptr, &g_vsClear3D);
    g_dev->CreatePixelShader(bPSClear->GetBufferPointer(), bPSClear->GetBufferSize(), nullptr, &g_psClear3D);

    D3D11_INPUT_ELEMENT_DESC ied[] = {
        { "POSITION", 0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 0,  D3D11_INPUT_PER_VERTEX_DATA, 0 },
        { "TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT,       0, 16, D3D11_INPUT_PER_VERTEX_DATA, 0 },
        { "COLOR",    0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 24, D3D11_INPUT_PER_VERTEX_DATA, 0 },
    };
    g_dev->CreateInputLayout(ied, 3, bVS3D->GetBufferPointer(), bVS3D->GetBufferSize(), &g_il3D);

    SafeRelease(bVSQ); SafeRelease(bPSPal); SafeRelease(bPSMask); SafeRelease(bPSBlit);
    SafeRelease(bVS3D); SafeRelease(bPSTex); SafeRelease(bPSSolid);
    SafeRelease(bVSClear); SafeRelease(bPSClear);

    // Dynamic Vertex Buffer for 3D
    D3D11_BUFFER_DESC vbd = {};
    vbd.ByteWidth = (UINT)(MAX_BATCH_VERTS * sizeof(Vertex3D));
    vbd.Usage = D3D11_USAGE_DYNAMIC;
    vbd.BindFlags = D3D11_BIND_VERTEX_BUFFER;
    vbd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
    g_dev->CreateBuffer(&vbd, nullptr, &g_vb3D);

    // Samplers
    D3D11_SAMPLER_DESC sd = {};
    sd.Filter = D3D11_FILTER_MIN_MAG_MIP_POINT;
    sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    sd.MaxLOD = D3D11_FLOAT32_MAX;
    g_dev->CreateSamplerState(&sd, &g_sampPoint);

    sd.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
    g_dev->CreateSamplerState(&sd, &g_sampLinear);

    sd.Filter = g_cfg.linearFilter3D ? D3D11_FILTER_ANISOTROPIC : D3D11_FILTER_MIN_MAG_MIP_POINT;
    sd.MaxAnisotropy = 8;
    sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_WRAP;
    g_dev->CreateSamplerState(&sd, &g_samp3D);

    // Rasterizers
    D3D11_RASTERIZER_DESC rsd = {};
    rsd.FillMode = D3D11_FILL_SOLID;
    rsd.CullMode = D3D11_CULL_NONE;
    rsd.DepthClipEnable = TRUE;
    rsd.MultisampleEnable = (g_actualMSAA > 1);
    g_dev->CreateRasterizerState(&rsd, &g_rsNoCull);

    rsd.ScissorEnable = TRUE;
    g_dev->CreateRasterizerState(&rsd, &g_rsScissor);

    // Depth Stencil States
    D3D11_DEPTH_STENCIL_DESC dsd = {};
    dsd.DepthEnable = FALSE;
    dsd.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO;
    g_dev->CreateDepthStencilState(&dsd, &g_dssOff);

    dsd.DepthEnable = TRUE;
    dsd.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ALL;
    dsd.DepthFunc = D3D11_COMPARISON_LESS_EQUAL;
    g_dev->CreateDepthStencilState(&dsd, &g_dssOpaque);

    dsd.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO;
    g_dev->CreateDepthStencilState(&dsd, &g_dssTrans);

    dsd.DepthEnable = TRUE;
    dsd.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ALL;
    dsd.DepthFunc = D3D11_COMPARISON_ALWAYS;
    g_dev->CreateDepthStencilState(&dsd, &g_dssClear);

    // Blend States
    D3D11_BLEND_DESC bsd = {};
    bsd.RenderTarget[0].BlendEnable = FALSE;
    bsd.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
    g_dev->CreateBlendState(&bsd, &g_bsOpaque);

    bsd.RenderTarget[0].BlendEnable = TRUE;
    bsd.RenderTarget[0].SrcBlend = D3D11_BLEND_SRC_ALPHA;
    bsd.RenderTarget[0].DestBlend = D3D11_BLEND_INV_SRC_ALPHA;
    bsd.RenderTarget[0].BlendOp = D3D11_BLEND_OP_ADD;
    bsd.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_ONE;
    bsd.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_INV_SRC_ALPHA;
    bsd.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD;
    g_dev->CreateBlendState(&bsd, &g_bsAlpha);

    // Initialize default grayscale palette & buffers ONLY on first init.
    // On D3D11 device recovery, preserve the game's live 2D Workshop UI & palette so the screen never turns black!
    static bool g_initialBuffersReady = false;
    bool isRecovery = g_initialBuffersReady;
    if (!g_initialBuffersReady) {
        for (int i = 0; i < 256; ++i) {
            g_paletteBGRA[i] = 0xFF000000u | ((uint32_t)i << 16) | ((uint32_t)i << 8) | (uint32_t)i;
        }
        memset(g_frontBuf2D, 0, sizeof(g_frontBuf2D));
        memset(g_backBuf2D, 0, sizeof(g_backBuf2D));
        memset(g_pre3DBuf2D, 0, sizeof(g_pre3DBuf2D));
        memset(g_overlayMask, 255, sizeof(g_overlayMask));
        g_initialBuffersReady = true;
    } else {
        g_paletteDirty = true;
        g_primaryDirty = true;
    }

    DWHD_Log("D3D11 initialized successfully: swap=%dx%d, 3DRT=%dx%d (MSAA=%dx), FL=0x%X (recovery=%d)",
             g_cfg.width, g_cfg.height, g_rt3DW, g_rt3DH, g_actualMSAA, (unsigned)flOut, (int)isRecovery);

    // Initialize lightweight D3D11 HUD overlay, and start Co-op + Watchdog once
    HudInit(g_dev);
    if (!isRecovery) {
        MP_Init();
        Watchdog_Start();
    }
    return true;
}

void InvalidateTextureCache() {
    for (auto& kv : g_texCache) {
        SafeRelease(kv.second.srv);
        SafeRelease(kv.second.tex);
    }
    g_texCache.clear();
}

static void ShutdownD3D11Internal(bool forRecovery, bool skipFlush) {
    if (!forRecovery) {
        Watchdog_Stop();
        if (g_timerPeriodActive) {
            timeEndPeriod(1);
            g_timerPeriodActive = false;
        }
    }
    HudShutdown();
    if (g_ctx && !skipFlush) {
        g_ctx->ClearState();
        g_ctx->Flush();
    }
    InvalidateTextureCache();
    g_in3DPass = false;
    g_has3DThisFrame = false;
    g_pendingTexCacheClear = false;
    SafeRelease(g_bsAlpha); g_bsAlpha = nullptr;
    SafeRelease(g_bsOpaque); g_bsOpaque = nullptr;
    SafeRelease(g_dssClear); g_dssClear = nullptr;
    SafeRelease(g_dssTrans); g_dssTrans = nullptr;
    SafeRelease(g_dssOpaque); g_dssOpaque = nullptr;
    SafeRelease(g_dssOff); g_dssOff = nullptr;
    SafeRelease(g_rsScissor); g_rsScissor = nullptr;
    SafeRelease(g_rsNoCull); g_rsNoCull = nullptr;
    SafeRelease(g_samp3D); g_samp3D = nullptr;
    SafeRelease(g_sampLinear); g_sampLinear = nullptr;
    SafeRelease(g_sampPoint); g_sampPoint = nullptr;
    SafeRelease(g_vb3D); g_vb3D = nullptr;
    SafeRelease(g_il3D); g_il3D = nullptr;
    SafeRelease(g_psClear3D); g_psClear3D = nullptr;
    SafeRelease(g_vsClear3D); g_vsClear3D = nullptr;
    SafeRelease(g_ps3DSolid); g_ps3DSolid = nullptr;
    SafeRelease(g_ps3DTex); g_ps3DTex = nullptr;
    SafeRelease(g_vs3D); g_vs3D = nullptr;
    SafeRelease(g_psBlit3D); g_psBlit3D = nullptr;
    SafeRelease(g_ps2DMask); g_ps2DMask = nullptr;
    SafeRelease(g_ps2DPal); g_ps2DPal = nullptr;
    SafeRelease(g_vsQuad); g_vsQuad = nullptr;
    SafeRelease(g_dsv3D); g_dsv3D = nullptr;
    SafeRelease(g_texDepth); g_texDepth = nullptr;
    SafeRelease(g_srv3D); g_srv3D = nullptr;
    SafeRelease(g_tex3DResolve); g_tex3DResolve = nullptr;
    SafeRelease(g_rtv3D); g_rtv3D = nullptr;
    SafeRelease(g_tex3DMSAA); g_tex3DMSAA = nullptr;
    SafeRelease(g_srvPal); g_srvPal = nullptr;
    SafeRelease(g_texPal); g_texPal = nullptr;
    SafeRelease(g_srvMask); g_srvMask = nullptr;
    SafeRelease(g_texMask); g_texMask = nullptr;
    SafeRelease(g_srv2DPost); g_srv2DPost = nullptr;
    SafeRelease(g_tex2DPost); g_tex2DPost = nullptr;
    SafeRelease(g_srv2DPre); g_srv2DPre = nullptr;
    SafeRelease(g_tex2DPre); g_tex2DPre = nullptr;
    SafeRelease(g_backRTV); g_backRTV = nullptr;
    SafeRelease(g_swap); g_swap = nullptr;
    SafeRelease(g_ctx); g_ctx = nullptr;
    SafeRelease(g_dev); g_dev = nullptr;
}

void ShutdownD3D11() {
    ShutdownD3D11Internal(false);
}

bool IsD3D11Ready() { return g_dev != nullptr && g_swap != nullptr; }

void OnSetDisplayMode(HWND hwnd, int width, int height, int bpp) {
    DWHD_Log("OnSetDisplayMode(hwnd=0x%08lX, %dx%dx%d)", (unsigned long)hwnd, width, height, bpp);
    if (hwnd && !g_dev) {
        InitD3D11(hwnd);
    } else if (hwnd) {
        SubclassGameWindow(hwnd);
    }
}

void SetPaletteEntries(int start, int count, const PALETTEENTRY* entries) {
    if (!entries) return;
    if (start < 0) start = 0;
    if (start + count > 256) count = 256 - start;
    for (int i = 0; i < count; ++i) {
        const PALETTEENTRY& e = entries[i];
        g_paletteBGRA[start + i] = 0xFF000000u |
            ((uint32_t)e.peRed << 16) |
            ((uint32_t)e.peGreen << 8) |
            ((uint32_t)e.peBlue);
    }
    g_paletteDirty = true;
}

uint8_t* GetPrimaryBuffer2D() { return g_frontBuf2D; }
uint8_t* GetBackBuffer2D() { return g_backBuf2D; }
int GetBackBufferPitch() { return GAME_W; }
void MarkPrimaryDirty() { g_primaryDirty = true; }

void Notify3DGameplayTick() {
    g_last3DGameplayTick = GetTickCount();
}

void Notify3DGameplayUnload() {
    g_last3DGameplayTick = 0;
    g_gameplay3DLogCount = 0;
    g_3dViewports.clear();
    g_lastFlipHad3D = false;
    g_has3DThisFrame = false;
    g_in3DPass = false;
    g_pendingTexCacheClear = true;
}

static bool IsIn3DGameplay() {
    return (g_last3DGameplayTick != 0) && ((GetTickCount() - g_last3DGameplayTick) < 500);
}

static bool RectContainsPt(const RECT& r, int x, int y) {
    return x >= r.left && x <= r.right && y >= r.top && y <= r.bottom;
}

static bool IsInsideAny3DViewport(int x, int y) {
    for (const RECT& vr : g_3dViewports) {
        if (RectContainsPt(vr, x, y)) return true;
    }
    return false;
}

static void AddUnique3DViewport(const RECT& vr) {
    for (const RECT& existing : g_3dViewports) {
        if (existing.left == vr.left && existing.top == vr.top &&
            existing.right == vr.right && existing.bottom == vr.bottom) {
            return;
        }
    }
    if (g_3dViewports.size() < 16) {
        g_3dViewports.push_back(vr);
    }
}

void NotifyPrimaryUnlock() {
    g_primaryDirty = true;
    if (g_lastFlipHad3D && !g_in3DPass) {
        // Reconcile mask inside 3D viewports so cursor/UI erases never stick on top of 3D droid
        for (const RECT& vr : g_3dViewports) {
            for (int ry = vr.top; ry <= vr.bottom; ++ry) {
                const uint8_t* frow = g_frontBuf2D + ry * GAME_W;
                const uint8_t* prow = g_pre3DBuf2D + ry * GAME_W;
                uint8_t* mrow = g_overlayMask + ry * GAME_W;
                for (int rx = vr.left; rx <= vr.right; ++rx) {
                    if (IsIn3DGameplay()) {
                        mrow[rx] = (frow[rx] != SENTINEL_BYTE) ? 255 : 0;
                    } else {
                        mrow[rx] = (frow[rx] != prow[rx]) ? 255 : 0;
                    }
                }
            }
        }
    }
    DWORD now = GetTickCount();
    if (!g_in3DPass && (now - g_lastPrimaryPresentTick) >= 16 && (now - g_lastFlipTick) >= 120) {
        PresentPrimaryIfDirty(false);
    }
}

void NotifyPrimaryBltRect(int x, int y, int w, int h, bool fromBackBuffer, bool hasColorKey) {
    g_primaryDirty = true;
    int x0 = std::max(0, x);
    int y0 = std::max(0, y);
    int x1 = std::min(GAME_W, x + w);
    int y1 = std::min(GAME_H, y + h);
    if (x1 <= x0 || y1 <= y0) return;

    if (fromBackBuffer && g_has3DThisFrame && IsHD3DRuntimeEnabled()) {
        // Workshop / Briefing rendered 3D into BackBuffer and is Blt-presenting it to Primary!
        if (g_in3DPass) {
            // Ensure deferred translucent faces are flushed if game blitted before rdFinishFrame
            On3DFinishFrame();
        }
        g_lastFlipHad3D = true;
        g_has3DThisFrame = false;
        g_in3DPass = false;

        // In 3D Gameplay (Training Room / Missions), DroidWorks presents every frame via Primary->Blt(BackBuffer)
        // instead of Flip(). We MUST present and pace to 60 FPS so the game never spins at 600 FPS flooding the GPU!
        if (IsIn3DGameplay()) {
            SafeResolve3D();
            PresentPrimaryIfDirty(true);
            return;
        }

        // In Workshop/Briefing, only resolve & present at 60Hz so rapid part-hover thumbnails
        // never overload the GPU driver or trigger DXGI_ERROR_DRIVER_INTERNAL_ERROR!
        DWORD now = GetTickCount();
        if ((now - g_lastPrimaryPresentTick) >= 16) {
            SafeResolve3D();
            PresentPrimaryIfDirty(true);
        }
        return;
    }

    if (g_lastFlipHad3D) {
        if (!fromBackBuffer && x0 == 0 && y0 == 0 && x1 == GAME_W && y1 == GAME_H) {
            // Fullscreen 2D transition (e.g. leaving Workshop to menu/briefing)
            memset(g_overlayMask, 255, sizeof(g_overlayMask));
            g_lastFlipHad3D = false;
            g_3dViewports.clear();
        } else {
            // Check if this is a large opaque UI popup (e.g. Parts Tray or Dialog box) vs cursor save/restore!
            bool isLargeOpaquePopup = false;
            if (!fromBackBuffer && !hasColorKey && ((x1 - x0) > 80 || (y1 - y0) > 80)) {
                int totalPx = 0, diffPx = 0;
                for (int ry = y0; ry < y1; ry += 2) {
                    const uint8_t* frow = g_frontBuf2D + ry * GAME_W;
                    const uint8_t* prow = g_pre3DBuf2D + ry * GAME_W;
                    for (int rx = x0; rx < x1; rx += 2) {
                        totalPx++;
                        if (frow[rx] != prow[rx]) diffPx++;
                    }
                }
                // A real UI popup differs heavily from the cyan grid; a background restore matches it!
                if (totalPx > 0 && (diffPx * 4 >= totalPx)) {
                    isLargeOpaquePopup = true;
                }
            }

            if (isLargeOpaquePopup) {
                for (int ry = y0; ry < y1; ++ry) {
                    memset(g_overlayMask + ry * GAME_W + x0, 255, x1 - x0);
                }
            } else {
                // Cursor draw, cursor save-under restore, or partial BackBuffer update:
                // Pixels matching pre-3D background MUST reset mask -> 0 so the 3D droid is NEVER erased!
                for (int ry = y0; ry < y1; ++ry) {
                    const uint8_t* frow = g_frontBuf2D + ry * GAME_W;
                    const uint8_t* prow = g_pre3DBuf2D + ry * GAME_W;
                    uint8_t* mrow = g_overlayMask + ry * GAME_W;
                    for (int rx = x0; rx < x1; ++rx) {
                        if (IsInsideAny3DViewport(rx, ry)) {
                            mrow[rx] = (frow[rx] != prow[rx]) ? 255 : 0;
                        } else {
                            mrow[rx] = 255;
                        }
                    }
                }
            }
        }
    }

    // Also present immediately (throttled to 60Hz) so mouse cursor & dragged parts stay live even if WM_TIMER is starved!
    DWORD now = GetTickCount();
    if (!g_in3DPass && (now - g_lastPrimaryPresentTick) >= 16 && (now - g_lastFlipTick) >= 120) {
        PresentPrimaryIfDirty(false);
    }
}

void NotifyBackBufferClear(uint8_t color, const RECT* rc) {
    int x0 = 0, y0 = 0, x1 = GAME_W, y1 = GAME_H;
    if (rc) {
        x0 = std::max(0, (int)rc->left);
        y0 = std::max(0, (int)rc->top);
        x1 = std::min(GAME_W, (int)rc->right);
        y1 = std::min(GAME_H, (int)rc->bottom);
    }
    for (int y = y0; y < y1; ++y) {
        memset(g_backBuf2D + y * GAME_W + x0, color, x1 - x0);
        if (g_has3DThisFrame && !g_in3DPass) {
            memset(g_overlayMask + y * GAME_W + x0, 255, x1 - x0);
        }
    }
}

void NotifyBackBufferBltRect(int dx, int dy, int w, int h, bool hasColorKey, uint8_t colorKey, const uint8_t* src, int srcPitch) {
    if (!g_has3DThisFrame || g_in3DPass) return;
    for (int row = 0; row < h; ++row) {
        int y = dy + row;
        if (y < 0 || y >= GAME_H) continue;
        uint8_t* mrow = g_overlayMask + y * GAME_W;
        if (!hasColorKey) {
            int x0 = std::max(0, dx);
            int x1 = std::min(GAME_W, dx + w);
            if (x1 > x0) memset(mrow + x0, 255, x1 - x0);
        } else if (src) {
            const uint8_t* srow = src + row * srcPitch;
            for (int col = 0; col < w; ++col) {
                int x = dx + col;
                if (x >= 0 && x < GAME_W && srow[col] != colorKey) {
                    mrow[x] = 255;
                }
            }
        }
    }
}

void NotifyBackBufferLock() {
    // Nothing needed before lock; sentinel is already in the 3D rect after rdFinishFrame
}

void NotifyBackBufferUnlock() {
    if (!g_has3DThisFrame || g_in3DPass) return;
    // Detect any CPU pixel written into the 3D viewport since rdAdvanceFrame
    int x0 = std::max(0, g_vpX0);
    int y0 = std::max(0, g_vpY0);
    int x1 = std::min(GAME_W - 1, g_vpX1);
    int y1 = std::min(GAME_H - 1, g_vpY1);
    bool inGameplay = IsIn3DGameplay();
    for (int y = y0; y <= y1; ++y) {
        const uint8_t* brow = g_backBuf2D + y * GAME_W;
        const uint8_t* prow = g_pre3DBuf2D + y * GAME_W;
        uint8_t* mrow = g_overlayMask + y * GAME_W;
        for (int x = x0; x <= x1; ++x) {
            if (inGameplay ? (brow[x] != SENTINEL_BYTE) : (brow[x] != prow[x])) {
                mrow[x] = 255;
            }
        }
    }
}

// ==================== 3D NATIVE 1080p RENDERING ====================
static ID3D11ShaderResourceView* GetOrCreate3DTexture(const RDTexture* tex, const RDColormap* cmap, uint32_t& outW, uint32_t& outH) {
    outW = 1; outH = 1;
    if (!tex || !cmap) return nullptr;
    const StdVBuffer* mip0 = tex->mipmaps[0];
    if (!mip0 || !mip0->surface_lock_alloc) return nullptr;

    uint32_t w = mip0->width;
    uint32_t h = mip0->height;
    if (w == 0 || h == 0 || w > 2048 || h > 2048) return nullptr;
    outW = w;
    outH = h;

    bool alphaKey = (tex->alpha_en & 1) != 0;
    TexCacheKey key = { (uintptr_t)tex, (uintptr_t)cmap, (uintptr_t)mip0->surface_lock_alloc, w, h, alphaKey };
    auto it = g_texCache.find(key);
    if (it != g_texCache.end()) {
        return it->second.srv;
    }

    if (g_texCache.size() > 2048) {
        // Defer cache clear until end of frame so g_transDraws SRV pointers are never freed mid-frame!
        g_pendingTexCacheClear = true;
    }

    std::vector<uint32_t> rgba(w * h);
    const uint8_t* pal = cmap->colors; // 256 * 3 RGB
    const uint8_t* src = mip0->surface_lock_alloc;
    uint32_t pitch = mip0->pitchBytes ? mip0->pitchBytes : w;
    uint8_t alphaCol = (uint8_t)(tex->alpha_color & 0xFF);

    for (uint32_t y = 0; y < h; ++y) {
        const uint8_t* srow = src + y * pitch;
        uint32_t* drow = rgba.data() + y * w;
        for (uint32_t x = 0; x < w; ++x) {
            uint8_t idx = srow[x];
            if (alphaKey && idx == alphaCol) {
                drow[x] = 0x00000000u;
            } else {
                uint8_t r = pal[idx * 3 + 0];
                uint8_t g = pal[idx * 3 + 1];
                uint8_t b = pal[idx * 3 + 2];
                drow[x] = 0xFF000000u | ((uint32_t)r << 16) | ((uint32_t)g << 8) | (uint32_t)b;
            }
        }
    }

    D3D11_TEXTURE2D_DESC td = {};
    td.Width = w;
    td.Height = h;
    td.MipLevels = 1;
    td.ArraySize = 1;
    td.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    td.SampleDesc.Count = 1;
    td.Usage = D3D11_USAGE_IMMUTABLE;
    td.BindFlags = D3D11_BIND_SHADER_RESOURCE;

    D3D11_SUBRESOURCE_DATA init = {};
    init.pSysMem = rgba.data();
    init.SysMemPitch = w * 4;

    TexCacheEntry entry = {};
    entry.w = w;
    entry.h = h;
    if (SUCCEEDED(g_dev->CreateTexture2D(&td, &init, &entry.tex))) {
        if (SUCCEEDED(g_dev->CreateShaderResourceView(entry.tex, nullptr, &entry.srv))) {
            g_texCache[key] = entry;
            return entry.srv;
        }
        entry.tex->Release();
    }
    return nullptr;
}

bool IsCurrent3DPassHD() {
    return g_in3DPass && (g_cur3DTargetType == 0 || g_cur3DTargetType == 1) && IsHD3DRuntimeEnabled() && IsD3D11Ready();
}

void On3DAdvanceFrame(int x0, int y0, int x1, int y1, int targetType) {
    g_cur3DTargetType = targetType;
    if (targetType == 2 || !g_dev || !g_ctx || !IsHD3DRuntimeEnabled()) {
        g_in3DPass = false;
        return;
    }

    int cx0 = std::max(0, std::min(GAME_W - 1, x0));
    int cy0 = std::max(0, std::min(GAME_H - 1, y0));
    int cx1 = std::max(0, std::min(GAME_W - 1, x1));
    int cy1 = std::max(0, std::min(GAME_H - 1, y1));
    bool isFullScreen = (cx0 == 0 && cy0 == 0 && cx1 >= GAME_W - 1 && cy1 >= GAME_H - 1);

    bool inGameplay = IsIn3DGameplay();
    if (inGameplay && g_gameplay3DLogCount < 4) {
        g_gameplay3DLogCount++;
        DWHD_Log("3D Gameplay AdvanceFrame #%d: vp=(%d,%d)-(%d,%d) targetType=%d isFS=%d",
                 g_gameplay3DLogCount, cx0, cy0, cx1, cy1, targetType, (int)isFullScreen);
    }

    const uint8_t* src2D = (targetType == 1) ? g_frontBuf2D : g_backBuf2D;
    if (!g_has3DThisFrame) {
        g_transVerts.clear();
        g_transDraws.clear();
        g_3DFacesThisFrame = 0;
        if (isFullScreen || inGameplay || !g_lastFlipHad3D) {
            g_3dViewports.clear();
            memcpy(g_pre3DBuf2D, src2D, sizeof(g_pre3DBuf2D));
            const float clearCol[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
            g_ctx->ClearRenderTargetView(g_rtv3D, clearCol);
            g_ctx->ClearDepthStencilView(g_dsv3D, D3D11_CLEAR_DEPTH, 1.0f, 0);
            memset(g_overlayMask, 255, sizeof(g_overlayMask));
        }
    }

    // Copy this 3D viewport's pre-3D background pixels (preserving Workshop bay or other viewports)
    for (int y = cy0; y <= cy1; ++y) {
        memcpy(g_pre3DBuf2D + y * GAME_W + cx0, src2D + y * GAME_W + cx0, cx1 - cx0 + 1);
    }

    g_has3DThisFrame = true;
    g_in3DPass = true;
    g_in3DPassStartTick = GetTickCount();
    g_vpX0 = cx0;
    g_vpY0 = cy0;
    g_vpX1 = cx1;
    g_vpY1 = cy1;
    RECT vr = { g_vpX0, g_vpY0, g_vpX1, g_vpY1 };
    AddUnique3DViewport(vr);

    // Mark 3D viewport interior as transparent in overlayMask (until post-3D 2D draws into it)
    for (int y = g_vpY0; y <= g_vpY1; ++y) {
        memset(g_overlayMask + y * GAME_W + g_vpX0, 0, g_vpX1 - g_vpX0 + 1);
    }

    // Set up 3D pipeline state on 1080p MSAA RT with exact scaled scissor rect
    g_ctx->OMSetRenderTargets(1, &g_rtv3D, g_dsv3D);
    D3D11_VIEWPORT vp = {};
    vp.TopLeftX = 0.0f;
    vp.TopLeftY = 0.0f;
    vp.Width = (float)g_rt3DW;
    vp.Height = (float)g_rt3DH;
    vp.MinDepth = 0.0f;
    vp.MaxDepth = 1.0f;
    g_ctx->RSSetViewports(1, &vp);

    D3D11_RECT sc = {};
    sc.left   = std::max<LONG>(0, std::min<LONG>(g_rt3DW - 1, (LONG)((double)g_vpX0 * g_rt3DW / GAME_W)));
    sc.top    = std::max<LONG>(0, std::min<LONG>(g_rt3DH - 1, (LONG)((double)g_vpY0 * g_rt3DH / GAME_H)));
    sc.right  = std::max<LONG>(sc.left + 1, std::min<LONG>(g_rt3DW, (LONG)((double)(g_vpX1 + 1) * g_rt3DW / GAME_W + 0.5)));
    sc.bottom = std::max<LONG>(sc.top + 1, std::min<LONG>(g_rt3DH, (LONG)((double)(g_vpY1 + 1) * g_rt3DH / GAME_H + 0.5)));
    g_ctx->RSSetScissorRects(1, &sc);

    // Scissored clear of ONLY this viewport rect in g_rtv3D (transparent) & g_dsv3D (z=1.0)!
    if (!isFullScreen && !inGameplay && g_vsClear3D && g_psClear3D && g_dssClear) {
        g_ctx->RSSetState(g_rsScissor);
        g_ctx->OMSetDepthStencilState(g_dssClear, 0);
        g_ctx->OMSetBlendState(g_bsOpaque, nullptr, 0xFFFFFFFF);
        g_ctx->IASetInputLayout(nullptr);
        g_ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);
        g_ctx->VSSetShader(g_vsClear3D, nullptr, 0);
        g_ctx->PSSetShader(g_psClear3D, nullptr, 0);
        g_ctx->Draw(4, 0);
    }
}

static void FlushOpaqueBatch(ID3D11ShaderResourceView* srv, const Vertex3D* verts, uint32_t count) {
    if (count == 0) return;
    D3D11_MAPPED_SUBRESOURCE m = {};
    if (FAILED(g_ctx->Map(g_vb3D, 0, D3D11_MAP_WRITE_DISCARD, 0, &m))) return;
    uint32_t n = std::min(count, (uint32_t)MAX_BATCH_VERTS);
    memcpy(m.pData, verts, n * sizeof(Vertex3D));
    g_ctx->Unmap(g_vb3D, 0);

    UINT stride = sizeof(Vertex3D), offset = 0;
    g_ctx->IASetVertexBuffers(0, 1, &g_vb3D, &stride, &offset);
    g_ctx->IASetInputLayout(g_il3D);
    g_ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    g_ctx->VSSetShader(g_vs3D, nullptr, 0);
    g_ctx->RSSetState(g_rsScissor);
    g_ctx->OMSetDepthStencilState(g_dssOpaque, 0);
    g_ctx->OMSetBlendState(g_bsOpaque, nullptr, 0xFFFFFFFF);
    if (srv) {
        g_ctx->PSSetShader(g_ps3DTex, nullptr, 0);
        g_ctx->PSSetShaderResources(0, 1, &srv);
        g_ctx->PSSetSamplers(1, 1, &g_samp3D);
    } else {
        g_ctx->PSSetShader(g_ps3DSolid, nullptr, 0);
    }
    g_ctx->Draw(n, 0);
}

static inline float Clamp01(float v) {
    return v < 0.0f ? 0.0f : (v > 1.0f ? 1.0f : v);
}

void On3DFlushFaces(const RDProcEntry* faces, uint32_t count, uint32_t renderOptions, int maxGeo, int maxLight, int maxTex) {
    if (!g_dev || !g_ctx || !faces || count == 0 || !IsHD3DRuntimeEnabled()) return;
    if (!g_in3DPass) {
        // Fallback if rdCache_Flush was called without rdAdvanceFrame
        On3DAdvanceFrame(0, 0, GAME_W - 1, GAME_H - 1, 0);
    }

    g_3DFacesThisFrame += count;
    if (!g_loggedFirst3D) {
        g_loggedFirst3D = true;
        const RDProcEntry& f0 = faces[0];
        DWHD_Log("First 3D Flush! count=%u vp=(%d,%d)-(%d,%d) f0: geo=%d light=%d tex=%d nV=%u mat=0x%p cmap=0x%p v0=(%.2f,%.2f,%.4f)",
                 count, g_vpX0, g_vpY0, g_vpX1, g_vpY1, f0.geometryMode, f0.lightingMode, f0.textureMode,
                 f0.numVertices, f0.material, f0.colormap,
                 f0.vertices ? f0.vertices[0][0] : 0.0f,
                 f0.vertices ? f0.vertices[0][1] : 0.0f,
                 f0.vertices ? f0.vertices[0][2] : 0.0f);
        if (f0.vertexUVs) {
            DWHD_Log("  f0 uv0=(%.3f, %.3f)", f0.vertexUVs[0][0], f0.vertexUVs[0][1]);
        }
    }

    // Ensure RT & scissor are bound
    g_ctx->OMSetRenderTargets(1, &g_rtv3D, g_dsv3D);
    D3D11_VIEWPORT vp = { 0.0f, 0.0f, (float)g_rt3DW, (float)g_rt3DH, 0.0f, 1.0f };
    g_ctx->RSSetViewports(1, &vp);

    g_vtxScratch.clear();
    g_wireScratch.clear();
    ID3D11ShaderResourceView* curSRV = (ID3D11ShaderResourceView*)(uintptr_t)1; // sentinel

    const float zNear = 0.005f;
    const float zFar  = 1000.0f;

    for (uint32_t fi = 0; fi < count; ++fi) {
        const RDProcEntry& f = faces[fi];
        if (f.numVertices < 2 || !f.vertices) continue;

        int geo = std::min(f.geometryMode, maxGeo);
        if (geo < 2) continue; // skip 0=none, 1=point
        bool isWireframe = (geo == 2);
        if (!isWireframe && f.numVertices < 3) continue;
        int lmode = std::min(f.lightingMode, maxLight);

        const RDTexinfo* ti = nullptr;
        if (f.material && f.material->num_texinfo > 0) {
            int cel = (f.wallCel == -1) ? f.material->celIdx : f.wallCel;
            if (cel < 0) cel = 0;
            if (cel >= f.material->num_texinfo) cel = f.material->num_texinfo - 1;
            ti = f.material->texinfos[cel];
            if (geo == 4 && (!ti || !(ti->header_type & 8) || !ti->texture_ptr)) {
                geo = 3;
            }
        } else {
            geo = 3;
        }

        const RDColormap* cmap = f.colormap;
        ID3D11ShaderResourceView* srv = nullptr;
        uint32_t texW = 1, texH = 1;
        float baseR = 1.0f, baseG = 1.0f, baseB = 1.0f;

        if (geo == 4 && ti && ti->texture_ptr && cmap) {
            srv = GetOrCreate3DTexture(ti->texture_ptr, cmap, texW, texH);
            if (!srv) geo = 3;
        }
        if (geo == 3 || isWireframe) {
            srv = nullptr;
            uint8_t cidx = ti ? (uint8_t)(ti->colorIdx & 0xFF) : 0;
            if (cmap) {
                baseR = cmap->colors[cidx * 3 + 0] / 255.0f;
                baseG = cmap->colors[cidx * 3 + 1] / 255.0f;
                baseB = cmap->colors[cidx * 3 + 2] / 255.0f;
            } else {
                uint32_t c = g_paletteBGRA[cidx];
                baseR = ((c >> 16) & 0xFF) / 255.0f;
                baseG = ((c >> 8) & 0xFF) / 255.0f;
                baseB = (c & 0xFF) / 255.0f;
            }
            if (isWireframe && (baseR + baseG + baseB) < 0.08f) {
                // Ensure holographic wireframe in Workshop is bright cyan-green even if colorIdx=0
                baseR = 0.2f; baseG = 0.95f; baseB = 0.95f;
            }
        }

        bool translucent = (f.type & 2) != 0;
        float alpha = translucent ? 0.5f : 1.0f;
        float amb = (renderOptions & 2) ? Clamp01(f.ambientLight) : 0.0f;

        // Compute flat intensity for modes 0, 1, 2
        float flatI = 1.0f;
        if (lmode == 0) {
            flatI = 1.0f;
        } else if (lmode == 1) {
            flatI = std::max(Clamp01(f.extralight), amb);
        } else if (lmode == 2) {
            flatI = std::max(Clamp01(f.extralight + f.light_level_static), amb);
        }
        // Slight visual lift so darkest ambient matches 1998 CRT/colormap gamma cleanly
        auto mapLight = [](float l) -> float {
            return Clamp01(l);
        };

        // Build fan vertices
        uint32_t nv = f.numVertices;
        if (nv > 64) nv = 64;
        Vertex3D poly[64];
        float invW = 1.0f / (float)texW;
        float invH = 1.0f / (float)texH;

        // Detect sky polygons (HorizonFaceToPlane sets textureMode=0; CeilingFaceToPlane in pulley.jkl
        // forces lightingMode=0 and writes unclipped sky-dome Z values that can be <= 0 or huge, which
        // otherwise clamp to zNear=0.005, occluding the whole room ahead with 1 solid yellow texel!).
        // NOTE: do NOT use textureMode==0 (affine) as a sky criterion: droid/thing models are
        // rasterized affine too, and pinning them to zFar made the player's droid invisible.
        bool isSkyOrAffine = false;
        if (geo == 4) {
            for (uint32_t vi = 0; vi < nv; ++vi) {
                float rz = f.vertices[vi][2];
                if (!isfinite(rz) || rz <= 0.001f || (f.lightingMode == 0 && rz >= 50.0f)) {
                    isSkyOrAffine = true;
                    break;
                }
            }
        }

        for (uint32_t vi = 0; vi < nv; ++vi) {
            float sx = f.vertices[vi][0];
            float sy = f.vertices[vi][1];
            float vz = f.vertices[vi][2];
            if (!isfinite(sx) || !isfinite(sy) || !isfinite(vz)) {
                sx = 0.0f; sy = 0.0f; vz = zNear;
            }

            float ndcX = (sx / (GAME_W * 0.5f)) - 1.0f;
            float ndcY = 1.0f - (sy / (GAME_H * 0.5f));
            float ndcZ;
            if (isSkyOrAffine) {
                vz = zFar;
                ndcZ = 0.99999f;
            } else {
                if (vz < zNear) vz = zNear;
                if (vz > zFar) vz = zFar;
                ndcZ = (zFar * (vz - zNear)) / (vz * (zFar - zNear));
                if (ndcZ < 0.0f) ndcZ = 0.0f;
                if (ndcZ > 0.99999f) ndcZ = 0.99999f;
            }

            float li = flatI;
            if (lmode == 3 && f.vertexIntensities) {
                li = std::max(Clamp01(f.extralight + f.vertexIntensities[vi]), amb);
            }
            li = mapLight(li);

            Vertex3D& v = poly[vi];
            v.x = ndcX * vz;
            v.y = ndcY * vz;
            v.z = ndcZ * vz;
            v.w = vz;
            if (srv && f.vertexUVs) {
                v.u = f.vertexUVs[vi][0] * invW;
                v.v = f.vertexUVs[vi][1] * invH;
            } else {
                v.u = 0.0f;
                v.v = 0.0f;
            }
            v.r = baseR * li;
            v.g = baseG * li;
            v.b = baseB * li;
            v.a = alpha;
        }

        if (isWireframe) {
            for (uint32_t k = 0; k < nv; ++k) {
                if (g_wireScratch.size() + 2 <= MAX_BATCH_VERTS) {
                    g_wireScratch.push_back(poly[k]);
                    g_wireScratch.push_back(poly[(k + 1) % nv]);
                }
            }
        } else if (translucent) {
            uint32_t triVerts = (nv - 2) * 3;
            if (g_transVerts.size() + triVerts <= MAX_BATCH_VERTS * 4) {
                DrawCall3D dc = {};
                dc.srv = srv;
                dc.startVert = (uint32_t)g_transVerts.size();
                dc.numVerts = triVerts;
                dc.translucent = true;
                dc.zSort = f.z_min;
                for (uint32_t k = 1; k + 1 < nv; ++k) {
                    g_transVerts.push_back(poly[0]);
                    g_transVerts.push_back(poly[k]);
                    g_transVerts.push_back(poly[k + 1]);
                }
                g_transDraws.push_back(dc);
            }
        } else {
            if (srv != curSRV || g_vtxScratch.size() + (nv - 2) * 3 > MAX_BATCH_VERTS) {
                if (!g_vtxScratch.empty()) {
                    FlushOpaqueBatch(curSRV, g_vtxScratch.data(), (uint32_t)g_vtxScratch.size());
                    g_vtxScratch.clear();
                }
                curSRV = srv;
            }
            for (uint32_t k = 1; k + 1 < nv; ++k) {
                g_vtxScratch.push_back(poly[0]);
                g_vtxScratch.push_back(poly[k]);
                g_vtxScratch.push_back(poly[k + 1]);
            }
        }
    }

    if (!g_vtxScratch.empty()) {
        FlushOpaqueBatch(curSRV, g_vtxScratch.data(), (uint32_t)g_vtxScratch.size());
        g_vtxScratch.clear();
    }

    if (!g_wireScratch.empty()) {
        D3D11_MAPPED_SUBRESOURCE m = {};
        if (SUCCEEDED(g_ctx->Map(g_vb3D, 0, D3D11_MAP_WRITE_DISCARD, 0, &m))) {
            uint32_t n = std::min((uint32_t)g_wireScratch.size(), (uint32_t)MAX_BATCH_VERTS);
            memcpy(m.pData, g_wireScratch.data(), n * sizeof(Vertex3D));
            g_ctx->Unmap(g_vb3D, 0);
            UINT stride = sizeof(Vertex3D), offset = 0;
            g_ctx->IASetVertexBuffers(0, 1, &g_vb3D, &stride, &offset);
            g_ctx->IASetInputLayout(g_il3D);
            g_ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_LINELIST);
            g_ctx->VSSetShader(g_vs3D, nullptr, 0);
            g_ctx->PSSetShader(g_ps3DSolid, nullptr, 0);
            g_ctx->RSSetState(g_rsScissor);
            g_ctx->OMSetDepthStencilState(g_dssOpaque, 0);
            g_ctx->OMSetBlendState(g_bsOpaque, nullptr, 0xFFFFFFFF);
            g_ctx->Draw(n, 0);
        }
        g_wireScratch.clear();
    }
}

void On3DFinishFrame() {
    if (!g_dev || !g_ctx || !g_in3DPass) return;

    // Draw deferred translucent faces sorted back-to-front (largest zSort first)
    if (!g_transDraws.empty() && !g_transVerts.empty()) {
        std::sort(g_transDraws.begin(), g_transDraws.end(),
                  [](const DrawCall3D& a, const DrawCall3D& b) { return a.zSort > b.zSort; });

        g_ctx->OMSetRenderTargets(1, &g_rtv3D, g_dsv3D);
        D3D11_VIEWPORT vp = { 0.0f, 0.0f, (float)g_rt3DW, (float)g_rt3DH, 0.0f, 1.0f };
        g_ctx->RSSetViewports(1, &vp);
        g_ctx->RSSetState(g_rsScissor);
        g_ctx->OMSetDepthStencilState(g_dssTrans, 0);
        g_ctx->OMSetBlendState(g_bsAlpha, nullptr, 0xFFFFFFFF);
        g_ctx->IASetInputLayout(g_il3D);
        g_ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        g_ctx->VSSetShader(g_vs3D, nullptr, 0);

        for (const auto& dc : g_transDraws) {
            if (dc.numVerts == 0 || dc.startVert + dc.numVerts > g_transVerts.size()) continue;
            D3D11_MAPPED_SUBRESOURCE m = {};
            if (SUCCEEDED(g_ctx->Map(g_vb3D, 0, D3D11_MAP_WRITE_DISCARD, 0, &m))) {
                uint32_t n = std::min(dc.numVerts, (uint32_t)MAX_BATCH_VERTS);
                memcpy(m.pData, &g_transVerts[dc.startVert], n * sizeof(Vertex3D));
                g_ctx->Unmap(g_vb3D, 0);
                UINT stride = sizeof(Vertex3D), offset = 0;
                g_ctx->IASetVertexBuffers(0, 1, &g_vb3D, &stride, &offset);
                if (dc.srv) {
                    g_ctx->PSSetShader(g_ps3DTex, nullptr, 0);
                    g_ctx->PSSetShaderResources(0, 1, &dc.srv);
                    g_ctx->PSSetSamplers(1, 1, &g_samp3D);
                } else {
                    g_ctx->PSSetShader(g_ps3DSolid, nullptr, 0);
                }
                g_ctx->Draw(n, 0);
            }
        }
        g_transDraws.clear();
        g_transVerts.clear();
    }

    if (g_cur3DTargetType == 0 && IsIn3DGameplay()) {
        // Fill the 3D viewport in the 2D backbuffer with SENTINEL_BYTE so any pixel
        // drawn by the game's CPU cockpit HUD blitter (even identical to last frame)
        // is detected accurately as opaque overlay, while untouched holes show HD 3D.
        int x0 = std::max(0, g_vpX0);
        int y0 = std::max(0, g_vpY0);
        int x1 = std::min(GAME_W - 1, g_vpX1);
        int y1 = std::min(GAME_H - 1, g_vpY1);
        for (int y = y0; y <= y1; ++y) {
            memset(g_backBuf2D + y * GAME_W + x0, SENTINEL_BYTE, x1 - x0 + 1);
        }
    }

    if (g_cur3DTargetType == 1) {
        // Single-buffered Primary mode: resolve 1080p MSAA RT cleanly & mark dirty
        SafeResolve3D();
        g_lastFlipHad3D = true;
        g_primaryDirty = true;
    }

    g_in3DPass = false;
}

// ==================== PRESENT & 60 FPS PACING ====================
static void UploadDynamicTexR8(ID3D11Texture2D* tex, const uint8_t* src) {
    D3D11_MAPPED_SUBRESOURCE m = {};
    if (SUCCEEDED(g_ctx->Map(tex, 0, D3D11_MAP_WRITE_DISCARD, 0, &m))) {
        for (int y = 0; y < GAME_H; ++y) {
            memcpy((uint8_t*)m.pData + y * m.RowPitch, src + y * GAME_W, GAME_W);
        }
        g_ctx->Unmap(tex, 0);
    }
}

static void PaceFrame60FPS() {
    if (g_qpcFreq.QuadPart == 0) return;
    double ticksPerFrame = (double)g_qpcFreq.QuadPart / (double)g_cfg.targetFps;

    LARGE_INTEGER now;
    QueryPerformanceCounter(&now);
    double nowD = (double)now.QuadPart;

    if (g_nextFrameTarget < nowD - ticksPerFrame * 2.0) {
        g_nextFrameTarget = nowD;
    }
    g_nextFrameTarget += ticksPerFrame;

    double remainMs = (g_nextFrameTarget - nowD) * 1000.0 / (double)g_qpcFreq.QuadPart;
    if (remainMs > 2.5) {
        Sleep((DWORD)(remainMs - 1.5));
    }
    for (;;) {
        QueryPerformanceCounter(&now);
        if ((double)now.QuadPart >= g_nextFrameTarget) break;
        SwitchToThread();
    }

    g_lastPresentQpc = now;
    g_frameCount++;
    g_fpsWindowFrames++;
    double winSec = (double)(now.QuadPart - g_fpsWindowStart.QuadPart) / (double)g_qpcFreq.QuadPart;
    if (winSec >= 2.0) {
        g_currentFps = (double)g_fpsWindowFrames / winSec;
        g_fpsWindowStart = now;
        g_fpsWindowFrames = 0;
        if (g_frameCount % 300 < 125) {
            DWHD_Log("Perf: %.1f FPS | totalFrames=%llu | has3D=%d | 3DFaces=%u | texCache=%u",
                     g_currentFps, (unsigned long long)g_frameCount, (int)g_has3DThisFrame,
                     g_3DFacesThisFrame, (unsigned)g_texCache.size());
        }
    }
}

static void CheckExternalCaptureTrigger() {
    if (g_screenshotPending) return;
    char trig[MAX_PATH];
    _snprintf_s(trig, sizeof(trig), _TRUNCATE, "%s\\_capture.txt", g_gameDir);
    FILE* tf = nullptr;
    if (fopen_s(&tf, trig, "r") == 0 && tf) {
        char line[MAX_PATH] = {0};
        if (fgets(line, sizeof(line), tf)) {
            size_t len = strlen(line);
            while (len > 0 && (line[len-1] == '\r' || line[len-1] == '\n')) line[--len] = 0;
            if (len > 0) RequestScreenshot(line);
        }
        fclose(tf);
        DeleteFileA(trig);
    }
}

static void HandlePresentResult(HRESULT hrPres, bool inGameplay, const char* where) {
    DWORD nowLog = GetTickCount();
    if (SUCCEEDED(hrPres)) {
        // After 30 seconds of clean frames post-recovery, re-arm the recovery budget
        if (g_deviceRecoverAttempts > 0 && g_lastRecoverSuccessTick != 0 &&
            (nowLog - g_lastRecoverSuccessTick) >= 30000) {
            g_deviceRecoverAttempts = 0;
            g_lastRecoverSuccessTick = 0;
        }
        return;
    }

    g_presentFailCount++;
    if (g_presentFailCount <= 3 || (nowLog - g_lastPresentFailLogTick) >= 5000) {
        g_lastPresentFailLogTick = nowLog;
        HRESULT reason = g_dev ? g_dev->GetDeviceRemovedReason() : S_OK;
        DWHD_Log("WARNING: %s SwapChain->Present failed #%u (hr=0x%08lX, removedReason=0x%08lX, inGameplay=%d, texCache=%u)",
                 where, g_presentFailCount, (unsigned long)hrPres, (unsigned long)reason,
                 (int)inGameplay, (unsigned)g_texCache.size());
    }
    if ((hrPres == DXGI_ERROR_DEVICE_REMOVED || hrPres == DXGI_ERROR_DEVICE_RESET) &&
        g_deviceRecoverAttempts < 3 && g_hwnd) {
        g_deviceRecoverAttempts++;
        HWND savedHwnd = g_hwnd;
        DWHD_Log("Attempting D3D11 device recovery #%d (skipFlush=1)...", g_deviceRecoverAttempts);
        ShutdownD3D11Internal(true, true);
        if (InitD3D11(savedHwnd)) {
            DWHD_Log("D3D11 device recovery #%d SUCCEEDED!", g_deviceRecoverAttempts);
            g_presentFailCount = 0;
            g_lastRecoverSuccessTick = GetTickCount();
        }
    }
}

void PresentPrimaryIfDirty(bool force) {
    if (!g_dev || !g_ctx || !g_swap) return;
    DWORD now = GetTickCount();
    if (g_in3DPass) {
        // Guard against any unclosed 3D pass ever freezing frontend presentation!
        if ((now - g_in3DPassStartTick) < 50) return;
        g_in3DPass = false;
    }
    Watchdog_Beat("PresentPrimary");
    if (!force && (now - g_lastFlipTick) < 120) return;

    // Keep Co-op LAN discovery & lobby status alive on 2D menus / Workshop
    MP_PollNetworkOnly();

    // In Workshop/menus, NEVER exceed 60 presents/sec AND never block the game's UI animation loop
    bool inGameplayEarly = IsIn3DGameplay();
    if (!inGameplayEarly && !g_screenshotPending && (now - g_lastPrimaryPresentTick) < 16) {
        return;
    }

    g_primaryPresentCount++;
    if ((g_primaryPresentCount % 4) == 0) {
        CheckExternalCaptureTrigger();
    }
    MPHudSnapshot mpSnap;
    MP_GetHudSnapshot(mpSnap);
    bool hudTick = mpSnap.visible && ((g_timerTicks % 6) == 0);
    if (!force && !g_primaryDirty && !g_paletteDirty && !g_screenshotPending && !hudTick) return;

    if (g_paletteDirty) {
        D3D11_MAPPED_SUBRESOURCE m = {};
        if (SUCCEEDED(g_ctx->Map(g_texPal, 0, D3D11_MAP_WRITE_DISCARD, 0, &m))) {
            memcpy(m.pData, g_paletteBGRA, 256 * 4);
            g_ctx->Unmap(g_texPal, 0);
        }
        g_paletteDirty = false;
    }

    g_ctx->OMSetRenderTargets(1, &g_backRTV, nullptr);
    const float black[4] = { 0.0f, 0.0f, 0.0f, 1.0f };
    g_ctx->ClearRenderTargetView(g_backRTV, black);

    int rx, ry, rw, rh;
    DWHD_Get2DRect(rx, ry, rw, rh);
    D3D11_VIEWPORT vp2D = { (float)rx, (float)ry, (float)rw, (float)rh, 0.0f, 1.0f };
    g_ctx->RSSetViewports(1, &vp2D);
    g_ctx->RSSetState(g_rsNoCull);
    g_ctx->OMSetDepthStencilState(g_dssOff, 0);
    g_ctx->IASetInputLayout(nullptr);
    g_ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);
    g_ctx->VSSetShader(g_vsQuad, nullptr, 0);

    ID3D11SamplerState* samps[2] = { g_sampPoint, g_sampLinear };
    g_ctx->PSSetSamplers(0, 2, samps);

    if (g_lastFlipHad3D && IsHD3DRuntimeEnabled()) {
        // Keep the 1080p 3D layer alive underneath Primary cursor/UI updates!
        UploadDynamicTexR8(g_tex2DPre, g_pre3DBuf2D);
        ID3D11ShaderResourceView* srvsPre[2] = { g_srv2DPre, g_srvPal };
        g_ctx->OMSetBlendState(g_bsOpaque, nullptr, 0xFFFFFFFF);
        g_ctx->PSSetShader(g_ps2DPal, nullptr, 0);
        g_ctx->PSSetShaderResources(0, 2, srvsPre);
        g_ctx->Draw(4, 0);

        g_ctx->OMSetBlendState(g_bsAlpha, nullptr, 0xFFFFFFFF);
        g_ctx->PSSetShader(g_psBlit3D, nullptr, 0);
        g_ctx->PSSetShaderResources(0, 1, &g_srv3D);
        g_ctx->Draw(4, 0);

        static uint8_t liveMask[GAME_W * GAME_H];
        memcpy(liveMask, g_overlayMask, sizeof(liveMask));
        bool inGameplay = IsIn3DGameplay();
        for (const RECT& vr : g_3dViewports) {
            for (int y = vr.top; y <= vr.bottom; ++y) {
                const uint8_t* frow = g_frontBuf2D + y * GAME_W;
                const uint8_t* prow = g_pre3DBuf2D + y * GAME_W;
                uint8_t* mrow = liveMask + y * GAME_W;
                for (int x = vr.left; x <= vr.right; ++x) {
                    if (inGameplay) {
                        mrow[x] = (frow[x] != SENTINEL_BYTE) ? 255 : 0;
                    } else if (frow[x] != prow[x]) {
                        mrow[x] = 255;
                    }
                }
            }
        }
        UploadDynamicTexR8(g_tex2DPost, g_frontBuf2D);
        UploadDynamicTexR8(g_texMask, liveMask);
        ID3D11ShaderResourceView* srvsPost[3] = { g_srv2DPost, g_srvPal, g_srvMask };
        g_ctx->PSSetShader(g_ps2DMask, nullptr, 0);
        g_ctx->PSSetShaderResources(0, 3, srvsPost);
        g_ctx->Draw(4, 0);

        ID3D11ShaderResourceView* nullSrvs[3] = { nullptr, nullptr, nullptr };
        g_ctx->PSSetShaderResources(0, 3, nullSrvs);
    } else {
        UploadDynamicTexR8(g_tex2DPost, g_frontBuf2D);
        ID3D11ShaderResourceView* srvs[2] = { g_srv2DPost, g_srvPal };
        g_ctx->OMSetBlendState(g_bsOpaque, nullptr, 0xFFFFFFFF);
        g_ctx->PSSetShader(g_ps2DPal, nullptr, 0);
        g_ctx->PSSetShaderResources(0, 2, srvs);
        g_ctx->Draw(4, 0);
    }

    // Draw Co-op Multiplayer status overlay if active or toast visible
    HudRender(g_ctx, g_cfg.width, g_cfg.height);

    if (g_screenshotPending) {
        SaveSwapChainBMP(g_screenshotPath);
        g_screenshotPending = false;
    }

    bool inGameplay = IsIn3DGameplay();
    // Only VSync-block during 3D gameplay (60 FPS locked). In Workshop/menus, use non-blocking
    // Present(0, 0) capped at 60Hz above so unfolding UI animations stay snappy and never stall!
    // Note: in D3D11, calling Flush() on a DEVICE_REMOVED Intel Iris Xe context deadlocks inside igd10um32xe.DLL!
    HRESULT hrPres = g_swap->Present((inGameplay && g_cfg.vsync) ? 1 : 0, 0);
    HandlePresentResult(hrPres, inGameplay, "PresentPrimary");
    if (SUCCEEDED(hrPres) && inGameplay) {
        PaceFrame60FPS();
    }
    g_lastPrimaryPresentTick = GetTickCount();
    Watchdog_CountPrimaryBlt();
    g_primaryDirty = false;
    if (g_pendingTexCacheClear && !g_in3DPass) {
        InvalidateTextureCache();
        g_pendingTexCacheClear = false;
    }
}

void PresentFrame() {
    if (!g_dev || !g_ctx || !g_swap) return;
    Watchdog_Beat("PresentFrame");
    Watchdog_CountFlip();
    g_lastFlipTick = GetTickCount();
    g_primaryDirty = false;

    // Upload palette if dirty
    if (g_paletteDirty) {
        D3D11_MAPPED_SUBRESOURCE m = {};
        if (SUCCEEDED(g_ctx->Map(g_texPal, 0, D3D11_MAP_WRITE_DISCARD, 0, &m))) {
            memcpy(m.pData, g_paletteBGRA, 256 * 4);
            g_ctx->Unmap(g_texPal, 0);
        }
        g_paletteDirty = false;
    }

    // Bind 1920x1080 swapchain backbuffer
    g_ctx->OMSetRenderTargets(1, &g_backRTV, nullptr);
    const float black[4] = { 0.0f, 0.0f, 0.0f, 1.0f };
    g_ctx->ClearRenderTargetView(g_backRTV, black);

    int rx, ry, rw, rh;
    DWHD_Get2DRect(rx, ry, rw, rh);
    D3D11_VIEWPORT vp2D = { (float)rx, (float)ry, (float)rw, (float)rh, 0.0f, 1.0f };
    g_ctx->RSSetViewports(1, &vp2D);
    g_ctx->RSSetState(g_rsNoCull);
    g_ctx->OMSetDepthStencilState(g_dssOff, 0);
    g_ctx->IASetInputLayout(nullptr);
    g_ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);
    g_ctx->VSSetShader(g_vsQuad, nullptr, 0);

    ID3D11SamplerState* samps[2] = { g_sampPoint, g_sampLinear };
    g_ctx->PSSetSamplers(0, 2, samps);

    if (g_has3DThisFrame && IsHD3DRuntimeEnabled()) {
        // 1) Draw Pre-3D 2D Background (e.g. Workshop bay)
        UploadDynamicTexR8(g_tex2DPre, g_pre3DBuf2D);
        ID3D11ShaderResourceView* srvsPre[2] = { g_srv2DPre, g_srvPal };
        g_ctx->OMSetBlendState(g_bsOpaque, nullptr, 0xFFFFFFFF);
        g_ctx->PSSetShader(g_ps2DPal, nullptr, 0);
        g_ctx->PSSetShaderResources(0, 2, srvsPre);
        g_ctx->Draw(4, 0);

        // 2) Resolve MSAA 1080p 3D RT cleanly (with RTV/SRV unbound!) and alpha-blend on top
        SafeResolve3D();
        g_ctx->OMSetRenderTargets(1, &g_backRTV, nullptr);
        g_ctx->OMSetBlendState(g_bsAlpha, nullptr, 0xFFFFFFFF);
        g_ctx->PSSetShader(g_psBlit3D, nullptr, 0);
        g_ctx->PSSetShaderResources(0, 1, &g_srv3D);
        g_ctx->Draw(4, 0);

        // 3) Sweep all 3D viewports for post-3D HUD/cursor writes (comparing against pre-3D snapshot)
        for (const RECT& vr : g_3dViewports) {
            for (int y = vr.top; y <= vr.bottom; ++y) {
                const uint8_t* brow = g_backBuf2D + y * GAME_W;
                const uint8_t* prow = g_pre3DBuf2D + y * GAME_W;
                uint8_t* mrow = g_overlayMask + y * GAME_W;
                for (int x = vr.left; x <= vr.right; ++x) {
                    if (brow[x] != prow[x]) {
                        mrow[x] = 255;
                    }
                }
            }
        }
        memcpy(g_frontBuf2D, g_backBuf2D, sizeof(g_frontBuf2D));
        g_lastFlipHad3D = true;

        UploadDynamicTexR8(g_tex2DPost, g_backBuf2D);
        UploadDynamicTexR8(g_texMask, g_overlayMask);
        ID3D11ShaderResourceView* srvsPost[3] = { g_srv2DPost, g_srvPal, g_srvMask };
        g_ctx->PSSetShader(g_ps2DMask, nullptr, 0);
        g_ctx->PSSetShaderResources(0, 3, srvsPost);
        g_ctx->Draw(4, 0);

        // Unbind SRVs so next frame's RTV bind has zero D3D11 warnings
        ID3D11ShaderResourceView* nullSrvs[3] = { nullptr, nullptr, nullptr };
        g_ctx->PSSetShaderResources(0, 3, nullSrvs);
    } else {
        // Pure 2D frame (FMV cutscene, menus, sign-in, briefing, or software 3D fallback)
        memcpy(g_frontBuf2D, g_backBuf2D, sizeof(g_frontBuf2D));
        g_lastFlipHad3D = false;

        UploadDynamicTexR8(g_tex2DPost, g_backBuf2D);
        ID3D11ShaderResourceView* srvs[2] = { g_srv2DPost, g_srvPal };
        g_ctx->OMSetBlendState(g_bsOpaque, nullptr, 0xFFFFFFFF);
        g_ctx->PSSetShader(g_ps2DPal, nullptr, 0);
        g_ctx->PSSetShaderResources(0, 2, srvs);
        g_ctx->Draw(4, 0);
    }

    // Poll Co-op networking on 2D flip screens (briefing/cutscenes) & draw HUD overlay
    MP_PollNetworkOnly();
    HudRender(g_ctx, g_cfg.width, g_cfg.height);

    // Check for external screenshot trigger file (for automated test verification)
    if (!g_screenshotPending && (g_frameCount % 8 == 0)) {
        CheckExternalCaptureTrigger();
    }

    if (g_screenshotPending) {
        SaveSwapChainBMP(g_screenshotPath);
        g_screenshotPending = false;
    }

    // Present (VSync or immediate) + precision 60 FPS pacing
    HRESULT hrPres = g_swap->Present(g_cfg.vsync ? 1 : 0, 0);
    HandlePresentResult(hrPres, g_has3DThisFrame, "PresentFrame");
    PaceFrame60FPS();

    // Reset per-frame 3D flag
    g_has3DThisFrame = false;
    g_in3DPass = false;
    if (g_pendingTexCacheClear) {
        InvalidateTextureCache();
        g_pendingTexCacheClear = false;
    }
}

double GetCurrentFPS() { return g_currentFps; }
uint64_t GetFrameCount() { return g_frameCount; }

} // namespace DWHD
