#include "dwhd_hud.h"
#include "dwhd_multiplayer.h"
#include "dwhd_addrs.h"
#include <d3dcompiler.h>
#include <vector>
#include <string.h>
#include <stdio.h>

namespace DWHD {

// Compact 8x8 monochrome ASCII font (chars 32..126 + index 95 = superscript '²', 96 glyphs)
// Standard classic 8x8 bitmap font (public domain / IBM VGA style)
static const uint8_t g_font8x8[96][8] = {
    {0x00,0x00,0x00,0x00,0x00,0x00,0x00,0x00}, // ' ' 32
    {0x18,0x3C,0x3C,0x18,0x18,0x00,0x18,0x00}, // '!'
    {0x6C,0x6C,0x24,0x00,0x00,0x00,0x00,0x00}, // '"'
    {0x6C,0xFE,0x6C,0x6C,0xFE,0x6C,0x00,0x00}, // '#'
    {0x18,0x7E,0xC0,0x7C,0x06,0xFC,0x18,0x00}, // '$'
    {0xC6,0xCC,0x18,0x30,0x66,0xC6,0x00,0x00}, // '%'
    {0x38,0x6C,0x38,0x76,0xDC,0xCC,0x76,0x00}, // '&'
    {0x18,0x18,0x30,0x00,0x00,0x00,0x00,0x00}, // '''
    {0x0C,0x18,0x30,0x30,0x30,0x18,0x0C,0x00}, // '('
    {0x30,0x18,0x0C,0x0C,0x0C,0x18,0x30,0x00}, // ')'
    {0x00,0x66,0x3C,0xFF,0x3C,0x66,0x00,0x00}, // '*'
    {0x00,0x18,0x18,0x7E,0x18,0x18,0x00,0x00}, // '+'
    {0x00,0x00,0x00,0x00,0x00,0x18,0x18,0x30}, // ','
    {0x00,0x00,0x00,0x7E,0x00,0x00,0x00,0x00}, // '-'
    {0x00,0x00,0x00,0x00,0x00,0x18,0x18,0x00}, // '.'
    {0x06,0x0C,0x18,0x30,0x60,0xC0,0x00,0x00}, // '/'
    {0x7C,0xC6,0xCE,0xD6,0xE6,0xC6,0x7C,0x00}, // '0'
    {0x18,0x38,0x18,0x18,0x18,0x18,0x7E,0x00}, // '1'
    {0x7C,0xC6,0x06,0x1C,0x30,0x60,0xFE,0x00}, // '2'
    {0x7C,0xC6,0x06,0x3C,0x06,0xC6,0x7C,0x00}, // '3'
    {0x0C,0x1C,0x3C,0x6C,0xFE,0x0C,0x0C,0x00}, // '4'
    {0xFE,0xC0,0xFC,0x06,0x06,0xC6,0x7C,0x00}, // '5'
    {0x3C,0x60,0xC0,0xFC,0xC6,0xC6,0x7C,0x00}, // '6'
    {0xFE,0xC6,0x0C,0x18,0x30,0x30,0x30,0x00}, // '7'
    {0x7C,0xC6,0xC6,0x7C,0xC6,0xC6,0x7C,0x00}, // '8'
    {0x7C,0xC6,0xC6,0x7E,0x06,0x0C,0x78,0x00}, // '9'
    {0x00,0x18,0x18,0x00,0x18,0x18,0x00,0x00}, // ':'
    {0x00,0x18,0x18,0x00,0x18,0x18,0x30,0x00}, // ';'
    {0x0C,0x18,0x30,0x60,0x30,0x18,0x0C,0x00}, // '<'
    {0x00,0x00,0x7E,0x00,0x7E,0x00,0x00,0x00}, // '='
    {0x30,0x18,0x0C,0x06,0x0C,0x18,0x30,0x00}, // '>'
    {0x7C,0xC6,0x0C,0x18,0x18,0x00,0x18,0x00}, // '?'
    {0x7C,0xC6,0xDE,0xDE,0xDC,0xC0,0x7C,0x00}, // '@'
    {0x38,0x6C,0xC6,0xFE,0xC6,0xC6,0xC6,0x00}, // 'A'
    {0xFC,0x66,0x66,0x7C,0x66,0x66,0xFC,0x00}, // 'B'
    {0x3C,0x66,0xC0,0xC0,0xC0,0x66,0x3C,0x00}, // 'C'
    {0xF8,0x6C,0x66,0x66,0x66,0x6C,0xF8,0x00}, // 'D'
    {0xFE,0x60,0x60,0x7C,0x60,0x60,0xFE,0x00}, // 'E'
    {0xFE,0x60,0x60,0x7C,0x60,0x60,0x60,0x00}, // 'F'
    {0x3C,0x66,0xC0,0xCE,0xC6,0x66,0x3E,0x00}, // 'G'
    {0xC6,0xC6,0xC6,0xFE,0xC6,0xC6,0xC6,0x00}, // 'H'
    {0x7E,0x18,0x18,0x18,0x18,0x18,0x7E,0x00}, // 'I'
    {0x1E,0x06,0x06,0x06,0xC6,0xC6,0x7C,0x00}, // 'J'
    {0xC6,0xCC,0xD8,0xF0,0xD8,0xCC,0xC6,0x00}, // 'K'
    {0x60,0x60,0x60,0x60,0x60,0x60,0xFE,0x00}, // 'L'
    {0xC6,0xEE,0xFE,0xD6,0xC6,0xC6,0xC6,0x00}, // 'M'
    {0xC6,0xE6,0xF6,0xDE,0xCE,0xC6,0xC6,0x00}, // 'N'
    {0x7C,0xC6,0xC6,0xC6,0xC6,0xC6,0x7C,0x00}, // 'O'
    {0xFC,0x66,0x66,0x7C,0x60,0x60,0x60,0x00}, // 'P'
    {0x7C,0xC6,0xC6,0xC6,0xD6,0xDE,0x7C,0x06}, // 'Q'
    {0xFC,0x66,0x66,0x7C,0x6C,0x66,0x66,0x00}, // 'R'
    {0x7C,0xC6,0x60,0x38,0x0C,0xC6,0x7C,0x00}, // 'S'
    {0xFE,0x18,0x18,0x18,0x18,0x18,0x18,0x00}, // 'T'
    {0xC6,0xC6,0xC6,0xC6,0xC6,0xC6,0x7C,0x00}, // 'U'
    {0xC6,0xC6,0xC6,0xC6,0x6C,0x38,0x10,0x00}, // 'V'
    {0xC6,0xC6,0xC6,0xD6,0xFE,0xEE,0xC6,0x00}, // 'W'
    {0xC6,0x6C,0x38,0x38,0x6C,0xC6,0xC6,0x00}, // 'X'
    {0x66,0x66,0x66,0x3C,0x18,0x18,0x18,0x00}, // 'Y'
    {0xFE,0x06,0x0C,0x18,0x30,0x60,0xFE,0x00}, // 'Z'
    {0x3C,0x30,0x30,0x30,0x30,0x30,0x3C,0x00}, // '['
    {0xC0,0x60,0x30,0x18,0x0C,0x06,0x00,0x00}, // '\'
    {0x3C,0x0C,0x0C,0x0C,0x0C,0x0C,0x3C,0x00}, // ']'
    {0x10,0x38,0x6C,0xC6,0x00,0x00,0x00,0x00}, // '^'
    {0x00,0x00,0x00,0x00,0x00,0x00,0x00,0xFF}, // '_'
    {0x30,0x18,0x0C,0x00,0x00,0x00,0x00,0x00}, // '`'
    {0x00,0x00,0x78,0x0C,0x7C,0xCC,0x76,0x00}, // 'a'
    {0x60,0x60,0x7C,0x66,0x66,0x66,0x7C,0x00}, // 'b'
    {0x00,0x00,0x7C,0xC6,0xC0,0xC6,0x7C,0x00}, // 'c'
    {0x0C,0x0C,0x7C,0xCC,0xCC,0xCC,0x76,0x00}, // 'd'
    {0x00,0x00,0x7C,0xC6,0xFE,0xC0,0x7C,0x00}, // 'e'
    {0x1C,0x30,0x7C,0x30,0x30,0x30,0x30,0x00}, // 'f'
    {0x00,0x00,0x76,0xCC,0xCC,0x7C,0x0C,0x78}, // 'g'
    {0x60,0x60,0x7C,0x66,0x66,0x66,0x66,0x00}, // 'h'
    {0x18,0x00,0x38,0x18,0x18,0x18,0x3C,0x00}, // 'i'
    {0x0C,0x00,0x1C,0x0C,0x0C,0xCC,0xCC,0x78}, // 'j'
    {0x60,0x60,0x66,0x6C,0x78,0x6C,0x66,0x00}, // 'k'
    {0x38,0x18,0x18,0x18,0x18,0x18,0x3C,0x00}, // 'l'
    {0x00,0x00,0xEC,0xFE,0xD6,0xD6,0xC6,0x00}, // 'm'
    {0x00,0x00,0x7C,0x66,0x66,0x66,0x66,0x00}, // 'n'
    {0x00,0x00,0x7C,0xC6,0xC6,0xC6,0x7C,0x00}, // 'o'
    {0x00,0x00,0x7C,0x66,0x66,0x7C,0x60,0x60}, // 'p'
    {0x00,0x00,0x76,0xCC,0xCC,0x7C,0x0C,0x0C}, // 'q'
    {0x00,0x00,0x7C,0x66,0x60,0x60,0x60,0x00}, // 'r'
    {0x00,0x00,0x7C,0xC0,0x7C,0x06,0xFC,0x00}, // 's'
    {0x30,0x30,0x7C,0x30,0x30,0x34,0x18,0x00}, // 't'
    {0x00,0x00,0xCC,0xCC,0xCC,0xCC,0x76,0x00}, // 'u'
    {0x00,0x00,0xC6,0xC6,0x6C,0x38,0x10,0x00}, // 'v'
    {0x00,0x00,0xC6,0xD6,0xFE,0xEE,0x44,0x00}, // 'w'
    {0x00,0x00,0xC6,0x6C,0x38,0x6C,0xC6,0x00}, // 'x'
    {0x00,0x00,0xC6,0xC6,0xC6,0x7E,0x06,0x7C}, // 'y'
    {0x00,0x00,0xFE,0x0C,0x38,0x60,0xFE,0x00}, // 'z'
    {0x0E,0x18,0x18,0x70,0x18,0x18,0x0E,0x00}, // '{'
    {0x18,0x18,0x18,0x00,0x18,0x18,0x18,0x00}, // '|'
    {0x70,0x18,0x18,0x0E,0x18,0x18,0x70,0x00}, // '}'
    {0x76,0xDC,0x00,0x00,0x00,0x00,0x00,0x00}, // '~' 126
    {0x70,0x88,0x10,0x20,0xF8,0x00,0x00,0x00}  // '²' (glyph 95)
};

struct HudVert {
    float x, y;
    float u, v;
    float r, g, b, a;
};

static const char* g_hudHlsl = R"(
struct VSIn {
    float2 pos : POSITION;
    float2 uv  : TEXCOORD0;
    float4 col : COLOR0;
};
struct VSOut {
    float4 pos : SV_Position;
    float2 uv  : TEXCOORD0;
    float4 col : COLOR0;
};
VSOut VSHud(VSIn i) {
    VSOut o;
    o.pos = float4(i.pos, 0.0, 1.0);
    o.uv  = i.uv;
    o.col = i.col;
    return o;
}
Texture2D<float4> g_fontTex : register(t0);
SamplerState g_samp : register(s0);
float4 PSHud(VSOut i) : SV_Target {
    if (i.uv.x < 0.0) return i.col;
    float a = g_fontTex.Sample(g_samp, i.uv).r;
    return float4(i.col.rgb, i.col.a * a);
}
)";

static constexpr uint32_t HUD_MAX_VERTS = 16384;
static constexpr int FONT_COLS = 96;
static constexpr int FONT_TEX_W = FONT_COLS * 8;
static constexpr int FONT_TEX_H = 8;

static ID3D11VertexShader*      g_vsHud = nullptr;
static ID3D11PixelShader*       g_psHud = nullptr;
static ID3D11InputLayout*       g_ilHud = nullptr;
static ID3D11Buffer*            g_vbHud = nullptr;
static ID3D11Texture2D*         g_fontTex = nullptr;
static ID3D11ShaderResourceView* g_fontSRV = nullptr;
static ID3D11SamplerState*      g_hudSamp = nullptr;
static ID3D11BlendState*        g_hudBlend = nullptr;
static ID3D11RasterizerState*   g_hudRS = nullptr;
static ID3D11DepthStencilState* g_hudDSS = nullptr;
static std::vector<HudVert>     g_hudVerts;

static void SafeRel(IUnknown* p) { if (p) p->Release(); }

bool HudInit(ID3D11Device* dev) {
    HudShutdown();
    if (!dev) return false;

    ID3DBlob *bVS = nullptr, *bPS = nullptr, *err = nullptr;
    if (FAILED(D3DCompile(g_hudHlsl, strlen(g_hudHlsl), "hud.hlsl", nullptr, nullptr, "VSHud", "vs_4_0", 0, 0, &bVS, &err))) {
        SafeRel(err);
        return false;
    }
    SafeRel(err);
    if (FAILED(D3DCompile(g_hudHlsl, strlen(g_hudHlsl), "hud.hlsl", nullptr, nullptr, "PSHud", "ps_4_0", 0, 0, &bPS, &err))) {
        SafeRel(bVS); SafeRel(err);
        return false;
    }
    SafeRel(err);

    dev->CreateVertexShader(bVS->GetBufferPointer(), bVS->GetBufferSize(), nullptr, &g_vsHud);
    dev->CreatePixelShader(bPS->GetBufferPointer(), bPS->GetBufferSize(), nullptr, &g_psHud);

    D3D11_INPUT_ELEMENT_DESC ied[] = {
        { "POSITION", 0, DXGI_FORMAT_R32G32_FLOAT,       0, 0,  D3D11_INPUT_PER_VERTEX_DATA, 0 },
        { "TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT,       0, 8,  D3D11_INPUT_PER_VERTEX_DATA, 0 },
        { "COLOR",    0, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, 16, D3D11_INPUT_PER_VERTEX_DATA, 0 },
    };
    dev->CreateInputLayout(ied, 3, bVS->GetBufferPointer(), bVS->GetBufferSize(), &g_ilHud);
    SafeRel(bVS);
    SafeRel(bPS);

    // Upload 8x8 glyph atlas as R8_UNORM (760 x 8)
    std::vector<uint8_t> pixels(FONT_TEX_W * FONT_TEX_H, 0);
    for (int g = 0; g < FONT_COLS; ++g) {
        for (int row = 0; row < 8; ++row) {
            uint8_t bits = g_font8x8[g][row];
            for (int col = 0; col < 8; ++col) {
                if (bits & (0x80u >> col)) {
                    pixels[row * FONT_TEX_W + g * 8 + col] = 255;
                }
            }
        }
    }

    D3D11_TEXTURE2D_DESC td = {};
    td.Width = FONT_TEX_W;
    td.Height = FONT_TEX_H;
    td.MipLevels = 1;
    td.ArraySize = 1;
    td.Format = DXGI_FORMAT_R8_UNORM;
    td.SampleDesc.Count = 1;
    td.Usage = D3D11_USAGE_IMMUTABLE;
    td.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    D3D11_SUBRESOURCE_DATA init = {};
    init.pSysMem = pixels.data();
    init.SysMemPitch = FONT_TEX_W;
    if (SUCCEEDED(dev->CreateTexture2D(&td, &init, &g_fontTex))) {
        dev->CreateShaderResourceView(g_fontTex, nullptr, &g_fontSRV);
    }

    D3D11_BUFFER_DESC vbd = {};
    vbd.ByteWidth = HUD_MAX_VERTS * sizeof(HudVert);
    vbd.Usage = D3D11_USAGE_DYNAMIC;
    vbd.BindFlags = D3D11_BIND_VERTEX_BUFFER;
    vbd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
    dev->CreateBuffer(&vbd, nullptr, &g_vbHud);

    D3D11_SAMPLER_DESC sd = {};
    sd.Filter = D3D11_FILTER_MIN_MAG_MIP_POINT;
    sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    dev->CreateSamplerState(&sd, &g_hudSamp);

    D3D11_BLEND_DESC bsd = {};
    bsd.RenderTarget[0].BlendEnable = TRUE;
    bsd.RenderTarget[0].SrcBlend = D3D11_BLEND_SRC_ALPHA;
    bsd.RenderTarget[0].DestBlend = D3D11_BLEND_INV_SRC_ALPHA;
    bsd.RenderTarget[0].BlendOp = D3D11_BLEND_OP_ADD;
    bsd.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_ONE;
    bsd.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_INV_SRC_ALPHA;
    bsd.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD;
    bsd.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
    dev->CreateBlendState(&bsd, &g_hudBlend);

    D3D11_RASTERIZER_DESC rsd = {};
    rsd.FillMode = D3D11_FILL_SOLID;
    rsd.CullMode = D3D11_CULL_NONE;
    dev->CreateRasterizerState(&rsd, &g_hudRS);

    D3D11_DEPTH_STENCIL_DESC dsd = {};
    dsd.DepthEnable = FALSE;
    dev->CreateDepthStencilState(&dsd, &g_hudDSS);

    return (g_vsHud && g_psHud && g_ilHud && g_vbHud && g_fontSRV);
}

void HudShutdown() {
    SafeRel(g_hudDSS); g_hudDSS = nullptr;
    SafeRel(g_hudRS); g_hudRS = nullptr;
    SafeRel(g_hudBlend); g_hudBlend = nullptr;
    SafeRel(g_hudSamp); g_hudSamp = nullptr;
    SafeRel(g_fontSRV); g_fontSRV = nullptr;
    SafeRel(g_fontTex); g_fontTex = nullptr;
    SafeRel(g_vbHud); g_vbHud = nullptr;
    SafeRel(g_ilHud); g_ilHud = nullptr;
    SafeRel(g_psHud); g_psHud = nullptr;
    SafeRel(g_vsHud); g_vsHud = nullptr;
}

static void PushQuad(float x0, float y0, float x1, float y1,
                     float u0, float v0, float u1, float v1,
                     float r, float g, float b, float a,
                     int sw, int sh) {
    if (g_hudVerts.size() + 6 > HUD_MAX_VERTS) return;
    float nx0 = (x0 / (float)sw) * 2.0f - 1.0f;
    float ny0 = 1.0f - (y0 / (float)sh) * 2.0f;
    float nx1 = (x1 / (float)sw) * 2.0f - 1.0f;
    float ny1 = 1.0f - (y1 / (float)sh) * 2.0f;

    HudVert tl = { nx0, ny0, u0, v0, r, g, b, a };
    HudVert tr = { nx1, ny0, u1, v0, r, g, b, a };
    HudVert bl = { nx0, ny1, u0, v1, r, g, b, a };
    HudVert br = { nx1, ny1, u1, v1, r, g, b, a };

    g_hudVerts.push_back(tl); g_hudVerts.push_back(tr); g_hudVerts.push_back(br);
    g_hudVerts.push_back(tl); g_hudVerts.push_back(br); g_hudVerts.push_back(bl);
}

static void PushRect(float x, float y, float w, float h, float r, float g, float b, float a, int sw, int sh) {
    PushQuad(x, y, x + w, y + h, -1.0f, -1.0f, -1.0f, -1.0f, r, g, b, a, sw, sh);
}

static int MapLatin1ToGlyph(unsigned char code) {
    if (code >= 32 && code <= 126) return (int)(code - 32);
    if (code == 0xB2) return 95; // '²'
    switch (code) {
        case 0xC0: case 0xC1: case 0xC2: case 0xC3: case 0xC4: case 0xC5: return 'A' - 32;
        case 0xC7: return 'C' - 32;
        case 0xC8: case 0xC9: case 0xCA: case 0xCB: return 'E' - 32;
        case 0xCC: case 0xCD: case 0xCE: case 0xCF: return 'I' - 32;
        case 0xD2: case 0xD3: case 0xD4: case 0xD5: case 0xD6: return 'O' - 32;
        case 0xD9: case 0xDA: case 0xDB: case 0xDC: return 'U' - 32;
        case 0xE0: case 0xE1: case 0xE2: case 0xE3: case 0xE4: case 0xE5: return 'a' - 32;
        case 0xE7: return 'c' - 32;
        case 0xE8: case 0xE9: case 0xEA: case 0xEB: return 'e' - 32;
        case 0xEC: case 0xED: case 0xEE: case 0xEF: return 'i' - 32;
        case 0xF2: case 0xF3: case 0xF4: case 0xF5: case 0xF6: return 'o' - 32;
        case 0xF9: case 0xFA: case 0xFB: case 0xFC: return 'u' - 32;
        default: return -1;
    }
}

static int CountDisplayChars(const char* text) {
    if (!text) return 0;
    int n = 0;
    for (const unsigned char* p = (const unsigned char*)text; *p; ++p) {
        if ((p[0] == 0xC2 || p[0] == 0xC3) && (p[1] & 0xC0) == 0x80) {
            ++p;
        }
        ++n;
    }
    return n;
}

static void PushText(float x, float y, float scale, const char* text, float r, float g, float b, float a, int sw, int sh) {
    if (!text) return;
    float cx = x;
    float gw = 8.0f * scale;
    float gh = 8.0f * scale;
    for (const unsigned char* p = (const unsigned char*)text; *p; ++p) {
        unsigned char ch = *p;
        // Decode 2-byte UTF-8 Latin-1 supplement (U+0080..U+00FF, e.g. '²' = C2 B2, 'é' = C3 A9)
        if ((ch == 0xC2 || ch == 0xC3) && (p[1] & 0xC0) == 0x80) {
            ch = (unsigned char)(((ch & 0x03u) << 6) | (p[1] & 0x3Fu));
            ++p;
        }
        int idx = MapLatin1ToGlyph(ch);
        if (idx >= 0 && idx < FONT_COLS) {
            float u0 = (float)(idx * 8) / (float)FONT_TEX_W;
            float u1 = (float)((idx + 1) * 8) / (float)FONT_TEX_W;
            PushQuad(cx, y, cx + gw, y + gh, u0, 0.0f, u1, 1.0f, r, g, b, a, sw, sh);
        }
        cx += gw;
    }
}

void HudRender(ID3D11DeviceContext* ctx, int sw, int sh) {
    if (!ctx || !g_vsHud || !g_psHud || !g_fontSRV || sw <= 0 || sh <= 0) return;

    MPHudSnapshot snap;
    MP_GetHudSnapshot(snap);
    if (!snap.visible) return;

    g_hudVerts.clear();

    const bool fr = g_isFrenchExe;
    const float scale = (sh >= 900) ? 2.0f : 1.5f;
    const float padX = 14.0f;
    const float padY = 10.0f;
    const float lineH = 8.0f * scale + 6.0f;

    char line1[128] = "";
    char line2[128] = "";
    const char* line3 = fr
        ? "F5:Heberger  F6:Rejoindre  F8:TP 2eme joueur  F9:HUD  ²:Souris"
        : "F5:Host  F6:Join  F8:TP to Peer  F9:HUD  `:MouseLook";

    float statusR = 0.35f, statusG = 0.90f, statusB = 1.0f;

    if (snap.mode == MPMode::Host) {
        if (snap.connected) {
            _snprintf_s(line1, sizeof(line1), _TRUNCATE,
                        fr ? "CO-OP HOTE (%s) | CONNECTE: %s (%dms)"
                           : "CO-OP HOST (%s) | CONNECTED: %s (%dms)",
                        snap.peerIP[0] ? snap.peerIP : "UDP", snap.peerName, snap.pingMs);
            statusR = 0.25f; statusG = 1.0f; statusB = 0.45f;
        } else {
            _snprintf_s(line1, sizeof(line1), _TRUNCATE,
                        fr ? "CO-OP HOTE (:%d) | En attente du 2eme joueur..."
                           : "CO-OP HOST (:%d) | Waiting for 2nd player...",
                        snap.port);
            statusR = 0.35f; statusG = 0.90f; statusB = 1.0f;
        }
    } else if (snap.mode == MPMode::Client) {
        if (snap.connected) {
            _snprintf_s(line1, sizeof(line1), _TRUNCATE,
                        fr ? "CO-OP CLIENT (%s) | CONNECTE: %s (%dms)"
                           : "CO-OP CLIENT (%s) | CONNECTED: %s (%dms)",
                        snap.peerIP, snap.peerName, snap.pingMs);
            statusR = 0.25f; statusG = 1.0f; statusB = 0.45f;
        } else {
            _snprintf_s(line1, sizeof(line1), _TRUNCATE,
                        fr ? "CO-OP CLIENT | Recherche de l'hote..."
                           : "CO-OP CLIENT | Searching for host...");
            statusR = 1.0f; statusG = 0.85f; statusB = 0.25f;
        }
    } else {
        _snprintf_s(line1, sizeof(line1), _TRUNCATE, "DROIDWORKS HD");
    }

    if (snap.toastMsg[0]) {
        strncpy_s(line2, snap.toastMsg, _TRUNCATE);
    } else if (snap.connected) {
        if (snap.localInMission && snap.remoteInMission) {
            if (snap.sameLevel) {
                _snprintf_s(line2, sizeof(line2), _TRUNCATE,
                            fr ? "Mission synchronisee (%s) - Droide visible!"
                               : "Mission synced (%s) - Co-op droid active!",
                            snap.localLevel);
            } else {
                _snprintf_s(line2, sizeof(line2), _TRUNCATE,
                            fr ? "Mission differente! Vous:%s / %s:%s"
                               : "Different mission! You:%s / %s:%s",
                            snap.localLevel, snap.peerName, snap.remoteLevel);
            }
        } else if (snap.localInMission) {
            _snprintf_s(line2, sizeof(line2), _TRUNCATE,
                        fr ? "En mission (%s) - En attente de %s..."
                           : "In mission (%s) - Waiting for %s...",
                        snap.localLevel, snap.peerName);
        } else if (snap.remoteInMission) {
            _snprintf_s(line2, sizeof(line2), _TRUNCATE,
                        fr ? "%s est en mission (%s) - Lancez la meme!"
                           : "%s is in mission (%s) - Launch the same one!",
                        snap.peerName, snap.remoteLevel);
        } else {
            _snprintf_s(line2, sizeof(line2), _TRUNCATE,
                        fr ? "Dans l'atelier / menus - Lancez la meme mission ensemble!"
                           : "In workshop / menus - Launch the same mission together!");
        }
    }

    int maxChars = CountDisplayChars(line1);
    int c2 = CountDisplayChars(line2);
    int c3 = CountDisplayChars(line3);
    if (c2 > maxChars) maxChars = c2;
    if (snap.mode != MPMode::Off && c3 > maxChars) maxChars = c3;

    int numLines = 1 + (line2[0] ? 1 : 0) + (snap.mode != MPMode::Off ? 1 : 0);
    float boxX = 16.0f;
    float boxY = 14.0f;
    float boxW = maxChars * (8.0f * scale) + padX * 2.0f;
    float boxH = numLines * lineH + padY * 2.0f - 4.0f;

    // Star Wars holo dark panel + cyan border
    PushRect(boxX - 2.0f, boxY - 2.0f, boxW + 4.0f, boxH + 4.0f, statusR * 0.6f, statusG * 0.6f, statusB * 0.6f, 0.85f, sw, sh);
    PushRect(boxX, boxY, boxW, boxH, 0.03f, 0.06f, 0.12f, 0.84f, sw, sh);

    float ty = boxY + padY;
    PushText(boxX + padX, ty, scale, line1, statusR, statusG, statusB, 1.0f, sw, sh);
    ty += lineH;
    if (line2[0]) {
        PushText(boxX + padX, ty, scale, line2, 0.95f, 0.96f, 1.0f, 1.0f, sw, sh);
        ty += lineH;
    }
    if (snap.mode != MPMode::Off) {
        PushText(boxX + padX, ty, scale, line3, 0.65f, 0.78f, 0.90f, 0.92f, sw, sh);
    }

    if (g_hudVerts.empty()) return;

    D3D11_MAPPED_SUBRESOURCE m = {};
    if (FAILED(ctx->Map(g_vbHud, 0, D3D11_MAP_WRITE_DISCARD, 0, &m))) return;
    memcpy(m.pData, g_hudVerts.data(), g_hudVerts.size() * sizeof(HudVert));
    ctx->Unmap(g_vbHud, 0);

    D3D11_VIEWPORT vp = { 0.0f, 0.0f, (float)sw, (float)sh, 0.0f, 1.0f };
    ctx->RSSetViewports(1, &vp);
    ctx->RSSetState(g_hudRS);
    ctx->OMSetDepthStencilState(g_hudDSS, 0);
    ctx->OMSetBlendState(g_hudBlend, nullptr, 0xFFFFFFFF);
    UINT stride = sizeof(HudVert), offset = 0;
    ctx->IASetVertexBuffers(0, 1, &g_vbHud, &stride, &offset);
    ctx->IASetInputLayout(g_ilHud);
    ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    ctx->VSSetShader(g_vsHud, nullptr, 0);
    ctx->PSSetShader(g_psHud, nullptr, 0);
    ctx->PSSetShaderResources(0, 1, &g_fontSRV);
    ctx->PSSetSamplers(0, 1, &g_hudSamp);
    ctx->Draw((UINT)g_hudVerts.size(), 0);

    ID3D11ShaderResourceView* nullSrv = nullptr;
    ctx->PSSetShaderResources(0, 1, &nullSrv);
}

} // namespace DWHD
