/* Nocturne recomp: what the host's files share. */
#pragma once
#include <stdint.h>
#include "native32.h"
#include "present/present.h"

/* A shim's argument n (inside the lifted model: the return address at g_esp). */
#define ARG(n) MEM32(g_esp + 4 + 4 * (n))

/* host.c: a finished frame, from DirectDraw or the renderer: the presenter,
 * --shot, --fps. The game's window, once it has one. */
void noct_show(HWND wnd, const present_frame* f);
void noct_window_ready(HWND wnd);
void noct_mode_set(int bpp);   /* ddraw.c: a display mode was set (--key counts from the game's) */
extern HWND g_noct_wnd;
extern int g_noct_classic;    /* --classic: the window as the game left it */
extern int g_noct_software;   /* --software: no 3D renderer, the engine's own */

/* ddraw.c */
HRESULT WINAPI noct_DirectDrawCreate(GUID* guid, void* out, void* outer);

/* renderer.c: the 37 APIDLL* exports, as shims GetProcAddress hands out */
extern native32_shim_t g_renderer_shims[];
extern const int g_renderer_nshims;

/* sound.c: the DirectSound tap (--wav FILE) */
extern const native32_shim_t g_sound_shims[];
extern const int g_sound_nshims;
void sound_init(const char* wav);
void sound_flush(void);   /* the WAV as it stands (the watchdog, at exit) */
