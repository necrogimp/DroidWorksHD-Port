#pragma once
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>

#define WM_DWHD_UPDATE_RESULT   (WM_USER + 101)
#define WM_DWHD_DOWNLOAD_RESULT (WM_USER + 102)

struct DWHDUpdateInfo {
    bool checked;             // true if GitHub API responded with valid JSON
    bool updateAvailable;     // true if latestTag > current version
    char latestTag[64];       // e.g. "v1.4.0"
    char releaseUrl[512];     // GitHub HTML release page (fallback)
    char installerUrl[512];   // Direct browser_download_url for DroidWorksHD-Installer-*.exe
    char errorMsg[128];       // short diagnostic if !checked
};

struct DWHDDownloadResult {
    bool ok;
    char savedPath[MAX_PATH];
    char errorMsg[128];
};

// Starts a detached background thread that queries GitHub Releases API.
// Posts WM_DWHD_UPDATE_RESULT with LPARAM = heap-allocated DWHDUpdateInfo* (caller must delete).
void DWHD_CheckForUpdatesAsync(HWND notifyHwnd);

// Downloads an HTTPS file (following redirects, e.g. GitHub Releases -> objects.githubusercontent.com)
// in a background thread and posts WM_DWHD_DOWNLOAD_RESULT with LPARAM = DWHDDownloadResult*.
void DWHD_DownloadFileAsync(HWND notifyHwnd, const char* httpsUrl, const char* destPath);

// Helper: compares "v1.2.3" / "1.2.3" against (maj, min, pat).
// Returns true if remote > local.
bool DWHD_IsNewerVersion(const char* remoteTag, int localMajor, int localMinor, int localPatch);

// Helper: detects installed game language from DroidWorks.exe PE timestamp.
// Returns: 1 = FR (v1.01), 0 = EN (v1.0), -1 = missing/invalid/unknown.
int DWHD_DetectExeLanguage(const char* exePath, unsigned long* outTimestamp = nullptr);
