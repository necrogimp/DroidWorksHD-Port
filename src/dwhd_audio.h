#pragma once
#include "dwhd_common.h"
#include <mmsystem.h>

namespace DWHD {

void AudioInit();
void AudioShutdown();

MCIERROR WINAPI Hook_mciSendCommandA(MCIDEVICEID IDDevice, UINT uMsg, DWORD_PTR fdwCommand, DWORD_PTR dwParam);
UINT     WINAPI Hook_auxGetNumDevs();
MMRESULT WINAPI Hook_auxGetDevCapsA(UINT_PTR uDeviceID, LPAUXCAPSA pac, UINT cbac);
MMRESULT WINAPI Hook_auxGetVolume(UINT uDeviceID, LPDWORD pdwVolume);
MMRESULT WINAPI Hook_auxSetVolume(UINT uDeviceID, DWORD dwVolume);

} // namespace DWHD
