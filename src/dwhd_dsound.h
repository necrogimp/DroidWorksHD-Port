#pragma once
#include "dwhd_common.h"
#include <mmsystem.h>
#include <dsound.h>

namespace DWHD {

// Zero-freeze 44.1 kHz stereo software DirectSound implementation.
// Eliminates all Windows 10/11 DSOUND.dll -> AUDIOSES.DLL -> RPCRT4.dll 2-4s freezes and deadlocks!
HRESULT WINAPI Hook_DirectSoundCreate(LPCGUID lpGuid, LPDIRECTSOUND* ppDS, LPUNKNOWN pUnkOuter);
void DSound_Shutdown();

} // namespace DWHD
