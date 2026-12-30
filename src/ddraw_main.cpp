#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#define INITGUID
#include <windows.h>
#include <ddraw.h>
#include <stdint.h>
#include <string.h>
#include <algorithm>
#include <vector>

#include "dwhd_common.h"
#include "dwhd_renderer.h"
#include "dwhd_hooks.h"
#include "dwhd_audio.h"
#include "dwhd_dsound.h"
#include "dwhd_multiplayer.h"
#include "dwhd_steam.h"
#include "dwhd_watchdog.h"

static void Fill8BitPixelFormat(DDPIXELFORMAT& pf) {
    memset(&pf, 0, sizeof(pf));
    pf.dwSize = sizeof(DDPIXELFORMAT);
    pf.dwFlags = DDPF_RGB | DDPF_PALETTEINDEXED8;
    pf.dwRGBBitCount = 8;
}

// =========================================================================
// IDirectDrawPalette implementation
// =========================================================================
class DWPalette final : public IDirectDrawPalette {
    ULONG m_ref = 1;
    PALETTEENTRY m_entries[256] = {};
    bool m_attachedToPrimary = false;
public:
    DWPalette(const PALETTEENTRY* initEntries) {
        if (initEntries) {
            memcpy(m_entries, initEntries, sizeof(m_entries));
        } else {
            for (int i = 0; i < 256; ++i) {
                m_entries[i].peRed = (BYTE)i;
                m_entries[i].peGreen = (BYTE)i;
                m_entries[i].peBlue = (BYTE)i;
                m_entries[i].peFlags = 0;
            }
        }
    }

    void SetAttached(bool a) {
        m_attachedToPrimary = a;
        if (a) {
            DWHD::SetPaletteEntries(0, 256, m_entries);
        }
    }

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, LPVOID* ppvObj) override {
        if (!ppvObj) return E_POINTER;
        if (riid == IID_IUnknown || riid == IID_IDirectDrawPalette) {
            *ppvObj = this;
            AddRef();
            return S_OK;
        }
        *ppvObj = nullptr;
        return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++m_ref; }
    ULONG STDMETHODCALLTYPE Release() override {
        ULONG r = --m_ref;
        if (r == 0) delete this;
        return r;
    }

    HRESULT STDMETHODCALLTYPE GetCaps(LPDWORD lpdwCaps) override {
        if (lpdwCaps) *lpdwCaps = DDPCAPS_8BIT | DDPCAPS_ALLOW256;
        return DD_OK;
    }
    HRESULT STDMETHODCALLTYPE GetEntries(DWORD, DWORD dwBase, DWORD dwNum, LPPALETTEENTRY lpEntries) override {
        if (!lpEntries) return DDERR_INVALIDPARAMS;
        if (dwBase >= 256) return DDERR_INVALIDPARAMS;
        DWORD n = std::min(dwNum, 256 - dwBase);
        memcpy(lpEntries, m_entries + dwBase, n * sizeof(PALETTEENTRY));
        return DD_OK;
    }
    HRESULT STDMETHODCALLTYPE Initialize(LPDIRECTDRAW, DWORD, LPPALETTEENTRY) override { return DD_OK; }
    HRESULT STDMETHODCALLTYPE SetEntries(DWORD, DWORD dwStartingEntry, DWORD dwCount, LPPALETTEENTRY lpEntries) override {
        if (!lpEntries) return DDERR_INVALIDPARAMS;
        if (dwStartingEntry >= 256) return DDERR_INVALIDPARAMS;
        DWORD n = std::min(dwCount, 256 - dwStartingEntry);
        memcpy(m_entries + dwStartingEntry, lpEntries, n * sizeof(PALETTEENTRY));
        // Always push palette updates to D3D11 renderer so SMUSH & menus never miss a fade
        DWHD::SetPaletteEntries((int)dwStartingEntry, (int)n, lpEntries);
        DWHD::MarkPrimaryDirty();
        return DD_OK;
    }
};

// =========================================================================
// IDirectDrawSurface implementation (Primary, BackBuffer, Offscreen 8-bit)
// =========================================================================
class DWSurface final : public IDirectDrawSurface {
    ULONG m_ref = 1;
    int m_width = 640;
    int m_height = 480;
    int m_pitch = 640;
    DWORD m_caps = 0;
    bool m_isPrimary = false;
    bool m_isBackBuffer = false;
    std::vector<uint8_t> m_sysPixels; // used for offscreen surfaces only
    DWSurface* m_backBuffer = nullptr;
    DWPalette* m_palette = nullptr;
    bool m_hasSrcColorKey = false;
    uint8_t m_srcColorKeyLow = 0;
    uint8_t m_srcColorKeyHigh = 0;

public:
    DWSurface(int w, int h, DWORD caps, bool isPrimary, bool isBackBuffer)
        : m_width(w), m_height(h), m_pitch(w), m_caps(caps),
          m_isPrimary(isPrimary), m_isBackBuffer(isBackBuffer)
    {
        if (m_isPrimary || m_isBackBuffer) {
            m_width = 640;
            m_height = 480;
            m_pitch = DWHD::GetBackBufferPitch();
        } else {
            m_pitch = (w + 3) & ~3;
            m_sysPixels.assign((size_t)m_pitch * (size_t)m_height, 0);
        }
    }

    ~DWSurface() {
        if (m_backBuffer) m_backBuffer->Release();
        if (m_palette) m_palette->Release();
    }

    void AttachBackBuffer(DWSurface* bb) {
        if (m_backBuffer) m_backBuffer->Release();
        m_backBuffer = bb;
        if (m_backBuffer) m_backBuffer->AddRef();
    }

    uint8_t* GetPixels() {
        if (m_isPrimary) return DWHD::GetPrimaryBuffer2D();
        if (m_isBackBuffer) return DWHD::GetBackBuffer2D();
        return m_sysPixels.empty() ? nullptr : m_sysPixels.data();
    }
    int GetWidth() const { return m_width; }
    int GetHeight() const { return m_height; }
    int GetPitch() const { return m_pitch; }
    bool IsDisplayTarget() const { return m_isPrimary || m_isBackBuffer; }

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, LPVOID* ppvObj) override {
        if (!ppvObj) return E_POINTER;
        if (riid == IID_IUnknown || riid == IID_IDirectDrawSurface) {
            *ppvObj = this;
            AddRef();
            return S_OK;
        }
        *ppvObj = nullptr;
        return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++m_ref; }
    ULONG STDMETHODCALLTYPE Release() override {
        ULONG r = --m_ref;
        if (r == 0) delete this;
        return r;
    }

    HRESULT STDMETHODCALLTYPE AddAttachedSurface(LPDIRECTDRAWSURFACE lpDDSAttachedSurface) override {
        if (lpDDSAttachedSurface) {
            AttachBackBuffer((DWSurface*)lpDDSAttachedSurface);
        }
        return DD_OK;
    }
    HRESULT STDMETHODCALLTYPE AddOverlayDirtyRect(LPRECT) override { return DD_OK; }

    HRESULT STDMETHODCALLTYPE Blt(LPRECT lpDestRect, LPDIRECTDRAWSURFACE lpDDSrcSurface,
                                  LPRECT lpSrcRect, DWORD dwFlags, LPDDBLTFX lpDDBltFx) override {
        RECT dstR = { 0, 0, m_width, m_height };
        if (lpDestRect) dstR = *lpDestRect;
        int dx0 = std::max(0, (int)dstR.left);
        int dy0 = std::max(0, (int)dstR.top);
        int dx1 = std::min(m_width, (int)dstR.right);
        int dy1 = std::min(m_height, (int)dstR.bottom);
        if (dx1 <= dx0 || dy1 <= dy0) return DD_OK;

        uint8_t* dstBuf = GetPixels();
        if (!dstBuf) return DD_OK;

        // Color fill
        if ((dwFlags & DDBLT_COLORFILL) && lpDDBltFx) {
            uint8_t fillColor = (uint8_t)(lpDDBltFx->dwFillColor & 0xFF);
            if (m_isBackBuffer) {
                RECT rc = { dx0, dy0, dx1, dy1 };
                DWHD::NotifyBackBufferClear(fillColor, &rc);
            } else {
                for (int y = dy0; y < dy1; ++y) {
                    memset(dstBuf + y * m_pitch + dx0, fillColor, dx1 - dx0);
                }
                if (m_isPrimary) DWHD::MarkPrimaryDirty();
            }
            return DD_OK;
        }

        if (!lpDDSrcSurface) return DD_OK;
        DWSurface* srcSurf = (DWSurface*)lpDDSrcSurface;
        uint8_t* srcBuf = srcSurf->GetPixels();
        if (!srcBuf) return DD_OK;

        RECT srcR = { 0, 0, srcSurf->GetWidth(), srcSurf->GetHeight() };
        if (lpSrcRect) srcR = *lpSrcRect;
        int sw = srcR.right - srcR.left;
        int sh = srcR.bottom - srcR.top;
        int dw = dstR.right - dstR.left;
        int dh = dstR.bottom - dstR.top;
        if (sw <= 0 || sh <= 0 || dw <= 0 || dh <= 0) return DD_OK;

        bool useCK = false;
        uint8_t ckLow = 0, ckHigh = 0;
        if ((dwFlags & DDBLT_KEYSRCOVERRIDE) && lpDDBltFx) {
            useCK = true;
            ckLow = (uint8_t)(lpDDBltFx->ddckSrcColorkey.dwColorSpaceLowValue & 0xFF);
            ckHigh = (uint8_t)(lpDDBltFx->ddckSrcColorkey.dwColorSpaceHighValue & 0xFF);
        } else if ((dwFlags & DDBLT_KEYSRC) && srcSurf->m_hasSrcColorKey) {
            useCK = true;
            ckLow = srcSurf->m_srcColorKeyLow;
            ckHigh = srcSurf->m_srcColorKeyHigh;
        }

        int srcPitch = srcSurf->GetPitch();
        if (sw == dw && sh == dh) {
            // 1:1 copy
            int ox = dx0 - dstR.left;
            int oy = dy0 - dstR.top;
            int sx0 = srcR.left + ox;
            int sy0 = srcR.top + oy;
            int copyW = dx1 - dx0;
            int copyH = dy1 - dy0;

            if (sx0 < 0) { copyW += sx0; dx0 -= sx0; sx0 = 0; }
            if (sy0 < 0) { copyH += sy0; dy0 -= sy0; sy0 = 0; }
            if (sx0 + copyW > srcSurf->GetWidth()) copyW = srcSurf->GetWidth() - sx0;
            if (sy0 + copyH > srcSurf->GetHeight()) copyH = srcSurf->GetHeight() - sy0;
            if (copyW <= 0 || copyH <= 0) return DD_OK;

            for (int row = 0; row < copyH; ++row) {
                const uint8_t* sp = srcBuf + (sy0 + row) * srcPitch + sx0;
                uint8_t* dp = dstBuf + (dy0 + row) * m_pitch + dx0;
                if (!useCK) {
                    memcpy(dp, sp, copyW);
                } else {
                    for (int x = 0; x < copyW; ++x) {
                        uint8_t v = sp[x];
                        if (v < ckLow || v > ckHigh) dp[x] = v;
                    }
                }
            }
            if (m_isBackBuffer) {
                DWHD::NotifyBackBufferBltRect(dx0, dy0, copyW, copyH, useCK, ckLow,
                                              srcBuf + sy0 * srcPitch + sx0, srcPitch);
            } else if (m_isPrimary) {
                DWHD::NotifyPrimaryBltRect(dx0, dy0, copyW, copyH, srcSurf->m_isBackBuffer, useCK);
            }
        } else {
            // Nearest-neighbor stretched blit
            for (int y = dy0; y < dy1; ++y) {
                int sy = srcR.top + (int)((int64_t)(y - dstR.top) * sh / dh);
                sy = std::max(0, std::min(srcSurf->GetHeight() - 1, sy));
                const uint8_t* sp = srcBuf + sy * srcPitch;
                uint8_t* dp = dstBuf + y * m_pitch;
                for (int x = dx0; x < dx1; ++x) {
                    int sx = srcR.left + (int)((int64_t)(x - dstR.left) * sw / dw);
                    sx = std::max(0, std::min(srcSurf->GetWidth() - 1, sx));
                    uint8_t v = sp[sx];
                    if (!useCK || v < ckLow || v > ckHigh) {
                        dp[x] = v;
                    }
                }
            }
            if (m_isBackBuffer) {
                DWHD::NotifyBackBufferBltRect(dx0, dy0, dx1 - dx0, dy1 - dy0, false, 0, nullptr, 0);
            } else if (m_isPrimary) {
                DWHD::NotifyPrimaryBltRect(dx0, dy0, dx1 - dx0, dy1 - dy0, srcSurf->m_isBackBuffer, useCK);
            }
        }
        return DD_OK;
    }

    HRESULT STDMETHODCALLTYPE BltBatch(LPDDBLTBATCH, DWORD, DWORD) override { return DD_OK; }

    HRESULT STDMETHODCALLTYPE BltFast(DWORD dwX, DWORD dwY, LPDIRECTDRAWSURFACE lpDDSrcSurface,
                                      LPRECT lpSrcRect, DWORD dwTrans) override {
        if (!lpDDSrcSurface) return DD_OK;
        DWSurface* srcSurf = (DWSurface*)lpDDSrcSurface;
        RECT srcR = { 0, 0, srcSurf->GetWidth(), srcSurf->GetHeight() };
        if (lpSrcRect) srcR = *lpSrcRect;
        RECT dstR = { (LONG)dwX, (LONG)dwY, (LONG)dwX + (srcR.right - srcR.left), (LONG)dwY + (srcR.bottom - srcR.top) };
        DWORD flags = (dwTrans & DDBLTFAST_SRCCOLORKEY) ? DDBLT_KEYSRC : 0;
        return Blt(&dstR, lpDDSrcSurface, &srcR, flags, nullptr);
    }

    HRESULT STDMETHODCALLTYPE DeleteAttachedSurface(DWORD, LPDIRECTDRAWSURFACE) override { return DD_OK; }
    HRESULT STDMETHODCALLTYPE EnumAttachedSurfaces(LPVOID, LPDDENUMSURFACESCALLBACK) override { return DD_OK; }
    HRESULT STDMETHODCALLTYPE EnumOverlayZOrders(DWORD, LPVOID, LPDDENUMSURFACESCALLBACK) override { return DD_OK; }

    HRESULT STDMETHODCALLTYPE Flip(LPDIRECTDRAWSURFACE, DWORD) override {
        DWHD::PresentFrame();
        return DD_OK;
    }

    HRESULT STDMETHODCALLTYPE GetAttachedSurface(LPDDSCAPS lpDDSCaps, LPDIRECTDRAWSURFACE* lplpDDAttachedSurface) override {
        if (!lplpDDAttachedSurface) return E_POINTER;
        if (m_backBuffer) {
            *lplpDDAttachedSurface = m_backBuffer;
            m_backBuffer->AddRef();
            return DD_OK;
        }
        *lplpDDAttachedSurface = nullptr;
        return DDERR_NOTFOUND;
    }

    HRESULT STDMETHODCALLTYPE GetBltStatus(DWORD) override { return DD_OK; }
    HRESULT STDMETHODCALLTYPE GetCaps(LPDDSCAPS lpDDSCaps) override {
        if (lpDDSCaps) lpDDSCaps->dwCaps = m_caps;
        return DD_OK;
    }
    HRESULT STDMETHODCALLTYPE GetClipper(LPDIRECTDRAWCLIPPER*) override { return DDERR_NOCLIPPERATTACHED; }
    HRESULT STDMETHODCALLTYPE GetColorKey(DWORD dwFlags, LPDDCOLORKEY lpDDColorKey) override {
        if (!lpDDColorKey) return DDERR_INVALIDPARAMS;
        if ((dwFlags & DDCKEY_SRCBLT) && m_hasSrcColorKey) {
            lpDDColorKey->dwColorSpaceLowValue = m_srcColorKeyLow;
            lpDDColorKey->dwColorSpaceHighValue = m_srcColorKeyHigh;
            return DD_OK;
        }
        return DDERR_NOCOLORKEY;
    }
    HRESULT STDMETHODCALLTYPE GetDC(HDC*) override { return DDERR_UNSUPPORTED; }
    HRESULT STDMETHODCALLTYPE GetFlipStatus(DWORD) override { return DD_OK; }
    HRESULT STDMETHODCALLTYPE GetOverlayPosition(LPLONG, LPLONG) override { return DDERR_UNSUPPORTED; }
    HRESULT STDMETHODCALLTYPE GetPalette(LPDIRECTDRAWPALETTE* lplpDDPalette) override {
        if (!lplpDDPalette) return E_POINTER;
        if (!m_palette) return DDERR_NOPALETTEATTACHED;
        *lplpDDPalette = m_palette;
        m_palette->AddRef();
        return DD_OK;
    }
    HRESULT STDMETHODCALLTYPE GetPixelFormat(LPDDPIXELFORMAT lpDDPixelFormat) override {
        if (!lpDDPixelFormat) return DDERR_INVALIDPARAMS;
        Fill8BitPixelFormat(*lpDDPixelFormat);
        return DD_OK;
    }
    HRESULT STDMETHODCALLTYPE GetSurfaceDesc(LPDDSURFACEDESC lpDDSurfaceDesc) override {
        if (!lpDDSurfaceDesc) return DDERR_INVALIDPARAMS;
        DWORD sz = lpDDSurfaceDesc->dwSize ? lpDDSurfaceDesc->dwSize : sizeof(DDSURFACEDESC);
        memset(lpDDSurfaceDesc, 0, sz);
        lpDDSurfaceDesc->dwSize = sz;
        lpDDSurfaceDesc->dwFlags = DDSD_CAPS | DDSD_HEIGHT | DDSD_WIDTH | DDSD_PITCH | DDSD_PIXELFORMAT;
        lpDDSurfaceDesc->dwWidth = (DWORD)m_width;
        lpDDSurfaceDesc->dwHeight = (DWORD)m_height;
        lpDDSurfaceDesc->lPitch = m_pitch;
        lpDDSurfaceDesc->lpSurface = GetPixels();
        Fill8BitPixelFormat(lpDDSurfaceDesc->ddpfPixelFormat);
        lpDDSurfaceDesc->ddsCaps.dwCaps = m_caps;
        return DD_OK;
    }
    HRESULT STDMETHODCALLTYPE Initialize(LPDIRECTDRAW, LPDDSURFACEDESC) override { return DD_OK; }
    HRESULT STDMETHODCALLTYPE IsLost() override { return DD_OK; }

    HRESULT STDMETHODCALLTYPE Lock(LPRECT lpDestRect, LPDDSURFACEDESC lpDDSurfaceDesc, DWORD, HANDLE) override {
        if (!lpDDSurfaceDesc) return DDERR_INVALIDPARAMS;
        if (m_isBackBuffer) DWHD::NotifyBackBufferLock();
        GetSurfaceDesc(lpDDSurfaceDesc);
        lpDDSurfaceDesc->dwFlags |= DDSD_LPSURFACE;
        uint8_t* ptr = GetPixels();
        if (lpDestRect && ptr) {
            ptr += lpDestRect->top * m_pitch + lpDestRect->left;
        }
        lpDDSurfaceDesc->lpSurface = ptr;
        return DD_OK;
    }

    HRESULT STDMETHODCALLTYPE ReleaseDC(HDC) override { return DD_OK; }
    HRESULT STDMETHODCALLTYPE Restore() override { return DD_OK; }
    HRESULT STDMETHODCALLTYPE SetClipper(LPDIRECTDRAWCLIPPER) override { return DD_OK; }
    HRESULT STDMETHODCALLTYPE SetColorKey(DWORD dwFlags, LPDDCOLORKEY lpDDColorKey) override {
        if (dwFlags & DDCKEY_SRCBLT) {
            if (lpDDColorKey) {
                m_hasSrcColorKey = true;
                m_srcColorKeyLow = (uint8_t)(lpDDColorKey->dwColorSpaceLowValue & 0xFF);
                m_srcColorKeyHigh = (uint8_t)(lpDDColorKey->dwColorSpaceHighValue & 0xFF);
            } else {
                m_hasSrcColorKey = false;
            }
        }
        return DD_OK;
    }
    HRESULT STDMETHODCALLTYPE SetOverlayPosition(LONG, LONG) override { return DD_OK; }
    HRESULT STDMETHODCALLTYPE SetPalette(LPDIRECTDRAWPALETTE lpDDPalette) override {
        if (m_palette) {
            m_palette->SetAttached(false);
            m_palette->Release();
        }
        m_palette = (DWPalette*)lpDDPalette;
        if (m_palette) {
            m_palette->AddRef();
            m_palette->SetAttached(true);
        }
        return DD_OK;
    }
    HRESULT STDMETHODCALLTYPE Unlock(LPVOID) override {
        if (m_isBackBuffer) DWHD::NotifyBackBufferUnlock();
        if (m_isPrimary) DWHD::NotifyPrimaryUnlock();
        return DD_OK;
    }
    HRESULT STDMETHODCALLTYPE UpdateOverlay(LPRECT, LPDIRECTDRAWSURFACE, LPRECT, DWORD, LPDDOVERLAYFX) override { return DD_OK; }
    HRESULT STDMETHODCALLTYPE UpdateOverlayDisplay(DWORD) override { return DD_OK; }
    HRESULT STDMETHODCALLTYPE UpdateOverlayZOrder(DWORD, LPDIRECTDRAWSURFACE) override { return DD_OK; }
};

// =========================================================================
// IDirectDraw + IDirectDraw2 (separate vtables so SetDisplayMode stack matches!)
// =========================================================================
class DWDirectDraw;

class DWDirectDraw2 final : public IDirectDraw2 {
    DWDirectDraw* m_parent;
public:
    explicit DWDirectDraw2(DWDirectDraw* p) : m_parent(p) {}
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, LPVOID* ppvObj) override;
    ULONG STDMETHODCALLTYPE AddRef() override;
    ULONG STDMETHODCALLTYPE Release() override;

    HRESULT STDMETHODCALLTYPE Compact() override;
    HRESULT STDMETHODCALLTYPE CreateClipper(DWORD, LPDIRECTDRAWCLIPPER*, IUnknown*) override;
    HRESULT STDMETHODCALLTYPE CreatePalette(DWORD, LPPALETTEENTRY, LPDIRECTDRAWPALETTE*, IUnknown*) override;
    HRESULT STDMETHODCALLTYPE CreateSurface(LPDDSURFACEDESC, LPDIRECTDRAWSURFACE*, IUnknown*) override;
    HRESULT STDMETHODCALLTYPE DuplicateSurface(LPDIRECTDRAWSURFACE, LPDIRECTDRAWSURFACE*) override;
    HRESULT STDMETHODCALLTYPE EnumDisplayModes(DWORD, LPDDSURFACEDESC, LPVOID, LPDDENUMMODESCALLBACK) override;
    HRESULT STDMETHODCALLTYPE EnumSurfaces(DWORD, LPDDSURFACEDESC, LPVOID, LPDDENUMSURFACESCALLBACK) override;
    HRESULT STDMETHODCALLTYPE FlipToGDISurface() override;
    HRESULT STDMETHODCALLTYPE GetCaps(LPDDCAPS, LPDDCAPS) override;
    HRESULT STDMETHODCALLTYPE GetDisplayMode(LPDDSURFACEDESC) override;
    HRESULT STDMETHODCALLTYPE GetFourCCCodes(LPDWORD, LPDWORD) override;
    HRESULT STDMETHODCALLTYPE GetGDISurface(LPDIRECTDRAWSURFACE*) override;
    HRESULT STDMETHODCALLTYPE GetMonitorFrequency(LPDWORD) override;
    HRESULT STDMETHODCALLTYPE GetScanLine(LPDWORD) override;
    HRESULT STDMETHODCALLTYPE GetVerticalBlankStatus(LPBOOL) override;
    HRESULT STDMETHODCALLTYPE Initialize(GUID*) override;
    HRESULT STDMETHODCALLTYPE RestoreDisplayMode() override;
    HRESULT STDMETHODCALLTYPE SetCooperativeLevel(HWND, DWORD) override;
    HRESULT STDMETHODCALLTYPE SetDisplayMode(DWORD, DWORD, DWORD, DWORD, DWORD) override;
    HRESULT STDMETHODCALLTYPE WaitForVerticalBlank(DWORD, HANDLE) override;
    HRESULT STDMETHODCALLTYPE GetAvailableVidMem(LPDDSCAPS, LPDWORD, LPDWORD) override;
};

class DWDirectDraw final : public IDirectDraw {
    ULONG m_ref = 1;
    HWND m_hwnd = nullptr;
    DWDirectDraw2 m_dd2;
    DWSurface* m_primary = nullptr;

public:
    DWDirectDraw() : m_dd2(this) {}
    ~DWDirectDraw() {
        if (m_primary) m_primary->Release();
    }

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, LPVOID* ppvObj) override {
        if (!ppvObj) return E_POINTER;
        if (riid == IID_IUnknown || riid == IID_IDirectDraw) {
            *ppvObj = static_cast<IDirectDraw*>(this);
            AddRef();
            return S_OK;
        }
        if (riid == IID_IDirectDraw2) {
            DWHD_Log("DWDirectDraw::QueryInterface(IDirectDraw2) -> S_OK");
            *ppvObj = static_cast<IDirectDraw2*>(&m_dd2);
            AddRef();
            return S_OK;
        }
        DWHD_Log("DWDirectDraw::QueryInterface(other %08lX) -> E_NOINTERFACE", (unsigned long)riid.Data1);
        *ppvObj = nullptr;
        return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++m_ref; }
    ULONG STDMETHODCALLTYPE Release() override {
        ULONG r = --m_ref;
        if (r == 0) delete this;
        return r;
    }

    HRESULT STDMETHODCALLTYPE Compact() override { return DD_OK; }
    HRESULT STDMETHODCALLTYPE CreateClipper(DWORD, LPDIRECTDRAWCLIPPER*, IUnknown*) override { return DDERR_UNSUPPORTED; }

    HRESULT STDMETHODCALLTYPE CreatePalette(DWORD, LPPALETTEENTRY lpColorTable, LPDIRECTDRAWPALETTE* lplpDDPalette, IUnknown*) override {
        if (!lplpDDPalette) return E_POINTER;
        *lplpDDPalette = new DWPalette(lpColorTable);
        return DD_OK;
    }

    HRESULT STDMETHODCALLTYPE CreateSurface(LPDDSURFACEDESC lpDDSurfaceDesc, LPDIRECTDRAWSURFACE* lplpDDSurface, IUnknown*) override {
        if (!lpDDSurfaceDesc || !lplpDDSurface) return DDERR_INVALIDPARAMS;
        DWORD caps = (lpDDSurfaceDesc->dwFlags & DDSD_CAPS) ? lpDDSurfaceDesc->ddsCaps.dwCaps : 0;
        bool isPrimary = (caps & DDSCAPS_PRIMARYSURFACE) != 0;

        if (isPrimary) {
            DWSurface* prim = new DWSurface(640, 480, caps | DDSCAPS_VIDEOMEMORY, true, false);
            if ((caps & DDSCAPS_COMPLEX) && (lpDDSurfaceDesc->dwFlags & DDSD_BACKBUFFERCOUNT) && lpDDSurfaceDesc->dwBackBufferCount > 0) {
                DWSurface* bb = new DWSurface(640, 480, DDSCAPS_BACKBUFFER | DDSCAPS_FLIP | DDSCAPS_VIDEOMEMORY, false, true);
                prim->AttachBackBuffer(bb);
                bb->Release(); // prim owns ref
            }
            if (m_primary) m_primary->Release();
            m_primary = prim;
            m_primary->AddRef();
            *lplpDDSurface = prim;
            DWHD_Log("CreateSurface: PRIMARY (caps=0x%X, backBuf=%u)", (unsigned)caps,
                     (lpDDSurfaceDesc->dwFlags & DDSD_BACKBUFFERCOUNT) ? (unsigned)lpDDSurfaceDesc->dwBackBufferCount : 0u);
            return DD_OK;
        }

        int w = (lpDDSurfaceDesc->dwFlags & DDSD_WIDTH) ? (int)lpDDSurfaceDesc->dwWidth : 640;
        int h = (lpDDSurfaceDesc->dwFlags & DDSD_HEIGHT) ? (int)lpDDSurfaceDesc->dwHeight : 480;
        if (w <= 0 || w > 4096) w = 640;
        if (h <= 0 || h > 4096) h = 480;
        DWSurface* surf = new DWSurface(w, h, caps | DDSCAPS_OFFSCREENPLAIN | DDSCAPS_SYSTEMMEMORY, false, false);
        *lplpDDSurface = surf;
        return DD_OK;
    }

    HRESULT STDMETHODCALLTYPE DuplicateSurface(LPDIRECTDRAWSURFACE, LPDIRECTDRAWSURFACE*) override { return DDERR_UNSUPPORTED; }

    HRESULT STDMETHODCALLTYPE EnumDisplayModes(DWORD, LPDDSURFACEDESC, LPVOID lpContext, LPDDENUMMODESCALLBACK lpEnumModesCallback) override {
        DWHD_Log("DWDirectDraw::EnumDisplayModes()");
        if (!lpEnumModesCallback) return DDERR_INVALIDPARAMS;
        DDSURFACEDESC d = {};
        d.dwSize = sizeof(d);
        d.dwFlags = DDSD_WIDTH | DDSD_HEIGHT | DDSD_PITCH | DDSD_PIXELFORMAT | DDSD_REFRESHRATE;
        d.dwWidth = 640;
        d.dwHeight = 480;
        d.lPitch = 640;
        d.dwRefreshRate = (DWORD)g_cfg.targetFps;
        Fill8BitPixelFormat(d.ddpfPixelFormat);
        lpEnumModesCallback(&d, lpContext);
        return DD_OK;
    }

    HRESULT STDMETHODCALLTYPE EnumSurfaces(DWORD, LPDDSURFACEDESC, LPVOID, LPDDENUMSURFACESCALLBACK) override { return DD_OK; }
    HRESULT STDMETHODCALLTYPE FlipToGDISurface() override { return DD_OK; }

    HRESULT STDMETHODCALLTYPE GetCaps(LPDDCAPS lpDDDriverCaps, LPDDCAPS lpDDHELCaps) override {
        DWHD_Log("DWDirectDraw::GetCaps(drv=%p sz=%u, hel=%p sz=%u)",
                 lpDDDriverCaps, lpDDDriverCaps ? (unsigned)lpDDDriverCaps->dwSize : 0u,
                 lpDDHELCaps, lpDDHELCaps ? (unsigned)lpDDHELCaps->dwSize : 0u);
        auto fillCaps = [](LPDDCAPS c) {
            if (!c) return;
            DWORD sz = c->dwSize ? c->dwSize : sizeof(DDCAPS_DX5);
            DDCAPS tmp = {};
            tmp.dwSize = sz;
            tmp.dwCaps = DDCAPS_BLT | DDCAPS_BLTCOLORFILL | DDCAPS_BLTDEPTHFILL | DDCAPS_BLTSTRETCH |
                         DDCAPS_COLORKEY | DDCAPS_PALETTE | DDCAPS_GDI;
            tmp.dwCaps2 = 0;
            tmp.dwCKeyCaps = DDCKEYCAPS_SRCBLT;
            tmp.dwFXCaps = DDFXCAPS_BLTSTRETCHX | DDFXCAPS_BLTSTRETCHY;
            tmp.dwPalCaps = DDPCAPS_8BIT | DDPCAPS_ALLOW256;
            tmp.dwVidMemTotal = 128 * 1024 * 1024;
            tmp.dwVidMemFree = 120 * 1024 * 1024;
            tmp.ddsCaps.dwCaps = DDSCAPS_PRIMARYSURFACE | DDSCAPS_BACKBUFFER | DDSCAPS_FLIP |
                                 DDSCAPS_COMPLEX | DDSCAPS_OFFSCREENPLAIN | DDSCAPS_PALETTE | DDSCAPS_VIDEOMEMORY;
            DWORD copySz = std::min<DWORD>(sz, sizeof(tmp));
            memcpy(c, &tmp, copySz);
        };
        fillCaps(lpDDDriverCaps);
        fillCaps(lpDDHELCaps);
        return DD_OK;
    }

    HRESULT STDMETHODCALLTYPE GetDisplayMode(LPDDSURFACEDESC lpDDSurfaceDesc) override {
        if (!lpDDSurfaceDesc) return DDERR_INVALIDPARAMS;
        DWORD sz = lpDDSurfaceDesc->dwSize ? lpDDSurfaceDesc->dwSize : sizeof(DDSURFACEDESC);
        memset(lpDDSurfaceDesc, 0, sz);
        lpDDSurfaceDesc->dwSize = sz;
        lpDDSurfaceDesc->dwFlags = DDSD_WIDTH | DDSD_HEIGHT | DDSD_PITCH | DDSD_PIXELFORMAT;
        lpDDSurfaceDesc->dwWidth = 640;
        lpDDSurfaceDesc->dwHeight = 480;
        lpDDSurfaceDesc->lPitch = 640;
        Fill8BitPixelFormat(lpDDSurfaceDesc->ddpfPixelFormat);
        return DD_OK;
    }

    HRESULT STDMETHODCALLTYPE GetFourCCCodes(LPDWORD lpNumCodes, LPDWORD) override {
        if (lpNumCodes) *lpNumCodes = 0;
        return DD_OK;
    }
    HRESULT STDMETHODCALLTYPE GetGDISurface(LPDIRECTDRAWSURFACE* lplpGDIDDSSurface) override {
        if (lplpGDIDDSSurface && m_primary) {
            *lplpGDIDDSSurface = m_primary;
            m_primary->AddRef();
            return DD_OK;
        }
        return DDERR_NOTFOUND;
    }
    HRESULT STDMETHODCALLTYPE GetMonitorFrequency(LPDWORD lpdwFrequency) override {
        if (lpdwFrequency) *lpdwFrequency = (DWORD)g_cfg.targetFps;
        return DD_OK;
    }
    HRESULT STDMETHODCALLTYPE GetScanLine(LPDWORD lpdwScanLine) override {
        if (lpdwScanLine) *lpdwScanLine = 0;
        return DD_OK;
    }
    HRESULT STDMETHODCALLTYPE GetVerticalBlankStatus(LPBOOL lpbIsInVB) override {
        if (lpbIsInVB) *lpbIsInVB = TRUE;
        return DD_OK;
    }
    HRESULT STDMETHODCALLTYPE Initialize(GUID*) override { return DD_OK; }
    HRESULT STDMETHODCALLTYPE RestoreDisplayMode() override { return DD_OK; }

    HRESULT STDMETHODCALLTYPE SetCooperativeLevel(HWND hWnd, DWORD dwFlags) override {
        DWHD_Log("SetCooperativeLevel(hwnd=0x%08lX, flags=0x%X)", (unsigned long)hWnd, (unsigned)dwFlags);
        if (hWnd) {
            m_hwnd = hWnd;
        }
        return DD_OK;
    }

    HRESULT STDMETHODCALLTYPE SetDisplayMode(DWORD dwWidth, DWORD dwHeight, DWORD dwBPP) override {
        DWHD::OnSetDisplayMode(m_hwnd, (int)dwWidth, (int)dwHeight, (int)dwBPP);
        return DD_OK;
    }

    HRESULT STDMETHODCALLTYPE WaitForVerticalBlank(DWORD, HANDLE) override { return DD_OK; }

    HRESULT GetAvailableVidMemImpl(LPDDSCAPS, LPDWORD lpdwTotal, LPDWORD lpdwFree) {
        if (lpdwTotal) *lpdwTotal = 128 * 1024 * 1024;
        if (lpdwFree)  *lpdwFree  = 120 * 1024 * 1024;
        return DD_OK;
    }
};

// DWDirectDraw2 forwarders
HRESULT STDMETHODCALLTYPE DWDirectDraw2::QueryInterface(REFIID riid, LPVOID* ppvObj) { return m_parent->QueryInterface(riid, ppvObj); }
ULONG   STDMETHODCALLTYPE DWDirectDraw2::AddRef() { return m_parent->AddRef(); }
ULONG   STDMETHODCALLTYPE DWDirectDraw2::Release() { return m_parent->Release(); }
HRESULT STDMETHODCALLTYPE DWDirectDraw2::Compact() { return m_parent->Compact(); }
HRESULT STDMETHODCALLTYPE DWDirectDraw2::CreateClipper(DWORD f, LPDIRECTDRAWCLIPPER* c, IUnknown* u) { return m_parent->CreateClipper(f, c, u); }
HRESULT STDMETHODCALLTYPE DWDirectDraw2::CreatePalette(DWORD f, LPPALETTEENTRY e, LPDIRECTDRAWPALETTE* p, IUnknown* u) { return m_parent->CreatePalette(f, e, p, u); }
HRESULT STDMETHODCALLTYPE DWDirectDraw2::CreateSurface(LPDDSURFACEDESC d, LPDIRECTDRAWSURFACE* s, IUnknown* u) { return m_parent->CreateSurface(d, s, u); }
HRESULT STDMETHODCALLTYPE DWDirectDraw2::DuplicateSurface(LPDIRECTDRAWSURFACE a, LPDIRECTDRAWSURFACE* b) { return m_parent->DuplicateSurface(a, b); }
HRESULT STDMETHODCALLTYPE DWDirectDraw2::EnumDisplayModes(DWORD f, LPDDSURFACEDESC d, LPVOID c, LPDDENUMMODESCALLBACK cb) { return m_parent->EnumDisplayModes(f, d, c, cb); }
HRESULT STDMETHODCALLTYPE DWDirectDraw2::EnumSurfaces(DWORD f, LPDDSURFACEDESC d, LPVOID c, LPDDENUMSURFACESCALLBACK cb) { return m_parent->EnumSurfaces(f, d, c, cb); }
HRESULT STDMETHODCALLTYPE DWDirectDraw2::FlipToGDISurface() { return m_parent->FlipToGDISurface(); }
HRESULT STDMETHODCALLTYPE DWDirectDraw2::GetCaps(LPDDCAPS a, LPDDCAPS b) { return m_parent->GetCaps(a, b); }
HRESULT STDMETHODCALLTYPE DWDirectDraw2::GetDisplayMode(LPDDSURFACEDESC d) { return m_parent->GetDisplayMode(d); }
HRESULT STDMETHODCALLTYPE DWDirectDraw2::GetFourCCCodes(LPDWORD a, LPDWORD b) { return m_parent->GetFourCCCodes(a, b); }
HRESULT STDMETHODCALLTYPE DWDirectDraw2::GetGDISurface(LPDIRECTDRAWSURFACE* s) { return m_parent->GetGDISurface(s); }
HRESULT STDMETHODCALLTYPE DWDirectDraw2::GetMonitorFrequency(LPDWORD f) { return m_parent->GetMonitorFrequency(f); }
HRESULT STDMETHODCALLTYPE DWDirectDraw2::GetScanLine(LPDWORD s) { return m_parent->GetScanLine(s); }
HRESULT STDMETHODCALLTYPE DWDirectDraw2::GetVerticalBlankStatus(LPBOOL b) { return m_parent->GetVerticalBlankStatus(b); }
HRESULT STDMETHODCALLTYPE DWDirectDraw2::Initialize(GUID* g) { return m_parent->Initialize(g); }
HRESULT STDMETHODCALLTYPE DWDirectDraw2::RestoreDisplayMode() { return m_parent->RestoreDisplayMode(); }
HRESULT STDMETHODCALLTYPE DWDirectDraw2::SetCooperativeLevel(HWND h, DWORD f) { return m_parent->SetCooperativeLevel(h, f); }
HRESULT STDMETHODCALLTYPE DWDirectDraw2::SetDisplayMode(DWORD w, DWORD h, DWORD bpp, DWORD, DWORD) { return m_parent->SetDisplayMode(w, h, bpp); }
HRESULT STDMETHODCALLTYPE DWDirectDraw2::WaitForVerticalBlank(DWORD f, HANDLE h) { return m_parent->WaitForVerticalBlank(f, h); }
HRESULT STDMETHODCALLTYPE DWDirectDraw2::GetAvailableVidMem(LPDDSCAPS c, LPDWORD t, LPDWORD f) { return m_parent->GetAvailableVidMemImpl(c, t, f); }

// =========================================================================
// Exported DirectDraw Entry Points
// =========================================================================
extern "C" {

HRESULT WINAPI DW_DirectDrawCreate(GUID* lpGUID, LPDIRECTDRAW* lplpDD, IUnknown* pUnkOuter) {
    DWHD_Log("DirectDrawCreate(guid=%p)", lpGUID);
    if (!lplpDD) return E_POINTER;
    DWHD::Steam_PromptAndInitIfRequested();
    DWHD::InstallEngineHooks();
    *lplpDD = new DWDirectDraw();
    return DD_OK;
}

HRESULT WINAPI DW_DirectDrawEnumerateA(LPDDENUMCALLBACKA lpCallback, LPVOID lpContext) {
    DWHD_Log("DirectDrawEnumerateA()");
    DWHD::InstallEngineHooks();
    if (lpCallback) {
        char desc[] = "DroidWorks HD Direct3D 11 (1080p 60fps)";
        char name[] = "display";
        lpCallback(nullptr, desc, name, lpContext);
    }
    return DD_OK;
}

} // extern "C"

// =========================================================================
// DllMain
// =========================================================================
BOOL WINAPI DllMain(HMODULE hMod, DWORD reason, LPVOID lpReserved) {
    if (reason == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(hMod);

        // Enable DPI awareness immediately so 1920x1080 is pixel-exact
        HMODULE hUser32 = GetModuleHandleA("user32.dll");
        if (hUser32) {
            typedef BOOL(WINAPI* PFN_SetProcessDPIAware)();
            auto fn = (PFN_SetProcessDPIAware)GetProcAddress(hUser32, "SetProcessDPIAware");
            if (fn) fn();
        }

        DWHD_InitPathsAndConfig(hMod);
        DWHD_InstallCrashHandler();
        DWHD::InstallEngineHooks();
    } else if (reason == DLL_PROCESS_DETACH) {
        // Per Win32 DllMain spec: when lpReserved != nullptr (process is exiting), worker threads
        // have already been terminated by ExitProcess while holding driver/CRT locks, so calling
        // D3D11/DXGI Release() or WSACleanup() under the loader lock deadlocks in the background!
        DWHD::Watchdog_Stop();
        if (lpReserved == nullptr) {
            DWHD::MP_Shutdown();
            DWHD::DSound_Shutdown();
            DWHD::AudioShutdown();
            DWHD::ShutdownD3D11();
        }
        DWHD_Log("DroidWorks HD shutting down cleanly (frames=%llu, fps=%.1f)",
                 (unsigned long long)DWHD::GetFrameCount(), DWHD::GetCurrentFPS());
    }
    return TRUE;
}
