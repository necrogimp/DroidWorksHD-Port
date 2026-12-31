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

static bool ExtractJsonStringFrom(const char* json, const char* key, char* outBuf, size_t outSize, const char** outNext = nullptr) {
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
    if (outNext) *outNext = (*p == '"') ? (p + 1) : p;
    return i > 0;
}

static bool ExtractInstallerAssetUrl(const char* json, char* outUrl, size_t outSize) {
    outUrl[0] = 0;
    const char* cursor = json;
    char cand[512];
    while (cursor && *cursor) {
        const char* next = nullptr;
        if (!ExtractJsonStringFrom(cursor, "browser_download_url", cand, sizeof(cand), &next)) {
            break;
        }
        cursor = next;
        size_t len = strlen(cand);
        if (strstr(cand, "DroidWorksHD-Installer") && len > 4 && _stricmp(cand + len - 4, ".exe") == 0) {
            strncpy_s(outUrl, outSize, cand, _TRUNCATE);
            return true;
        }
    }
    return false;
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
            const size_t kMaxBody = 131071;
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

                if (ExtractJsonStringFrom(body, "tag_name", info->latestTag, sizeof(info->latestTag))) {
                    info->checked = true;
                    ExtractJsonStringFrom(body, "html_url", info->releaseUrl, sizeof(info->releaseUrl));
                    ExtractInstallerAssetUrl(body, info->installerUrl, sizeof(info->installerUrl));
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

// =========================================================================
// Background HTTPS File Downloader (follows GitHub Releases 302 redirects)
// =========================================================================
struct DownloadJob {
    HWND hwnd;
    char url[512];
    char destPath[MAX_PATH];
};

static DWORD WINAPI DownloadThread(LPVOID param) {
    DownloadJob* job = (DownloadJob*)param;
    DWHDDownloadResult* res = new DWHDDownloadResult();
    ZeroMemory(res, sizeof(*res));
    strncpy_s(res->savedPath, job->destPath, _TRUNCATE);

    wchar_t wUrl[512] = {};
    MultiByteToWideChar(CP_UTF8, 0, job->url, -1, wUrl, _countof(wUrl));

    URL_COMPONENTS uc = {};
    uc.dwStructSize = sizeof(uc);
    wchar_t host[256] = {}, path[1024] = {};
    uc.lpszHostName = host;
    uc.dwHostNameLength = _countof(host);
    uc.lpszUrlPath = path;
    uc.dwUrlPathLength = _countof(path);

    if (!WinHttpCrackUrl(wUrl, 0, 0, &uc)) {
        strncpy_s(res->errorMsg, "Invalid download URL", _TRUNCATE);
    } else {
        HINTERNET hSess = WinHttpOpen(L"DroidWorksHD-Updater/1.0",
                                      WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
                                      WINHTTP_NO_PROXY_NAME, WINHTTP_NO_PROXY_BYPASS, 0);
        if (hSess) {
            WinHttpSetTimeouts(hSess, 10000, 10000, 15000, 30000);
            HINTERNET hConn = WinHttpConnect(hSess, host, uc.nPort, 0);
            if (hConn) {
                DWORD flags = (uc.nScheme == INTERNET_SCHEME_HTTPS) ? WINHTTP_FLAG_SECURE : 0;
                HINTERNET hReq = WinHttpOpenRequest(hConn, L"GET", path, nullptr,
                                                    WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, flags);
                if (hReq) {
                    DWORD redir = WINHTTP_OPTION_REDIRECT_POLICY_ALWAYS;
                    WinHttpSetOption(hReq, WINHTTP_OPTION_REDIRECT_POLICY, &redir, sizeof(redir));

                    if (WinHttpSendRequest(hReq, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) &&
                        WinHttpReceiveResponse(hReq, nullptr)) {
                        DWORD statusCode = 0, sz = sizeof(statusCode);
                        WinHttpQueryHeaders(hReq, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                                            WINHTTP_HEADER_NAME_BY_INDEX, &statusCode, &sz, WINHTTP_NO_HEADER_INDEX);
                        if (statusCode == 200) {
                            HANDLE hOut = CreateFileA(job->destPath, GENERIC_WRITE, 0, nullptr,
                                                      CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
                            if (hOut != INVALID_HANDLE_VALUE) {
                                BYTE buf[16384];
                                DWORD avail = 0, totalWritten = 0;
                                bool writeOk = true;
                                while (WinHttpQueryDataAvailable(hReq, &avail) && avail > 0) {
                                    DWORD toRead = (avail < sizeof(buf)) ? avail : (DWORD)sizeof(buf);
                                    DWORD read = 0, written = 0;
                                    if (!WinHttpReadData(hReq, buf, toRead, &read) || read == 0) break;
                                    if (!WriteFile(hOut, buf, read, &written, nullptr) || written != read) {
                                        writeOk = false;
                                        break;
                                    }
                                    totalWritten += written;
                                }
                                CloseHandle(hOut);
                                if (writeOk && totalWritten > 65536) {
                                    res->ok = true;
                                } else {
                                    DeleteFileA(job->destPath);
                                    strncpy_s(res->errorMsg, "Incomplete download", _TRUNCATE);
                                }
                            } else {
                                strncpy_s(res->errorMsg, "Cannot write temp installer", _TRUNCATE);
                            }
                        } else {
                            _snprintf_s(res->errorMsg, sizeof(res->errorMsg), _TRUNCATE, "HTTP %lu", statusCode);
                        }
                    } else {
                        strncpy_s(res->errorMsg, "Download request failed", _TRUNCATE);
                    }
                    WinHttpCloseHandle(hReq);
                }
                WinHttpCloseHandle(hConn);
            }
            WinHttpCloseHandle(hSess);
        }
    }

    HWND hwnd = job->hwnd;
    delete job;
    if (IsWindow(hwnd)) {
        PostMessageA(hwnd, WM_DWHD_DOWNLOAD_RESULT, 0, (LPARAM)res);
    } else {
        delete res;
    }
    return 0;
}

void DWHD_DownloadFileAsync(HWND notifyHwnd, const char* httpsUrl, const char* destPath) {
    if (!httpsUrl || !httpsUrl[0] || !destPath || !destPath[0]) return;
    DownloadJob* job = new DownloadJob();
    job->hwnd = notifyHwnd;
    strncpy_s(job->url, httpsUrl, _TRUNCATE);
    strncpy_s(job->destPath, destPath, _TRUNCATE);
    HANDLE hThread = CreateThread(nullptr, 0, DownloadThread, job, 0, nullptr);
    if (hThread) CloseHandle(hThread);
    else delete job;
}
