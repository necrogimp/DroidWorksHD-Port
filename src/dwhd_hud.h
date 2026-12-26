#pragma once
#include "dwhd_common.h"
#include <d3d11.h>

namespace DWHD {

// Lightweight D3D11 overlay renderer for Co-op Multiplayer status bar (no external fonts needed)
bool HudInit(ID3D11Device* dev);
void HudShutdown();
void HudRender(ID3D11DeviceContext* ctx, int screenW, int screenH);

} // namespace DWHD
