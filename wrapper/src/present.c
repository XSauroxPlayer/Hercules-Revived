/* Shows the game's 320x240 8-bit picture scaled into its window with Direct3D 11 (or GDI).

   HERCULES.EXE draws every frame into a 320x240 8-bit buffer and shows it in one of two ways:
   - window mode: StretchDIBits of its DIB section onto the main window (sizes 320x240, 480x360, 640x480 from its
     "Visualizza" menu);
   - "full screen 320x240" (Alt+Enter): the window becomes a popup over the whole monitor and the frame goes to a
     DirectDraw 320x240x8 flipping chain (our ddraw.c, a virtual display).
   Both end here: the StretchDIBits onto the game window is taken over (the game's 8-bit pixels and colours), the
   DirectDraw primary surface is converted when it changes; a thread of ours shows the latest picture once per
   refresh, scaled to the window's client area keeping 4:3 (black bars). */
#define COBJMACROS
#include "dd.h"
#include <d3d11.h>
#include <dxgi1_2.h>
#include <d3dcompiler.h>
#include <stdlib.h>

enum { FILTER_SHARP, FILTER_SMOOTH, FILTER_NEAREST };

static struct {
    int filter;
    BOOL integer_scale;
    BOOL gpu;
    int window_scale;           /* window mode: client size = 320x240 times this at start (0 = as large as fits) */
} cfg = { FILTER_SHARP, FALSE, TRUE, 0 };

static HWND g_hwnd;                     /* the game's main window */
#define g_view g_hwnd                   /* where the picture is shown */
static int g_vw = 320, g_vh = 240;      /* the picture */
static RECT g_dst;                      /* picture rect in client coordinates */
static DWORD *g_frame;                  /* the last frame, BGRA, g_vw x g_vh */
static CRITICAL_SECTION g_lock;         /* g_frame, g_vw, g_vh, g_dst, g_front between the game and our thread */
static HANDLE g_wake;                   /* set when there is something to show */
static volatile LONG g_dirty, g_updates, g_presents, g_pictures;
static volatile LONGLONG g_convert_ticks;  /* QPC ticks the present thread spent converting frames */
static Surface *g_front;                /* DirectDraw mode: the primary surface to show (under g_lock), else NULL */
static RECT g_changed;                  /* its part changed since the last conversion (under g_lock) */
static BOOL g_test_input;               /* tests (HRC_TEST_INPUT=1): never activate or raise the window */
static BOOL g_sized;                    /* the window was given its start size */

static int (WINAPI *real_StretchDIBits)(HDC, int, int, int, int, int, int, int, int, const void *, const BITMAPINFO *, UINT, DWORD);
static BOOL (WINAPI *real_SetWindowPos)(HWND, HWND, int, int, int, int, UINT);
static BOOL (WINAPI *real_ShowWindow)(HWND, int);
static BOOL (WINAPI *real_SetForegroundWindow)(HWND);
static BOOL (WINAPI *real_BringWindowToTop)(HWND);

int g_fps_limit = 60;

void present_config(const char *ini)
{
    InitializeCriticalSection(&g_lock);
    char buf[32];
    GetPrivateProfileStringA("display", "filter", "sharp", buf, sizeof buf, ini);
    cfg.filter = !lstrcmpiA(buf, "smooth") ? FILTER_SMOOTH : !lstrcmpiA(buf, "nearest") ? FILTER_NEAREST : FILTER_SHARP;
    cfg.integer_scale = GetPrivateProfileIntA("display", "integer_scale", 0, ini) != 0;
    GetPrivateProfileStringA("display", "renderer", "gpu", buf, sizeof buf, ini);
    cfg.gpu = lstrcmpiA(buf, "gdi") != 0;
    cfg.window_scale = GetPrivateProfileIntA("display", "window_scale", 0, ini);
    g_fps_limit = GetPrivateProfileIntA("display", "fps", 60, ini);
    g_test_input = GetEnvironmentVariableA("HRC_TEST_INPUT", buf, sizeof buf) && atoi(buf);
    log_line("display: filter %s, integer scale %d, %s, window scale %d, at most %d fps",
             cfg.filter == FILTER_SMOOTH ? "smooth" : cfg.filter == FILTER_NEAREST ? "nearest" : "sharp",
             cfg.integer_scale, cfg.gpu ? "Direct3D 11" : "GDI", cfg.window_scale, g_fps_limit);
}

/* ---- geometry ---- */

static void fit_picture(void)
{
    RECT rc;
    GetClientRect(g_hwnd, &rc);
    int aw = rc.right, ah = rc.bottom, w, h;
    /* the picture is 4:3 whatever its pixels (320x240 is square pixels already) */
    int k = min(aw / g_vw, ah / g_vh);
    if (cfg.integer_scale && k >= 1) {
        w = g_vw * k;
        h = g_vh * k;
    } else if (aw * 3 > ah * 4) {
        h = ah;
        w = ah * 4 / 3;
    } else {
        w = aw;
        h = aw * 3 / 4;
    }
    EnterCriticalSection(&g_lock);
    SetRect(&g_dst, (aw - w) / 2, (ah - h) / 2, (aw - w) / 2 + w, (ah - h) / 2 + h);
    LeaveCriticalSection(&g_lock);
}

/* Window mode at start: the game's window has a 320x240 client area; it becomes the largest multiple that fits the
   screen (or [display] window_scale), centred, and it can be resized and maximized (the game made it fixed). The
   game's own sizes (its "Visualizza" menu) still work after. */
static void size_window(void)
{
    if (g_sized || !g_hwnd || g_front) return;
    g_sized = TRUE;
    MONITORINFO mi = { sizeof mi };
    GetMonitorInfoA(MonitorFromWindow(g_hwnd, MONITOR_DEFAULTTOPRIMARY), &mi);
    SetWindowLongA(g_hwnd, GWL_STYLE, GetWindowLongA(g_hwnd, GWL_STYLE) | WS_THICKFRAME | WS_MAXIMIZEBOX);
    real_SetWindowPos(g_hwnd, NULL, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_FRAMECHANGED);
    RECT work = mi.rcWork, wr, cr;
    GetWindowRect(g_hwnd, &wr);
    GetClientRect(g_hwnd, &cr);
    int extra_w = (wr.right - wr.left) - cr.right, extra_h = (wr.bottom - wr.top) - cr.bottom;
    int k = cfg.window_scale;
    if (k <= 0) k = max(1, min(((work.right - work.left) * 9 / 10 - extra_w) / 320, ((work.bottom - work.top) * 9 / 10 - extra_h) / 240));
    int w = 320 * k + extra_w, h = 240 * k + extra_h;
    real_SetWindowPos(g_hwnd, NULL, work.left + ((work.right - work.left) - w) / 2, work.top + ((work.bottom - work.top) - h) / 2,
                      w, h, SWP_NOZORDER | SWP_NOACTIVATE);
    log_line("window mode: client %dx%d (x%d), style 0x%08lx", 320 * k, 240 * k, k, GetWindowLongA(g_hwnd, GWL_STYLE));
}

/* ---- Direct3D 11 ---- */

static const char shader_src[] =
    "cbuffer c : register(b0) { float2 tex_size; float2 scale; int filter; int3 pad; };\n"
    "Texture2D tex : register(t0);\n"
    "SamplerState smp_linear : register(s0);\n"
    "SamplerState smp_point : register(s1);\n"
    "struct V { float4 pos : SV_Position; float2 uv : TEXCOORD0; };\n"
    "V vs(uint id : SV_VertexID) {\n"
    "    V o; float2 t = float2(id & 1, id >> 1);\n"
    "    o.pos = float4(t.x * 2 - 1, 1 - t.y * 2, 0, 1); o.uv = t; return o;\n"
    "}\n"
    /* sharp bilinear: each texel stays a flat square, only the border pixels between texels are blended */
    "float4 ps(V i) : SV_Target {\n"
    "    if (filter == 1) return float4(tex.Sample(smp_linear, i.uv).rgb, 1);\n"
    "    if (filter == 2) return float4(tex.Sample(smp_point, i.uv).rgb, 1);\n"
    "    float2 texel = i.uv * tex_size;\n"
    "    float2 d = frac(texel) - 0.5;\n"
    "    float2 range = 0.5 - 0.5 / scale;\n"
    "    float2 f = (d - clamp(d, -range, range)) * scale + 0.5;\n"
    "    return float4(tex.Sample(smp_linear, (floor(texel) + f) / tex_size).rgb, 1);\n"
    "}\n";

typedef struct { float tex_w, tex_h, scale_x, scale_y; int filter, pad[3]; } Consts;

static struct {
    BOOL failed;
    ID3D11Device *dev;
    ID3D11DeviceContext *ctx;
    IDXGIFactory2 *factory;
    IDXGISwapChain1 *swap;
    ID3D11RenderTargetView *rtv;
    int swap_w, swap_h;
    ID3D11VertexShader *vs;
    ID3D11PixelShader *ps;
    ID3D11SamplerState *smp[2];
    ID3D11Buffer *cbuf;
    ID3D11Texture2D *tex;
    ID3D11ShaderResourceView *srv;
    int tex_w, tex_h;
} gpu;

static ID3DBlob *compile(pD3DCompile fn, const char *entry, const char *profile)
{
    ID3DBlob *code = NULL, *err = NULL;
    HRESULT hr = fn(shader_src, sizeof shader_src - 1, "present.hlsl", NULL, NULL, entry, profile,
                    D3DCOMPILE_OPTIMIZATION_LEVEL3, 0, &code, &err);
    if (FAILED(hr)) log_line("GPU: shader %s does not compile: %s", entry, err ? (char *)ID3D10Blob_GetBufferPointer(err) : "?");
    if (err) ID3D10Blob_Release(err);
    return SUCCEEDED(hr) ? code : NULL;
}

static BOOL gpu_setup(void)
{
    D3D_FEATURE_LEVEL levels[] = { D3D_FEATURE_LEVEL_11_0, D3D_FEATURE_LEVEL_10_1, D3D_FEATURE_LEVEL_10_0 }, got;
    HRESULT hr = D3D11CreateDevice(NULL, D3D_DRIVER_TYPE_HARDWARE, NULL, D3D11_CREATE_DEVICE_BGRA_SUPPORT, levels,
                                   ARRAYSIZE(levels), D3D11_SDK_VERSION, &gpu.dev, &got, &gpu.ctx);
    if (FAILED(hr)) {
        log_line("GPU: no Direct3D 11 device (0x%08lx)", (unsigned long)hr);
        return FALSE;
    }
    IDXGIDevice *dxdev = NULL;
    IDXGIAdapter *adapter = NULL;
    DXGI_ADAPTER_DESC ad = { 0 };
    if (SUCCEEDED(ID3D11Device_QueryInterface(gpu.dev, &IID_IDXGIDevice, (void **)&dxdev)) &&
        SUCCEEDED(IDXGIDevice_GetAdapter(dxdev, &adapter))) {
        IDXGIAdapter_GetDesc(adapter, &ad);
        IDXGIAdapter_GetParent(adapter, &IID_IDXGIFactory2, (void **)&gpu.factory);
    }
    if (adapter) IDXGIAdapter_Release(adapter);
    if (dxdev) IDXGIDevice_Release(dxdev);
    if (!gpu.factory) return FALSE;

    HMODULE m = LoadLibraryA("d3dcompiler_47.dll");
    pD3DCompile fn = m ? (pD3DCompile)(void *)GetProcAddress(m, "D3DCompile") : NULL;
    if (!fn) {
        log_line("GPU: d3dcompiler_47.dll not available");
        return FALSE;
    }
    ID3DBlob *vs = compile(fn, "vs", "vs_4_0"), *ps = compile(fn, "ps", "ps_4_0");
    BOOL ok = vs && ps &&
              SUCCEEDED(ID3D11Device_CreateVertexShader(gpu.dev, ID3D10Blob_GetBufferPointer(vs), ID3D10Blob_GetBufferSize(vs), NULL, &gpu.vs)) &&
              SUCCEEDED(ID3D11Device_CreatePixelShader(gpu.dev, ID3D10Blob_GetBufferPointer(ps), ID3D10Blob_GetBufferSize(ps), NULL, &gpu.ps));
    if (vs) ID3D10Blob_Release(vs);
    if (ps) ID3D10Blob_Release(ps);
    if (!ok) return FALSE;

    for (int i = 0; i < 2; i++) {
        D3D11_SAMPLER_DESC sd = { i ? D3D11_FILTER_MIN_MAG_MIP_POINT : D3D11_FILTER_MIN_MAG_MIP_LINEAR, D3D11_TEXTURE_ADDRESS_CLAMP,
                                  D3D11_TEXTURE_ADDRESS_CLAMP, D3D11_TEXTURE_ADDRESS_CLAMP, 0, 1, D3D11_COMPARISON_NEVER, { 0 }, 0, D3D11_FLOAT32_MAX };
        if (FAILED(ID3D11Device_CreateSamplerState(gpu.dev, &sd, &gpu.smp[i]))) return FALSE;
    }
    D3D11_BUFFER_DESC bd = { sizeof(Consts), D3D11_USAGE_DEFAULT, D3D11_BIND_CONSTANT_BUFFER };
    if (FAILED(ID3D11Device_CreateBuffer(gpu.dev, &bd, NULL, &gpu.cbuf))) return FALSE;
    log_line("GPU: %ls, feature level %x", ad.Description, got);
    return TRUE;
}

static BOOL gpu_ready(void)
{
    if (gpu.dev && gpu.ps) return TRUE;
    if (gpu.failed || !cfg.gpu) return FALSE;
    if (!gpu_setup()) {
        log_line("GPU: setup failed: showing frames with GDI");
        gpu.failed = TRUE;
        return FALSE;
    }
    return TRUE;
}

static BOOL swap_ready(int w, int h)
{
    if (!gpu.swap) {
        DXGI_SWAP_CHAIN_DESC1 d = { w, h, DXGI_FORMAT_B8G8R8A8_UNORM, FALSE, { 1, 0 }, DXGI_USAGE_RENDER_TARGET_OUTPUT, 2,
                                    DXGI_SCALING_NONE, DXGI_SWAP_EFFECT_FLIP_DISCARD, DXGI_ALPHA_MODE_IGNORE, 0 };
        HRESULT hr = IDXGIFactory2_CreateSwapChainForHwnd(gpu.factory, (IUnknown *)gpu.dev, g_view, &d, NULL, NULL, &gpu.swap);
        if (FAILED(hr)) {
            log_line("GPU: no swap chain (0x%08lx): showing frames with GDI", (unsigned long)hr);
            gpu.failed = TRUE;
            return FALSE;
        }
        IDXGIFactory2_MakeWindowAssociation(gpu.factory, g_view, DXGI_MWA_NO_ALT_ENTER | DXGI_MWA_NO_WINDOW_CHANGES);
    } else if (w != gpu.swap_w || h != gpu.swap_h) {
        if (gpu.rtv) ID3D11RenderTargetView_Release(gpu.rtv);
        gpu.rtv = NULL;
        ID3D11DeviceContext_OMSetRenderTargets(gpu.ctx, 0, NULL, NULL);
        IDXGISwapChain1_ResizeBuffers(gpu.swap, 0, w, h, DXGI_FORMAT_UNKNOWN, 0);
    }
    gpu.swap_w = w;
    gpu.swap_h = h;
    if (!gpu.rtv) {
        ID3D11Texture2D *bb = NULL;
        IDXGISwapChain1_GetBuffer(gpu.swap, 0, &IID_ID3D11Texture2D, (void **)&bb);
        if (bb) {
            ID3D11Device_CreateRenderTargetView(gpu.dev, (ID3D11Resource *)bb, NULL, &gpu.rtv);
            ID3D11Texture2D_Release(bb);
        }
    }
    return gpu.rtv != NULL;
}

static BOOL texture_ready(int w, int h)
{
    if (gpu.tex && gpu.tex_w == w && gpu.tex_h == h) return TRUE;
    if (gpu.srv) ID3D11ShaderResourceView_Release(gpu.srv);
    if (gpu.tex) ID3D11Texture2D_Release(gpu.tex);
    gpu.srv = NULL;
    gpu.tex = NULL;
    D3D11_TEXTURE2D_DESC td = { w, h, 1, 1, DXGI_FORMAT_B8G8R8A8_UNORM, { 1, 0 }, D3D11_USAGE_DEFAULT, D3D11_BIND_SHADER_RESOURCE };
    if (FAILED(ID3D11Device_CreateTexture2D(gpu.dev, &td, NULL, &gpu.tex)) ||
        FAILED(ID3D11Device_CreateShaderResourceView(gpu.dev, (ID3D11Resource *)gpu.tex, NULL, &gpu.srv)))
        return FALSE;
    gpu.tex_w = w;
    gpu.tex_h = h;
    return TRUE;
}

static BOOL gpu_show(const RECT *client)
{
    if (!gpu_ready() || !swap_ready(client->right, client->bottom) || !texture_ready(g_vw, g_vh)) return FALSE;
    EnterCriticalSection(&g_lock);
    ID3D11DeviceContext_UpdateSubresource(gpu.ctx, (ID3D11Resource *)gpu.tex, 0, NULL, g_frame, g_vw * 4, 0);
    LeaveCriticalSection(&g_lock);
    int dw = g_dst.right - g_dst.left, dh = g_dst.bottom - g_dst.top;
    Consts c = { (float)g_vw, (float)g_vh, (float)dw / g_vw, (float)dh / g_vh, cfg.filter };
    if (cfg.filter == FILTER_SHARP && (dw < g_vw || dh < g_vh)) c.filter = FILTER_SMOOTH; /* shrinking: average */
    ID3D11DeviceContext_UpdateSubresource(gpu.ctx, (ID3D11Resource *)gpu.cbuf, 0, NULL, &c, 0, 0);
    static const float black[4] = { 0, 0, 0, 1 };
    ID3D11DeviceContext_OMSetRenderTargets(gpu.ctx, 1, &gpu.rtv, NULL);
    ID3D11DeviceContext_ClearRenderTargetView(gpu.ctx, gpu.rtv, black);
    D3D11_VIEWPORT vp = { (float)g_dst.left, (float)g_dst.top, (float)dw, (float)dh, 0, 1 };
    ID3D11DeviceContext_RSSetViewports(gpu.ctx, 1, &vp);
    ID3D11DeviceContext_IASetPrimitiveTopology(gpu.ctx, D3D11_PRIMITIVE_TOPOLOGY_TRIANGLESTRIP);
    ID3D11DeviceContext_IASetInputLayout(gpu.ctx, NULL);
    ID3D11DeviceContext_VSSetShader(gpu.ctx, gpu.vs, NULL, 0);
    ID3D11DeviceContext_PSSetShader(gpu.ctx, gpu.ps, NULL, 0);
    ID3D11DeviceContext_PSSetConstantBuffers(gpu.ctx, 0, 1, &gpu.cbuf);
    ID3D11DeviceContext_PSSetSamplers(gpu.ctx, 0, 2, gpu.smp);
    ID3D11DeviceContext_PSSetShaderResources(gpu.ctx, 0, 1, &gpu.srv);
    ID3D11DeviceContext_Draw(gpu.ctx, 4, 0);
    HRESULT hr = IDXGISwapChain1_Present(gpu.swap, 1, 0); /* waits for the vsync: on our thread only */
    if (FAILED(hr)) log_once("GPU: Present failed (0x%08lx)", (unsigned long)hr);
    return TRUE;
}

static void gdi_show(const RECT *rc)
{
    BITMAPINFOHEADER bi = { sizeof bi, g_vw, -g_vh, 1, 32, BI_RGB };
    HDC dc = GetDC(g_view);
    HBRUSH black = GetStockObject(BLACK_BRUSH);
    RECT bars[4] = {
        { 0, 0, rc->right, g_dst.top }, { 0, g_dst.bottom, rc->right, rc->bottom },
        { 0, g_dst.top, g_dst.left, g_dst.bottom }, { g_dst.right, g_dst.top, rc->right, g_dst.bottom },
    };
    for (int i = 0; i < 4; i++) if (!IsRectEmpty(&bars[i])) FillRect(dc, &bars[i], black);
    SetStretchBltMode(dc, cfg.filter == FILTER_SMOOTH ? HALFTONE : COLORONCOLOR);
    SetBrushOrgEx(dc, 0, 0, NULL);
    EnterCriticalSection(&g_lock);
    StretchDIBits(dc, g_dst.left, g_dst.top, g_dst.right - g_dst.left, g_dst.bottom - g_dst.top, 0, 0, g_vw, g_vh, g_frame,
                  (BITMAPINFO *)&bi, DIB_RGB_COLORS, SRCCOPY);
    LeaveCriticalSection(&g_lock);
    ReleaseDC(g_view, dc);
}

/* Shows g_frame (present thread only). */
static void show(void)
{
    if (!g_hwnd || !g_frame || !IsWindow(g_hwnd) || IsIconic(g_hwnd)) return;
    RECT rc;
    GetClientRect(g_hwnd, &rc);
    if (rc.right <= 0 || rc.bottom <= 0) return;
    static RECT last_client;
    if (!EqualRect(&rc, &last_client)) {
        last_client = rc;
        fit_picture();
    }
    if (!gpu_show(&rc)) gdi_show(&rc);
    g_presents++;
}

static void convert_frame(void);

static void request_show(void)
{
    if (!g_wake) return;
    InterlockedExchange(&g_dirty, 1);
    SetEvent(g_wake);
}

static DWORD WINAPI present_thread(void *arg)
{
    LARGE_INTEGER freq, start, now;
    QueryPerformanceFrequency(&freq);
    QueryPerformanceCounter(&start);
    for (;;) {
        WaitForSingleObject(g_wake, 500);
        if (InterlockedExchange(&g_dirty, 0)) {
            LONGLONG t0 = qpc();
            EnterCriticalSection(&g_lock);
            convert_frame();
            if (g_log_level >= 2 && g_frame) { /* statistics: how many different pictures the game shows */
                static DWORD last;
                DWORD h = 2166136261u;
                for (size_t i = 0; i < (size_t)g_vw * g_vh; i += 7) h = (h ^ g_frame[i]) * 16777619u;
                if (h != last) g_pictures++;
                last = h;
            }
            LeaveCriticalSection(&g_lock);
            g_convert_ticks += qpc() - t0;
            show();
        }
        QueryPerformanceCounter(&now);
        if (now.QuadPart - start.QuadPart >= 2 * freq.QuadPart) { /* statistics for the log */
            LONGLONG conv = g_convert_ticks;
            g_convert_ticks = 0;
            log_debug("2 s: %ld frames from the game, %ld shown, %ld different (%s); %.0f ms converting",
                      InterlockedExchange(&g_updates, 0), InterlockedExchange(&g_presents, 0),
                      InterlockedExchange(&g_pictures, 0), g_front ? "DirectDraw" : "window", conv * 1000.0 / freq.QuadPart);
            start = now;
        }
    }
}

static void start_thread(void)
{
    if (g_wake) return;
    g_wake = CreateEventA(NULL, FALSE, FALSE, NULL);
    CloseHandle(CreateThread(NULL, 0, present_thread, NULL, 0, NULL));
}

/* ---- frames ---- */

/* Tests: with HRC_SHOTS=n in the environment, every n seconds the shown frame is saved as shots\<ms>.bmp next
   to the game, so tests see the game even when its window is covered. */
static void save_shot_if_due(void)
{
    static DWORD every, next;
    if (!every) {
        char v[16];
        every = GetEnvironmentVariableA("HRC_SHOTS", v, sizeof v) ? max(1, atoi(v)) * 1000 : MAXDWORD;
        next = GetTickCount() + every;
    }
    if (every == MAXDWORD || GetTickCount() < next) return;
    next = GetTickCount() + every;
    char path[MAX_PATH];
    GetModuleFileNameA(NULL, path, MAX_PATH);
    lstrcpyA(strrchr(path, '\\') + 1, "shots");
    CreateDirectoryA(path, NULL);
    wsprintfA(path + lstrlenA(path), "\\%06lu.bmp", log_ms());
    HANDLE f = CreateFileA(path, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
    if (f == INVALID_HANDLE_VALUE) return;
    BITMAPINFOHEADER ih = { sizeof ih, g_vw, -g_vh, 1, 32, BI_RGB };
    BITMAPFILEHEADER fh = { 0x4D42, sizeof fh + sizeof ih + g_vw * g_vh * 4, 0, 0, sizeof fh + sizeof ih };
    DWORD n;
    WriteFile(f, &fh, sizeof fh, &n, NULL);
    WriteFile(f, &ih, sizeof ih, &n, NULL);
    WriteFile(f, g_frame, g_vw * g_vh * 4, &n, NULL);
    CloseHandle(f);
}

/* g_frame at w x h (under g_lock) */
static BOOL frame_size(int w, int h)
{
    if (g_frame && w == g_vw && h == g_vh) return TRUE;
    free(g_frame);
    g_frame = calloc((size_t)w * h, 4);
    g_vw = w;
    g_vh = h;
    return g_frame != NULL;
}

/* DirectDraw mode: converts the changed part of the primary surface into g_frame (present thread, under g_lock).
   The game may be drawing into it meanwhile, as it would on a real primary surface. */
static void convert_frame(void)
{
    Surface *front = g_front;
    if (!front || IsRectEmpty(&g_changed)) return;
    RECT r = g_changed;
    SetRectEmpty(&g_changed);
    if (!g_frame || front->w != g_vw || front->h != g_vh) {
        if (!frame_size(front->w, front->h)) return;
        SetRect(&r, 0, 0, g_vw, g_vh);
    }
    if (front->bpp == 8) {
        DWORD lut[256];
        const Palette *pal = front->pal;
        for (int i = 0; i < 256; i++)
            lut[i] = pal ? 0xFF000000 | pal->entries[i].peRed << 16 | pal->entries[i].peGreen << 8 | pal->entries[i].peBlue
                         : 0xFF000000 | i * 0x010101;
        for (int y = 0; y < g_vh; y++) {
            const BYTE *src = front->buf.bits + y * front->pitch;
            DWORD *dst = g_frame + (size_t)y * g_vw;
            for (int x = 0; x < g_vw; x++) dst[x] = lut[src[x]];
        }
    } else if (front->bpp == 16) {
        for (int y = r.top; y < r.bottom; y++) {
            const WORD *src = (const WORD *)(front->buf.bits + y * front->pitch);
            DWORD *dst = g_frame + (size_t)y * g_vw;
            for (int x = r.left; x < r.right; x++) {
                DWORD p = src[x], r5 = p >> 11, g6 = (p >> 5) & 63, b5 = p & 31;
                dst[x] = 0xFF000000 | (r5 << 19 | (r5 >> 2) << 16) | (g6 << 10 | (g6 >> 4) << 8) | (b5 << 3 | b5 >> 2);
            }
        }
    } else {
        log_once("present: %d-bit primary surface not supported", front->bpp);
    }
    save_shot_if_due();
}

/* Game thread, DirectDraw mode: the primary surface changed (in `changed`, NULL: anywhere). */
void present_frame(Surface *front, const RECT *changed)
{
    if (!g_hwnd) return;
    RECT r = { 0, 0, front->w, front->h };
    if (changed && !IntersectRect(&r, &r, changed)) return;
    EnterCriticalSection(&g_lock);
    g_front = front;
    UnionRect(&g_changed, &g_changed, &r);
    LeaveCriticalSection(&g_lock);
    InterlockedIncrement(&g_updates);
    request_show();
}

/* The surface is being destroyed. */
void present_forget(Surface *s)
{
    EnterCriticalSection(&g_lock);
    if (g_front == s) g_front = NULL;
    LeaveCriticalSection(&g_lock);
}

static void set_window(HWND hwnd)
{
    if (g_hwnd == hwnd) return;
    g_hwnd = hwnd;
    log_line("game window %p", hwnd);
    start_thread();
    /* The game runs only while it is the active application (WM_ACTIVATEAPP); a test window on its hidden desktop
       never is: tell the game it is. */
    if (g_test_input) PostMessageA(hwnd, WM_ACTIVATEAPP, TRUE, 0);
}

/* SetDisplayMode: the game went "full screen" (its window already covers the monitor). */
void present_set_mode(HWND hwnd, int w, int h)
{
    if (!hwnd) {
        log_line("SetDisplayMode before SetCooperativeLevel: no window to show the game in");
        return;
    }
    set_window(hwnd);
    log_line("DirectDraw mode %dx%d: shown in the whole window", w, h);
    request_show();
}

/* RestoreDisplayMode: back to window mode; the frames come from StretchDIBits again. */
void present_restore(void)
{
    EnterCriticalSection(&g_lock);
    g_front = NULL;
    LeaveCriticalSection(&g_lock);
    log_line("DirectDraw mode ended: window mode");
}

/* ---- window mode: the game's StretchDIBits onto its window ---- */

static int WINAPI my_StretchDIBits(HDC dc, int xd, int yd, int wd, int hd, int xs, int ys, int ws, int hs,
                                   const void *bits, const BITMAPINFO *bi, UINT usage, DWORD rop)
{
    HWND w = WindowFromDC(dc);
    const BITMAPINFOHEADER *h = bi ? &bi->bmiHeader : NULL;
    if (!w || (g_hwnd && w != g_hwnd) || !h || h->biBitCount != 8 || h->biCompression != BI_RGB ||
        usage != DIB_RGB_COLORS || rop != SRCCOPY || !bits)
        return real_StretchDIBits(dc, xd, yd, wd, hd, xs, ys, ws, hs, bits, bi, usage, rop);
    if (!g_hwnd) set_window(w);
    size_window();
    int bw = h->biWidth, bh = h->biHeight < 0 ? -h->biHeight : h->biHeight;
    int stride = (bw + 3) & ~3;
    DWORD lut[256];
    int ncolors = h->biClrUsed ? (int)min(h->biClrUsed, 256) : 256;
    for (int i = 0; i < 256; i++) {
        RGBQUAD q = i < ncolors ? bi->bmiColors[i] : (RGBQUAD){ 0 };
        lut[i] = 0xFF000000 | q.rgbRed << 16 | q.rgbGreen << 8 | q.rgbBlue;
    }
    ws = min(ws, bw - xs);
    hs = min(hs, bh - ys);
    EnterCriticalSection(&g_lock);
    if (!g_front && ws > 0 && hs > 0 && frame_size(ws, hs)) {
        for (int y = 0; y < hs; y++) {
            int row = h->biHeight < 0 ? ys + y : bh - 1 - (ys + y);
            const BYTE *src = (const BYTE *)bits + (size_t)row * stride + xs;
            DWORD *dst = g_frame + (size_t)y * g_vw;
            for (int x = 0; x < ws; x++) dst[x] = lut[src[x]];
        }
        save_shot_if_due();
    }
    LeaveCriticalSection(&g_lock);
    InterlockedIncrement(&g_updates);
    request_show();
    return hd;
}

/* ---- the game window ---- */

/* tests: the game's window stays behind and inactive (the user is working meanwhile) */
static BOOL WINAPI my_SetWindowPos(HWND h, HWND after, int x, int y, int cx, int cy, UINT flags)
{
    if (g_test_input) flags |= SWP_NOACTIVATE | SWP_NOZORDER;
    return real_SetWindowPos(h, after, x, y, cx, cy, flags);
}

static BOOL WINAPI my_ShowWindow(HWND h, int cmd)
{
    if (g_test_input && (cmd == SW_SHOW || cmd == SW_SHOWNORMAL || cmd == SW_RESTORE || cmd == SW_SHOWDEFAULT)) cmd = SW_SHOWNOACTIVATE;
    return real_ShowWindow(h, cmd);
}

static BOOL WINAPI my_SetForegroundWindow(HWND h) { return g_test_input ? TRUE : real_SetForegroundWindow(h); }
static BOOL WINAPI my_BringWindowToTop(HWND h) { return g_test_input ? TRUE : real_BringWindowToTop(h); }

void present_install_hooks(HMODULE mod)
{
#define HOOK(dll, fn) hook_iat(mod, dll, #fn, my_##fn, (void **)&real_##fn)
    HOOK("GDI32.dll", StretchDIBits);
    HOOK("USER32.dll", SetWindowPos);
    HOOK("USER32.dll", ShowWindow);
    HOOK("USER32.dll", SetForegroundWindow);
    HOOK("USER32.dll", BringWindowToTop);
#undef HOOK
    if (!real_SetWindowPos) real_SetWindowPos = SetWindowPos;
}
