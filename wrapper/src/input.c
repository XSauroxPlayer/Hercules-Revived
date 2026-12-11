/* Keyboard: the game reads every key with GetAsyncKeyState, which sees the keys whatever window has the focus:
   typing in another window moved Hercules. Keys now reach the game only while one of its windows is in front.

   Tests: HRC_TEST_KEYS="4:Down 5:Return 7:Space+2000 9:Alt~F4" (seconds since start : key names, ~ joins keys
   pressed together, +ms holds them, default 150 ms). The game then sees only these keys, never the real keyboard,
   so a test sends nothing to the other windows and the user's typing does not reach the game. */
#include "dd.h"
#include <stdlib.h>

static SHORT (WINAPI *real_GetAsyncKeyState)(int);

static const struct { const char *name; BYTE vk; } key_names[] = {
    { "Esc", VK_ESCAPE }, { "Return", VK_RETURN }, { "Enter", VK_RETURN }, { "Space", VK_SPACE }, { "Tab", VK_TAB },
    { "Back", VK_BACK }, { "Shift", VK_SHIFT }, { "Ctrl", VK_CONTROL }, { "Alt", VK_MENU },
    { "Left", VK_LEFT }, { "Right", VK_RIGHT }, { "Up", VK_UP }, { "Down", VK_DOWN },
    { "Home", VK_HOME }, { "End", VK_END }, { "PageUp", VK_PRIOR }, { "PageDown", VK_NEXT },
    { "Insert", VK_INSERT }, { "Delete", VK_DELETE },
    { "F1", VK_F1 }, { "F2", VK_F2 }, { "F3", VK_F3 }, { "F4", VK_F4 }, { "F5", VK_F5 }, { "F6", VK_F6 },
    { "F7", VK_F7 }, { "F8", VK_F8 }, { "F9", VK_F9 }, { "F10", VK_F10 }, { "F11", VK_F11 }, { "F12", VK_F12 },
    { "Numpad0", VK_NUMPAD0 }, { "Numpad1", VK_NUMPAD1 }, { "Numpad2", VK_NUMPAD2 }, { "Numpad3", VK_NUMPAD3 },
    { "Numpad4", VK_NUMPAD4 }, { "Numpad5", VK_NUMPAD5 }, { "Numpad6", VK_NUMPAD6 }, { "Numpad7", VK_NUMPAD7 },
    { "Numpad8", VK_NUMPAD8 }, { "Numpad9", VK_NUMPAD9 },
};

static BYTE key_code(const char *n)
{
    if (!n[0]) return 0;
    if (!n[1] && ((n[0] >= 'A' && n[0] <= 'Z') || (n[0] >= '0' && n[0] <= '9'))) return (BYTE)n[0];
    if (!n[1] && n[0] >= 'a' && n[0] <= 'z') return (BYTE)(n[0] - 32);
    if (n[0] == '0' && (n[1] == 'x' || n[1] == 'X')) return (BYTE)strtoul(n, NULL, 16);
    for (int i = 0; i < ARRAYSIZE(key_names); i++)
        if (!lstrcmpiA(n, key_names[i].name)) return key_names[i].vk;
    log_line("keys: unknown key name \"%s\"", n);
    return 0;
}

/* ---- tests: scripted keys ---- */

typedef struct { DWORD at, until; BYTE keys[4]; } TestKey;
static TestKey g_test[256];
static int g_ntest = -1;                /* -1: not read yet; 0: no test keys */
static BYTE g_test_seen[256];           /* the key was reported down since it last went down (for bit 0) */

static void load_test_keys(void)
{
    static char buf[4096];
    char *ctx = NULL;
    g_ntest = 0;
    if (!GetEnvironmentVariableA("HRC_TEST_KEYS", buf, sizeof buf)) return;
    for (char *tok = strtok_s(buf, " ", &ctx); tok && g_ntest < ARRAYSIZE(g_test); tok = strtok_s(NULL, " ", &ctx)) {
        char *colon = strchr(tok, ':');
        if (!colon) continue;
        *colon = 0;
        TestKey *t = &g_test[g_ntest];
        t->at = (DWORD)(atof(tok) * 1000);
        char *what = colon + 1, *plus = strchr(what, '+');
        t->until = t->at + (plus ? (DWORD)atoi(plus + 1) : 150);
        if (plus) *plus = 0;
        int n = 0;
        char *kctx = NULL;
        for (char *k = strtok_s(what, "~", &kctx); k && n < 4; k = strtok_s(NULL, "~", &kctx))
            if ((t->keys[n] = key_code(k)) != 0) n++;
        if (n) g_ntest++;
    }
    log_line("tests: %d scripted keys, the real keyboard is ignored", g_ntest);
}

static BOOL test_key_down(int vk)
{
    DWORD now = log_ms();
    for (int i = 0; i < g_ntest; i++)
        if (now >= g_test[i].at && now < g_test[i].until)
            for (int k = 0; k < 4 && g_test[i].keys[k]; k++)
                if (g_test[i].keys[k] == vk || (vk == VK_LMENU && g_test[i].keys[k] == VK_MENU) ||
                    (vk == VK_LSHIFT && g_test[i].keys[k] == VK_SHIFT) || (vk == VK_LCONTROL && g_test[i].keys[k] == VK_CONTROL))
                    return TRUE;
    return FALSE;
}

BOOL input_testing(void)
{
    if (g_ntest < 0) load_test_keys();
    return g_ntest > 0;
}

/* tests: HRC_MUTE=1 silences the game (music, effects, films), for runs in the background */
BOOL test_muted(void)
{
    static int muted = -1;
    if (muted < 0) {
        char buf[8];
        muted = GetEnvironmentVariableA("HRC_MUTE", buf, sizeof buf) && buf[0] == '1';
        if (muted) log_line("tests: sound off (HRC_MUTE)");
    }
    return muted;
}

/* ---- the game's keyboard ---- */

static BOOL game_in_front(void)
{
    HWND fg = GetForegroundWindow();
    DWORD pid = 0;
    if (fg) GetWindowThreadProcessId(fg, &pid);
    return pid == GetCurrentProcessId();
}

static SHORT WINAPI my_GetAsyncKeyState(int vk)
{
    vk &= 0xff;
    if (input_testing()) {
        if (!test_key_down(vk)) {
            g_test_seen[vk] = 0;
            return 0;
        }
        SHORT r = (SHORT)(g_test_seen[vk] ? 0x8000 : 0x8001);
        g_test_seen[vk] = 1;
        return r;
    }
    if (!game_in_front()) return 0;
    return real_GetAsyncKeyState(vk);
}

/* the game centres the cursor when it goes full screen: not in tests, the cursor is the user's */
static BOOL (WINAPI *real_SetCursorPos)(int, int);
static BOOL WINAPI my_SetCursorPos(int x, int y)
{
    return input_testing() ? TRUE : real_SetCursorPos(x, y);
}

void input_install_hooks(HMODULE exe, const char *ini)
{
    hook_iat(exe, "USER32.dll", "SetCursorPos", my_SetCursorPos, (void **)&real_SetCursorPos);
    hook_iat(exe, "USER32.dll", "GetAsyncKeyState", my_GetAsyncKeyState, (void **)&real_GetAsyncKeyState);
}
