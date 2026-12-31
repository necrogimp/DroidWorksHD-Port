#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <shellapi.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include "dwhd_version.h"
#include "dwhd_updater.h"

// =========================================================================
// DroidWorks HD Launcher (Auto-detect FR / EN + Co-op + GitHub Update Check)
// Zero external dependencies, instant startup, updates DroidWorksHD.ini
// =========================================================================

enum ControlId {
    ID_BTN_PLAY     = 101,
    ID_BTN_UPDATE   = 102,
    ID_RADIO_SOLO   = 201,
    ID_RADIO_HOST   = 202,
    ID_RADIO_JOIN   = 203,
    ID_RADIO_TR_UDP = 211,
    ID_RADIO_TR_PUR = 212,
    ID_RADIO_TR_STM = 213,
    ID_EDIT_NAME    = 301,
    ID_EDIT_IP      = 302,
    ID_EDIT_ROOM    = 305,
    ID_EDIT_VOL_MUS = 306,
    ID_EDIT_VOL_SFX = 307,
    ID_CHK_WINDOWED = 303,
    ID_CHK_FRENCH   = 308
};

static char g_dir[MAX_PATH] = {0};
static char g_ini[MAX_PATH] = {0};
static char g_targetExe[MAX_PATH] = {0};
static char g_releaseUrl[512] = DWHD_RELEASES_URL;
static char g_installerUrl[512] = {0};
static char g_latestTag[64] = {0};
static bool g_downloadingUpdate = false;
static bool g_isFrench = false;
static int  g_detectedLang = -1; // 1 = FR, 0 = EN, -1 = unknown/missing

static HBRUSH g_bgBrush = nullptr;
static HBRUSH g_editBrush = nullptr;
static HFONT g_fontTitle = nullptr;
static HFONT g_fontNormal = nullptr;
static HFONT g_fontBold = nullptr;
static HFONT g_fontSmall = nullptr;

static HWND g_hLblEdition = nullptr;
static HWND g_hLblMode = nullptr;
static HWND g_hLblName = nullptr;
static HWND g_hLblIP = nullptr;
static HWND g_hLblNet = nullptr;
static HWND g_hLblRoom = nullptr;
static HWND g_hLblMus = nullptr;
static HWND g_hLblSfx = nullptr;
static HWND g_hLblHint = nullptr;
static HWND g_hBtnPlay = nullptr;
static HWND g_hChkFrench = nullptr;
static HWND g_hRadioSolo = nullptr;
static HWND g_hRadioHost = nullptr;
static HWND g_hRadioJoin = nullptr;
static HWND g_hRadioTrUdp = nullptr;
static HWND g_hRadioTrPurr = nullptr;
static HWND g_hRadioTrSteam = nullptr;
static HWND g_hEditName = nullptr;
static HWND g_hEditIP = nullptr;
static HWND g_hEditRoom = nullptr;
static HWND g_hEditVolMus = nullptr;
static HWND g_hEditVolSfx = nullptr;
static HWND g_hChkWin = nullptr;
static HWND g_hStatusUpdate = nullptr;
static HWND g_hBtnUpdate = nullptr;

static void DetectGameExecutable() {
    char cand1[MAX_PATH];
    char cand2[MAX_PATH];
    _snprintf_s(cand1, sizeof(cand1), _TRUNCATE, "%s\\DroidWorks.exe", g_dir);
    _snprintf_s(cand2, sizeof(cand2), _TRUNCATE, "%s\\DroidWorks_FR.exe", g_dir);

    int lang = DWHD_DetectExeLanguage(cand1);
    if (lang >= 0) {
        strncpy_s(g_targetExe, cand1, _TRUNCATE);
        g_detectedLang = lang;
        return;
    }

    lang = DWHD_DetectExeLanguage(cand2);
    if (lang >= 0) {
        strncpy_s(g_targetExe, cand2, _TRUNCATE);
        g_detectedLang = lang;
        return;
    }

    if (GetFileAttributesA(cand1) != INVALID_FILE_ATTRIBUTES) {
        strncpy_s(g_targetExe, cand1, _TRUNCATE);
    } else if (GetFileAttributesA(cand2) != INVALID_FILE_ATTRIBUTES) {
        strncpy_s(g_targetExe, cand2, _TRUNCATE);
    } else {
        g_targetExe[0] = 0;
    }

    g_detectedLang = -1;
}

static void TrimStr(char* s) {
    if (!s || !s[0]) return;
    char* p = s;
    while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') ++p;
    size_t len = strlen(p);
    while (len > 0 && (p[len - 1] == ' ' || p[len - 1] == '\t' || p[len - 1] == '\r' || p[len - 1] == '\n')) --len;
    if (p != s && len > 0) memmove(s, p, len);
    s[len] = '\0';
}

static void SaveSettingsToIni() {
    WritePrivateProfileStringA("Gameplay", "Language", "auto", g_ini);

    const char* mpMode = "off";
    if (SendMessageA(g_hRadioHost, BM_GETCHECK, 0, 0) == BST_CHECKED) mpMode = "host";
    else if (SendMessageA(g_hRadioJoin, BM_GETCHECK, 0, 0) == BST_CHECKED) mpMode = "join";
    WritePrivateProfileStringA("Multiplayer", "Mode", mpMode, g_ini);

    char nameBuf[32] = {0};
    GetWindowTextA(g_hEditName, nameBuf, sizeof(nameBuf));
    TrimStr(nameBuf);
    if (nameBuf[0]) WritePrivateProfileStringA("Multiplayer", "PlayerName", nameBuf, g_ini);

    char ipBuf[64] = {0};
    GetWindowTextA(g_hEditIP, ipBuf, sizeof(ipBuf));
    TrimStr(ipBuf);
    if (ipBuf[0]) WritePrivateProfileStringA("Multiplayer", "HostIP", ipBuf, g_ini);

    const char* trMode = "udp";
    if (SendMessageA(g_hRadioTrPurr, BM_GETCHECK, 0, 0) == BST_CHECKED) trMode = "purrnet";
    else if (SendMessageA(g_hRadioTrSteam, BM_GETCHECK, 0, 0) == BST_CHECKED) trMode = "steam";
    WritePrivateProfileStringA("Multiplayer", "Transport", trMode, g_ini);

    char roomBuf[64] = {0};
    GetWindowTextA(g_hEditRoom, roomBuf, sizeof(roomBuf));
    TrimStr(roomBuf);
    if (roomBuf[0]) WritePrivateProfileStringA("Multiplayer", "PurrNetRoom", roomBuf, g_ini);

    char volBuf[16] = {0};
    GetWindowTextA(g_hEditVolMus, volBuf, sizeof(volBuf));
    int musVol = atoi(volBuf);
    if (musVol < 0) musVol = 0; if (musVol > 100) musVol = 100;
    _snprintf_s(volBuf, sizeof(volBuf), _TRUNCATE, "%d", musVol);
    WritePrivateProfileStringA("Audio", "MusicVolume", volBuf, g_ini);

    GetWindowTextA(g_hEditVolSfx, volBuf, sizeof(volBuf));
    int sfxVol = atoi(volBuf);
    if (sfxVol < 0) sfxVol = 0; if (sfxVol > 100) sfxVol = 100;
    _snprintf_s(volBuf, sizeof(volBuf), _TRUNCATE, "%d", sfxVol);
    WritePrivateProfileStringA("Audio", "SoundVolume", volBuf, g_ini);
    WritePrivateProfileStringA("Audio", "VolumeSaved", "1", g_ini);

    bool winMode = (SendMessageA(g_hChkWin, BM_GETCHECK, 0, 0) == BST_CHECKED);
    WritePrivateProfileStringA("Display", "Windowed", winMode ? "1" : "0", g_ini);
}

static void StartAutoUpdate(HWND hwnd) {
    if (g_downloadingUpdate) return;
    if (!g_installerUrl[0]) {
        // Fallback to GitHub Releases page if no standalone installer asset was found
        ShellExecuteA(hwnd, "open", g_releaseUrl, nullptr, nullptr, SW_SHOWNORMAL);
        return;
    }

    char tempDir[MAX_PATH] = {};
    if (GetTempPathA(sizeof(tempDir), tempDir) == 0) {
        ShellExecuteA(hwnd, "open", g_releaseUrl, nullptr, nullptr, SW_SHOWNORMAL);
        return;
    }
    char tempExe[MAX_PATH];
    _snprintf_s(tempExe, sizeof(tempExe), _TRUNCATE, "%sDroidWorksHD-AutoUpdate.exe", tempDir);

    g_downloadingUpdate = true;
    EnableWindow(g_hBtnUpdate, FALSE);
    SetWindowTextA(g_hStatusUpdate,
                   g_isFrench
                       ? "Telechargement de la mise a jour..."
                       : "Downloading update...");
    DWHD_DownloadFileAsync(hwnd, g_installerUrl, tempExe);
}

static void LaunchGame(HWND hwnd) {
    SaveSettingsToIni();

    if (!g_targetExe[0] || GetFileAttributesA(g_targetExe) == INVALID_FILE_ATTRIBUTES) {
        MessageBoxA(hwnd,
                    g_isFrench
                        ? "DroidWorks.exe est introuvable dans ce dossier.\nUtilisez DroidWorksHD-Installer.exe pour patcher votre installation."
                        : "DroidWorks.exe was not found in this folder.\nUse DroidWorksHD-Installer.exe to patch your game installation.",
                    "DroidWorks HD", MB_OK | MB_ICONERROR);
        return;
    }

    // Pass Steam Spacewar opt-in choice to DroidWorks.exe for this session only
    // (only enabled if the user explicitly picked Steam Spacewar)
    bool useSteam = (SendMessageA(g_hRadioTrSteam, BM_GETCHECK, 0, 0) == BST_CHECKED);
    SetEnvironmentVariableA("DWHD_STEAM_CHOICE", useSteam ? "1" : "0");

    STARTUPINFOA si = {};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi = {};
    if (CreateProcessA(g_targetExe, nullptr, nullptr, nullptr, FALSE, 0, nullptr, g_dir, &si, &pi)) {
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
        PostQuitMessage(0);
    } else {
        char err[512];
        _snprintf_s(err, sizeof(err), _TRUNCATE,
                    g_isFrench
                        ? "Impossible de lancer :\n%s\n(Erreur Windows %lu)"
                        : "Unable to launch:\n%s\n(Windows Error %lu)",
                    g_targetExe, GetLastError());
        MessageBoxA(hwnd, err, "DroidWorks HD", MB_OK | MB_ICONERROR);
    }
}

static void RefreshLauncherLanguage(HWND hwnd) {
    char winTitle[128];
    _snprintf_s(winTitle, sizeof(winTitle), _TRUNCATE,
                g_isFrench
                    ? "Star Wars: DroidWorks HD v%s - Lanceur"
                    : "Star Wars: DroidWorks HD v%s - Launcher",
                DWHD_VERSION);
    SetWindowTextA(hwnd, winTitle);

    char editionLine[128];
    if (g_detectedLang == 1) {
        _snprintf_s(editionLine, sizeof(editionLine), _TRUNCATE,
                    g_isFrench
                        ? "Jeu detecte : Francais (v1.01)  |  DroidWorks HD v%s"
                        : "Detected game: French (v1.01)  |  DroidWorks HD v%s",
                    DWHD_VERSION);
    } else if (g_detectedLang == 0) {
        _snprintf_s(editionLine, sizeof(editionLine), _TRUNCATE,
                    g_isFrench
                        ? "Jeu detecte : Anglais (v1.0)  |  DroidWorks HD v%s"
                        : "Detected game: English (v1.0)  |  DroidWorks HD v%s",
                    DWHD_VERSION);
    } else {
        _snprintf_s(editionLine, sizeof(editionLine), _TRUNCATE,
                    g_isFrench
                        ? "Executable non reconnu / introuvable  |  DroidWorks HD v%s"
                        : "Executable unknown / missing  |  DroidWorks HD v%s",
                    DWHD_VERSION);
    }
    if (g_hLblEdition) SetWindowTextA(g_hLblEdition, editionLine);
    if (g_hBtnUpdate)  SetWindowTextA(g_hBtnUpdate, g_isFrench ? "Mettre a jour" : "Update now");
    if (g_hLblMode)    SetWindowTextA(g_hLblMode, g_isFrench ? "Mode de jeu :" : "Game mode:");
    if (g_hRadioHost)  SetWindowTextA(g_hRadioHost, g_isFrench ? "Co-op : Heberger (F5)" : "Co-op: Host (F5)");
    if (g_hRadioJoin)  SetWindowTextA(g_hRadioJoin, g_isFrench ? "Co-op : Rejoindre (F6)" : "Co-op: Join (F6)");
    if (g_hLblName)    SetWindowTextA(g_hLblName, g_isFrench ? "Pseudo :" : "Name:");
    if (g_hLblIP)      SetWindowTextA(g_hLblIP, g_isFrench ? "IP Hote :" : "Host IP:");
    if (g_hLblNet)     SetWindowTextA(g_hLblNet, g_isFrench ? "Reseau Co-op :" : "Co-op network:");
    if (g_hLblRoom)    SetWindowTextA(g_hLblRoom, g_isFrench ? "Salon PurrNet :" : "PurrNet Room:");
    if (g_hLblMus)     SetWindowTextA(g_hLblMus, g_isFrench ? "Musique (%) :" : "Music (%):");
    if (g_hLblSfx)     SetWindowTextA(g_hLblSfx, g_isFrench ? "Sons (%) :" : "SFX (%):");
    if (g_hChkWin)     SetWindowTextA(g_hChkWin,
                                      g_isFrench
                                          ? "Mode fenetre (sinon plein ecran 1080p sans bordure)"
                                          : "Windowed mode (otherwise borderless 1080p fullscreen)");
    if (g_hLblHint)    SetWindowTextA(g_hLblHint,
                                      g_isFrench
                                          ? "En jeu : F5 Heberger | F6 Rejoindre | F8 TP | F9 HUD | ² Souris+Clavier"
                                          : "In-game: F5 Host | F6 Join | F8 TP | F9 HUD | ` Mouse+Keyboard");
    if (g_hBtnPlay)    SetWindowTextA(g_hBtnPlay, g_isFrench ? "JOUER" : "PLAY");
}

static LRESULT CALLBACK LauncherWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    switch (msg) {
        case WM_CREATE: {
            g_bgBrush = CreateSolidBrush(RGB(14, 20, 32));
            g_editBrush = CreateSolidBrush(RGB(24, 34, 52));
            g_fontTitle  = CreateFontA(24, 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, "Segoe UI");
            g_fontBold   = CreateFontA(16, 0, 0, 0, FW_BOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, "Segoe UI");
            g_fontNormal = CreateFontA(15, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, "Segoe UI");
            g_fontSmall  = CreateFontA(13, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET, 0, 0, CLEARTYPE_QUALITY, 0, "Segoe UI");

            auto mkLabel = [&](const char* txt, int x, int y, int w, int h, HFONT f, int style = 0) {
                HWND ctl = CreateWindowA("STATIC", txt, WS_CHILD | WS_VISIBLE | style,
                                         x, y, w, h, hwnd, nullptr, nullptr, nullptr);
                SendMessageA(ctl, WM_SETFONT, (WPARAM)f, TRUE);
                return ctl;
            };

            mkLabel("STAR WARS : DROIDWORKS HD", 20, 14, 440, 28, g_fontTitle, SS_CENTER);

            g_hLblEdition = mkLabel("", 20, 44, 440, 20, g_fontSmall, SS_CENTER);

            // Update status bar + Update button at top (right under version)
            g_hStatusUpdate = mkLabel(
                g_isFrench ? "Verification des mises a jour GitHub..." : "Checking GitHub for updates...",
                28, 76, 300, 22, g_fontSmall, SS_LEFT);
            g_hBtnUpdate = CreateWindowA("BUTTON",
                                         g_isFrench ? "Mettre a jour" : "Update now",
                                         WS_CHILD | BS_PUSHBUTTON,
                                         334, 72, 118, 26, hwnd, (HMENU)ID_BTN_UPDATE, nullptr, nullptr);
            SendMessageA(g_hBtnUpdate, WM_SETFONT, (WPARAM)g_fontSmall, TRUE);

            // Multiplayer Mode + Launcher UI language toggle (FR checkbox)
            g_hLblMode = mkLabel("", 28, 112, 160, 20, g_fontBold);
            g_hChkFrench = CreateWindowA("BUTTON", "Francais",
                                         WS_CHILD | WS_VISIBLE | BS_AUTOCHECKBOX,
                                         376, 110, 80, 22, hwnd, (HMENU)ID_CHK_FRENCH, nullptr, nullptr);
            SendMessageA(g_hChkFrench, WM_SETFONT, (WPARAM)g_fontSmall, TRUE);
            if (g_isFrench) SendMessageA(g_hChkFrench, BM_SETCHECK, BST_CHECKED, 0);

            g_hRadioSolo = CreateWindowA("BUTTON", "Solo", WS_CHILD | WS_VISIBLE | BS_AUTORADIOBUTTON | WS_GROUP,
                                         28, 136, 75, 22, hwnd, (HMENU)ID_RADIO_SOLO, nullptr, nullptr);
            g_hRadioHost = CreateWindowA("BUTTON", "",
                                         WS_CHILD | WS_VISIBLE | BS_AUTORADIOBUTTON,
                                         108, 136, 170, 22, hwnd, (HMENU)ID_RADIO_HOST, nullptr, nullptr);
            g_hRadioJoin = CreateWindowA("BUTTON", "",
                                         WS_CHILD | WS_VISIBLE | BS_AUTORADIOBUTTON,
                                         284, 136, 172, 22, hwnd, (HMENU)ID_RADIO_JOIN, nullptr, nullptr);
            SendMessageA(g_hRadioSolo, WM_SETFONT, (WPARAM)g_fontNormal, TRUE);
            SendMessageA(g_hRadioHost, WM_SETFONT, (WPARAM)g_fontNormal, TRUE);
            SendMessageA(g_hRadioJoin, WM_SETFONT, (WPARAM)g_fontNormal, TRUE);

            // Name & IP inputs
            g_hLblName = mkLabel("", 28, 172, 65, 22, g_fontNormal);
            g_hEditName = CreateWindowExA(WS_EX_CLIENTEDGE, "EDIT", "Player1",
                                          WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL,
                                          95, 169, 125, 24, hwnd, (HMENU)ID_EDIT_NAME, nullptr, nullptr);
            SendMessageA(g_hEditName, WM_SETFONT, (WPARAM)g_fontNormal, TRUE);

            g_hLblIP = mkLabel("", 235, 172, 62, 22, g_fontNormal);
            g_hEditIP = CreateWindowExA(WS_EX_CLIENTEDGE, "EDIT", "auto",
                                        WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL,
                                        300, 169, 152, 24, hwnd, (HMENU)ID_EDIT_IP, nullptr, nullptr);
            SendMessageA(g_hEditIP, WM_SETFONT, (WPARAM)g_fontNormal, TRUE);

            // Transport selection (UDP LAN/IP vs PurrNet Relay vs Steam Spacewar)
            g_hLblNet = mkLabel("", 28, 202, 160, 20, g_fontBold);
            g_hRadioTrUdp = CreateWindowA("BUTTON", "UDP (LAN/IP)",
                                          WS_CHILD | WS_VISIBLE | BS_AUTORADIOBUTTON | WS_GROUP,
                                          28, 224, 118, 22, hwnd, (HMENU)ID_RADIO_TR_UDP, nullptr, nullptr);
            g_hRadioTrPurr = CreateWindowA("BUTTON", "PurrNet (purrnet.dev)",
                                           WS_CHILD | WS_VISIBLE | BS_AUTORADIOBUTTON,
                                           150, 224, 166, 22, hwnd, (HMENU)ID_RADIO_TR_PUR, nullptr, nullptr);
            g_hRadioTrSteam = CreateWindowA("BUTTON", "Steam (Spacewar)",
                                            WS_CHILD | WS_VISIBLE | BS_AUTORADIOBUTTON,
                                            320, 224, 140, 22, hwnd, (HMENU)ID_RADIO_TR_STM, nullptr, nullptr);
            SendMessageA(g_hRadioTrUdp, WM_SETFONT, (WPARAM)g_fontSmall, TRUE);
            SendMessageA(g_hRadioTrPurr, WM_SETFONT, (WPARAM)g_fontSmall, TRUE);
            SendMessageA(g_hRadioTrSteam, WM_SETFONT, (WPARAM)g_fontSmall, TRUE);

            g_hLblRoom = mkLabel("", 28, 254, 102, 22, g_fontNormal);
            g_hEditRoom = CreateWindowExA(WS_EX_CLIENTEDGE, "EDIT", "DroidWorks-Coop",
                                          WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL,
                                          134, 251, 318, 24, hwnd, (HMENU)ID_EDIT_ROOM, nullptr, nullptr);
            SendMessageA(g_hEditRoom, WM_SETFONT, (WPARAM)g_fontNormal, TRUE);

            g_hLblMus = mkLabel("", 28, 286, 92, 22, g_fontNormal);
            g_hEditVolMus = CreateWindowExA(WS_EX_CLIENTEDGE, "EDIT", "85",
                                            WS_CHILD | WS_VISIBLE | ES_NUMBER | ES_CENTER,
                                            124, 283, 56, 24, hwnd, (HMENU)ID_EDIT_VOL_MUS, nullptr, nullptr);
            SendMessageA(g_hEditVolMus, WM_SETFONT, (WPARAM)g_fontNormal, TRUE);

            g_hLblSfx = mkLabel("", 210, 286, 76, 22, g_fontNormal);
            g_hEditVolSfx = CreateWindowExA(WS_EX_CLIENTEDGE, "EDIT", "85",
                                            WS_CHILD | WS_VISIBLE | ES_NUMBER | ES_CENTER,
                                            290, 283, 56, 24, hwnd, (HMENU)ID_EDIT_VOL_SFX, nullptr, nullptr);
            SendMessageA(g_hEditVolSfx, WM_SETFONT, (WPARAM)g_fontNormal, TRUE);

            g_hChkWin = CreateWindowA("BUTTON", "",
                                      WS_CHILD | WS_VISIBLE | BS_AUTOCHECKBOX,
                                      28, 314, 420, 22, hwnd, (HMENU)ID_CHK_WINDOWED, nullptr, nullptr);
            SendMessageA(g_hChkWin, WM_SETFONT, (WPARAM)g_fontSmall, TRUE);

            g_hLblHint = mkLabel("", 16, 342, 448, 20, g_fontSmall, SS_CENTER);

            // Play button at bottom (natural flow after choosing settings)
            g_hBtnPlay = CreateWindowA("BUTTON", "",
                                       WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON | BS_DEFPUSHBUTTON,
                                       90, 368, 300, 44, hwnd, (HMENU)ID_BTN_PLAY, nullptr, nullptr);
            SendMessageA(g_hBtnPlay, WM_SETFONT, (WPARAM)g_fontBold, TRUE);

            RefreshLauncherLanguage(hwnd);

            // Load current settings from DroidWorksHD.ini
            char mpMode[16] = "off";
            char trMode[16] = "udp";
            char room[64] = "DroidWorks-Coop";
            char name[32] = "Player1";
            char ip[64] = "auto";
            GetPrivateProfileStringA("Multiplayer", "Mode", "off", mpMode, sizeof(mpMode), g_ini);
            GetPrivateProfileStringA("Multiplayer", "Transport", "udp", trMode, sizeof(trMode), g_ini);
            GetPrivateProfileStringA("Multiplayer", "PurrNetRoom", "DroidWorks-Coop", room, sizeof(room), g_ini);
            GetPrivateProfileStringA("Multiplayer", "PlayerName", g_isFrench ? "Joueur1" : "Player1",
                                     name, sizeof(name), g_ini);
            GetPrivateProfileStringA("Multiplayer", "HostIP", "auto", ip, sizeof(ip), g_ini);
            int windowed = GetPrivateProfileIntA("Display", "Windowed", 0, g_ini);
            int musVol = GetPrivateProfileIntA("Audio", "MusicVolume", 85, g_ini);
            int sfxVol = GetPrivateProfileIntA("Audio", "SoundVolume", 85, g_ini);
            if (musVol < 0) musVol = 0; if (musVol > 100) musVol = 100;
            if (sfxVol < 0) sfxVol = 0; if (sfxVol > 100) sfxVol = 100;
            char vBuf[16];
            _snprintf_s(vBuf, sizeof(vBuf), _TRUNCATE, "%d", musVol);
            SetWindowTextA(g_hEditVolMus, vBuf);
            _snprintf_s(vBuf, sizeof(vBuf), _TRUNCATE, "%d", sfxVol);
            SetWindowTextA(g_hEditVolSfx, vBuf);

            if (_stricmp(mpMode, "host") == 0) SendMessageA(g_hRadioHost, BM_SETCHECK, BST_CHECKED, 0);
            else if (_stricmp(mpMode, "join") == 0) SendMessageA(g_hRadioJoin, BM_SETCHECK, BST_CHECKED, 0);
            else SendMessageA(g_hRadioSolo, BM_SETCHECK, BST_CHECKED, 0);

            if (_stricmp(trMode, "purrnet") == 0) SendMessageA(g_hRadioTrPurr, BM_SETCHECK, BST_CHECKED, 0);
            else if (_stricmp(trMode, "steam") == 0) SendMessageA(g_hRadioTrSteam, BM_SETCHECK, BST_CHECKED, 0);
            else SendMessageA(g_hRadioTrUdp, BM_SETCHECK, BST_CHECKED, 0);

            SetWindowTextA(g_hEditName, name);
            SetWindowTextA(g_hEditIP, ip);
            SetWindowTextA(g_hEditRoom, room);
            if (windowed) SendMessageA(g_hChkWin, BM_SETCHECK, BST_CHECKED, 0);

            // Trigger async update check
            DWHD_CheckForUpdatesAsync(hwnd);
            return 0;
        }
        case WM_DWHD_UPDATE_RESULT: {
            DWHDUpdateInfo* info = (DWHDUpdateInfo*)lParam;
            if (info) {
                char txt[256];
                if (info->checked && info->updateAvailable) {
                    strncpy_s(g_releaseUrl, info->releaseUrl, _TRUNCATE);
                    strncpy_s(g_installerUrl, info->installerUrl, _TRUNCATE);
                    strncpy_s(g_latestTag, info->latestTag, _TRUNCATE);
                    _snprintf_s(txt, sizeof(txt), _TRUNCATE,
                                g_isFrench
                                    ? "Nouvelle mise a jour disponible : %s"
                                    : "New update available: %s",
                                info->latestTag);
                    SetWindowTextA(g_hStatusUpdate, txt);
                    SetWindowTextA(g_hBtnUpdate, g_isFrench ? "Mettre a jour" : "Update now");
                    ShowWindow(g_hBtnUpdate, SW_SHOW);

                    // Proactively offer 1-click automatic update at launcher startup
                    if (g_installerUrl[0]) {
                        char q[512];
                        _snprintf_s(q, sizeof(q), _TRUNCATE,
                                    g_isFrench
                                        ? "Une nouvelle version de DroidWorks HD (%s) est disponible (actuelle : v%s).\n\nVoulez-vous la telecharger et l'installer automatiquement maintenant ?"
                                        : "A new version of DroidWorks HD (%s) is available (current: v%s).\n\nDo you want to download and install it automatically now?",
                                    info->latestTag, DWHD_VERSION);
                        if (MessageBoxA(hwnd, q, "DroidWorks HD", MB_YESNO | MB_ICONINFORMATION) == IDYES) {
                            StartAutoUpdate(hwnd);
                        }
                    }
                } else if (info->checked) {
                    _snprintf_s(txt, sizeof(txt), _TRUNCATE,
                                g_isFrench
                                    ? "A jour (v%s - GitHub)"
                                    : "Up to date (v%s - GitHub)",
                                DWHD_VERSION);
                    SetWindowTextA(g_hStatusUpdate, txt);
                } else {
                    _snprintf_s(txt, sizeof(txt), _TRUNCATE,
                                g_isFrench
                                    ? "Mise a jour non verifiee (hors ligne)"
                                    : "Update check unavailable (offline)");
                    SetWindowTextA(g_hStatusUpdate, txt);
                }
                delete info;
            }
            return 0;
        }
        case WM_DWHD_DOWNLOAD_RESULT: {
            DWHDDownloadResult* res = (DWHDDownloadResult*)lParam;
            g_downloadingUpdate = false;
            EnableWindow(g_hBtnUpdate, TRUE);
            if (res) {
                if (res->ok) {
                    SetWindowTextA(g_hStatusUpdate,
                                   g_isFrench ? "Installation de la mise a jour..." : "Installing update...");
                    char cmdLine[MAX_PATH * 2 + 64];
                    _snprintf_s(cmdLine, sizeof(cmdLine), _TRUNCATE,
                                "\"%s\" --auto-update \"%s\"", res->savedPath, g_dir);
                    STARTUPINFOA si = {};
                    si.cb = sizeof(si);
                    PROCESS_INFORMATION pi = {};
                    if (CreateProcessA(res->savedPath, cmdLine, nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi)) {
                        CloseHandle(pi.hThread);
                        CloseHandle(pi.hProcess);
                        PostQuitMessage(0); // Exit immediately so updater can replace DroidWorksLauncher.exe
                    } else {
                        MessageBoxA(hwnd,
                                    g_isFrench
                                        ? "Impossible de lancer l'installateur de mise a jour."
                                        : "Unable to launch the update installer.",
                                    "DroidWorks HD", MB_OK | MB_ICONERROR);
                    }
                } else {
                    SetWindowTextA(g_hStatusUpdate,
                                   g_isFrench ? "Echec du telechargement." : "Download failed.");
                    MessageBoxA(hwnd,
                                res->errorMsg[0] ? res->errorMsg : "Download failed.",
                                "DroidWorks HD", MB_OK | MB_ICONERROR);
                }
                delete res;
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
            if (id == ID_BTN_PLAY) {
                LaunchGame(hwnd);
                return 0;
            } else if (id == ID_BTN_UPDATE) {
                StartAutoUpdate(hwnd);
                return 0;
            } else if (id == ID_CHK_FRENCH) {
                g_isFrench = (SendMessageA(g_hChkFrench, BM_GETCHECK, 0, 0) == BST_CHECKED);
                WritePrivateProfileStringA("Launcher", "Language", g_isFrench ? "fr" : "en", g_ini);
                RefreshLauncherLanguage(hwnd);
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

int WINAPI WinMain(HINSTANCE hInst, HINSTANCE, LPSTR, int nCmdShow) {
    HMODULE hU32 = GetModuleHandleA("user32.dll");
    if (hU32) {
        typedef BOOL(WINAPI* PFN_DPI)();
        auto fn = (PFN_DPI)GetProcAddress(hU32, "SetProcessDPIAware");
        if (fn) fn();
    }

    GetModuleFileNameA(nullptr, g_dir, MAX_PATH);
    char* slash = strrchr(g_dir, '\\');
    if (slash) *slash = 0;
    _snprintf_s(g_ini, sizeof(g_ini), _TRUNCATE, "%s\\DroidWorksHD.ini", g_dir);

    DetectGameExecutable();

    // Launcher UI is English by default (independent of the installed game's language);
    // respects saved [Launcher] Language=fr if user checked the "Francais" checkbox.
    char uiLang[16] = "en";
    GetPrivateProfileStringA("Launcher", "Language", "en", uiLang, sizeof(uiLang), g_ini);
    g_isFrench = (_stricmp(uiLang, "fr") == 0);

    WNDCLASSA wc = {};
    wc.lpfnWndProc = LauncherWndProc;
    wc.hInstance = hInst;
    wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
    wc.hbrBackground = CreateSolidBrush(RGB(14, 20, 32));
    wc.lpszClassName = "DroidWorksHDLauncher";
    RegisterClassA(&wc);

    DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX;
    RECT rc = { 0, 0, 480, 426 };
    AdjustWindowRect(&rc, style, FALSE);
    int w = rc.right - rc.left;
    int h = rc.bottom - rc.top;
    int x = (GetSystemMetrics(SM_CXSCREEN) - w) / 2;
    int y = (GetSystemMetrics(SM_CYSCREEN) - h) / 2;

    char winTitle[128];
    _snprintf_s(winTitle, sizeof(winTitle), _TRUNCATE,
                g_isFrench
                    ? "Star Wars: DroidWorks HD v%s - Lanceur"
                    : "Star Wars: DroidWorks HD v%s - Launcher",
                DWHD_VERSION);

    HWND hwnd = CreateWindowA("DroidWorksHDLauncher", winTitle,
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
    return 0;
}
