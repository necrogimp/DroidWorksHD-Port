#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <shellapi.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <objbase.h>
#include <stdio.h>
#include <string.h>
#include <vector>
#include <string>
#include "dwhd_version.h"
#include "dwhd_updater.h"
#include "dwhd_installer_res.h"
#include "dwhd_iso.h"

#define WM_DWHD_ISO_PROGRESS (WM_USER + 110)
#define WM_DWHD_ISO_DONE     (WM_USER + 111)

// =========================================================================
// DroidWorks HD Installer / Patcher
// Auto-detects classic Star Wars: DroidWorks installation & language (FR/EN)
// Installs only the HD overlay (zero copyrighted game files)
// Checks GitHub Releases for newer versions
// =========================================================================

enum ControlId {
    ID_EDIT_PATH    = 101,
    ID_BTN_BROWSE   = 102,
    ID_CHK_SHORTCUT = 103,
    ID_BTN_INSTALL  = 104,
    ID_BTN_LAUNCH   = 105,
    ID_BTN_UPDATE   = 106,
    ID_BTN_FROM_ISO = 107,
    ID_CHK_FRENCH   = 108
};

static char g_selfDir[MAX_PATH] = {0};
static char g_installDir[MAX_PATH] = {0};
static char g_releaseUrl[512] = DWHD_RELEASES_URL;
static bool g_uiFrench = false;
static int  g_detectedLang = -1;

static HBRUSH g_bgBrush = nullptr;
static HBRUSH g_editBrush = nullptr;
static HFONT g_fontTitle = nullptr;
static HFONT g_fontBold = nullptr;
static HFONT g_fontNormal = nullptr;
static HFONT g_fontSmall = nullptr;

static HWND g_hLblSub = nullptr;
static HWND g_hLblFolder = nullptr;
static HWND g_hBtnBrowse = nullptr;
static HWND g_hChkFrench = nullptr;
static HWND g_hEditPath = nullptr;
static HWND g_hDetectStatus = nullptr;
static HWND g_hChkShortcut = nullptr;
static HWND g_hBtnFromIso = nullptr;
static HWND g_hBtnInstall = nullptr;
static HWND g_hBtnLaunch = nullptr;
static HWND g_hActionStatus = nullptr;
static HWND g_hUpdateStatus = nullptr;
static HWND g_hBtnUpdate = nullptr;
static bool g_extracting = false;

static bool FileExists(const char* p) {
    DWORD a = GetFileAttributesA(p);
    return (a != INVALID_FILE_ATTRIBUTES) && ((a & FILE_ATTRIBUTE_DIRECTORY) == 0);
}

static bool TryRegistryPath(HKEY root, const char* subkey, const char* valueName, char* outBuf, DWORD outSize) {
    HKEY hKey = nullptr;
    if (RegOpenKeyExA(root, subkey, 0, KEY_READ, &hKey) != ERROR_SUCCESS) return false;
    DWORD type = 0;
    DWORD sz = outSize;
    LONG r = RegQueryValueExA(hKey, valueName, nullptr, &type, (LPBYTE)outBuf, &sz);
    RegCloseKey(hKey);
    return (r == ERROR_SUCCESS && type == REG_SZ && outBuf[0] != 0);
}

static void AutoDetectInstallDir() {
    char cand[MAX_PATH];

    // 1. Check same folder as installer
    _snprintf_s(cand, sizeof(cand), _TRUNCATE, "%s\\DroidWorks.exe", g_selfDir);
    if (FileExists(cand)) {
        strncpy_s(g_installDir, g_selfDir, _TRUNCATE);
        return;
    }

    // 2. Check standard Lucas Learning paths
    const char* defaults[] = {
        "C:\\Program Files (x86)\\Lucas Learning\\Star Wars DroidWorks",
        "C:\\Program Files\\Lucas Learning\\Star Wars DroidWorks",
        "D:\\Program Files (x86)\\Lucas Learning\\Star Wars DroidWorks",
        "D:\\Games\\Star Wars DroidWorks"
    };
    for (int i = 0; i < (int)(sizeof(defaults) / sizeof(defaults[0])); ++i) {
        _snprintf_s(cand, sizeof(cand), _TRUNCATE, "%s\\DroidWorks.exe", defaults[i]);
        if (FileExists(cand)) {
            strncpy_s(g_installDir, defaults[i], _TRUNCATE);
            return;
        }
    }

    // 3. Check registry keys
    const char* regKeys[] = {
        "SOFTWARE\\WOW6432Node\\Lucas Learning\\Star Wars DroidWorks\\1.0",
        "SOFTWARE\\Lucas Learning\\Star Wars DroidWorks\\1.0",
        "SOFTWARE\\WOW6432Node\\Lucas Learning\\Star Wars DroidWorks",
        "SOFTWARE\\Lucas Learning\\Star Wars DroidWorks"
    };
    for (int i = 0; i < (int)(sizeof(regKeys) / sizeof(regKeys[0])); ++i) {
        char regPath[MAX_PATH] = {0};
        if (TryRegistryPath(HKEY_LOCAL_MACHINE, regKeys[i], "Install Path", regPath, sizeof(regPath)) ||
            TryRegistryPath(HKEY_LOCAL_MACHINE, regKeys[i], "Path", regPath, sizeof(regPath))) {
            _snprintf_s(cand, sizeof(cand), _TRUNCATE, "%s\\DroidWorks.exe", regPath);
            if (FileExists(cand)) {
                strncpy_s(g_installDir, regPath, _TRUNCATE);
                return;
            }
        }
    }

    strncpy_s(g_installDir, defaults[0], _TRUNCATE);
}

static void RefreshDetectionStatus() {
    GetWindowTextA(g_hEditPath, g_installDir, sizeof(g_installDir));
    size_t len = strlen(g_installDir);
    while (len > 0 && (g_installDir[len - 1] == '\\' || g_installDir[len - 1] == '/' || g_installDir[len - 1] == ' ')) {
        g_installDir[--len] = 0;
    }

    char exePath[MAX_PATH];
    unsigned long ts = 0;
    _snprintf_s(exePath, sizeof(exePath), _TRUNCATE, "%s\\DroidWorks.exe", g_installDir);
    g_detectedLang = DWHD_DetectExeLanguage(exePath, &ts);

    if (g_detectedLang == -1) {
        _snprintf_s(exePath, sizeof(exePath), _TRUNCATE, "%s\\DroidWorks_FR.exe", g_installDir);
        int frAlt = DWHD_DetectExeLanguage(exePath, &ts);
        if (frAlt >= 0) g_detectedLang = frAlt;
    }

    char msg[256];
    if (g_detectedLang == 1) {
        _snprintf_s(msg, sizeof(msg), _TRUNCATE,
                    g_uiFrench
                        ? "Detecte : Star Wars DroidWorks - Edition Francaise (v1.01)"
                        : "Detected: Star Wars DroidWorks - French Edition (v1.01)");
        EnableWindow(g_hBtnInstall, TRUE);
    } else if (g_detectedLang == 0) {
        _snprintf_s(msg, sizeof(msg), _TRUNCATE,
                    g_uiFrench
                        ? "Detecte : Star Wars DroidWorks - Edition Anglaise (v1.0)"
                        : "Detected: Star Wars DroidWorks - English Edition (v1.0)");
        EnableWindow(g_hBtnInstall, TRUE);
    } else if (ts != 0) {
        _snprintf_s(msg, sizeof(msg), _TRUNCATE,
                    g_uiFrench
                        ? "DroidWorks.exe inconnu (PE timestamp 0x%08lX)"
                        : "Unknown DroidWorks.exe (PE timestamp 0x%08lX)",
                    ts);
        EnableWindow(g_hBtnInstall, FALSE);
    } else {
        _snprintf_s(msg, sizeof(msg), _TRUNCATE,
                    g_uiFrench
                        ? "DroidWorks.exe introuvable dans ce dossier."
                        : "DroidWorks.exe not found in this folder.");
        EnableWindow(g_hBtnInstall, FALSE);
    }
    SetWindowTextA(g_hDetectStatus, msg);
}

static bool FindSourceFile(const char* fileName, char* outPath, size_t outSize) {
    _snprintf_s(outPath, outSize, _TRUNCATE, "%s\\patch\\%s", g_selfDir, fileName);
    if (FileExists(outPath)) return true;
    _snprintf_s(outPath, outSize, _TRUNCATE, "%s\\%s", g_selfDir, fileName);
    if (FileExists(outPath)) return true;
    return false;
}

static bool CreateShortcutAt(const char* lnkPath, const char* targetExe, const char* workDir, const char* iconExe) {
    IShellLinkA* psl = nullptr;
    HRESULT hr = CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER,
                                  IID_IShellLinkA, (LPVOID*)&psl);
    if (FAILED(hr) || !psl) return false;

    psl->SetPath(targetExe);
    psl->SetWorkingDirectory(workDir);
    psl->SetDescription("Star Wars: DroidWorks HD");
    if (iconExe && FileExists(iconExe)) {
        psl->SetIconLocation(iconExe, 0);
    }

    IPersistFile* ppf = nullptr;
    bool ok = false;
    if (SUCCEEDED(psl->QueryInterface(IID_IPersistFile, (LPVOID*)&ppf)) && ppf) {
        WCHAR wLnk[MAX_PATH];
        MultiByteToWideChar(CP_ACP, 0, lnkPath, -1, wLnk, MAX_PATH);
        ok = SUCCEEDED(ppf->Save(wLnk, TRUE));
        ppf->Release();
    }
    psl->Release();
    return ok;
}

static bool CreateDesktopShortcut(const char* targetExe, const char* workDir, const char* iconExe) {
    char desktop[MAX_PATH] = {0};
    if (FAILED(SHGetFolderPathA(nullptr, CSIDL_DESKTOPDIRECTORY, nullptr, 0, desktop))) return false;

    char lnkPath[MAX_PATH];
    _snprintf_s(lnkPath, sizeof(lnkPath), _TRUNCATE, "%s\\Star Wars DroidWorks HD.lnk", desktop);
    return CreateShortcutAt(lnkPath, targetExe, workDir, iconExe);
}

static void EnsureStartMenuShortcut(const char* targetExe, const char* workDir, const char* iconExe) {
    const int csidls[2] = { CSIDL_COMMON_PROGRAMS, CSIDL_PROGRAMS };
    bool created = false;
    for (int i = 0; i < 2; ++i) {
        char base[MAX_PATH] = {0};
        if (FAILED(SHGetFolderPathA(nullptr, csidls[i], nullptr, 0, base))) continue;

        char dir1[MAX_PATH], dir2[MAX_PATH], lnkPath[MAX_PATH];
        _snprintf_s(dir1, sizeof(dir1), _TRUNCATE, "%s\\Lucas Learning", base);
        _snprintf_s(dir2, sizeof(dir2), _TRUNCATE, "%s\\Lucas Learning\\Star Wars DroidWorks", base);
        _snprintf_s(lnkPath, sizeof(lnkPath), _TRUNCATE, "%s\\Star Wars DroidWorks.lnk", dir2);

        // If an old shortcut already exists here, always update it; otherwise create in All Users first, else Current User
        if (FileExists(lnkPath) || !created) {
            CreateDirectoryA(dir1, nullptr);
            CreateDirectoryA(dir2, nullptr);
            if (CreateShortcutAt(lnkPath, targetExe, workDir, iconExe)) {
                created = true;
            }
        }
    }
}

static bool CopyDirectoryFiles(const char* srcDir, const char* dstDir) {
    char search[MAX_PATH];
    _snprintf_s(search, sizeof(search), _TRUNCATE, "%s\\*", srcDir);
    WIN32_FIND_DATAA fd = {};
    HANDLE hFind = FindFirstFileA(search, &fd);
    if (hFind == INVALID_HANDLE_VALUE) return false;
    CreateDirectoryA(dstDir, nullptr);
    bool any = false;
    do {
        if (fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) continue;
        char s[MAX_PATH], d[MAX_PATH];
        _snprintf_s(s, sizeof(s), _TRUNCATE, "%s\\%s", srcDir, fd.cFileName);
        _snprintf_s(d, sizeof(d), _TRUNCATE, "%s\\%s", dstDir, fd.cFileName);
        if (!FileExists(d)) {
            if (CopyFileA(s, d, TRUE)) any = true;
        }
    } while (FindNextFileA(hFind, &fd));
    FindClose(hFind);
    return any;
}

// Copies dwCD.gob (+ Movie\) from any mounted CD/ISO drive if missing in install dir (enables full No-CD)
static bool TryAutoCopyNoCdData(const char* installDir) {
    char dstGob[MAX_PATH];
    _snprintf_s(dstGob, sizeof(dstGob), _TRUNCATE, "%s\\dwCD.gob", installDir);
    if (FileExists(dstGob)) return true;

    DWORD drives = GetLogicalDrives();
    for (int d = 0; d < 26; ++d) {
        if (!(drives & (1u << d))) continue;
        char roots[2][MAX_PATH];
        _snprintf_s(roots[0], sizeof(roots[0]), _TRUNCATE, "%c:", 'A' + d);
        _snprintf_s(roots[1], sizeof(roots[1]), _TRUNCATE, "%c:\\DroidWorks", 'A' + d);
        for (int r = 0; r < 2; ++r) {
            char srcGob[MAX_PATH];
            _snprintf_s(srcGob, sizeof(srcGob), _TRUNCATE, "%s\\dwCD.gob", roots[r]);
            if (FileExists(srcGob)) {
                if (CopyFileA(srcGob, dstGob, FALSE)) {
                    char srcMov[MAX_PATH], dstMov[MAX_PATH];
                    _snprintf_s(srcMov, sizeof(srcMov), _TRUNCATE, "%s\\Movie", roots[r]);
                    _snprintf_s(dstMov, sizeof(dstMov), _TRUNCATE, "%s\\Movie", installDir);
                    CopyDirectoryFiles(srcMov, dstMov);
                    return true;
                }
            }
        }
    }
    return false;
}

// Validates that a candidate steam_api.dll is 32-bit x86 and exports the flat C API we use
static bool IsCompatibleSteamApi32(const char* dllPath) {
    HANDLE hFile = CreateFileA(dllPath, GENERIC_READ, FILE_SHARE_READ, nullptr,
                               OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (hFile == INVALID_HANDLE_VALUE) return false;
    DWORD sz = GetFileSize(hFile, nullptr);
    if (sz == INVALID_FILE_SIZE || sz < 65536 || sz > 2 * 1024 * 1024) {
        CloseHandle(hFile);
        return false;
    }
    std::vector<char> buf(sz);
    DWORD read = 0;
    bool ok = ReadFile(hFile, buf.data(), sz, &read, nullptr) && read == sz;
    CloseHandle(hFile);
    if (!ok) return false;

    const IMAGE_DOS_HEADER* dos = (const IMAGE_DOS_HEADER*)buf.data();
    if (dos->e_magic != IMAGE_DOS_SIGNATURE || (DWORD)dos->e_lfanew + sizeof(IMAGE_NT_HEADERS32) > sz) {
        return false;
    }
    const IMAGE_NT_HEADERS32* nt = (const IMAGE_NT_HEADERS32*)(buf.data() + dos->e_lfanew);
    if (nt->Signature != IMAGE_NT_SIGNATURE || nt->FileHeader.Machine != IMAGE_FILE_MACHINE_I386) {
        return false;
    }

    auto hasStr = [&](const char* needle) -> bool {
        size_t nlen = strlen(needle);
        for (size_t i = 0; i + nlen <= sz; ++i) {
            if (memcmp(buf.data() + i, needle, nlen) == 0) return true;
        }
        return false;
    };

    return hasStr("SteamAPI_ISteamNetworking_SendP2PPacket") &&
           hasStr("SteamAPI_ISteamFriends_GetPersonaName") &&
           (hasStr("SteamAPI_InitFlat") || hasStr("SteamAPI_Init"));
}

static bool FindSteamApiInDir(const char* dir, int depth, char* outPath, size_t outSz) {
    if (depth < 0) return false;
    char direct[MAX_PATH];
    _snprintf_s(direct, sizeof(direct), _TRUNCATE, "%s\\steam_api.dll", dir);
    if (FileExists(direct) && IsCompatibleSteamApi32(direct)) {
        strncpy_s(outPath, outSz, direct, _TRUNCATE);
        return true;
    }
    if (depth == 0) return false;

    char search[MAX_PATH];
    _snprintf_s(search, sizeof(search), _TRUNCATE, "%s\\*", dir);
    WIN32_FIND_DATAA fd = {};
    HANDLE hFind = FindFirstFileA(search, &fd);
    if (hFind == INVALID_HANDLE_VALUE) return false;

    bool found = false;
    do {
        if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) continue;
        if (fd.cFileName[0] == '.') continue;
        char sub[MAX_PATH];
        _snprintf_s(sub, sizeof(sub), _TRUNCATE, "%s\\%s", dir, fd.cFileName);
        if (FindSteamApiInDir(sub, depth - 1, outPath, outSz)) {
            found = true;
            break;
        }
    } while (FindNextFileA(hFind, &fd));
    FindClose(hFind);
    return found;
}

static void ParseSteamLibraryFoldersVdf(const char* steamRoot, std::vector<std::string>& outLibs) {
    char vdfPath[MAX_PATH];
    _snprintf_s(vdfPath, sizeof(vdfPath), _TRUNCATE, "%s\\steamapps\\libraryfolders.vdf", steamRoot);
    FILE* f = nullptr;
    if (fopen_s(&f, vdfPath, "rb") != 0 || !f) return;
    char line[512];
    while (fgets(line, sizeof(line), f)) {
        const char* p = strstr(line, "\"path\"");
        if (!p) continue;
        p += 6;
        const char* q1 = strchr(p, '"');
        if (!q1) continue;
        const char* q2 = strchr(q1 + 1, '"');
        if (!q2) continue;
        std::string raw(q1 + 1, (size_t)(q2 - (q1 + 1)));
        std::string norm;
        for (size_t i = 0; i < raw.size(); ++i) {
            if (raw[i] == '\\' && i + 1 < raw.size() && raw[i + 1] == '\\') {
                norm.push_back('\\');
                ++i;
            } else if (raw[i] == '/') {
                norm.push_back('\\');
            } else {
                norm.push_back(raw[i]);
            }
        }
        if (!norm.empty()) outLibs.push_back(norm);
    }
    fclose(f);
}

// Auto-locates a compatible 32-bit steam_api.dll from the user's local Steam library
static bool TryAutoCopySteamApiDll(const char* installDir) {
    char dstDll[MAX_PATH];
    _snprintf_s(dstDll, sizeof(dstDll), _TRUNCATE, "%s\\steam_api.dll", installDir);
    if (FileExists(dstDll)) return true;

    std::vector<std::string> steamRoots;
    char regBuf[MAX_PATH] = {};
    if (TryRegistryPath(HKEY_CURRENT_USER, "Software\\Valve\\Steam", "SteamPath", regBuf, sizeof(regBuf))) {
        for (char* c = regBuf; *c; ++c) if (*c == '/') *c = '\\';
        steamRoots.push_back(regBuf);
    }
    if (TryRegistryPath(HKEY_LOCAL_MACHINE, "SOFTWARE\\WOW6432Node\\Valve\\Steam", "InstallPath", regBuf, sizeof(regBuf))) {
        steamRoots.push_back(regBuf);
    }
    if (TryRegistryPath(HKEY_LOCAL_MACHINE, "SOFTWARE\\Valve\\Steam", "InstallPath", regBuf, sizeof(regBuf))) {
        steamRoots.push_back(regBuf);
    }
    steamRoots.push_back("C:\\Program Files (x86)\\Steam");
    steamRoots.push_back("D:\\SteamLibrary");
    steamRoots.push_back("E:\\SteamLibrary");

    std::vector<std::string> libraries;
    for (const auto& r : steamRoots) {
        libraries.push_back(r);
        ParseSteamLibraryFoldersVdf(r.c_str(), libraries);
    }

    char foundDll[MAX_PATH] = {};
    for (const auto& lib : libraries) {
        char commonDir[MAX_PATH];
        _snprintf_s(commonDir, sizeof(commonDir), _TRUNCATE, "%s\\steamapps\\common", lib.c_str());
        DWORD attr = GetFileAttributesA(commonDir);
        if (attr == INVALID_FILE_ATTRIBUTES || !(attr & FILE_ATTRIBUTE_DIRECTORY)) continue;
        if (FindSteamApiInDir(commonDir, 3, foundDll, sizeof(foundDll))) {
            if (CopyFileA(foundDll, dstDll, FALSE)) {
                return true;
            }
        }
    }
    return false;
}

static bool WriteEmbeddedResource(int resId, const char* dstPath, DWORD* outErr) {
    if (outErr) *outErr = 0;
    HRSRC hRes = FindResourceA(nullptr, MAKEINTRESOURCEA(resId), RT_RCDATA);
    if (!hRes) { if (outErr) *outErr = ERROR_RESOURCE_DATA_NOT_FOUND; return false; }
    DWORD sz = SizeofResource(nullptr, hRes);
    HGLOBAL hMem = LoadResource(nullptr, hRes);
    if (!hMem || sz == 0) { if (outErr) *outErr = ERROR_RESOURCE_DATA_NOT_FOUND; return false; }
    const void* data = LockResource(hMem);
    if (!data) { if (outErr) *outErr = ERROR_RESOURCE_DATA_NOT_FOUND; return false; }

    HANDLE hOut = CreateFileA(dstPath, GENERIC_WRITE, 0, nullptr,
                              CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (hOut == INVALID_HANDLE_VALUE) {
        if (outErr) *outErr = GetLastError();
        return false;
    }
    DWORD written = 0;
    BOOL ok = WriteFile(hOut, data, sz, &written, nullptr) && written == sz;
    if (!ok && outErr) *outErr = GetLastError();
    CloseHandle(hOut);
    return ok != FALSE;
}

static bool InstallOverlayFile(const char* fileName, int resId, const char* dstPath, bool overwrite, DWORD* outErr) {
    if (outErr) *outErr = 0;
    if (!overwrite && FileExists(dstPath)) return true;

    char src[MAX_PATH];
    if (FindSourceFile(fileName, src, sizeof(src))) {
        if (CopyFileA(src, dstPath, overwrite ? FALSE : TRUE)) return true;
        if (outErr) *outErr = GetLastError();
        return false;
    }
    return WriteEmbeddedResource(resId, dstPath, outErr);
}

static void DoInstall(HWND hwnd) {
    RefreshDetectionStatus();
    if (g_detectedLang < 0) return;

    struct OverlayItem { const char* name; int resId; };
    const OverlayItem required[] = {
        { "ddraw.dll",              IDR_PATCH_DDRAW    },
        { "DroidWorksLauncher.exe", IDR_PATCH_LAUNCHER }
    };
    char dst[MAX_PATH];

    for (int i = 0; i < 2; ++i) {
        _snprintf_s(dst, sizeof(dst), _TRUNCATE, "%s\\%s", g_installDir, required[i].name);
        DWORD errCode = 0;
        if (!InstallOverlayFile(required[i].name, required[i].resId, dst, true, &errCode)) {
            char err[512];
            _snprintf_s(err, sizeof(err), _TRUNCATE,
                        g_uiFrench
                            ? "Impossible d'installer %s\n(Erreur Windows %lu)\n\nSi le jeu est dans Program Files, lancez l'installateur en tant qu'administrateur."
                            : "Unable to install %s\n(Windows Error %lu)\n\nIf the game is in Program Files, run the installer as Administrator.",
                        dst, errCode);
            MessageBoxA(hwnd, err, "DroidWorks HD Installer", MB_OK | MB_ICONERROR);
            return;
        }
    }

    // Install DroidWorksHD.ini only if not already present (preserve existing user config)
    _snprintf_s(dst, sizeof(dst), _TRUNCATE, "%s\\DroidWorksHD.ini", g_installDir);
    InstallOverlayFile("DroidWorksHD.ini", IDR_PATCH_INI, dst, false, nullptr);

    // Ensure Language=auto so the launcher/DLL always follow the installed game
    WritePrivateProfileStringA("Gameplay", "Language", "auto", dst);

    _snprintf_s(dst, sizeof(dst), _TRUNCATE, "%s\\LISEZMOI_FR.txt", g_installDir);
    InstallOverlayFile("LISEZMOI_FR.txt", IDR_PATCH_README, dst, true, nullptr);

    // Replace classic Launch.exe (backing up to Launch_orig.exe once) so ALL existing
    // Windows Start Menu / Autorun shortcuts automatically open DroidWorksLauncher.exe!
    char launcherExe[MAX_PATH];
    _snprintf_s(launcherExe, sizeof(launcherExe), _TRUNCATE, "%s\\DroidWorksLauncher.exe", g_installDir);
    char origLaunch[MAX_PATH], bakLaunch[MAX_PATH];
    _snprintf_s(origLaunch, sizeof(origLaunch), _TRUNCATE, "%s\\Launch.exe", g_installDir);
    _snprintf_s(bakLaunch, sizeof(bakLaunch), _TRUNCATE, "%s\\Launch_orig.exe", g_installDir);
    if (FileExists(origLaunch) && !FileExists(bakLaunch)) {
        CopyFileA(origLaunch, bakLaunch, TRUE);
    }
    CopyFileA(launcherExe, origLaunch, FALSE);

    // Ensure Player\ folder and DroidWorksHD.ini are writable by standard users
    // (prevents UAC VirtualStore split when installed in Program Files (x86)!)
    char playerDir[MAX_PATH];
    _snprintf_s(playerDir, sizeof(playerDir), _TRUNCATE, "%s\\Player", g_installDir);
    CreateDirectoryA(playerDir, nullptr);
    auto grantUsersWrite = [](const char* targetPath) {
        char cmd[MAX_PATH * 2];
        _snprintf_s(cmd, sizeof(cmd), _TRUNCATE,
                    "icacls \"%s\" /grant *S-1-5-32-545:(OI)(CI)M /Q", targetPath);
        STARTUPINFOA si = {}; si.cb = sizeof(si); si.dwFlags = STARTF_USESHOWWINDOW; si.wShowWindow = SW_HIDE;
        PROCESS_INFORMATION pi = {};
        if (CreateProcessA(nullptr, cmd, nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) {
            WaitForSingleObject(pi.hProcess, 3000);
            CloseHandle(pi.hThread);
            CloseHandle(pi.hProcess);
        }
    };
    grantUsersWrite(playerDir);
    char iniAclPath[MAX_PATH];
    _snprintf_s(iniAclPath, sizeof(iniAclPath), _TRUNCATE, "%s\\DroidWorksHD.ini", g_installDir);
    {
        char cmd[MAX_PATH * 2];
        _snprintf_s(cmd, sizeof(cmd), _TRUNCATE,
                    "icacls \"%s\" /grant *S-1-5-32-545:M /Q", iniAclPath);
        STARTUPINFOA si = {}; si.cb = sizeof(si); si.dwFlags = STARTF_USESHOWWINDOW; si.wShowWindow = SW_HIDE;
        PROCESS_INFORMATION pi = {};
        if (CreateProcessA(nullptr, cmd, nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) {
            WaitForSingleObject(pi.hProcess, 3000);
            CloseHandle(pi.hThread);
            CloseHandle(pi.hProcess);
        }
    }

    // Resolve real game EXE for the authentic Star Wars: DroidWorks icon
    char iconExe[MAX_PATH];
    _snprintf_s(iconExe, sizeof(iconExe), _TRUNCATE, "%s\\DroidWorks.exe", g_installDir);
    if (!FileExists(iconExe)) {
        _snprintf_s(iconExe, sizeof(iconExe), _TRUNCATE, "%s\\DroidWorks_FR.exe", g_installDir);
    }

    // Create or update Windows Start Menu shortcut with the real game icon
    EnsureStartMenuShortcut(launcherExe, g_installDir, iconExe);

    if (SendMessageA(g_hChkShortcut, BM_GETCHECK, 0, 0) == BST_CHECKED) {
        CreateDesktopShortcut(launcherExe, g_installDir, iconExe);
    }

    bool hasNoCd = TryAutoCopyNoCdData(g_installDir);
    bool hasSteamDll = TryAutoCopySteamApiDll(g_installDir);
    if (hasNoCd && hasSteamDll) {
        SetWindowTextA(g_hActionStatus,
                       g_uiFrench
                           ? "Patch + No-CD + Steam Spacewar + raccourcis installes !"
                           : "Patch + No-CD + Steam Spacewar + shortcuts installed!");
    } else if (hasNoCd) {
        SetWindowTextA(g_hActionStatus,
                       g_uiFrench
                           ? "Patch + No-CD + raccourcis installes avec succes !"
                           : "Patch + No-CD + shortcuts installed successfully!");
    } else if (hasSteamDll) {
        SetWindowTextA(g_hActionStatus,
                       g_uiFrench
                           ? "Patch + Steam Spacewar installes ! (No-CD: copiez dwCD.gob)"
                           : "Patch + Steam Spacewar installed! (No-CD: copy dwCD.gob)");
    } else {
        SetWindowTextA(g_hActionStatus,
                       g_uiFrench
                           ? "Patch installe ! (Astuce No-CD : copiez dwCD.gob du CD dans ce dossier)"
                           : "Patch installed! (No-CD tip: copy dwCD.gob from the CD into this folder)");
    }
    EnableWindow(g_hBtnLaunch, TRUE);
}

static void BrowseForFolder(HWND hwnd) {
    IFileOpenDialog* pDlg = nullptr;
    HRESULT hr = CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER,
                                  IID_PPV_ARGS(&pDlg));
    if (SUCCEEDED(hr) && pDlg) {
        DWORD opts = 0;
        if (SUCCEEDED(pDlg->GetOptions(&opts))) {
            pDlg->SetOptions(opts | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM | FOS_PATHMUSTEXIST);
        }
        pDlg->SetTitle(g_uiFrench
                           ? L"Selectionnez le dossier d'installation de Star Wars DroidWorks"
                           : L"Select the Star Wars DroidWorks installation folder");

        // Pre-open at the currently entered folder if it exists
        if (g_installDir[0]) {
            WCHAR wInit[MAX_PATH] = {};
            MultiByteToWideChar(CP_ACP, 0, g_installDir, -1, wInit, MAX_PATH);
            IShellItem* pInitItem = nullptr;
            if (SUCCEEDED(SHCreateItemFromParsingName(wInit, nullptr, IID_PPV_ARGS(&pInitItem))) && pInitItem) {
                pDlg->SetFolder(pInitItem);
                pInitItem->Release();
            }
        }

        if (SUCCEEDED(pDlg->Show(hwnd))) {
            IShellItem* pItem = nullptr;
            if (SUCCEEDED(pDlg->GetResult(&pItem)) && pItem) {
                PWSTR pszPath = nullptr;
                if (SUCCEEDED(pItem->GetDisplayName(SIGDN_FILESYSPATH, &pszPath)) && pszPath) {
                    char pathA[MAX_PATH] = {};
                    WideCharToMultiByte(CP_ACP, 0, pszPath, -1, pathA, MAX_PATH, nullptr, nullptr);
                    if (pathA[0]) {
                        SetWindowTextA(g_hEditPath, pathA);
                        RefreshDetectionStatus();
                    }
                    CoTaskMemFree(pszPath);
                }
                pItem->Release();
            }
        }
        pDlg->Release();
        return;
    }

    // Fallback to legacy dialog only if IFileOpenDialog is unavailable
    BROWSEINFOA bi = {};
    bi.hwndOwner = hwnd;
    bi.lpszTitle = g_uiFrench
                       ? "Selectionnez le dossier d'installation de Star Wars DroidWorks"
                       : "Select the Star Wars DroidWorks installation folder";
    bi.ulFlags = BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE;
    LPITEMIDLIST pidl = SHBrowseForFolderA(&bi);
    if (pidl) {
        char path[MAX_PATH];
        if (SHGetPathFromIDListA(pidl, path)) {
            SetWindowTextA(g_hEditPath, path);
            RefreshDetectionStatus();
        }
        CoTaskMemFree(pidl);
    }
}

static bool PickImageFile(HWND hwnd, char* outPath, size_t outSz) {
    outPath[0] = 0;
    IFileOpenDialog* pDlg = nullptr;
    HRESULT hr = CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER,
                                  IID_PPV_ARGS(&pDlg));
    if (FAILED(hr) || !pDlg) return false;

    COMDLG_FILTERSPEC filters[2] = {
        { g_uiFrench ? L"Archive / Image CD DroidWorks (*.zip;*.bin;*.iso;*.cue)"
                     : L"DroidWorks Archive / CD Image (*.zip;*.bin;*.iso;*.cue)",
          L"*.zip;*.bin;*.iso;*.cue" },
        { g_uiFrench ? L"Tous les fichiers (*.*)" : L"All files (*.*)", L"*.*" }
    };
    pDlg->SetFileTypes(2, filters);
    pDlg->SetTitle(g_uiFrench
                       ? L"Selectionnez l'archive .zip (ou .bin / .iso / .cue) de Star Wars DroidWorks"
                       : L"Select the Star Wars DroidWorks .zip archive (or .bin / .iso / .cue)");

    bool picked = false;
    if (SUCCEEDED(pDlg->Show(hwnd))) {
        IShellItem* pItem = nullptr;
        if (SUCCEEDED(pDlg->GetResult(&pItem)) && pItem) {
            PWSTR pszPath = nullptr;
            if (SUCCEEDED(pItem->GetDisplayName(SIGDN_FILESYSPATH, &pszPath)) && pszPath) {
                WideCharToMultiByte(CP_ACP, 0, pszPath, -1, outPath, (int)outSz, nullptr, nullptr);
                picked = (outPath[0] != 0);
                CoTaskMemFree(pszPath);
            }
            pItem->Release();
        }
    }
    pDlg->Release();
    return picked;
}

static bool PickDestFolder(HWND hwnd, const char* initialDir, char* outPath, size_t outSz) {
    outPath[0] = 0;
    IFileOpenDialog* pDlg = nullptr;
    HRESULT hr = CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER,
                                  IID_PPV_ARGS(&pDlg));
    if (FAILED(hr) || !pDlg) return false;

    DWORD opts = 0;
    if (SUCCEEDED(pDlg->GetOptions(&opts))) {
        pDlg->SetOptions(opts | FOS_PICKFOLDERS | FOS_FORCEFILESYSTEM);
    }
    pDlg->SetTitle(g_uiFrench
                       ? L"Choisissez le dossier ou installer Star Wars DroidWorks"
                       : L"Choose where to install Star Wars DroidWorks");

    if (initialDir && initialDir[0]) {
        WCHAR wInit[MAX_PATH] = {};
        MultiByteToWideChar(CP_ACP, 0, initialDir, -1, wInit, MAX_PATH);
        IShellItem* pInitItem = nullptr;
        if (SUCCEEDED(SHCreateItemFromParsingName(wInit, nullptr, IID_PPV_ARGS(&pInitItem))) && pInitItem) {
            pDlg->SetFolder(pInitItem);
            pInitItem->Release();
        }
    }

    bool picked = false;
    if (SUCCEEDED(pDlg->Show(hwnd))) {
        IShellItem* pItem = nullptr;
        if (SUCCEEDED(pDlg->GetResult(&pItem)) && pItem) {
            PWSTR pszPath = nullptr;
            if (SUCCEEDED(pItem->GetDisplayName(SIGDN_FILESYSPATH, &pszPath)) && pszPath) {
                WideCharToMultiByte(CP_ACP, 0, pszPath, -1, outPath, (int)outSz, nullptr, nullptr);
                picked = (outPath[0] != 0);
                CoTaskMemFree(pszPath);
            }
            pItem->Release();
        }
    }
    pDlg->Release();
    return picked;
}

struct IsoExtractJob {
    HWND hwnd;
    char imagePath[MAX_PATH];
    char destDir[MAX_PATH];
};

struct IsoDoneResult {
    bool ok;
    char destDir[MAX_PATH];
    char errorMsg[256];
};

static void IsoProgressCallback(const char* statusText, int /*percent*/, void* userData) {
    HWND hwnd = (HWND)userData;
    if (!IsWindow(hwnd) || !statusText) return;
    char* copy = _strdup(statusText);
    if (copy) PostMessageA(hwnd, WM_DWHD_ISO_PROGRESS, 0, (LPARAM)copy);
}

static DWORD WINAPI IsoExtractThread(LPVOID param) {
    IsoExtractJob* job = (IsoExtractJob*)param;
    IsoDoneResult* res = new IsoDoneResult();
    ZeroMemory(res, sizeof(*res));
    strncpy_s(res->destDir, job->destDir, _TRUNCATE);

    res->ok = DWHD::ExtractDroidWorksFromImage(
        job->imagePath, job->destDir, g_uiFrench,
        IsoProgressCallback, (void*)job->hwnd,
        res->errorMsg, sizeof(res->errorMsg));

    HWND hwnd = job->hwnd;
    delete job;
    if (IsWindow(hwnd)) {
        PostMessageA(hwnd, WM_DWHD_ISO_DONE, 0, (LPARAM)res);
    } else {
        delete res;
    }
    return 0;
}

static void StartInstallFromImage(HWND hwnd) {
    if (g_extracting) return;

    char imgPath[MAX_PATH] = {};
    if (!PickImageFile(hwnd, imgPath, sizeof(imgPath))) return;

    const char* defaultRoot = "C:\\Program Files (x86)";
    if (GetFileAttributesA("C:\\Program Files (x86)\\Lucas Learning\\Star Wars DroidWorks") != INVALID_FILE_ATTRIBUTES) {
        defaultRoot = "C:\\Program Files (x86)\\Lucas Learning\\Star Wars DroidWorks";
    } else if (GetFileAttributesA("C:\\Program Files (x86)\\Lucas Learning") != INVALID_FILE_ATTRIBUTES) {
        defaultRoot = "C:\\Program Files (x86)\\Lucas Learning";
    } else if (GetFileAttributesA("C:\\Program Files (x86)") == INVALID_FILE_ATTRIBUTES) {
        defaultRoot = "C:\\Program Files";
    }

    char chosenDir[MAX_PATH] = {};
    if (!PickDestFolder(hwnd, defaultRoot, chosenDir, sizeof(chosenDir))) return;

    size_t len = strlen(chosenDir);
    while (len > 3 && (chosenDir[len - 1] == '\\' || chosenDir[len - 1] == '/')) chosenDir[--len] = 0;

    char finalDir[MAX_PATH];
    if (_stricmp(chosenDir, "C:\\Program Files (x86)") == 0 ||
        _stricmp(chosenDir, "C:\\Program Files") == 0) {
        _snprintf_s(finalDir, sizeof(finalDir), _TRUNCATE, "%s\\Lucas Learning\\Star Wars DroidWorks", chosenDir);
    } else if (strstr(chosenDir, "DroidWorks") == nullptr && strstr(chosenDir, "droidworks") == nullptr &&
               strstr(chosenDir, "Droid Works") == nullptr) {
        if (len > 0 && chosenDir[len - 1] == '\\') {
            _snprintf_s(finalDir, sizeof(finalDir), _TRUNCATE, "%sStar Wars DroidWorks", chosenDir);
        } else {
            _snprintf_s(finalDir, sizeof(finalDir), _TRUNCATE, "%s\\Star Wars DroidWorks", chosenDir);
        }
    } else {
        strncpy_s(finalDir, chosenDir, _TRUNCATE);
    }

    g_extracting = true;
    EnableWindow(g_hBtnFromIso, FALSE);
    EnableWindow(g_hBtnInstall, FALSE);
    EnableWindow(g_hBtnLaunch, FALSE);
    SetWindowTextA(g_hActionStatus,
                   g_uiFrench ? "Installation du jeu depuis l'image CD en cours..."
                              : "Installing game from CD image...");

    IsoExtractJob* job = new IsoExtractJob();
    job->hwnd = hwnd;
    strncpy_s(job->imagePath, imgPath, _TRUNCATE);
    strncpy_s(job->destDir, finalDir, _TRUNCATE);
    HANDLE hThread = CreateThread(nullptr, 0, IsoExtractThread, job, 0, nullptr);
    if (hThread) {
        CloseHandle(hThread);
    } else {
        delete job;
        g_extracting = false;
        EnableWindow(g_hBtnFromIso, TRUE);
        RefreshDetectionStatus();
    }
}

static void LaunchPatchedGame(HWND hwnd) {
    char launcherExe[MAX_PATH];
    _snprintf_s(launcherExe, sizeof(launcherExe), _TRUNCATE, "%s\\DroidWorksLauncher.exe", g_installDir);
    STARTUPINFOA si = {};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi = {};
    if (CreateProcessA(launcherExe, nullptr, nullptr, nullptr, FALSE, 0, nullptr, g_installDir, &si, &pi)) {
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
        PostQuitMessage(0);
    } else {
        MessageBoxA(hwnd,
                    g_uiFrench ? "Impossible de lancer DroidWorksLauncher.exe." : "Unable to launch DroidWorksLauncher.exe.",
                    "DroidWorks HD Installer", MB_OK | MB_ICONERROR);
    }
}

static void RefreshUiLanguage(HWND hwnd) {
    SetWindowTextA(hwnd, g_uiFrench
                             ? "Star Wars: DroidWorks HD - Installateur"
                             : "Star Wars: DroidWorks HD - Installer");
    char sub[128];
    _snprintf_s(sub, sizeof(sub), _TRUNCATE,
                g_uiFrench
                    ? "Installateur / Patcher v%s  (Auto-detection FR / EN)"
                    : "Installer / Patcher v%s  (Auto-detect FR / EN)",
                DWHD_VERSION);
    if (g_hLblSub) SetWindowTextA(g_hLblSub, sub);
    if (g_hLblFolder) SetWindowTextA(g_hLblFolder, g_uiFrench ? "Dossier du jeu original :" : "Original game folder:");
    if (g_hBtnBrowse) SetWindowTextA(g_hBtnBrowse, g_uiFrench ? "Parcourir..." : "Browse...");
    if (g_hBtnFromIso) SetWindowTextA(g_hBtnFromIso,
                                      g_uiFrench
                                          ? "Je n'ai pas encore le jeu (Installer depuis .zip / .bin / .iso)..."
                                          : "I don't have the game yet (Install from .zip / .bin / .iso)...");
    if (g_hChkShortcut) SetWindowTextA(g_hChkShortcut,
                                       g_uiFrench
                                           ? "Creer un raccourci sur le Bureau"
                                           : "Create a Desktop shortcut");
    if (g_hBtnInstall) SetWindowTextA(g_hBtnInstall, g_uiFrench ? "INSTALLER / PATCHER" : "INSTALL / PATCH");
    if (g_hBtnLaunch) SetWindowTextA(g_hBtnLaunch, g_uiFrench ? "Lancer le jeu" : "Launch game");
    if (g_hBtnUpdate) SetWindowTextA(g_hBtnUpdate, g_uiFrench ? "Telecharger" : "Download");
    RefreshDetectionStatus();
}

static LRESULT CALLBACK InstallerWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
        case WM_CREATE: {
            g_bgBrush = CreateSolidBrush(RGB(14, 20, 32));
            g_editBrush = CreateSolidBrush(RGB(24, 34, 52));
            g_fontTitle  = CreateFontA(22, 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, "Segoe UI");
            g_fontBold   = CreateFontA(15, 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, "Segoe UI");
            g_fontNormal = CreateFontA(14, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, "Segoe UI");
            g_fontSmall  = CreateFontA(13, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, "Segoe UI");

            auto mkLabel = [&](const char* txt, int x, int y, int w, int h, HFONT f, int style = 0) {
                HWND ctl = CreateWindowA("STATIC", txt, WS_CHILD | WS_VISIBLE | style,
                                         x, y, w, h, hwnd, nullptr, nullptr, nullptr);
                SendMessageA(ctl, WM_SETFONT, (WPARAM)f, TRUE);
                return ctl;
            };

            mkLabel("STAR WARS : DROIDWORKS HD", 20, 14, 480, 26, g_fontTitle, SS_CENTER);
            char sub[128];
            _snprintf_s(sub, sizeof(sub), _TRUNCATE,
                        g_uiFrench
                            ? "Installateur / Patcher v%s  (Auto-detection FR / EN)"
                            : "Installer / Patcher v%s  (Auto-detect FR / EN)",
                        DWHD_VERSION);
            g_hLblSub = mkLabel(sub, 20, 42, 480, 20, g_fontSmall, SS_CENTER);

            g_hLblFolder = mkLabel(g_uiFrench ? "Dossier du jeu original :" : "Original game folder:",
                                   24, 74, 300, 20, g_fontBold);

            g_hChkFrench = CreateWindowA("BUTTON", "Francais",
                                         WS_CHILD | WS_VISIBLE | BS_AUTOCHECKBOX,
                                         418, 72, 80, 22, hwnd, (HMENU)ID_CHK_FRENCH, nullptr, nullptr);
            SendMessageA(g_hChkFrench, WM_SETFONT, (WPARAM)g_fontSmall, TRUE);

            g_hEditPath = CreateWindowExA(WS_EX_CLIENTEDGE, "EDIT", g_installDir,
                                          WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL,
                                          24, 98, 372, 26, hwnd, (HMENU)ID_EDIT_PATH, nullptr, nullptr);
            SendMessageA(g_hEditPath, WM_SETFONT, (WPARAM)g_fontNormal, TRUE);

            g_hBtnBrowse = CreateWindowA("BUTTON", g_uiFrench ? "Parcourir..." : "Browse...",
                                         WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                                         404, 97, 92, 28, hwnd, (HMENU)ID_BTN_BROWSE, nullptr, nullptr);
            SendMessageA(g_hBtnBrowse, WM_SETFONT, (WPARAM)g_fontNormal, TRUE);

            g_hDetectStatus = mkLabel("", 24, 134, 472, 22, g_fontSmall);

            g_hBtnFromIso = CreateWindowA(
                "BUTTON",
                g_uiFrench
                    ? "Je n'ai pas encore le jeu (Installer depuis .zip / .bin / .iso)..."
                    : "I don't have the game yet (Install from .zip / .bin / .iso)...",
                WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                24, 162, 472, 28, hwnd, (HMENU)ID_BTN_FROM_ISO, nullptr, nullptr);
            SendMessageA(g_hBtnFromIso, WM_SETFONT, (WPARAM)g_fontNormal, TRUE);

            g_hChkShortcut = CreateWindowA("BUTTON",
                                           g_uiFrench
                                               ? "Creer un raccourci sur le Bureau"
                                               : "Create a Desktop shortcut",
                                           WS_CHILD | WS_VISIBLE | BS_AUTOCHECKBOX,
                                           24, 198, 320, 22, hwnd, (HMENU)ID_CHK_SHORTCUT, nullptr, nullptr);
            SendMessageA(g_hChkShortcut, WM_SETFONT, (WPARAM)g_fontNormal, TRUE);
            SendMessageA(g_hChkShortcut, BM_SETCHECK, BST_CHECKED, 0);

            g_hBtnInstall = CreateWindowA("BUTTON",
                                          g_uiFrench ? "INSTALLER / PATCHER" : "INSTALL / PATCH",
                                          WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON | BS_DEFPUSHBUTTON,
                                          24, 230, 250, 40, hwnd, (HMENU)ID_BTN_INSTALL, nullptr, nullptr);
            SendMessageA(g_hBtnInstall, WM_SETFONT, (WPARAM)g_fontBold, TRUE);

            g_hBtnLaunch = CreateWindowA("BUTTON",
                                         g_uiFrench ? "Lancer le jeu" : "Launch game",
                                         WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON | WS_DISABLED,
                                         290, 230, 206, 40, hwnd, (HMENU)ID_BTN_LAUNCH, nullptr, nullptr);
            SendMessageA(g_hBtnLaunch, WM_SETFONT, (WPARAM)g_fontBold, TRUE);

            g_hActionStatus = mkLabel("", 24, 280, 472, 22, g_fontSmall);

            g_hUpdateStatus = mkLabel(
                g_uiFrench ? "Verification des mises a jour GitHub..." : "Checking GitHub for updates...",
                24, 308, 336, 22, g_fontSmall);
            g_hBtnUpdate = CreateWindowA("BUTTON",
                                         g_uiFrench ? "Telecharger" : "Download",
                                         WS_CHILD | BS_PUSHBUTTON,
                                         368, 304, 128, 26, hwnd, (HMENU)ID_BTN_UPDATE, nullptr, nullptr);
            SendMessageA(g_hBtnUpdate, WM_SETFONT, (WPARAM)g_fontSmall, TRUE);

            RefreshDetectionStatus();
            DWHD_CheckForUpdatesAsync(hwnd);
            return 0;
        }
        case WM_DWHD_ISO_PROGRESS: {
            char* txt = (char*)lParam;
            if (txt) {
                SetWindowTextA(g_hActionStatus, txt);
                free(txt);
            }
            return 0;
        }
        case WM_DWHD_ISO_DONE: {
            IsoDoneResult* res = (IsoDoneResult*)lParam;
            g_extracting = false;
            EnableWindow(g_hBtnFromIso, TRUE);
            if (res) {
                if (res->ok) {
                    SetWindowTextA(g_hEditPath, res->destDir);
                    RefreshDetectionStatus();
                    SetWindowTextA(g_hActionStatus,
                                   g_uiFrench
                                       ? "Jeu installe depuis l'image CD ! Pret a patcher."
                                       : "Game installed from CD image! Ready to patch.");
                    char q[512];
                    _snprintf_s(q, sizeof(q), _TRUNCATE,
                                g_uiFrench
                                    ? "Star Wars: DroidWorks a ete installe avec succes dans :\n%s\n\nVoulez-vous appliquer le patch DroidWorks HD maintenant ?"
                                    : "Star Wars: DroidWorks was installed successfully to:\n%s\n\nDo you want to apply the DroidWorks HD patch now?",
                                res->destDir);
                    if (MessageBoxA(hwnd, q, "DroidWorks HD Installer", MB_YESNO | MB_ICONQUESTION) == IDYES) {
                        DoInstall(hwnd);
                    }
                } else {
                    RefreshDetectionStatus();
                    SetWindowTextA(g_hActionStatus, res->errorMsg[0] ? res->errorMsg : "Echec de l'extraction.");
                    MessageBoxA(hwnd,
                                res->errorMsg[0] ? res->errorMsg : "Extraction failed.",
                                "DroidWorks HD Installer", MB_OK | MB_ICONERROR);
                }
                delete res;
            }
            return 0;
        }
        case WM_DWHD_UPDATE_RESULT: {
            DWHDUpdateInfo* info = (DWHDUpdateInfo*)lParam;
            if (info) {
                char txt[256];
                if (info->checked && info->updateAvailable) {
                    strncpy_s(g_releaseUrl, info->releaseUrl, _TRUNCATE);
                    _snprintf_s(txt, sizeof(txt), _TRUNCATE,
                                g_uiFrench
                                    ? "Nouvelle version disponible : %s"
                                    : "New version available: %s",
                                info->latestTag);
                    SetWindowTextA(g_hUpdateStatus, txt);
                    ShowWindow(g_hBtnUpdate, SW_SHOW);
                } else if (info->checked) {
                    _snprintf_s(txt, sizeof(txt), _TRUNCATE,
                                g_uiFrench
                                    ? "A jour (v%s - GitHub)"
                                    : "Up to date (v%s - GitHub)",
                                DWHD_VERSION);
                    SetWindowTextA(g_hUpdateStatus, txt);
                } else {
                    SetWindowTextA(g_hUpdateStatus,
                                   g_uiFrench
                                       ? "Mise a jour non verifiee (hors ligne)"
                                       : "Update check unavailable (offline)");
                }
                delete info;
            }
            return 0;
        }
        case WM_CTLCOLORSTATIC:
        case WM_CTLCOLORBTN: {
            HDC hdc = (HDC)wParam;
            SetTextColor(hdc, RGB(220, 236, 255));
            SetBkColor(hdc, RGB(14, 20, 32));
            return (LRESULT)g_bgBrush;
        }
        case WM_CTLCOLOREDIT: {
            HDC hdc = (HDC)wParam;
            SetTextColor(hdc, RGB(240, 248, 255));
            SetBkColor(hdc, RGB(24, 34, 52));
            return (LRESULT)g_editBrush;
        }
        case WM_COMMAND: {
            int id = LOWORD(wParam);
            int code = HIWORD(wParam);
            if (id == ID_EDIT_PATH && code == EN_CHANGE) {
                RefreshDetectionStatus();
                return 0;
            } else if (id == ID_BTN_BROWSE) {
                BrowseForFolder(hwnd);
                return 0;
            } else if (id == ID_CHK_FRENCH) {
                g_uiFrench = (SendMessageA(g_hChkFrench, BM_GETCHECK, 0, 0) == BST_CHECKED);
                RefreshUiLanguage(hwnd);
                return 0;
            } else if (id == ID_BTN_FROM_ISO) {
                StartInstallFromImage(hwnd);
                return 0;
            } else if (id == ID_BTN_INSTALL) {
                DoInstall(hwnd);
                return 0;
            } else if (id == ID_BTN_LAUNCH) {
                LaunchPatchedGame(hwnd);
                return 0;
            } else if (id == ID_BTN_UPDATE) {
                ShellExecuteA(hwnd, "open", g_releaseUrl, nullptr, nullptr, SW_SHOWNORMAL);
                return 0;
            }
            break;
        }
        case WM_DESTROY: {
            if (g_bgBrush) DeleteObject(g_bgBrush);
            if (g_editBrush) DeleteObject(g_editBrush);
            if (g_fontTitle) DeleteObject(g_fontTitle);
            if (g_fontBold) DeleteObject(g_fontBold);
            if (g_fontNormal) DeleteObject(g_fontNormal);
            if (g_fontSmall) DeleteObject(g_fontSmall);
            PostQuitMessage(0);
            return 0;
        }
    }
    return DefWindowProcA(hwnd, msg, wParam, lParam);
}

// Silent 1-click auto-update mode invoked by DroidWorksLauncher.exe:
//   DroidWorksHD-Installer-vX.Y.Z.exe --auto-update "<gameDir>" [--elevated]
static int RunAutoUpdateMode(const char* targetDir, bool alreadyElevated) {
    if (!targetDir || !targetDir[0]) return 1;
    strncpy_s(g_installDir, targetDir, _TRUNCATE);

    // Wait briefly for the old DroidWorksLauncher.exe to exit so files can be replaced cleanly
    char launcherDst[MAX_PATH], ddrawDst[MAX_PATH], launchDst[MAX_PATH], readmeDst[MAX_PATH], iniDst[MAX_PATH];
    _snprintf_s(ddrawDst, sizeof(ddrawDst), _TRUNCATE, "%s\\ddraw.dll", g_installDir);
    _snprintf_s(launcherDst, sizeof(launcherDst), _TRUNCATE, "%s\\DroidWorksLauncher.exe", g_installDir);
    _snprintf_s(launchDst, sizeof(launchDst), _TRUNCATE, "%s\\Launch.exe", g_installDir);
    _snprintf_s(readmeDst, sizeof(readmeDst), _TRUNCATE, "%s\\LISEZMOI_FR.txt", g_installDir);
    _snprintf_s(iniDst, sizeof(iniDst), _TRUNCATE, "%s\\DroidWorksHD.ini", g_installDir);

    DWORD err1 = 0, err2 = 0;
    bool ok1 = false, ok2 = false;
    for (int attempt = 0; attempt < 15; ++attempt) {
        if (!ok1) ok1 = InstallOverlayFile("ddraw.dll", IDR_PATCH_DDRAW, ddrawDst, true, &err1);
        if (!ok2) ok2 = InstallOverlayFile("DroidWorksLauncher.exe", IDR_PATCH_LAUNCHER, launcherDst, true, &err2);
        if (ok1 && ok2) break;
        if (err1 == ERROR_ACCESS_DENIED || err2 == ERROR_ACCESS_DENIED) break;
        Sleep(250);
    }

    if ((!ok1 || !ok2) && (err1 == ERROR_ACCESS_DENIED || err2 == ERROR_ACCESS_DENIED) && !alreadyElevated) {
        // Re-launch self elevated (UAC) to update Program Files (x86) seamlessly
        char selfExe[MAX_PATH] = {};
        GetModuleFileNameA(nullptr, selfExe, MAX_PATH);
        char args[MAX_PATH + 64];
        _snprintf_s(args, sizeof(args), _TRUNCATE, "--auto-update \"%s\" --elevated", g_installDir);
        ShellExecuteA(nullptr, "runas", selfExe, args, nullptr, SW_SHOWNORMAL);
        return 0;
    }

    if (!ok1 || !ok2) {
        char msg[512];
        _snprintf_s(msg, sizeof(msg), _TRUNCATE,
                    "Auto-update failed (Error %lu / %lu).\nPlease run the installer manually.",
                    (unsigned long)err1, (unsigned long)err2);
        MessageBoxA(nullptr, msg, "DroidWorks HD Updater", MB_OK | MB_ICONERROR);
        return 1;
    }

    InstallOverlayFile("DroidWorksHD.ini", IDR_PATCH_INI, iniDst, false, nullptr);
    InstallOverlayFile("LISEZMOI_FR.txt", IDR_PATCH_README, readmeDst, true, nullptr);
    CopyFileA(launcherDst, launchDst, FALSE);

    // Relaunch the updated DroidWorksLauncher.exe immediately!
    STARTUPINFOA si = {};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi = {};
    if (CreateProcessA(launcherDst, nullptr, nullptr, nullptr, FALSE, 0, nullptr, g_installDir, &si, &pi)) {
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
    }
    return 0;
}

int WINAPI WinMain(HINSTANCE hInst, HINSTANCE, LPSTR lpCmdLine, int nCmdShow) {
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);

    GetModuleFileNameA(nullptr, g_selfDir, MAX_PATH);
    char* slash = strrchr(g_selfDir, '\\');
    if (slash) *slash = 0;

    // Check for --auto-update "<gameDir>" CLI mode
    if (lpCmdLine && strstr(lpCmdLine, "--auto-update")) {
        const char* p = strstr(lpCmdLine, "--auto-update") + 13;
        while (*p == ' ' || *p == '\t') ++p;
        char dirBuf[MAX_PATH] = {};
        if (*p == '"') {
            ++p;
            size_t i = 0;
            while (*p && *p != '"' && i + 1 < sizeof(dirBuf)) dirBuf[i++] = *p++;
            dirBuf[i] = 0;
        } else {
            size_t i = 0;
            while (*p && *p != ' ' && *p != '\t' && i + 1 < sizeof(dirBuf)) dirBuf[i++] = *p++;
            dirBuf[i] = 0;
        }
        bool elevated = (strstr(lpCmdLine, "--elevated") != nullptr);
        int rc = RunAutoUpdateMode(dirBuf, elevated);
        CoUninitialize();
        return rc;
    }

    HMODULE hU32 = GetModuleHandleA("user32.dll");
    if (hU32) {
        typedef BOOL(WINAPI* PFN_DPI)();
        auto fn = (PFN_DPI)GetProcAddress(hU32, "SetProcessDPIAware");
        if (fn) fn();
    }

    // English by default; user can toggle French live via the "Francais" checkbox
    g_uiFrench = false;

    AutoDetectInstallDir();

    WNDCLASSA wc = {};
    wc.lpfnWndProc = InstallerWndProc;
    wc.hInstance = hInst;
    wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
    wc.hbrBackground = CreateSolidBrush(RGB(14, 20, 32));
    wc.lpszClassName = "DroidWorksHDInstaller";
    RegisterClassA(&wc);

    DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX;
    RECT rc = { 0, 0, 520, 344 };
    AdjustWindowRect(&rc, style, FALSE);
    int w = rc.right - rc.left;
    int h = rc.bottom - rc.top;
    int x = (GetSystemMetrics(SM_CXSCREEN) - w) / 2;
    int y = (GetSystemMetrics(SM_CYSCREEN) - h) / 2;

    HWND hwnd = CreateWindowA("DroidWorksHDInstaller",
                              g_uiFrench
                                  ? "Star Wars: DroidWorks HD - Installateur"
                                  : "Star Wars: DroidWorks HD - Installer",
                              style, x, y, w, h, nullptr, nullptr, hInst, nullptr);
    ShowWindow(hwnd, nCmdShow);
    UpdateWindow(hwnd);

    MSG msg;
    while (GetMessageA(&msg, nullptr, 0, 0)) {
        if (!IsDialogMessageA(hwnd, &msg)) {
            TranslateMessage(&msg);
            DispatchMessageA(&msg);
        }
    }

    CoUninitialize();
    return 0;
}
