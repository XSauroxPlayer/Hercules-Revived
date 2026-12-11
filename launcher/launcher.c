/* Hercules.exe: picks the language and starts <lang>\HERCULES.EXE (the Italian or the English game, each with
   our ddraw.dll next to it).

   Hercules.exe [--lang it|en] [--ask] [game arguments...]
   The language goes to HerculesRevived.ini, [game] language. The window is shown while [launcher] ask=1; its
   "don't ask again" box sets ask=0 (--ask shows it anyway; ask=1 in the ini brings it back). Arguments it does
   not know are passed to the game. */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <shellapi.h>
#include <commctrl.h>
#include <string.h>

#define ID_LANG 100        /* + index in g_langs */
#define ID_DONT_ASK 120

static const struct { const char *code; const wchar_t *name; } g_langs[] = {
    { "it", L"Italiano" }, { "en", L"English" },
};
static wchar_t g_dir[MAX_PATH], g_ini[MAX_PATH];
static int g_choice = -1;
static HWND g_hwnd;
static BOOL g_dont_ask;
static HFONT g_font, g_title, g_big;

static int lang_index(const char *code)
{
    for (int i = 0; i < ARRAYSIZE(g_langs); i++)
        if (!lstrcmpiA(code, g_langs[i].code)) return i;
    return -1;
}

static void ini_get(const wchar_t *sec, const wchar_t *key, const wchar_t *def, char *out, int size)
{
    wchar_t w[32];
    GetPrivateProfileStringW(sec, key, def, w, ARRAYSIZE(w), g_ini);
    WideCharToMultiByte(CP_ACP, 0, w, -1, out, size, NULL, NULL);
    char *c = strchr(out, ';');       /* a comment after the value */
    if (c) *c = 0;
    for (int i = lstrlenA(out) - 1; i >= 0 && (out[i] == ' ' || out[i] == '\t'); i--) out[i] = 0;
}

static LRESULT CALLBACK wnd_proc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{
    switch (msg) {
    case WM_COMMAND:
        if (LOWORD(wp) >= ID_LANG && LOWORD(wp) < ID_LANG + ARRAYSIZE(g_langs)) {
            g_choice = LOWORD(wp) - ID_LANG;
            g_dont_ask = IsDlgButtonChecked(hwnd, ID_DONT_ASK) == BST_CHECKED;
            EnableWindow(hwnd, FALSE);
            PostQuitMessage(0);       /* the window stays (in front) until the game's window shows: see wWinMain */
        }
        return 0;
    case WM_CTLCOLORSTATIC:
        SetBkMode((HDC)wp, TRANSPARENT);
        return (LRESULT)GetSysColorBrush(COLOR_WINDOW);
    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

static HWND child(HWND parent, const wchar_t *cls, const wchar_t *text, DWORD style, int x, int y, int w, int h, int id,
                  HFONT font, UINT dpi)
{
    HWND c = CreateWindowExW(0, cls, text, WS_CHILD | WS_VISIBLE | style, MulDiv(x, dpi, 96), MulDiv(y, dpi, 96),
                             MulDiv(w, dpi, 96), MulDiv(h, dpi, 96), parent, (HMENU)(INT_PTR)id, NULL, NULL);
    SendMessageW(c, WM_SETFONT, (WPARAM)font, FALSE);
    return c;
}

/* The window: title, a button for each language, "don't ask again". Returns the index, -1 if closed. After a
   choice the window is still there, disabled: g_hwnd. */
static int ask(HINSTANCE inst, int last)
{
    INITCOMMONCONTROLSEX icc = { sizeof icc, ICC_STANDARD_CLASSES };
    InitCommonControlsEx(&icc);
    UINT dpi = GetDpiForSystem();
    NONCLIENTMETRICSW ncm = { sizeof ncm };
    SystemParametersInfoW(SPI_GETNONCLIENTMETRICS, sizeof ncm, &ncm, 0);
    ncm.lfMessageFont.lfHeight = -MulDiv(10, dpi, 72);
    g_font = CreateFontIndirectW(&ncm.lfMessageFont);
    ncm.lfMessageFont.lfWeight = FW_SEMIBOLD;
    ncm.lfMessageFont.lfHeight = -MulDiv(11, dpi, 72);
    g_title = CreateFontIndirectW(&ncm.lfMessageFont);
    ncm.lfMessageFont.lfHeight = -MulDiv(13, dpi, 72);
    g_big = CreateFontIndirectW(&ncm.lfMessageFont);

    wchar_t exe[MAX_PATH];
    wsprintfW(exe, L"%s\\it\\HERCULES.EXE", g_dir);
    HICON icon = ExtractIconW(inst, exe, 0);
    WNDCLASSEXW wc = { sizeof wc, 0, wnd_proc, 0, 0, inst, icon, LoadCursor(NULL, IDC_ARROW),
                       GetSysColorBrush(COLOR_WINDOW), NULL, L"HerculesLauncher", icon };
    RegisterClassExW(&wc);
    DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX;
    RECT r = { 0, 0, MulDiv(510, dpi, 96), MulDiv(180, dpi, 96) };
    AdjustWindowRectExForDpi(&r, style, FALSE, 0, dpi);
    int w = r.right - r.left, h = r.bottom - r.top;
    HWND hwnd = g_hwnd = CreateWindowExW(0, wc.lpszClassName, L"Disney\x2019s Hercules", style,
                                (GetSystemMetrics(SM_CXSCREEN) - w) / 2, (GetSystemMetrics(SM_CYSCREEN) - h) / 2, w, h,
                                NULL, NULL, inst, NULL);
    child(hwnd, L"STATIC", L"Lingua · Language", SS_CENTER, 10, 20, 490, 26, 0, g_title, dpi);
    for (int i = 0; i < ARRAYSIZE(g_langs); i++)
        child(hwnd, L"BUTTON", g_langs[i].name, (i == last ? BS_DEFPUSHBUTTON : BS_PUSHBUTTON) | WS_TABSTOP,
              110 + i * 150, 60, 140, 48, ID_LANG + i, g_big, dpi);
    child(hwnd, L"BUTTON", L"Non chiedere più · Don't ask again", BS_AUTOCHECKBOX | WS_TABSTOP,
          35, 130, 440, 24, ID_DONT_ASK, g_font, dpi);
    SetFocus(GetDlgItem(hwnd, ID_LANG + (last >= 0 ? last : 0)));
    ShowWindow(hwnd, SW_SHOWNORMAL);
    SetForegroundWindow(hwnd);

    MSG m;
    while (GetMessageW(&m, NULL, 0, 0) > 0) {
        if (IsDialogMessageW(hwnd, &m)) continue;
        TranslateMessage(&m);
        DispatchMessageW(&m);
    }
    return g_choice;
}

static BOOL CALLBACK find_game_window(HWND hwnd, LPARAM pid)
{
    DWORD owner;
    GetWindowThreadProcessId(hwnd, &owner);
    return !(owner == (DWORD)pid && IsWindowVisible(hwnd) && !GetWindow(hwnd, GW_OWNER));
}

/* Windows gives the front only to a process started by the one in front: so the launcher's window must stay in front
   until the game's window shows, or the game starts behind the other windows. At most 15 s. */
static void close_when_game_shows(HANDLE process, DWORD pid)
{
    if (!g_hwnd || !IsWindow(g_hwnd)) return;
    AllowSetForegroundWindow(pid);
    for (int i = 0; i < 300 && EnumWindows(find_game_window, pid); i++) {
        if (MsgWaitForMultipleObjects(1, &process, FALSE, 50, QS_ALLINPUT) == WAIT_OBJECT_0) break;
        MSG m;
        while (PeekMessageW(&m, NULL, 0, 0, PM_REMOVE)) DispatchMessageW(&m);
    }
    DestroyWindow(g_hwnd);
}

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE prev, LPWSTR cmd, int show)
{
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    GetModuleFileNameW(NULL, g_dir, MAX_PATH);
    wchar_t *slash = wcsrchr(g_dir, L'\\');
    if (slash) *slash = 0;
    wsprintfW(g_ini, L"%s\\HerculesRevived.ini", g_dir);

    /* our options; the rest goes to the game */
    int lang = -1;
    BOOL force_ask = FALSE;
    wchar_t game_args[1024] = L"";
    int argc;
    LPWSTR *argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    for (int i = 1; i < argc; i++) {
        if (!lstrcmpiW(argv[i], L"--lang") && i + 1 < argc) {
            char a[16];
            WideCharToMultiByte(CP_ACP, 0, argv[++i], -1, a, sizeof a, NULL, NULL);
            lang = lang_index(a);
        } else if (!lstrcmpiW(argv[i], L"--ask")) {
            force_ask = TRUE;
        } else if (lstrlenW(game_args) + lstrlenW(argv[i]) + 4 < ARRAYSIZE(game_args)) {
            lstrcatW(game_args, L" \"");
            lstrcatW(game_args, argv[i]);
            lstrcatW(game_args, L"\"");
        }
    }
    LocalFree(argv);

    char saved[16], asking[8];
    ini_get(L"game", L"language", L"it", saved, sizeof saved);
    ini_get(L"launcher", L"ask", L"1", asking, sizeof asking);
    if (lang < 0 && (force_ask || lstrcmpA(asking, "0"))) {
        lang = ask(inst, lang_index(saved));
        if (lang < 0) return 0;
        if (g_dont_ask) WritePrivateProfileStringW(L"launcher", L"ask", L"0", g_ini);
    }
    if (lang < 0) lang = max(0, lang_index(saved));
    wchar_t code[8];
    MultiByteToWideChar(CP_ACP, 0, g_langs[lang].code, -1, code, ARRAYSIZE(code));
    WritePrivateProfileStringW(L"game", L"language", code, g_ini);

    wchar_t exe[MAX_PATH], dir[MAX_PATH], line[MAX_PATH + 1100];
    wsprintfW(dir, L"%s\\%s", g_dir, code);
    wsprintfW(exe, L"%s\\HERCULES.EXE", dir);
    wsprintfW(line, L"\"%s\"%s", exe, game_args);
    STARTUPINFOW si = { sizeof si };
    PROCESS_INFORMATION pi;
    AllowSetForegroundWindow(ASFW_ANY);       /* the game window may take the front */
    if (!CreateProcessW(exe, line, NULL, NULL, FALSE, 0, NULL, dir, &si, &pi)) {
        wchar_t msg[MAX_PATH + 128];
        wsprintfW(msg, L"Cannot start %s (error %lu).", exe, GetLastError());
        MessageBoxW(NULL, msg, L"Hercules", MB_ICONERROR);
        return 1;
    }
    close_when_game_shows(pi.hProcess, pi.dwProcessId);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return 0;
}
