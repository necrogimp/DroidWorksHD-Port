#pragma once
#include "dwhd_common.h"

#pragma pack(push, 1)
struct StdVBuffer {
    uint32_t bSurfaceLocked;      // +0x00 (type: 0=sysmem, 1=ddraw)
    uint32_t lockCount;           // +0x04
    uint32_t bInVideoMem;         // +0x08
    uint32_t width;               // +0x0C
    uint32_t height;              // +0x10
    uint32_t sizeBytes;           // +0x14
    uint32_t pitchBytes;          // +0x18
    uint32_t pitchPixels;         // +0x1C
    uint32_t pixelFormatType;     // +0x20
    uint32_t bpp;                 // +0x24
    uint8_t  pad28[0x34];         // +0x28..0x5B
    uint8_t* surface_lock_alloc;  // +0x5C
    uint32_t transparentColor;    // +0x60
};

struct RDTexture {
    uint32_t alpha_en;            // +0x00 (bit 0 = color key transparency)
    int32_t  alpha_color;         // +0x04
    uint32_t width;               // +0x08 (actually check: +0x0C = width_bitcnt)
    int32_t  width_bitcnt;        // +0x0C
    int32_t  width_minus_1;       // +0x10
    int32_t  height_minus_1;      // +0x14
    int32_t  num_mipmaps;         // +0x18
    StdVBuffer* mipmaps[4];       // +0x1C
};

struct RDTexinfo {
    uint32_t header_type;         // +0x00 (bit 3 = 0x08 = has texture)
    uint32_t colorIdx;            // +0x04
    uint8_t  pad08[0x14];         // +0x08..0x1B
    RDTexture* texture_ptr;       // +0x1C
};

struct RDMaterial {
    uint8_t  pad00[0x64];         // +0x00..0x63
    int32_t  num_texinfo;         // +0x64
    int32_t  celIdx;              // +0x68
    RDTexinfo* texinfos[1];       // +0x6C (variable array)
};

struct RDColormap {
    uint8_t  pad00[0x30];         // +0x00..0x2F
    uint8_t  colors[256 * 3];     // +0x30..0x32F (RGB triplets)
    uint8_t* lightlevel;          // +0x330 (64 * 256 table)
    uint8_t* lightlevelAlloc;     // +0x334
    uint8_t* transparency;        // +0x338 (256 * 256 table)
};

struct RDCanvas {
    uint32_t flags;               // +0x00 (bit 0 = clipped subrect, bit 1 = has zbuf)
    StdVBuffer* vbuf;             // +0x04
    float    half_width;          // +0x08
    float    half_height;         // +0x0C
    StdVBuffer* zbuf;             // +0x10
    uint32_t unk14;               // +0x14
    int32_t  xStart;              // +0x18
    int32_t  yStart;              // +0x1C
    int32_t  xEnd;                // +0x20
    int32_t  yEnd;                // +0x24
};

struct RDProcEntry {
    uint32_t extraData;           // +0x00 (bit 0 = custom drawFunc)
    uint32_t type;                // +0x04 (bit 1 = translucent)
    int32_t  geometryMode;        // +0x08 (0..4)
    int32_t  lightingMode;        // +0x0C (0..3)
    int32_t  textureMode;         // +0x10 (0=affine, 1=persp)
    void*    drawFunc;            // +0x14
    void*    drawFuncAET;         // +0x18
    uint32_t numVertices;         // +0x1C
    float    (*vertices)[3];      // +0x20 (sx, sy, z)
    float    (*vertexUVs)[2];     // +0x24 (u, v)
    float*   vertexIntensities;   // +0x28
    RDMaterial* material;         // +0x2C
    int32_t  wallCel;             // +0x30
    float    ambientLight;        // +0x34
    float    light_level_static;  // +0x38
    float    extralight;          // +0x3C
    RDColormap* colormap;         // +0x40
    uint32_t flags;               // +0x44
    int32_t  x_min;               // +0x48
    int32_t  x_max;               // +0x4C
    int32_t  y_min;               // +0x50
    int32_t  y_max;               // +0x54
    float    z_min;               // +0x58
    float    z_max;               // +0x5C
    int32_t  y_min_vtx;           // +0x60
    int32_t  y_max_vtx;           // +0x64
    uint32_t light_flags;         // +0x68
};
#pragma pack(pop)

static_assert(sizeof(RDProcEntry) == 0x6C, "RDProcEntry must be 0x6C bytes");

namespace DWHD {
    void InstallEngineHooks();
    bool IsHD3DRuntimeEnabled();
    void SetHD3DRuntimeEnabled(bool en);

    // Direct trampoline callers for Co-op v2 replay (bypass hook reentrancy)
    int   CallOrig_PuppetPlayMode(void* thing, int subMode, int callback);
    void  CallOrig_TrackMoveToFrame(void* thing, int goalFrame, float speed);
    float CallOrig_CogSendMessageEx(void* cog, int msgId, int senderType, int senderIdx,
                                    int sourceType, int sourceIdx, int linkId,
                                    float p0, float p1, float p2, float p3);

    // Keyboard + Mouse FPS camera look mode (toggled with '²' / scan code 0x29)
    void Controls_ToggleMouseLook(HWND hwnd);
    void Controls_DisableMouseLook();
    bool Controls_IsMouseLookActive();
    void Controls_OnMouseMove(HWND hwnd);
    void Controls_OnRawInput(LPARAM lParam);
    void Controls_SetMouseLeftButton(bool down);
    void Controls_SetMouseRightButton(bool down);
    void Controls_SetMouseMiddleButton(bool down);

    // Bidirectional sync between DroidWorks's in-game Options audio sliders (.plr) and DroidWorksHD.ini
    void Audio_SyncEngineVolumes();
    void Audio_FlushProfileSave();
}
