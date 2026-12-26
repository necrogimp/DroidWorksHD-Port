#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <stdio.h>
#include <string.h>

// =========================================================================
// DroidWorks HD Bilingual Launcher (FR / EN + Quick Co-op Settings)
// Zero external dependencies, instant startup, updates DroidWorksHD.ini
// =========================================================================

enum ControlId {
    ID_BTN_FR       = 101,
    ID_BTN_EN       = 102,
    ID_RADIO_SOLO   = 201,
    ID_RADIO_HOST   = 202,
    ID_RADIO_JOIN   = 203,
    ID_EDIT_NAME    = 301,
    ID_EDIT_IP      = 302,
    ID_CHK_WINDOWED = 303
};

static char g_dir[MAX_PATH] = {0};
static char g_ini[MAX_PATH] = {0};
static HBRUSH g_bgBrush = nullptr;
static HBRUSH g_editBrush = nullptr;
static HFONT g_fontTitle = nullptr;
static HFONT g_fontNormal = nullptr;
static HFONT g_fontBold = nullptr;
static HFONT g_fontSmall = nullptr;

static HWND g_hRadioSolo = nullptr;
static HWND g_hRadioHost = nullptr;
static HWND g_hRadioJoin = nullptr;
static HWND g_hEditName = nullptr;
static HWND g_hEditIP = nullptr;
static HWND g_hChkWin = nullptr;

static void SaveSettingsToIni(const char* lang) {
    WritePrivateProfileStringA("Gameplay", "Language", lang, g_ini);

    const char* mpMode = "off";
    if (SendMessageA(g_hRadioHost, BM_GETCHECK, 0, 0) == BST_CHECKED) mpMode = "host";
    else if (SendMessageA(g_hRadioJoin, BM_GETCHECK, 0, 0) == BST_CHECKED) mpMode = "join";
    WritePrivateProfileStringA("Multiplayer", "Mode", mpMode, g_ini);

    char nameBuf[32] = {0};
    GetWindowTextA(g_hEditName, nameBuf, sizeof(nameBuf));
    if (nameBuf[0]) WritePrivateProfileStringA("Multiplayer", "PlayerName", nameBuf, g_ini);

    char ipBuf[64] = {0};
    GetWindowTextA(g_hEditIP, ipBuf, sizeof(ipBuf));
    if (ipBuf[0]) WritePrivateProfileStringA("Multiplayer", "HostIP", ipBuf, g_ini);

    bool winMode = (SendMessageA(g_hChkWin, BM_GETCHECK, 0, 0) == BST_CHECKED);
    WritePrivateProfileStringA("Display", "Windowed", winMode ? "1" : "0", g_ini);
}

static void LaunchGame(HWND hwnd, bool french) {
    SaveSettingsToIni(french ? "fr" : "en");

    char exePath[MAX_PATH];
    _snprintf_s(exePath, sizeof(exePath), _TRUNCATE, "%s\\%s", g_dir,
                french ? "DroidWorks_FR.exe" : "DroidWorks.exe");

    if (GetFileAttributesA(exePath) == INVALID_FILE_ATTRIBUTES) {
        // Fallback to DroidWorks.exe if FR exe is not present
        _snprintf_s(exePath, sizeof(exePath), _TRUNCATE, "%s\\DroidWorks.exe", g_dir);
    }

    STARTUPINFOA si = {};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi = {};
    if (CreateProcessA(exePath, nullptr, nullptr, nullptr, FALSE, 0, nullptr, g_dir, &si, &pi)) {
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
        PostQuitMessage(0);
    } else {
        char err[512];
        _snprintf_s(err, sizeof(err), _TRUNCATE,
                    "Impossible de lancer :\n%s\n(Erreur Windows %lu)", exePath, GetLastError());
        MessageBoxA(hwnd, err, "DroidWorks HD", MB_OK | MB_ICONERROR);
    }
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
            mkLabel("1080p 60 FPS  |  Edition Bilingue FR / EN  +  Co-op 2 Joueurs", 20, 44, 440, 20, g_fontSmall, SS_CENTER);

            // Language Buttons
            HWND btnFr = CreateWindowA("BUTTON", "JOUER EN FRANCAIS (VF)",
                                       WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON | BS_DEFPUSHBUTTON,
                                       28, 76, 204, 46, hwnd, (HMENU)ID_BTN_FR, nullptr, nullptr);
            SendMessageA(btnFr, WM_SETFONT, (WPARAM)g_fontBold, TRUE);

            HWND btnEn = CreateWindowA("BUTTON", "PLAY IN ENGLISH (VO)",
                                       WS_CHILD | WS_VISIBLE | BS_PUSHBUTTON,
                                       248, 76, 204, 46, hwnd, (HMENU)ID_BTN_EN, nullptr, nullptr);
            SendMessageA(btnEn, WM_SETFONT, (WPARAM)g_fontBold, TRUE);

            // Multiplayer Mode
            mkLabel("Mode de jeu :", 28, 138, 120, 20, g_fontBold);
            g_hRadioSolo = CreateWindowA("BUTTON", "Solo", WS_CHILD | WS_VISIBLE | BS_AUTORADIOBUTTON | WS_GROUP,
                                         28, 162, 85, 22, hwnd, (HMENU)ID_RADIO_SOLO, nullptr, nullptr);
            g_hRadioHost = CreateWindowA("BUTTON", "Co-op : Heberger (F5)", WS_CHILD | WS_VISIBLE | BS_AUTORADIOBUTTON,
                                         118, 162, 165, 22, hwnd, (HMENU)ID_RADIO_HOST, nullptr, nullptr);
            g_hRadioJoin = CreateWindowA("BUTTON", "Co-op : Rejoindre (F6)", WS_CHILD | WS_VISIBLE | BS_AUTORADIOBUTTON,
                                         288, 162, 170, 22, hwnd, (HMENU)ID_RADIO_JOIN, nullptr, nullptr);
            SendMessageA(g_hRadioSolo, WM_SETFONT, (WPARAM)g_fontNormal, TRUE);
            SendMessageA(g_hRadioHost, WM_SETFONT, (WPARAM)g_fontNormal, TRUE);
            SendMessageA(g_hRadioJoin, WM_SETFONT, (WPARAM)g_fontNormal, TRUE);

            // Name & IP inputs
            mkLabel("Pseudo :", 28, 198, 65, 22, g_fontNormal);
            g_hEditName = CreateWindowExA(WS_EX_CLIENTEDGE, "EDIT", "Joueur1",
                                          WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL,
                                          95, 195, 125, 24, hwnd, (HMENU)ID_EDIT_NAME, nullptr, nullptr);
            SendMessageA(g_hEditName, WM_SETFONT, (WPARAM)g_fontNormal, TRUE);

            mkLabel("IP Hote :", 235, 198, 62, 22, g_fontNormal);
            g_hEditIP = CreateWindowExA(WS_EX_CLIENTEDGE, "EDIT", "auto",
                                        WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL,
                                        300, 195, 152, 24, hwnd, (HMENU)ID_EDIT_IP, nullptr, nullptr);
            SendMessageA(g_hEditIP, WM_SETFONT, (WPARAM)g_fontNormal, TRUE);

            g_hChkWin = CreateWindowA("BUTTON", "Mode fenetre (sinon plein ecran 1080p sans bordure)",
                                      WS_CHILD | WS_VISIBLE | BS_AUTOCHECKBOX,
                                      28, 230, 420, 22, hwnd, (HMENU)ID_CHK_WINDOWED, nullptr, nullptr);
            SendMessageA(g_hChkWin, WM_SETFONT, (WPARAM)g_fontSmall, TRUE);

            mkLabel("En jeu : F5 Heberger | F6 Rejoindre | F8 TP 2eme joueur | F9 HUD | F12 Capture",
                    16, 262, 448, 20, g_fontSmall, SS_CENTER);

            // Load current settings from DroidWorksHD.ini
            char mpMode[16] = "off";
            char name[32] = "Joueur1";
            char ip[64] = "auto";
            GetPrivateProfileStringA("Multiplayer", "Mode", "off", mpMode, sizeof(mpMode), g_ini);
            GetPrivateProfileStringA("Multiplayer", "PlayerName", "Joueur1", name, sizeof(name), g_ini);
            GetPrivateProfileStringA("Multiplayer", "HostIP", "auto", ip, sizeof(ip), g_ini);
            int windowed = GetPrivateProfileIntA("Display", "Windowed", 0, g_ini);

            if (_stricmp(mpMode, "host") == 0) SendMessageA(g_hRadioHost, BM_SETCHECK, BST_CHECKED, 0);
            else if (_stricmp(mpMode, "join") == 0) SendMessageA(g_hRadioJoin, BM_SETCHECK, BST_CHECKED, 0);
            else SendMessageA(g_hRadioSolo, BM_SETCHECK, BST_CHECKED, 0);

            SetWindowTextA(g_hEditName, name);
            SetWindowTextA(g_hEditIP, ip);
            if (windowed) SendMessageA(g_hChkWin, BM_SETCHECK, BST_CHECKED, 0);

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
            if (id == ID_BTN_FR) {
                LaunchGame(hwnd, true);
                return 0;
            } else if (id == ID_BTN_EN) {
                LaunchGame(hwnd, false);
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
    // Enable DPI awareness for crisp text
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

    WNDCLASSA wc = {};
    wc.lpfnWndProc = LauncherWndProc;
    wc.hInstance = hInst;
    wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
    wc.hbrBackground = CreateSolidBrush(RGB(14, 20, 32));
    wc.lpszClassName = "DroidWorksHDLauncher";
    RegisterClassA(&wc);

    DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX;
    RECT rc = { 0, 0, 480, 294 };
    AdjustWindowRect(&rc, style, FALSE);
    int w = rc.right - rc.left;
    int h = rc.bottom - rc.top;
    int x = (GetSystemMetrics(SM_CXSCREEN) - w) / 2;
    int y = (GetSystemMetrics(SM_CYSCREEN) - h) / 2;

    HWND hwnd = CreateWindowA("DroidWorksHDLauncher", "Star Wars: DroidWorks HD - Lanceur",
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
