#pragma once
#include <stdint.h>

namespace DWHD {

// Prompts the user (unless overridden by DWHD_STEAM_CHOICE env var or INI)
// whether to enable Steam Spacewar (AppID 480) for Co-op multiplayer.
// If declined, steam_api.dll is NEVER loaded and Steam is NEVER touched.
void Steam_PromptAndInitIfRequested();

bool Steam_IsActive();
void Steam_Shutdown();
void Steam_RunCallbacks();

// P2P packet transport over ISteamNetworking (channel 0)
bool Steam_SendP2P(uint64_t remoteSteamId, const void* data, int len, bool reliable = false);
int  Steam_ReadP2P(void* outBuf, int maxLen, uint64_t& outRemoteSteamId);

// Sends a discovery packet to all online Steam friends currently in Spacewar (AppID 480)
int  Steam_SendToSpacewarFriends(const void* data, int len);

// Returns local Steam persona name (or nullptr if inactive)
const char* Steam_GetPersonaName();

// Publishes/clears Steam Rich Presence "connect" key so "Invite to Game" / "Join Game"
// buttons appear in the Steam Friends list when hosting!
void Steam_SetHostingRichPresence(bool hosting);

// Returns a host SteamID64 if the user clicked "Join Game" or accepted a Steam Friend invite
// (consumes the pending join request so it fires once).
uint64_t Steam_ConsumePendingJoinHost();

} // namespace DWHD
