/* Entry point of our ddraw.dll: exports, hooks on the game's imports, crash report.
   HERCULES.EXE imports it (DirectDrawCreate) from its own folder. */
#include "dd.h"
#include <psapi.h>
#include <intrin.h>

/* ---- the system ddraw.dll, for the exports we do not implement ---- */

static HMODULE g_real;

static FARPROC real_proc(const char *name)
{
    if (!g_real) {
        char path[MAX_PATH];
        GetSystemDirectoryA(path, MAX_PATH);
        lstrcatA(path, "\\ddraw.dll");
        g_real = LoadLibraryA(path);
        if (!g_real) {
            log_line("cannot load %s", path);
            ExitProcess(2);
        }
    }
    return GetProcAddress(g_real, name);
}

static const char *const fwd_names[] = {
    "AcquireDDThreadLock", "CompleteCreateSysmemSurface", "D3DParseUnknownCommand", "DDGetAttachedSurfaceLcl",
    "DDInternalLock", "DDInternalUnlock", "DSoundHelp", "DirectDrawCreateEx", "DirectDrawEnumerateExW",
    "DirectDrawEnumerateW", "DllCanUnloadNow", "DllGetClassObject", "GetDDSurfaceLocal", "GetOLEThunkData",
    "GetSurfaceFromDC", "RegisterSpecialCase", "ReleaseDDThreadLock", "SetAppCompatData",
};
static FARPROC fwd_procs[ARRAYSIZE(fwd_names)];

FARPROC __cdecl fwd_resolve(int i)
{
    if (!fwd_procs[i]) {
        fwd_procs[i] = real_proc(fwd_names[i]);
        log_line("forwarding %s to the system ddraw.dll", fwd_names[i]);
    }
    return fwd_procs[i];
}

#define FWD(i, name) __declspec(naked) void fwd_##name(void) \
    { __asm push i __asm call fwd_resolve __asm add esp, 4 __asm jmp eax }
FWD(0, AcquireDDThreadLock)
FWD(1, CompleteCreateSysmemSurface)
FWD(2, D3DParseUnknownCommand)
FWD(3, DDGetAttachedSurfaceLcl)
FWD(4, DDInternalLock)
FWD(5, DDInternalUnlock)
FWD(6, DSoundHelp)
FWD(7, DirectDrawCreateEx)
FWD(8, DirectDrawEnumerateExW)
FWD(9, DirectDrawEnumerateW)
FWD(10, DllCanUnloadNow)
FWD(11, DllGetClassObject)
FWD(12, GetDDSurfaceLocal)
FWD(13, GetOLEThunkData)
FWD(14, GetSurfaceFromDC)
FWD(15, RegisterSpecialCase)
FWD(16, ReleaseDDThreadLock)
FWD(17, SetAppCompatData)

/* ---- our exports ---- */

static const char *caller_of(void *ret)
{
    HMODULE m;
    char name[MAX_PATH] = "?";
    if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, ret, &m)) {
        GetModuleBaseNameA(GetCurrentProcess(), m, name, sizeof name);
        return fmt("%s+0x%lx", name, (unsigned long)((BYTE *)ret - (BYTE *)m));
    }
    return fmt("%p", ret);
}

HRESULT WINAPI px_DirectDrawCreate(GUID *guid, void **out, IUnknown *outer)
{
    log_debug("DirectDrawCreate(%s) from %s", fmt_guid(guid), caller_of(_ReturnAddress()));
    DDraw *dd;
    HRESULT hr = ddraw_create(&dd);
    *out = SUCCEEDED(hr) ? &dd->dd1 : NULL;
    return hr;
}

HRESULT WINAPI px_DirectDrawEnumerateA(LPDDENUMCALLBACKA cb, void *ctx)
{
    cb(NULL, "Primary Display Driver", "display", ctx);
    return DD_OK;
}

HRESULT WINAPI px_DirectDrawEnumerateExA(LPDDENUMCALLBACKEXA cb, void *ctx, DWORD flags)
{
    cb(NULL, "Primary Display Driver", "display", ctx, NULL);
    return DD_OK;
}

HRESULT WINAPI px_DirectDrawCreateClipper(DWORD flags, void **out, IUnknown *outer)
{
    Clipper *c;
    HRESULT hr = clipper_create(&c);
    *out = SUCCEEDED(hr) ? &c->iface : NULL;
    return hr;
}

/* ---- import table hooks ---- */

void hook_iat(HMODULE mod, const char *dll, const char *fn, void *repl, void **orig)
{
    BYTE *base = (BYTE *)mod;
    IMAGE_NT_HEADERS *nt = (IMAGE_NT_HEADERS *)(base + ((IMAGE_DOS_HEADER *)base)->e_lfanew);
    IMAGE_DATA_DIRECTORY dir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    if (!dir.VirtualAddress) return;
    /* Delphi's linker leaves out the name table (OriginalFirstThunk): then the bound address tells the import */
    HMODULE m = GetModuleHandleA(dll);
    ULONG_PTR target = m ? (ULONG_PTR)GetProcAddress(m, fn) : 0;
    int hooked = 0;
    /* a DLL may be imported in several descriptors (Delphi: System and Windows units): patch them all */
    for (IMAGE_IMPORT_DESCRIPTOR *d = (IMAGE_IMPORT_DESCRIPTOR *)(base + dir.VirtualAddress); d->Name; d++) {
        if (lstrcmpiA((char *)base + d->Name, dll)) continue;
        IMAGE_THUNK_DATA *names = d->OriginalFirstThunk ? (IMAGE_THUNK_DATA *)(base + d->OriginalFirstThunk) : NULL;
        for (IMAGE_THUNK_DATA *addrs = (IMAGE_THUNK_DATA *)(base + d->FirstThunk); addrs->u1.Function; addrs++) {
            BOOL match;
            if (names) {
                match = !IMAGE_SNAP_BY_ORDINAL(names->u1.Ordinal) &&
                        !lstrcmpA((char *)((IMAGE_IMPORT_BY_NAME *)(base + names->u1.AddressOfData))->Name, fn);
                names++;
            } else {
                match = target && addrs->u1.Function == target;
            }
            if (!match) continue;
            DWORD old;
            VirtualProtect(&addrs->u1.Function, sizeof(void *), PAGE_READWRITE, &old);
            if (orig && !*orig) *orig = (void *)addrs->u1.Function;
            addrs->u1.Function = (ULONG_PTR)repl;
            VirtualProtect(&addrs->u1.Function, sizeof(void *), old, &old);
            hooked++;
        }
    }
    if (!hooked) log_debug("hook %s!%s: not imported", dll, fn);
}

/* ---- crash report ---- */

static LONG g_crashes;

static LONG CALLBACK on_exception(EXCEPTION_POINTERS *ep)
{
    DWORD code = ep->ExceptionRecord->ExceptionCode;
    if (code != EXCEPTION_ACCESS_VIOLATION && code != EXCEPTION_ILLEGAL_INSTRUCTION &&
        code != EXCEPTION_INT_DIVIDE_BY_ZERO && code != EXCEPTION_STACK_OVERFLOW)
        return EXCEPTION_CONTINUE_SEARCH;
    if (InterlockedIncrement(&g_crashes) > 3) return EXCEPTION_CONTINUE_SEARCH;
    const CONTEXT *c = ep->ContextRecord;
    const ULONG_PTR *info = ep->ExceptionRecord->ExceptionInformation;
    log_line("EXCEPTION 0x%08lx at %s (%s address %p)", code, caller_of(ep->ExceptionRecord->ExceptionAddress),
             info[0] == 1 ? "writing" : info[0] == 8 ? "executing" : "reading", (void *)info[1]);
    log_line("  eax %08lx ebx %08lx ecx %08lx edx %08lx esi %08lx edi %08lx ebp %08lx esp %08lx",
             c->Eax, c->Ebx, c->Ecx, c->Edx, c->Esi, c->Edi, c->Ebp, c->Esp);
    const ULONG_PTR *sp = (const ULONG_PTR *)c->Esp;
    for (int i = 0; i < 64; i++) {
        HMODULE m;
        if (!IsBadReadPtr(sp + i, 4) &&
            GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (void *)sp[i], &m))
            log_line("  stack[%d] %s", i, caller_of((void *)sp[i]));
    }
    return EXCEPTION_CONTINUE_SEARCH;
}

BOOL WINAPI DllMain(HINSTANCE inst, DWORD reason, void *reserved)
{
    if (reason == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(inst);
        char dir[MAX_PATH], root[MAX_PATH], ini[MAX_PATH], level[8];
        GetModuleFileNameA(NULL, dir, MAX_PATH);
        char *slash = strrchr(dir, '\\');
        if (slash) *slash = 0;
        /* the port's folder: the parent of the language folder (it\, en\) when it holds music\ */
        lstrcpyA(root, dir);
        slash = strrchr(root, '\\');
        if (slash) {
            char music[MAX_PATH];
            *slash = 0;
            wsprintfA(music, "%s\\music", root);
            if (GetFileAttributesA(music) == INVALID_FILE_ATTRIBUTES) lstrcpyA(root, dir);
        }
        wsprintfA(ini, "%s\\HerculesRevived.ini", root);
        g_log_level = GetEnvironmentVariableA("HRC_LOG_LEVEL", level, sizeof level) ? atoi(level)
                                                                                    : GetPrivateProfileIntA("debug", "log", 1, ini);
        if (g_log_level > 0) log_open();
        log_line("Hercules Revived ddraw.dll attached, game folder %s", dir);
        /* our swap chain draws at the monitor's real pixels (no DPI stretching by Windows); the game's dialogs are
           scaled by Windows (per-monitor v2) */
        SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
        present_config(ini);
        AddVectoredExceptionHandler(1, on_exception);
        HMODULE game = GetModuleHandleA(NULL);
        game_init(game, dir, root, ini);
        present_install_hooks(game);
        input_install_hooks(game, ini);
    } else if (reason == DLL_PROCESS_DETACH) {
        log_close();
    }
    return TRUE;
}
