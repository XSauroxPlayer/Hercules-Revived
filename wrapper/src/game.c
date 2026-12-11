/* What the port changes around HERCULES.EXE (Disney's Hercules Action Game, 1997), in memory only.

   Folder layout (tools/build.py): <root>\it and <root>\en hold the installed game of each language (HERCULES.EXE,
   HERCULES.FS, the engine DLLs) and its own films (data\*.etv); <root>\data the films both discs share,
   <root>\music\track02.ogg the CD audio. This ddraw.dll sits next to HERCULES.EXE; the ini is <root>\HerculesRevived.ini.

   - Registry: the game reads HKLM\Software\Disney Interactive\Hercules\1.00: "Path" (it makes it the current
     folder; without it: "Hercules non è installato") and "Config" (its settings, 0x48 bytes, written back at exit).
     Every key is virtual: "Path" is the game folder, the rest lives in [registry.<lang>] of the ini.
   - CD: the game wants a CD-ROM drive with \data\<n>.etv (the films, read while playing) and a CD audio track
     2 of 34 minutes. A free drive letter becomes our CD-ROM drive (real ones are hidden); its files are the
     films of the language folder or of <root>\data; cdaudio.c answers the MCI "cdaudio" device with the ogg.
   - Private profile files named without a path (MFC's win.ini settings) stay in the game folder.
   - Help (F1): Windows 10/11 cannot open HERCULES.HLP; tools/build.py converts it to help\*.html, opened in the
     default browser. */
#include "dd.h"
#include "cdaudio.h"
#include <shellapi.h>
#include <stdio.h>
#include <stdlib.h>

static char g_dir[MAX_PATH];            /* the folder of HERCULES.EXE (no trailing backslash) */
static char g_root[MAX_PATH];           /* the port's folder: the parent of g_dir when it holds music\ */
static char g_ini[MAX_PATH];
static char g_lang[8];                  /* "it", "en": the name of g_dir */
static char g_section[32];              /* "registry.<lang>" */

static int unhex(const char *s, BYTE *out, int max)
{
    int n = 0;
    for (; s[0] && s[1] && n < max; s += 2) {
        unsigned v;
        if (sscanf(s, "%2x", &v) != 1) break;
        out[n++] = (BYTE)v;
    }
    return n;
}

/* ---- code patches, both builds (checked against the original bytes first) ---- */

static BOOL patch(DWORD va, const char *orig, const char *repl, const char *what)
{
    BYTE o[16], r[16];
    int n = unhex(orig, o, sizeof o), nr = unhex(repl, r, sizeof r);
    BYTE *at = (BYTE *)(ULONG_PTR)va;
    if (memcmp(at, o, n)) {
        log_line("patch 0x%06lx (%s): unexpected bytes, skipped", va, what);
        return FALSE;
    }
    DWORD old;
    VirtualProtect(at, nr, PAGE_EXECUTE_READWRITE, &old);
    memcpy(at, r, nr);
    VirtualProtect(at, nr, old, &old);
    FlushInstructionCache(GetCurrentProcess(), at, nr);
    log_line("patch 0x%06lx: %s", va, what);
    return TRUE;
}

/* ---- the CD drive ---- */

static char g_cd;                       /* the letter of our CD-ROM drive, upper case */
static char g_exe_drive;                /* the letter of the game folder's drive, upper case, 0 for a UNC path */
static DWORD g_real_cd_drives;          /* bits of the real CD-ROM drives, hidden from the game */

static DWORD (WINAPI *real_GetLogicalDrives)(void);
static UINT (WINAPI *real_GetDriveTypeA)(LPCSTR);
static HANDLE (WINAPI *real_CreateFileA)(LPCSTR, DWORD, DWORD, LPSECURITY_ATTRIBUTES, DWORD, DWORD, HANDLE);
static DWORD (WINAPI *real_GetFileAttributesA)(LPCSTR);
static HANDLE (WINAPI *real_FindFirstFileA)(LPCSTR, LPWIN32_FIND_DATAA);
static BOOL (WINAPI *real_GetVolumeInformationA)(LPCSTR, LPSTR, DWORD, LPDWORD, LPDWORD, LPDWORD, LPSTR, DWORD);

static char upper(char c) { return c >= 'a' && c <= 'z' ? c - 32 : c; }

static DWORD WINAPI my_GetLogicalDrives(void)
{
    return (real_GetLogicalDrives() & ~g_real_cd_drives) | (1u << (g_cd - 'A'));
}

static UINT WINAPI my_GetDriveTypeA(LPCSTR root)
{
    char letter = root && root[0] && root[1] == ':' ? upper(root[0]) : root ? 0 : g_exe_drive;
    UINT type;
    if (letter && letter == g_cd) type = DRIVE_CDROM;
    else if (letter && letter == g_exe_drive) type = DRIVE_FIXED;
    else {
        type = real_GetDriveTypeA(root);
        if (type == DRIVE_CDROM) type = DRIVE_NO_ROOT_DIR;
    }
    log_trace("GetDriveTypeA(%s) = %u", root ? root : "(null)", type);
    return type;
}

static void pick_cd_letter(void)
{
    DWORD drives = real_GetLogicalDrives();
    char root[] = "A:\\";
    for (int i = 0; i < 26; i++) {
        root[0] = (char)('A' + i);
        if ((drives >> i & 1) && real_GetDriveTypeA(root) == DRIVE_CDROM) g_real_cd_drives |= 1u << i;
    }
    g_cd = 'Z';                         /* every letter taken: Z: stands for the CD whatever it is */
    for (int i = 25; i >= 3; i--) {
        if (!(drives >> i & 1)) {
            g_cd = (char)('A' + i);
            break;
        }
    }
}

/* "X:\data\4.etv" on our CD drive -> the language's film, else the shared one; other paths unchanged */
static const char *redirect(const char *path, char *buf)
{
    if (!path || upper(path[0]) != g_cd || path[1] != ':') return path;
    const char *rest = path + 2;
    while (*rest == '\\' || *rest == '/') rest++;
    _snprintf(buf, MAX_PATH, "%s\\%s", g_dir, rest);
    buf[MAX_PATH - 1] = 0;
    if (real_GetFileAttributesA(buf) == INVALID_FILE_ATTRIBUTES) {
        _snprintf(buf, MAX_PATH, "%s\\%s", g_root, rest);
        buf[MAX_PATH - 1] = 0;
    }
    return buf;
}

static HANDLE WINAPI my_CreateFileA(LPCSTR name, DWORD access, DWORD share, LPSECURITY_ATTRIBUTES sa, DWORD disp,
                                    DWORD flags, HANDLE tmpl)
{
    char buf[MAX_PATH];
    const char *path = redirect(name, buf);
    HANDLE h = real_CreateFileA(path, access, share, sa, disp, flags, tmpl);
    if (h == INVALID_HANDLE_VALUE) log_debug("open %s failed: %lu", path, GetLastError());
    else if (path != name) log_debug("open %s -> %s", name, path);
    else log_trace("open %s", name);
    return h;
}

static DWORD WINAPI my_GetFileAttributesA(LPCSTR name)
{
    char buf[MAX_PATH];
    const char *path = redirect(name, buf);
    DWORD a = real_GetFileAttributesA(path);
    if (path != name) {
        if (a != INVALID_FILE_ATTRIBUTES) a |= FILE_ATTRIBUTE_READONLY;
        log_trace("GetFileAttributesA(%s -> %s) = 0x%lx", name, path, a);
    }
    return a;
}

static HANDLE WINAPI my_FindFirstFileA(LPCSTR name, LPWIN32_FIND_DATAA fd)
{
    char buf[MAX_PATH];
    return real_FindFirstFileA(redirect(name, buf), fd);
}

static BOOL WINAPI my_GetVolumeInformationA(LPCSTR root, LPSTR label, DWORD label_size, LPDWORD serial,
                                            LPDWORD max_len, LPDWORD flags, LPSTR fs, DWORD fs_size)
{
    if (!root || upper(root[0]) != g_cd)
        return real_GetVolumeInformationA(root, label, label_size, serial, max_len, flags, fs, fs_size);
    if (label && label_size) lstrcpynA(label, "HERCULES_AG", label_size);
    if (serial) *serial = 0x1997;
    if (max_len) *max_len = 255;
    if (flags) *flags = FILE_READ_ONLY_VOLUME | FILE_CASE_PRESERVED_NAMES;
    if (fs && fs_size) lstrcpynA(fs, "CDFS", fs_size);
    return TRUE;
}

/* ---- registry ---- */

typedef struct {
    DWORD magic;
    char path[400];             /* HKLM\..., HKCU\... */
} VKey;
#define VKEY_MAGIC 0x5652454bu

static VKey *vkey_from(HKEY k)
{
    VKey *v = (VKey *)k;
    if (!k || (ULONG_PTR)k >= 0x80000000u) return NULL;
    __try {
        return v->magic == VKEY_MAGIC ? v : NULL;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return NULL;
    }
}

static const char *root_name(HKEY k)
{
    if (k == HKEY_LOCAL_MACHINE) return "HKLM";
    if (k == HKEY_CURRENT_USER) return "HKCU";
    if (k == HKEY_CLASSES_ROOT) return "HKCR";
    if (k == HKEY_USERS) return "HKU";
    return NULL;
}

static HKEY vkey_open(HKEY parent, LPCSTR sub)
{
    VKey *p = vkey_from(parent);
    const char *base = p ? p->path : root_name(parent);
    if (!base) return NULL;
    VKey *v = calloc(1, sizeof *v);
    v->magic = VKEY_MAGIC;
    while (sub && *sub == '\\') sub++;
    _snprintf(v->path, sizeof v->path - 1, sub && *sub ? "%s\\%s" : "%s", base, sub);
    size_t n = strlen(v->path);
    while (n && v->path[n - 1] == '\\') v->path[--n] = 0;
    return (HKEY)v;
}

static BOOL is_install_key(const VKey *v)
{
    return !lstrcmpiA(v->path, "HKLM\\Software\\Disney Interactive\\Hercules\\1.00");
}

/* the value as the game should see it: type and bytes; FALSE if there is none */
static BOOL value_get(const VKey *v, LPCSTR name, DWORD *type, BYTE *data, DWORD *size)
{
    const char *n = name ? name : "";
    if (is_install_key(v) && !lstrcmpiA(n, "Path")) {
        *type = REG_SZ;
        *size = wsprintfA((char *)data, "%s\\", g_dir) + 1;
        return TRUE;
    }
    char key[512], raw[1100];
    _snprintf(key, sizeof key, "%s\\%s", v->path, n);
    key[sizeof key - 1] = 0;
    if (!GetPrivateProfileStringA(g_section, key, "", raw, sizeof raw, g_ini) || raw[0] == 0) return FALSE;
    if (!strncmp(raw, "dword:", 6)) {
        DWORD d = strtoul(raw + 6, NULL, 16);
        *type = REG_DWORD;
        memcpy(data, &d, 4);
        *size = 4;
    } else if (!strncmp(raw, "hex:", 4)) {
        *type = REG_BINARY;
        *size = unhex(raw + 4, data, 512);
    } else {
        *type = REG_SZ;
        lstrcpynA((char *)data, !strncmp(raw, "sz:", 3) ? raw + 3 : raw, 512);
        *size = lstrlenA((char *)data) + 1;
    }
    return TRUE;
}

static LSTATUS (WINAPI *real_RegOpenKeyExA)(HKEY, LPCSTR, DWORD, REGSAM, PHKEY);
static LSTATUS (WINAPI *real_RegCreateKeyExA)(HKEY, LPCSTR, DWORD, LPSTR, DWORD, REGSAM, LPSECURITY_ATTRIBUTES, PHKEY, LPDWORD);
static LSTATUS (WINAPI *real_RegQueryValueExA)(HKEY, LPCSTR, LPDWORD, LPDWORD, LPBYTE, LPDWORD);
static LSTATUS (WINAPI *real_RegSetValueExA)(HKEY, LPCSTR, DWORD, DWORD, const BYTE *, DWORD);
static LSTATUS (WINAPI *real_RegCloseKey)(HKEY);

static LSTATUS WINAPI my_RegOpenKeyExA(HKEY root, LPCSTR sub, DWORD opt, REGSAM sam, PHKEY out)
{
    HKEY k = vkey_open(root, sub);
    if (!k) return real_RegOpenKeyExA(root, sub, opt, sam, out);
    log_debug("registry: open %s", ((VKey *)k)->path);
    *out = k;
    return ERROR_SUCCESS;
}

static LSTATUS WINAPI my_RegCreateKeyExA(HKEY root, LPCSTR sub, DWORD res, LPSTR cls, DWORD opt, REGSAM sam,
                                         LPSECURITY_ATTRIBUTES sa, PHKEY out, LPDWORD disp)
{
    HKEY k = vkey_open(root, sub);
    if (!k) return real_RegCreateKeyExA(root, sub, res, cls, opt, sam, sa, out, disp);
    log_debug("registry: create %s", ((VKey *)k)->path);
    *out = k;
    if (disp) *disp = REG_OPENED_EXISTING_KEY;
    return ERROR_SUCCESS;
}

static LSTATUS WINAPI my_RegQueryValueExA(HKEY key, LPCSTR name, LPDWORD res, LPDWORD type, LPBYTE data, LPDWORD size)
{
    VKey *v = vkey_from(key);
    if (!v) return real_RegQueryValueExA(key, name, res, type, data, size);
    BYTE buf[1024];
    DWORD t, n;
    if (!value_get(v, name, &t, buf, &n)) {
        log_debug("registry: %s\\%s not set", v->path, name ? name : "");
        return ERROR_FILE_NOT_FOUND;
    }
    log_debug("registry: %s\\%s read (%lu bytes)", v->path, name ? name : "", n);
    if (type) *type = t;
    if (data) {
        if (!size || *size < n) {
            if (size) *size = n;
            return ERROR_MORE_DATA;
        }
        memcpy(data, buf, n);
    }
    if (size) *size = n;
    return ERROR_SUCCESS;
}

static LSTATUS WINAPI my_RegSetValueExA(HKEY key, LPCSTR name, DWORD res, DWORD type, const BYTE *data, DWORD size)
{
    VKey *v = vkey_from(key);
    if (!v) return real_RegSetValueExA(key, name, res, type, data, size);
    char k[512], val[1100];
    _snprintf(k, sizeof k, "%s\\%s", v->path, name ? name : "");
    k[sizeof k - 1] = 0;
    if (type == REG_DWORD && size == 4) {
        sprintf(val, "dword:%08lx", *(const DWORD *)data);
    } else if (type == REG_SZ || type == REG_EXPAND_SZ) {
        _snprintf(val, sizeof val - 1, "sz:%.*s", (int)min(size, 1000), (const char *)data);
        val[sizeof val - 1] = 0;
    } else {
        lstrcpyA(val, "hex:");
        for (DWORD i = 0; i < size && i < 500; i++) sprintf(val + 4 + 2 * i, "%02x", data[i]);
    }
    WritePrivateProfileStringA(g_section, k, val, g_ini);
    log_debug("registry: %s = %s", k, val);
    return ERROR_SUCCESS;
}

static LSTATUS WINAPI my_RegCloseKey(HKEY key)
{
    VKey *v = vkey_from(key);
    if (!v) return real_RegCloseKey(key);
    v->magic = 0;
    free(v);
    return ERROR_SUCCESS;
}

/* ---- private profile files without a path: in the game folder, not in Windows ---- */

static BOOL (WINAPI *real_WritePrivateProfileStringA)(LPCSTR, LPCSTR, LPCSTR, LPCSTR);

static BOOL WINAPI my_WritePrivateProfileStringA(LPCSTR sec, LPCSTR key, LPCSTR val, LPCSTR file)
{
    char buf[MAX_PATH];
    if (file && !strchr(file, '\\') && !strchr(file, '/') && !strchr(file, ':')) {
        _snprintf(buf, MAX_PATH, "%s\\%s", g_dir, file);
        buf[MAX_PATH - 1] = 0;
        file = buf;
    }
    log_debug("profile: [%s] %s = %s in %s", sec ? sec : "", key ? key : "", val ? val : "", file ? file : "win.ini");
    if (!file) return TRUE;             /* win.ini: kept out of Windows */
    return real_WritePrivateProfileStringA(sec, key, val, file);
}

static DWORD (WINAPI *real_GetProfileStringA)(LPCSTR, LPCSTR, LPCSTR, LPSTR, DWORD);

static DWORD WINAPI my_GetProfileStringA(LPCSTR sec, LPCSTR key, LPCSTR def, LPSTR out, DWORD n)
{
    char path[MAX_PATH];
    _snprintf(path, MAX_PATH, "%s\\win.ini", g_dir);
    path[MAX_PATH - 1] = 0;
    return GetPrivateProfileStringA(sec, key, def, out, n, path);
}

/* ---- help ---- */

static BOOL (WINAPI *real_WinHelpA)(HWND, LPCSTR, UINT, ULONG_PTR);

static BOOL WINAPI my_WinHelpA(HWND hwnd, LPCSTR file, UINT cmd, ULONG_PTR data)
{
    char page[MAX_PATH];
    log_line("WinHelp %s cmd %u data 0x%lx", file ? file : "(null)", cmd, (unsigned long)data);
    if (cmd == HELP_QUIT) return TRUE;
    page[0] = 0;
    if (cmd == HELP_CONTEXT) {
        _snprintf(page, MAX_PATH, "%s\\help\\context_%lu.html", g_dir, (unsigned long)data);
        page[MAX_PATH - 1] = 0;
        if (GetFileAttributesA(page) == INVALID_FILE_ATTRIBUTES) page[0] = 0;
    }
    if (!page[0]) wsprintfA(page, "%s\\help\\index.html", g_dir);
    if (GetFileAttributesA(page) == INVALID_FILE_ATTRIBUTES) {
        log_line("help: %s is missing", page);
        return FALSE;
    }
    char v[8];
    if (GetEnvironmentVariableA("HRC_TEST_INPUT", v, sizeof v) && atoi(v)) {
        log_line("help: would open %s (not in tests)", page);
        return TRUE;
    }
    return (INT_PTR)ShellExecuteA(hwnd, "open", page, NULL, NULL, SW_SHOWNORMAL) > 32;
}

/* ---- tests: HRC_MUTE=1 keeps the game silent (the user works on this PC while tests run) ---- */

static HRESULT WINAPI my_DirectSoundCreate(const GUID *guid, void **out, void *outer)
{
    if (out) *out = NULL;
    return 0x88780078;                  /* DSERR_NODRIVER */
}

/* ---- start ---- */

void game_init(HMODULE game, const char *dir, const char *root, const char *ini)
{
    lstrcpynA(g_dir, dir, sizeof g_dir);
    lstrcpynA(g_root, root, sizeof g_root);
    lstrcpynA(g_ini, ini, sizeof g_ini);
    const char *name = strrchr(dir, '\\');
    lstrcpynA(g_lang, name ? name + 1 : dir, sizeof g_lang);
    CharLowerA(g_lang);
    wsprintfA(g_section, "registry.%s", g_lang);

    BYTE *base = (BYTE *)game;
    IMAGE_NT_HEADERS *nt = (IMAGE_NT_HEADERS *)(base + ((IMAGE_DOS_HEADER *)base)->e_lfanew);
    DWORD stamp = nt->FileHeader.TimeDateStamp;
    log_line("HERCULES.EXE time stamp 0x%08lx (%s); port folder %s", stamp,
             stamp == 0x342a5bb5 ? "Italian 1997-09-25" : stamp == 0x33fafdda ? "English 1997-08-20" : "unknown build",
             g_root);

    real_GetLogicalDrives = GetLogicalDrives;
    real_GetDriveTypeA = GetDriveTypeA;
    real_GetFileAttributesA = GetFileAttributesA;
    g_exe_drive = dir[1] == ':' ? upper(dir[0]) : 0;
    pick_cd_letter();
    log_line("the game's CD drive is %c:; hidden CD-ROM drives 0x%lx", g_cd, g_real_cd_drives);

    /* The last step of the start (0x405e60, both builds) asks for full screen: FUN_00406ec0(1). [display]
       mode=window keeps the window (Alt+Enter still switches). */
    char mode[16];
    GetPrivateProfileStringA("display", "mode", "fullscreen", mode, sizeof mode, ini);
    BOOL known = (stamp == 0x342a5bb5 || stamp == 0x33fafdda) && base == (BYTE *)0x400000;
    if (known && !lstrcmpiA(mode, "window")) patch(0x405e84, "6a01e835100000", "6a00", "start in a window");

#define HOOK(dll, fn) hook_iat(game, dll, #fn, my_##fn, (void **)&real_##fn)
    HOOK("KERNEL32.dll", GetLogicalDrives);
    HOOK("KERNEL32.dll", GetDriveTypeA);
    HOOK("KERNEL32.dll", CreateFileA);
    HOOK("KERNEL32.dll", GetFileAttributesA);
    HOOK("KERNEL32.dll", FindFirstFileA);
    HOOK("KERNEL32.dll", GetVolumeInformationA);
    HOOK("KERNEL32.dll", WritePrivateProfileStringA);
    HOOK("KERNEL32.dll", GetProfileStringA);
    HOOK("ADVAPI32.dll", RegOpenKeyExA);
    HOOK("ADVAPI32.dll", RegCreateKeyExA);
    HOOK("ADVAPI32.dll", RegQueryValueExA);
    HOOK("ADVAPI32.dll", RegSetValueExA);
    HOOK("ADVAPI32.dll", RegCloseKey);
    HOOK("USER32.dll", WinHelpA);
#undef HOOK
    char v[8];
    BOOL mute = GetEnvironmentVariableA("HRC_MUTE", v, sizeof v) && atoi(v);
    if (mute) hook_iat(game, "DSOUND.dll", "DirectSoundCreate", my_DirectSoundCreate, NULL);
    cdaudio_install(game, g_root, mute ? 0 : GetPrivateProfileIntA("audio", "music_volume", 100, ini));
}
