#pragma once
#include "dwhd_common.h"

namespace DWHD {

// Freeze / Hang Diagnostic Watchdog
// Monitors main-thread heartbeats; if frozen > 2s, captures main thread EIP, registers & stack backtrace to DroidWorksHD.log.
void Watchdog_Start();
void Watchdog_Stop();
void Watchdog_Beat(const char* phase);
void Watchdog_CountFlip();
void Watchdog_CountPrimaryBlt();
void Watchdog_CountTick();
void Watchdog_Count3DPass();

} // namespace DWHD
