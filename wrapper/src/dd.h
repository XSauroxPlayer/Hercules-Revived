/* Our own DirectDraw for Disney's Hercules (HERCULES.EXE, MFC, 8-bit 320x240): 2D only, shared types. */
#pragma once
#define CINTERFACE
#include <windows.h>
#include <ddraw.h>
#include "log.h"

/* Every COM interface of ours is a pointer to a vtable stored at the start of a field of the object. */
typedef struct { const void *const *vtbl; } Iface;
#define CONTAINER(ptr, type, field) ((type *)((BYTE *)(ptr) - offsetof(type, field)))

/* A method we do not implement: logs its name once and fails. N is the number of arguments after `this`. */
void dd_unimplemented(const char *name);
#define UNIMPL1(fn) static HRESULT WINAPI fn(void *s, void *a) { dd_unimplemented(#fn); return E_NOTIMPL; }
#define UNIMPL2(fn) static HRESULT WINAPI fn(void *s, void *a, void *b) { dd_unimplemented(#fn); return E_NOTIMPL; }
#define UNIMPL3(fn) static HRESULT WINAPI fn(void *s, void *a, void *b, void *c) { dd_unimplemented(#fn); return E_NOTIMPL; }
#define UNIMPL4(fn) static HRESULT WINAPI fn(void *s, void *a, void *b, void *c, void *d) { dd_unimplemented(#fn); return E_NOTIMPL; }
#define UNIMPL5(fn) static HRESULT WINAPI fn(void *s, void *a, void *b, void *c, void *d, void *e) { dd_unimplemented(#fn); return E_NOTIMPL; }

typedef struct DDraw DDraw;
typedef struct Surface Surface;

typedef struct Palette {
    Iface iface;
    LONG ref;
    PALETTEENTRY entries[256];
} Palette;

typedef struct Clipper {
    Iface iface;
    LONG ref;
    HWND hwnd;
} Clipper;

/* IDirectDraw, IDirectDraw2 and IDirectDraw4 share the object; the display is virtual: the mode the game sets is
   the size of the picture that present.c scales into its window. */
struct DDraw {
    Iface dd1, dd2, dd4;
    LONG ref;
    HWND hwnd;
    int width, height, bpp;     /* the display mode the game set (0 = none yet) */
    Surface *primary;
};

/* Pixels live in a DIB section, so GetDC works on every surface. A flipping chain swaps them on Flip. */
typedef struct {
    BYTE *bits;
    HBITMAP dib;
    HDC dc;
    HGDIOBJ old_bmp;
} Buffer;

struct Surface {
    Iface dds;                  /* IDirectDrawSurface 1, 2 and 3: one vtable */
    Iface dds4;                 /* IDirectDrawSurface4 (DDSURFACEDESC2, DDSCAPS2) */
    LONG ref;
    DDraw *dd;
    DWORD caps;
    int w, h, pitch, bpp;
    DDPIXELFORMAT pf;
    Buffer buf;
    Surface *back;              /* flipping chain: primary -> back buffer */
    Surface *chain_owner;       /* back buffer: the primary that owns it */
    Palette *pal;
    Clipper *clipper;
    DWORD ck_flags;             /* DDCKEY_SRCBLT / DDCKEY_DESTBLT that are set */
    DDCOLORKEY ck_src, ck_dst;
    RECT locked;                /* the rect of the current Lock (the whole surface without one) */
};

/* activity of the game, logged every 2 s by present.c (log level 2) */
extern volatile LONG g_stat_blts, g_stat_locks, g_stat_dcs;
extern volatile LONGLONG g_stat_blt_px, g_stat_ticks; /* pixels written by Blt; QPC ticks spent in Blt */
LONGLONG qpc(void);

extern DDraw *g_dd;              /* the DirectDraw object the game uses */
HRESULT ddraw_create(DDraw **out);
Surface *surface_from(void *iface); /* NULL if not one of ours */
HRESULT surface_create(DDraw *dd, const DDSURFACEDESC2 *sd, Surface **out);
void surface_addref(Surface *s);
void surface_release(Surface *s);
Palette *palette_from(void *iface);
HRESULT palette_create(DWORD flags, const PALETTEENTRY *entries, Palette **out);
void palette_release(Palette *p);
HRESULT clipper_create(Clipper **out);
void clipper_release(Clipper *c);
const char *fmt_sd(const DDSURFACEDESC2 *sd); /* also takes a DDSURFACEDESC: same layout up to ddsCaps */
void sd_to_sd2(const DDSURFACEDESC *in, DDSURFACEDESC2 *out);

/* frames a second at most ([display] fps, 0 = no limit): Flip and whole-frame Blts to the primary wait (surface.c) */
extern int g_fps_limit;

/* present.c: the virtual screen shown scaled in the game window, and the mouse mapped back */
void present_config(const char *ini);
void present_set_mode(HWND hwnd, int w, int h);
void present_frame(Surface *front, const RECT *changed); /* the primary surface changed (NULL: all of it) */
void present_forget(Surface *s);        /* s is being destroyed */
void present_restore(void);             /* RestoreDisplayMode: back to the game's window mode */
void present_install_hooks(HMODULE mod); /* gdi32/user32 imports of the game */

/* input.c: keys reach the game only while it is in front; tests script them (HRC_TEST_KEYS) */
void input_install_hooks(HMODULE exe, const char *ini);
BOOL input_testing(void);
BOOL test_muted(void);

/* game.c: what the port changes around HERCULES.EXE (registry, CD drive, CD audio) */
void game_init(HMODULE game, const char *dir, const char *root, const char *ini);

/* Replaces the address of an imported function in mod's import table; *orig gets the old one (if orig is not NULL and *orig still NULL). */
void hook_iat(HMODULE mod, const char *dll, const char *fn, void *repl, void **orig);
