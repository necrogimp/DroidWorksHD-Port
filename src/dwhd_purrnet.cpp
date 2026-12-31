#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <winhttp.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <vector>
#include <deque>
#include <string>
#include "dwhd_purrnet.h"
#include "dwhd_common.h"
#include "dwhd_addrs.h"

#pragma comment(lib, "winhttp.lib")

namespace DWHD {

// PurrLay wire protocol constants (matching PurrNet/PurrRelay)
enum PurrHostPkt : uint8_t {
    PURR_HOST_KEEPALIVE = 0,
    PURR_HOST_SEND_ONE  = 1,
    PURR_HOST_KICK      = 2
};

enum PurrServerPkt : uint8_t {
    PURR_SRV_CLIENT_CONNECTED    = 0,
    PURR_SRV_CLIENT_DISCONNECTED = 1,
    PURR_SRV_CLIENT_DATA         = 2,
    PURR_SRV_AUTHENTICATED       = 3,
    PURR_SRV_AUTH_FAILED         = 4
};

static CRITICAL_SECTION g_purrCs;
static CRITICAL_SECTION g_purrSendCs;
static bool             g_purrCsInit = false;

static HANDLE           g_purrThread = nullptr;
static volatile LONG    g_purrStopReq = 0;
static volatile LONG    g_purrRunning = 0;
static volatile LONG    g_purrAuth = 0;
static volatile LONG    g_purrIsHost = 0;
static volatile LONG    g_purrClientConnId = 0;

static HINTERNET        g_hWsSession = nullptr;
static HINTERNET        g_hWsConnect = nullptr;
static HINTERNET        g_hWsSocket  = nullptr;

static char             g_purrMasterUrl[256] = "https://purrtransport.purrservers.com";
static char             g_purrRegion[64]     = "france";
static char             g_purrRoom[64]       = "DroidWorks-Coop";
static char             g_purrStatus[128]    = "";
static bool             g_purrStatusDirty    = false;

static std::deque<std::vector<uint8_t>> g_rxQueue;

static void EnsureCs() {
    if (!g_purrCsInit) {
        InitializeCriticalSection(&g_purrCs);
        InitializeCriticalSection(&g_purrSendCs);
        g_purrCsInit = true;
    }
}

static void SetStatus(const char* fmt, ...) {
    EnsureCs();
    EnterCriticalSection(&g_purrCs);
    va_list ap;
    va_start(ap, fmt);
    _vsnprintf_s(g_purrStatus, sizeof(g_purrStatus), _TRUNCATE, fmt, ap);
    va_end(ap);
    g_purrStatusDirty = true;
    LeaveCriticalSection(&g_purrCs);
    DWHD_Log("PurrNet: %s", g_purrStatus);
}

// =========================================================================
// Minimal JSON helpers (zero external dependencies)
// =========================================================================
static bool JsonGetString(const char* json, const char* key, char* out, size_t outSz) {
    if (!json || !key || !out || outSz == 0) return false;
    out[0] = 0;
    char needle[96];
    _snprintf_s(needle, sizeof(needle), _TRUNCATE, "\"%s\"", key);
    const char* p = strstr(json, needle);
    if (!p) return false;
    p += strlen(needle);
    while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') ++p;
    if (*p != ':') return false;
    ++p;
    while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') ++p;
    if (*p != '"') return false;
    ++p;
    size_t i = 0;
    while (*p && *p != '"' && i + 1 < outSz) {
        if (*p == '\\' && p[1]) ++p;
        out[i++] = *p++;
    }
    out[i] = 0;
    return i > 0;
}

static bool JsonGetInt(const char* json, const char* key, int& outVal) {
    if (!json || !key) return false;
    char needle[96];
    _snprintf_s(needle, sizeof(needle), _TRUNCATE, "\"%s\"", key);
    const char* p = strstr(json, needle);
    if (!p) return false;
    p += strlen(needle);
    while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') ++p;
    if (*p != ':') return false;
    ++p;
    while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') ++p;
    if ((*p < '0' || *p > '9') && *p != '-') return false;
    outVal = atoi(p);
    return true;
}

static bool JsonGetBool(const char* json, const char* key, bool& outVal) {
    if (!json || !key) return false;
    char needle[96];
    _snprintf_s(needle, sizeof(needle), _TRUNCATE, "\"%s\"", key);
    const char* p = strstr(json, needle);
    if (!p) return false;
    p += strlen(needle);
    while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') ++p;
    if (*p != ':') return false;
    ++p;
    while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') ++p;
    if (strncmp(p, "true", 4) == 0) { outVal = true; return true; }
    if (strncmp(p, "false", 5) == 0) { outVal = false; return true; }
    return false;
}

// =========================================================================
// WinHTTP GET helper (supports custom headers & HTTPS)
// =========================================================================
struct ParsedUrl {
    bool    https;
    wchar_t host[128];
    INTERNET_PORT port;
    wchar_t pathPrefix[128];
};

static bool ParseBaseUrl(const char* url, ParsedUrl& out) {
    ZeroMemory(&out, sizeof(out));
    out.https = true;
    out.port = INTERNET_DEFAULT_HTTPS_PORT;

    const char* p = url;
    if (_strnicmp(p, "https://", 8) == 0) {
        out.https = true;
        out.port = INTERNET_DEFAULT_HTTPS_PORT;
        p += 8;
    } else if (_strnicmp(p, "http://", 7) == 0) {
        out.https = false;
        out.port = INTERNET_DEFAULT_HTTP_PORT;
        p += 7;
    }

    char hostBuf[128] = {};
    int hi = 0;
    while (*p && *p != ':' && *p != '/' && hi < 127) {
        hostBuf[hi++] = *p++;
    }
    hostBuf[hi] = 0;
    if (!hostBuf[0]) return false;

    if (*p == ':') {
        ++p;
        int port = atoi(p);
        if (port > 0 && port <= 65535) out.port = (INTERNET_PORT)port;
        while (*p && *p != '/') ++p;
    }

    char pathBuf[128] = {};
    if (*p == '/') {
        strncpy_s(pathBuf, p, _TRUNCATE);
        size_t l = strlen(pathBuf);
        while (l > 0 && pathBuf[l - 1] == '/') pathBuf[--l] = 0;
    }

    MultiByteToWideChar(CP_UTF8, 0, hostBuf, -1, out.host, _countof(out.host));
    MultiByteToWideChar(CP_UTF8, 0, pathBuf, -1, out.pathPrefix, _countof(out.pathPrefix));
    return true;
}

static bool HttpGetJson(const ParsedUrl& base, const wchar_t* endpoint,
                        const wchar_t* extraHeaders, std::string& outBody, DWORD& outStatus) {
    outBody.clear();
    outStatus = 0;

    HINTERNET hSess = WinHttpOpen(L"DroidWorksHD-PurrNet/1.0",
                                  WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
                                  WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!hSess) return false;
    WinHttpSetTimeouts(hSess, 5000, 5000, 5000, 5000);

    HINTERNET hConn = WinHttpConnect(hSess, base.host, base.port, 0);
    if (!hConn) { WinHttpCloseHandle(hSess); return false; }

    wchar_t fullPath[256];
    _snwprintf_s(fullPath, _countof(fullPath), _TRUNCATE, L"%s%s", base.pathPrefix, endpoint);

    HINTERNET hReq = WinHttpOpenRequest(hConn, L"GET", fullPath, nullptr,
                                        WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
                                        base.https ? WINHTTP_FLAG_SECURE : 0);
    if (!hReq) { WinHttpCloseHandle(hConn); WinHttpCloseHandle(hSess); return false; }

    BOOL ok = WinHttpSendRequest(hReq, extraHeaders ? extraHeaders : WINHTTP_NO_ADDITIONAL_HEADERS,
                                 extraHeaders ? (DWORD)-1 : 0,
                                 WINHTTP_NO_REQUEST_DATA, 0, 0, 0);
    if (ok && WinHttpReceiveResponse(hReq, nullptr)) {
        DWORD sz = sizeof(outStatus);
        WinHttpQueryHeaders(hReq, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                            WINHTTP_HEADER_NAME_BY_INDEX, &outStatus, &sz, WINHTTP_NO_HEADER_INDEX);
        DWORD avail = 0;
        while (WinHttpQueryDataAvailable(hReq, &avail) && avail > 0 && outBody.size() < 262144) {
            char chunk[4096];
            DWORD toRead = avail < sizeof(chunk) ? avail : (DWORD)sizeof(chunk);
            DWORD read = 0;
            if (!WinHttpReadData(hReq, chunk, toRead, &read) || read == 0) break;
            outBody.append(chunk, read);
        }
    }

    WinHttpCloseHandle(hReq);
    WinHttpCloseHandle(hConn);
    WinHttpCloseHandle(hSess);
    return outStatus >= 200 && outStatus < 300 && !outBody.empty();
}

// Finds relay host matching preferred region (or falls back to first non-draining server)
static bool PickRelayServer(const std::string& serversJson, const char* preferredRegion,
                            char* outRegion, size_t outRegionSz,
                            char* outHost, size_t outHostSz) {
    outRegion[0] = 0;
    outHost[0] = 0;

    const char* p = serversJson.c_str();
    char firstReg[64] = {}, firstHost[128] = {};

    while ((p = strstr(p, "{")) != nullptr) {
        const char* end = strchr(p, '}');
        if (!end) break;
        std::string obj(p, (size_t)(end - p + 1));
        p = end + 1;

        char reg[64] = {}, host[128] = {};
        bool draining = false;
        JsonGetBool(obj.c_str(), "draining", draining);
        if (draining) continue;
        if (!JsonGetString(obj.c_str(), "region", reg, sizeof(reg))) continue;
        if (!JsonGetString(obj.c_str(), "host", host, sizeof(host))) continue;

        if (!firstReg[0]) {
            strncpy_s(firstReg, reg, _TRUNCATE);
            strncpy_s(firstHost, host, _TRUNCATE);
        }
        if (preferredRegion && preferredRegion[0] && _stricmp(reg, preferredRegion) == 0) {
            strncpy_s(outRegion, outRegionSz, reg, _TRUNCATE);
            strncpy_s(outHost, outHostSz, host, _TRUNCATE);
            return true;
        }
    }

    if (firstReg[0] && firstHost[0]) {
        strncpy_s(outRegion, outRegionSz, firstReg, _TRUNCATE);
        strncpy_s(outHost, outHostSz, firstHost, _TRUNCATE);
        return true;
    }
    return false;
}

static bool WsSendBinary(const void* data, DWORD len) {
    if (!g_purrCsInit || !g_hWsSocket || !data || len == 0) return false;
    EnterCriticalSection(&g_purrSendCs);
    DWORD err = ERROR_INVALID_HANDLE;
    if (g_hWsSocket) {
        err = WinHttpWebSocketSend(g_hWsSocket,
                                   WINHTTP_WEB_SOCKET_BINARY_MESSAGE_BUFFER_TYPE,
                                   (PVOID)data, len);
    }
    LeaveCriticalSection(&g_purrSendCs);
    return err == NO_ERROR;
}

static void CloseWsHandles() {
    if (!g_purrCsInit) return;
    EnterCriticalSection(&g_purrSendCs);
    if (g_hWsSocket) {
        WinHttpWebSocketClose(g_hWsSocket, WINHTTP_WEB_SOCKET_SUCCESS_CLOSE_STATUS, nullptr, 0);
        WinHttpCloseHandle(g_hWsSocket);
        g_hWsSocket = nullptr;
    }
    if (g_hWsConnect) { WinHttpCloseHandle(g_hWsConnect); g_hWsConnect = nullptr; }
    if (g_hWsSession) { WinHttpCloseHandle(g_hWsSession); g_hWsSession = nullptr; }
    LeaveCriticalSection(&g_purrSendCs);
}

// =========================================================================
// Background PurrNet Relay Worker Thread
// =========================================================================
static DWORD WINAPI PurrNetWorkerThread(LPVOID) {
    ParsedUrl master = {};
    if (!ParseBaseUrl(g_purrMasterUrl, master)) {
        SetStatus("URL PurrNet invalide");
        InterlockedExchange(&g_purrRunning, 0);
        return 0;
    }

    bool isHost = (g_purrIsHost != 0);
    char relayHost[128] = {};
    char relaySecret[128] = {};
    char resolvedRoom[128] = {};
    int  relayPort = 0;
    bool relaySsl = true;

    strncpy_s(resolvedRoom, g_purrRoom, _TRUNCATE);

    if (isHost) {
        SetStatus("PurrNet: recherche du relais (%s)...", g_purrRegion);
        std::string srvBody;
        DWORD status = 0;
        if (!HttpGetJson(master, L"/servers", L"Cache-Control: no-cache\r\n", srvBody, status)) {
            SetStatus("PurrNet: impossible de joindre le serveur maitre (HTTP %lu)", status);
            InterlockedExchange(&g_purrRunning, 0);
            return 0;
        }
        char chosenRegion[64] = {};
        if (!PickRelayServer(srvBody, g_purrRegion, chosenRegion, sizeof(chosenRegion), relayHost, sizeof(relayHost))) {
            SetStatus("PurrNet: aucun relais disponible");
            InterlockedExchange(&g_purrRunning, 0);
            return 0;
        }

        SetStatus("PurrNet: creation du salon '%s' (%s)...", g_purrRoom, chosenRegion);
        wchar_t hdrs[512];
        _snwprintf_s(hdrs, _countof(hdrs), _TRUNCATE,
                     L"Cache-Control: no-cache\r\nregion: %S\r\nname: %S\r\n",
                     chosenRegion, g_purrRoom);

        std::string allocBody;
        if (!HttpGetJson(master, L"/allocate_ws", hdrs, allocBody, status)) {
            SetStatus("PurrNet: echec creation salon (HTTP %lu)", status);
            InterlockedExchange(&g_purrRunning, 0);
            return 0;
        }
        JsonGetBool(allocBody.c_str(), "ssl", relaySsl);
        JsonGetString(allocBody.c_str(), "secret", relaySecret, sizeof(relaySecret));
        JsonGetInt(allocBody.c_str(), "port", relayPort);
        char rn[128] = {};
        if (JsonGetString(allocBody.c_str(), "roomName", rn, sizeof(rn))) {
            strncpy_s(resolvedRoom, rn, _TRUNCATE);
        }
    } else {
        // Client: retry /join briefly in case host is still creating the room
        SetStatus("PurrNet: connexion au salon '%s'...", g_purrRoom);
        wchar_t hdrs[384];
        _snwprintf_s(hdrs, _countof(hdrs), _TRUNCATE,
                     L"Cache-Control: no-cache\r\nname: %S\r\n", g_purrRoom);

        bool joined = false;
        DWORD lastStatus = 0;
        for (int attempt = 0; attempt < 15 && !g_purrStopReq; ++attempt) {
            std::string joinBody;
            if (HttpGetJson(master, L"/join", hdrs, joinBody, lastStatus)) {
                JsonGetBool(joinBody.c_str(), "ssl", relaySsl);
                JsonGetString(joinBody.c_str(), "secret", relaySecret, sizeof(relaySecret));
                JsonGetString(joinBody.c_str(), "host", relayHost, sizeof(relayHost));
                JsonGetInt(joinBody.c_str(), "port", relayPort);
                char rn[128] = {};
                if (JsonGetString(joinBody.c_str(), "roomName", rn, sizeof(rn))) {
                    strncpy_s(resolvedRoom, rn, _TRUNCATE);
                }
                if (relayHost[0] && relaySecret[0] && relayPort > 0) {
                    joined = true;
                    break;
                }
            }
            Sleep(1000);
        }
        if (!joined) {
            SetStatus("PurrNet: salon '%s' introuvable (HTTP %lu)", g_purrRoom, lastStatus);
            InterlockedExchange(&g_purrRunning, 0);
            return 0;
        }
    }

    if (!relayHost[0] || !relaySecret[0] || relayPort <= 0 || g_purrStopReq) {
        SetStatus("PurrNet: reponse relais incomplete");
        InterlockedExchange(&g_purrRunning, 0);
        return 0;
    }

    // Upgrade to WebSocket (WSS/WS) via WinHTTP
    wchar_t wHost[128];
    MultiByteToWideChar(CP_UTF8, 0, relayHost, -1, wHost, _countof(wHost));

    g_hWsSession = WinHttpOpen(L"DroidWorksHD-PurrNet/1.0",
                               WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
                               WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
    if (!g_hWsSession) { InterlockedExchange(&g_purrRunning, 0); return 0; }
    // 5-second receive timeout ensures the loop wakes up periodically even when no peer has joined yet,
    // so PURR_HOST_KEEPALIVE is sent on time and idle lobby rooms never get dropped by the relay!
    WinHttpSetTimeouts(g_hWsSession, 8000, 8000, 8000, 5000);

    g_hWsConnect = WinHttpConnect(g_hWsSession, wHost, (INTERNET_PORT)relayPort, 0);
    if (!g_hWsConnect) { CloseWsHandles(); InterlockedExchange(&g_purrRunning, 0); return 0; }

    HINTERNET hReq = WinHttpOpenRequest(g_hWsConnect, L"GET", L"/", nullptr,
                                        WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
                                        relaySsl ? WINHTTP_FLAG_SECURE : 0);
    if (!hReq) { CloseWsHandles(); InterlockedExchange(&g_purrRunning, 0); return 0; }

    BOOL optOk = WinHttpSetOption(hReq, WINHTTP_OPTION_UPGRADE_TO_WEB_SOCKET, nullptr, 0);
    if (!optOk || !WinHttpSendRequest(hReq, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) ||
        !WinHttpReceiveResponse(hReq, nullptr)) {
        WinHttpCloseHandle(hReq);
        CloseWsHandles();
        SetStatus("PurrNet: echec connexion WebSocket (%s:%d)", relayHost, relayPort);
        InterlockedExchange(&g_purrRunning, 0);
        return 0;
    }

    g_hWsSocket = WinHttpWebSocketCompleteUpgrade(hReq, 0);
    WinHttpCloseHandle(hReq);
    if (!g_hWsSocket) {
        CloseWsHandles();
        SetStatus("PurrNet: echec upgrade WebSocket");
        InterlockedExchange(&g_purrRunning, 0);
        return 0;
    }

    // Send PurrLay ClientAuthenticate JSON as first binary frame
    char authJson[512];
    int authLen = _snprintf_s(authJson, sizeof(authJson), _TRUNCATE,
                              "{\"roomName\":\"%s\",\"clientSecret\":\"%s\",\"nat\":false,\"webRtcP2P\":false}",
                              resolvedRoom, relaySecret);
    if (!WsSendBinary(authJson, (DWORD)authLen)) {
        CloseWsHandles();
        SetStatus("PurrNet: echec envoi auth");
        InterlockedExchange(&g_purrRunning, 0);
        return 0;
    }

    // Main WebSocket receive loop
    std::vector<uint8_t> msgBuf;
    msgBuf.reserve(2048);
    uint8_t chunk[2048];
    DWORD lastKeepaliveMs = GetTickCount();

    while (!g_purrStopReq && g_hWsSocket) {
        DWORD bytesRead = 0;
        WINHTTP_WEB_SOCKET_BUFFER_TYPE bufType = WINHTTP_WEB_SOCKET_BINARY_MESSAGE_BUFFER_TYPE;
        DWORD err = WinHttpWebSocketReceive(g_hWsSocket, chunk, sizeof(chunk), &bytesRead, &bufType);
        if (err == ERROR_WINHTTP_TIMEOUT) {
            if (isHost && g_purrAuth && (GetTickCount() - lastKeepaliveMs) > 9000) {
                lastKeepaliveMs = GetTickCount();
                uint8_t ka = PURR_HOST_KEEPALIVE;
                WsSendBinary(&ka, 1);
            }
            continue;
        }
        if (err != NO_ERROR) {
            break;
        }
        if (bufType == WINHTTP_WEB_SOCKET_CLOSE_BUFFER_TYPE) {
            break;
        }
        if (bytesRead > 0 && msgBuf.size() + bytesRead <= 16384) {
            msgBuf.insert(msgBuf.end(), chunk, chunk + bytesRead);
        }

        bool isFinal = (bufType == WINHTTP_WEB_SOCKET_BINARY_MESSAGE_BUFFER_TYPE ||
                        bufType == WINHTTP_WEB_SOCKET_UTF8_MESSAGE_BUFFER_TYPE);
        if (!isFinal) continue;

        if (!msgBuf.empty()) {
            const uint8_t* d = msgBuf.data();
            size_t len = msgBuf.size();

            if (!g_purrAuth) {
                if (len == 1 && d[0] == PURR_SRV_AUTHENTICATED) {
                    InterlockedExchange(&g_purrAuth, 1);
                    SetStatus(isHost ? "PurrNet: salon '%s' pret (%s)" : "PurrNet: connecte au salon '%s'",
                              resolvedRoom, relayHost);
                } else if (len == 1 && d[0] == PURR_SRV_AUTH_FAILED) {
                    SetStatus("PurrNet: authentification refusee");
                    break;
                }
            } else if (isHost) {
                uint8_t pktType = d[0];
                if (pktType == PURR_SRV_CLIENT_CONNECTED && len >= 5) {
                    int32_t cid = (int32_t)(d[1] | (d[2] << 8) | (d[3] << 16) | (d[4] << 24));
                    InterlockedExchange(&g_purrClientConnId, cid);
                    DWHD_Log("PurrNet: client connected (connId=%d)", cid);
                } else if (pktType == PURR_SRV_CLIENT_DISCONNECTED && len >= 5) {
                    int32_t cid = (int32_t)(d[1] | (d[2] << 8) | (d[3] << 16) | (d[4] << 24));
                    if (g_purrClientConnId == cid) {
                        InterlockedExchange(&g_purrClientConnId, 0);
                    }
                    DWHD_Log("PurrNet: client disconnected (connId=%d)", cid);
                } else if (pktType == PURR_SRV_CLIENT_DATA && len > 5) {
                    int32_t cid = (int32_t)(d[1] | (d[2] << 8) | (d[3] << 16) | (d[4] << 24));
                    InterlockedExchange(&g_purrClientConnId, cid);
                    EnterCriticalSection(&g_purrCs);
                    if (g_rxQueue.size() < 128) {
                        g_rxQueue.emplace_back(d + 5, d + len);
                    }
                    LeaveCriticalSection(&g_purrCs);
                }
            } else {
                // Client: relay delivers raw host payload directly (ignore 1-byte control frames)
                if (len > 1) {
                    EnterCriticalSection(&g_purrCs);
                    if (g_rxQueue.size() < 128) {
                        g_rxQueue.emplace_back(d, d + len);
                    }
                    LeaveCriticalSection(&g_purrCs);
                }
            }
        }
        msgBuf.clear();

        if (isHost && g_purrAuth && (GetTickCount() - lastKeepaliveMs) > 10000) {
            lastKeepaliveMs = GetTickCount();
            uint8_t ka = PURR_HOST_KEEPALIVE;
            WsSendBinary(&ka, 1);
        }
    }

    CloseWsHandles();
    InterlockedExchange(&g_purrAuth, 0);
    InterlockedExchange(&g_purrClientConnId, 0);
    InterlockedExchange(&g_purrRunning, 0);
    DWHD_Log("PurrNet: worker thread exited");
    return 0;
}

// =========================================================================
// Public API
// =========================================================================
static bool StartCommon(bool asHost, const char* masterServerUrl, const char* region, const char* roomName) {
    EnsureCs();
    PurrNet_Stop();

    if (masterServerUrl && masterServerUrl[0]) {
        strncpy_s(g_purrMasterUrl, masterServerUrl, _TRUNCATE);
    } else {
        strncpy_s(g_purrMasterUrl, "https://purrtransport.purrservers.com", _TRUNCATE);
    }
    if (region && region[0]) {
        strncpy_s(g_purrRegion, region, _TRUNCATE);
    } else {
        strncpy_s(g_purrRegion, "france", _TRUNCATE);
    }
    if (roomName && roomName[0]) {
        strncpy_s(g_purrRoom, roomName, _TRUNCATE);
    } else {
        strncpy_s(g_purrRoom, "DroidWorks-Coop", _TRUNCATE);
    }

    InterlockedExchange(&g_purrStopReq, 0);
    InterlockedExchange(&g_purrAuth, 0);
    InterlockedExchange(&g_purrClientConnId, 0);
    InterlockedExchange(&g_purrIsHost, asHost ? 1 : 0);
    InterlockedExchange(&g_purrRunning, 1);

    EnterCriticalSection(&g_purrCs);
    g_rxQueue.clear();
    LeaveCriticalSection(&g_purrCs);

    g_purrThread = CreateThread(nullptr, 0, PurrNetWorkerThread, nullptr, 0, nullptr);
    if (!g_purrThread) {
        InterlockedExchange(&g_purrRunning, 0);
        return false;
    }
    return true;
}

bool PurrNet_StartHost(const char* masterServerUrl, const char* region, const char* roomName) {
    return StartCommon(true, masterServerUrl, region, roomName);
}

bool PurrNet_StartClient(const char* masterServerUrl, const char* roomName) {
    return StartCommon(false, masterServerUrl, nullptr, roomName);
}

void PurrNet_Stop() {
    if (!g_purrCsInit) return;
    InterlockedExchange(&g_purrStopReq, 1);
    CloseWsHandles();
    if (g_purrThread) {
        WaitForSingleObject(g_purrThread, 2000);
        CloseHandle(g_purrThread);
        g_purrThread = nullptr;
    }
    InterlockedExchange(&g_purrAuth, 0);
    InterlockedExchange(&g_purrClientConnId, 0);
    InterlockedExchange(&g_purrRunning, 0);
    if (g_purrCsInit) {
        EnterCriticalSection(&g_purrCs);
        g_rxQueue.clear();
        LeaveCriticalSection(&g_purrCs);
    }
}

bool PurrNet_IsRunning()       { return g_purrRunning != 0; }
bool PurrNet_IsAuthenticated() { return g_purrAuth != 0; }
bool PurrNet_HasPeer()         { return g_purrAuth != 0 && (!g_purrIsHost || g_purrClientConnId != 0); }

bool PurrNet_Send(const void* data, int len) {
    if (!g_purrAuth || !data || len <= 0 || len > 1500) return false;
    if (g_purrIsHost) {
        int32_t cid = g_purrClientConnId;
        if (cid == 0) return false;
        uint8_t frame[1512];
        frame[0] = PURR_HOST_SEND_ONE;
        frame[1] = (uint8_t)(cid & 0xFF);
        frame[2] = (uint8_t)((cid >> 8) & 0xFF);
        frame[3] = (uint8_t)((cid >> 16) & 0xFF);
        frame[4] = (uint8_t)((cid >> 24) & 0xFF);
        memcpy(frame + 5, data, (size_t)len);
        return WsSendBinary(frame, (DWORD)(len + 5));
    } else {
        return WsSendBinary(data, (DWORD)len);
    }
}

int PurrNet_PopPacket(void* outBuf, int maxLen) {
    if (!g_purrCsInit || !outBuf || maxLen <= 0) return 0;
    int copied = 0;
    EnterCriticalSection(&g_purrCs);
    if (!g_rxQueue.empty()) {
        const auto& pkt = g_rxQueue.front();
        copied = ((int)pkt.size() <= maxLen) ? (int)pkt.size() : maxLen;
        memcpy(outBuf, pkt.data(), (size_t)copied);
        g_rxQueue.pop_front();
    }
    LeaveCriticalSection(&g_purrCs);
    return copied;
}

void PurrNet_GetStatus(char* outBuf, int outSize) {
    if (!outBuf || outSize <= 0) return;
    outBuf[0] = 0;
    if (!g_purrCsInit) return;
    EnterCriticalSection(&g_purrCs);
    strncpy_s(outBuf, (size_t)outSize, g_purrStatus, _TRUNCATE);
    LeaveCriticalSection(&g_purrCs);
}

bool PurrNet_PopStatusEvent(char* outBuf, int outSize) {
    if (!outBuf || outSize <= 0) return false;
    outBuf[0] = 0;
    if (!g_purrCsInit) return false;
    bool got = false;
    EnterCriticalSection(&g_purrCs);
    if (g_purrStatusDirty && g_purrStatus[0]) {
        strncpy_s(outBuf, (size_t)outSize, g_purrStatus, _TRUNCATE);
        g_purrStatusDirty = false;
        got = true;
    }
    LeaveCriticalSection(&g_purrCs);
    return got;
}

} // namespace DWHD
