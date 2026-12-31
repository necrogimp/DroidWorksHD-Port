#pragma once
#include "dwhd_common.h"
#include <d3d11.h>

struct RDProcEntry;

namespace DWHD {

bool InitD3D11(HWND hwnd);
void ShutdownD3D11();
bool IsD3D11Ready();

// Called when game sets 640x480 mode
void OnSetDisplayMode(HWND hwnd, int width, int height, int bpp);

// Palette update (256 entries, PALETTEENTRY RGBA)
void SetPaletteEntries(int start, int count, const PALETTEENTRY* entries);

// 2D Primary & Backbuffer access (640x480 8-bit)
uint8_t* GetPrimaryBuffer2D();
uint8_t* GetBackBuffer2D();
int GetBackBufferPitch();
void MarkPrimaryDirty();
void NotifyPrimaryBltRect(int x, int y, int w, int h, bool fromBackBuffer, bool hasColorKey);
void NotifyPrimaryUnlock();
void PresentPrimaryIfDirty(bool force = false);
void NotifyBackBufferBltRect(int x, int y, int w, int h, bool hasColorKey, uint8_t colorKey, const uint8_t* src, int srcPitch);
void NotifyBackBufferLock();
void NotifyBackBufferUnlock();
void NotifyBackBufferClear(uint8_t color, const RECT* rc);

// 3D Hooks callbacks (from rdAdvanceFrame / rdCache_Flush / rdFinishFrame)
// targetType: 0 = BackBuffer (Flip), 1 = Primary (single-buffered), 2 = Offscreen (SW fallback)
void On3DAdvanceFrame(int x0, int y0, int x1, int y1, int targetType);
void On3DFlushFaces(const RDProcEntry* faces, uint32_t count, uint32_t renderOptions, int maxGeo, int maxLight, int maxTex);
void On3DFinishFrame();
bool IsCurrent3DPassHD();
void InvalidateTextureCache();
void Notify3DGameplayTick();
void Notify3DGameplayUnload();

// Present (Flip) with 60fps pacing
void PresentFrame();

// Request a 1080p screenshot to be saved on next PresentFrame
void RequestScreenshot(const char* outPath);

// Subclass game window for 1080p sizing + exact mouse coordinate remapping
void SubclassGameWindow(HWND hwnd);

// Park or reposition the game's internal 2D software cursor (in 640x480 coordinates)
void SetGameCursorPos2D(int gx, int gy);

// Deliver a synthetic WM_CHAR to the game's WndProc (e.g. 'h' for Droid Head Special Option)
void TriggerGameCharKey(char ch);

// Telemetry
double GetCurrentFPS();
uint64_t GetFrameCount();

} // namespace DWHD
