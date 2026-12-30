#include "dwhd_updater.h"
#include "dwhd_version.h"
#include "dwhd_addrs.h"
#include <winhttp.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>

#pragma comment(lib, "winhttp.lib")

static bool ParseSemVer(const char* tag, int& outMaj, int& outMin, int& outPat) {
    if (!tag || !tag[0]) return false;
    const char* p = tag;
    if (*p == 'v' || *p == 'V') ++p;
    int maj = 0, min = 0, pat = 0;
    int n = sscanf(p, "%d.%d.%d", &maj, &min, &pat);
    if (n < 2) return false;
    outMaj = maj;
    outMin = min;
    outPat = pat;
    return true;
}

bool DWHD_IsNewerVersion(const char* remoteTag, int localMajor, int localMinor, int localPatch) {
    int rMaj = 0, rMin = 0, rPat = 0;
    if (!ParseSemVer(remoteTag, rMaj, rMin, rPat)) return false;
    if (rMaj != localMajor) return rMaj > localMajor;
    if (rMin != localMinor) return rMin > localMinor;
    return rPat > localPatch;
}

int DWHD_DetectExeLanguage(const char* exePath, unsigned long* outTimestamp) {
    if (outTimestamp) *outTimestamp = 0;
    if (!exePath || !exePath[0]) return -1;

    HANDLE hFile = CreateFileA(exePath, GENERIC_READ, FILE_SHARE_READ, nullptr,
                               OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (hFile == INVALID_HANDLE_VALUE) return -1;

    DWORD bytesRead = 0;
    IMAGE_DOS_HEADER dos = {};
    if (!ReadFile(hFile, &dos, sizeof(dos), &bytesRead, nullptr) ||
        bytesRead != sizeof(dos) || dos.e_magic != IMAGE_DOS_SIGNATURE) {
        CloseHandle(hFile);
        return -1;
    }

    if (SetFilePointer(hFile, dos.e_lfanew, nullptr, FILE_BEGIN) == INVALID_SET_FILE_POINTER) {
        CloseHandle(hFile);
        return -1;
    }

    IMAGE_NT_HEADERS32 nt = {};
    if (!ReadFile(hFile, &nt, sizeof(nt), &bytesRead, nullptr) ||
        bytesRead != sizeof(nt) || nt.Signature != IMAGE_NT_SIGNATURE) {
        CloseHandle(hFile);
        return -1;
    }
    CloseHandle(hFile);

    uint32_t ts = nt.FileHeader.TimeDateStamp;
    if (outTimestamp) *outTimestamp = (unsigned long)ts;

    if (ts == DWHD::ADDRS_FR_V101.peTimestamp) return 1; // French v1.01
    if (ts == DWHD::ADDRS_EN_V10.peTimestamp)  return 0; // English v1.0
    return -1;
}

static bool ExtractJsonString(const char* json, const char* key, char* outBuf, size_t outSize) {
    if (!json || !key || !outBuf || outSize == 0) return false;
    outBuf[0] = 0;

    char needle[128];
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
    while (*p && *p != '"' && i + 1 < outSize) {
        if (*p == '\\' && p[1]) {
            ++p;
        }
        outBuf[i++] = *p++;
    }
    outBuf[i] = 0;
    return i > 0;
}

static DWORD WINAPI UpdateCheckThread(LPVOID param) {
    HWND notifyHwnd = (HWND)param;
    DWHDUpdateInfo* info = new DWHDUpdateInfo();
    ZeroMemory(info, sizeof(*info));
    strncpy_s(info->releaseUrl, DWHD_RELEASES_URL, _TRUNCATE);

    HINTERNET hSession = WinHttpOpen(L"DroidWorksHD-Updater/1.0",
                                     WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
                                     WINHTTP_NO_PROXY_NAME,
                                     WINHTTP_NO_PROXY_BYPASS, 0);
    if (!hSession) {
        strncpy_s(info->errorMsg, "WinHttpOpen failed", _TRUNCATE);
        if (IsWindow(notifyHwnd)) PostMessageA(notifyHwnd, WM_DWHD_UPDATE_RESULT, 0, (LPARAM)info);
        else delete info;
        return 0;
    }

    WinHttpSetTimeouts(hSession, 4000, 4000, 4000, 4000);

    HINTERNET hConnect = WinHttpConnect(hSession, L"api.github.com",
                                        INTERNET_DEFAULT_HTTPS_PORT, 0);
    if (!hConnect) {
        WinHttpCloseHandle(hSession);
        strncpy_s(info->errorMsg, "Connection failed", _TRUNCATE);
        if (IsWindow(notifyHwnd)) PostMessageA(notifyHwnd, WM_DWHD_UPDATE_RESULT, 0, (LPARAM)info);
        else delete info;
        return 0;
    }

    wchar_t wPath[256];
    _snwprintf_s(wPath, _countof(wPath), _TRUNCATE,
                 L"/repos/%S/%S/releases/latest",
                 DWHD_GITHUB_OWNER, DWHD_GITHUB_REPO);

    HINTERNET hRequest = WinHttpOpenRequest(hConnect, L"GET", wPath, nullptr,
                                            WINHTTP_NO_REFERER,
                                            WINHTTP_DEFAULT_ACCEPT_TYPES,
                                            WINHTTP_FLAG_SECURE);
    if (!hRequest) {
        WinHttpCloseHandle(hConnect);
        WinHttpCloseHandle(hSession);
        strncpy_s(info->errorMsg, "Request failed", _TRUNCATE);
        if (IsWindow(notifyHwnd)) PostMessageA(notifyHwnd, WM_DWHD_UPDATE_RESULT, 0, (LPARAM)info);
        else delete info;
        return 0;
    }

    const wchar_t* headers = L"Accept: application/vnd.github+json\r\n";
    BOOL sent = WinHttpSendRequest(hRequest, headers, (DWORD)-1,
                                   WINHTTP_NO_REQUEST_DATA, 0, 0, 0);
    if (sent && WinHttpReceiveResponse(hRequest, nullptr)) {
        DWORD statusCode = 0;
        DWORD statusSize = sizeof(statusCode);
        WinHttpQueryHeaders(hRequest,
                            WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                            WINHTTP_HEADER_NAME_BY_INDEX,
                            &statusCode, &statusSize, WINHTTP_NO_HEADER_INDEX);

        if (statusCode == 200) {
            const size_t kMaxBody = 65535;
            char* body = (char*)calloc(1, kMaxBody + 1);
            if (body) {
                size_t total = 0;
                DWORD avail = 0;
                while (WinHttpQueryDataAvailable(hRequest, &avail) && avail > 0 && total < kMaxBody) {
                    DWORD toRead = avail;
                    if (total + toRead > kMaxBody) toRead = (DWORD)(kMaxBody - total);
                    DWORD read = 0;
                    if (!WinHttpReadData(hRequest, body + total, toRead, &read) || read == 0) break;
                    total += read;
                }
                body[total] = 0;

                if (ExtractJsonString(body, "tag_name", info->latestTag, sizeof(info->latestTag))) {
                    info->checked = true;
                    ExtractJsonString(body, "html_url", info->releaseUrl, sizeof(info->releaseUrl));
                    info->updateAvailable = DWHD_IsNewerVersion(
                        info->latestTag,
                        DWHD_VERSION_MAJOR, DWHD_VERSION_MINOR, DWHD_VERSION_PATCH);
                } else {
                    strncpy_s(info->errorMsg, "No tag_name in response", _TRUNCATE);
                }
                free(body);
            }
        } else if (statusCode == 404) {
            strncpy_s(info->errorMsg, "No release published", _TRUNCATE);
        } else {
            _snprintf_s(info->errorMsg, sizeof(info->errorMsg), _TRUNCATE, "HTTP %lu", statusCode);
        }
    } else {
        strncpy_s(info->errorMsg, "Network unreachable", _TRUNCATE);
    }

    WinHttpCloseHandle(hRequest);
    WinHttpCloseHandle(hConnect);
    WinHttpCloseHandle(hSession);

    if (IsWindow(notifyHwnd)) {
        PostMessageA(notifyHwnd, WM_DWHD_UPDATE_RESULT, 0, (LPARAM)info);
    } else {
        delete info;
    }
    return 0;
}

void DWHD_CheckForUpdatesAsync(HWND notifyHwnd) {
    HANDLE hThread = CreateThread(nullptr, 0, UpdateCheckThread, (LPVOID)notifyHwnd, 0, nullptr);
    if (hThread) CloseHandle(hThread);
}
