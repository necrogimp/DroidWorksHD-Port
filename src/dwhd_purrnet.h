#pragma once
#include <stdint.h>

namespace DWHD {

// =========================================================================
// Native WinHTTP WebSocket Client for PurrNet Relay (https://purrnet.dev)
// Zero external dependencies — works over HTTPS/WSS with no port forwarding.
// =========================================================================

bool PurrNet_StartHost(const char* masterServerUrl, const char* region, const char* roomName);
bool PurrNet_StartClient(const char* masterServerUrl, const char* roomName);
void PurrNet_Stop();

bool PurrNet_IsRunning();
bool PurrNet_IsAuthenticated();
bool PurrNet_HasPeer();

// Thread-safe non-blocking send/receive of raw DWMP packets
bool PurrNet_Send(const void* data, int len);
int  PurrNet_PopPacket(void* outBuf, int maxLen);

// Short human-readable status (for HUD/toast)
void PurrNet_GetStatus(char* outBuf, int outSize);
bool PurrNet_PopStatusEvent(char* outBuf, int outSize);

} // namespace DWHD
