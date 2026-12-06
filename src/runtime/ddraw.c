/*
 * Nocturne recomp - DirectDraw, as much of it as the engine uses.
 *
 * wincore\wddvmem.cpp takes one IDirectDraw (v1), sets 640x480 at 8 or 32
 * bits, makes a primary with a back buffer, and draws every pixel itself into
 * the locked surfaces: DirectDraw is only where the frame is shown. So the
 * objects here are plain memory with native vtables (the guest calls them
 * through native32's bridge, as it would the real ones), nothing exclusive,
 * no display mode is ever changed, and a frame goes to noct_show() (host.c):
 * the shared presenter, the --shot files.
 *
 * Shown: at Flip (the back buffer), at a palette change in 8-bit, and at the
 * primary's Unlock (in 32-bit modes the engine copies its frame into the
 * primary itself and never flips).
 */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <ddraw.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "nocturne.h"

#define E_NOINTERFACE_    ((HRESULT)0x80004002)

typedef struct pal_s { void** vt; uint32_t rgb[256]; } pal_t;
typedef struct surf_s {
    void** vt;
    int w, h, bpp, pitch, primary;
    uint8_t* bits;
    struct surf_s* back;
    pal_t* pal;
} surf_t;
typedef struct { void** vt; } dd_t;

static struct { HWND wnd; int w, h, bpp; surf_t* primary; } g_dd = { NULL, 640, 480, 32, NULL };

HWND noct_ddraw_window(void) { return g_dd.wnd; }

static void show(surf_t* s) {
    if (!s || !s->bits) return;
    pal_t* p = g_dd.primary ? g_dd.primary->pal : NULL;
    present_frame f = { s->bits, s->w, s->h, s->bpp, s->pitch, p ? p->rgb : NULL, 0, 0 };
    noct_show(g_dd.wnd, &f);
}

/* Every slot the engine never calls: logged once, refused. Each takes its
 * own argument count (stdcall: the callee pops them). */
static HRESULT unsup(const char* what) {
    static char seen[64][40];
    for (int i = 0; i < 64; i++) {
        if (!strcmp(seen[i], what)) return DDERR_UNSUPPORTED;
        if (!seen[i][0]) { strncpy(seen[i], what, 39); break; }
    }
    fprintf(stderr, "[ddraw] unimplemented %s\n", what);
    return DDERR_UNSUPPORTED;
}
typedef void* P;
#define U1(n) static HRESULT WINAPI n(P a) { (void)a; return unsup(#n); }
#define U2(n) static HRESULT WINAPI n(P a, P b) { (void)a, (void)b; return unsup(#n); }
#define U3(n) static HRESULT WINAPI n(P a, P b, P c) { (void)a, (void)b, (void)c; return unsup(#n); }
#define U4(n) static HRESULT WINAPI n(P a, P b, P c, P d) { (void)a, (void)b, (void)c, (void)d; return unsup(#n); }
#define U5(n) static HRESULT WINAPI n(P a, P b, P c, P d, P e) { (void)a, (void)b, (void)c, (void)d, (void)e; return unsup(#n); }
#define U6(n) static HRESULT WINAPI n(P a, P b, P c, P d, P e, P f) { (void)a, (void)b, (void)c, (void)d, (void)e, (void)f; return unsup(#n); }

static HRESULT WINAPI any_QueryInterface(P self, P iid, P* out) { (void)self, (void)iid; if (out) *out = NULL; return E_NOINTERFACE_; }
static ULONG WINAPI any_AddRef(P self) { (void)self; return 2; }
static ULONG WINAPI any_Release(P self) { (void)self; return 0; }   /* ponytail: never freed; a handful per run */

/* ---- IDirectDrawPalette ---------------------------------------------------- */
U2(pal_GetCaps) U4(pal_Initialize)
static HRESULT WINAPI pal_GetEntries(pal_t* p, DWORD fl, DWORD start, DWORD n, PALETTEENTRY* e) {
    (void)fl;
    for (DWORD k = 0; k < n && start + k < 256; k++) {
        uint32_t c = p->rgb[start + k];
        e[k].peRed = (BYTE)(c >> 16), e[k].peGreen = (BYTE)(c >> 8), e[k].peBlue = (BYTE)c, e[k].peFlags = 0;
    }
    return DD_OK;
}
static HRESULT WINAPI pal_SetEntries(pal_t* p, DWORD fl, DWORD start, DWORD n, const PALETTEENTRY* e) {
    (void)fl;
    for (DWORD k = 0; k < n && start + k < 256; k++)
        p->rgb[start + k] = (uint32_t)e[k].peRed << 16 | (uint32_t)e[k].peGreen << 8 | e[k].peBlue;
    if (g_dd.primary && g_dd.primary->pal == p && g_dd.bpp == 8)
        show(g_dd.primary->back ? g_dd.primary->back : g_dd.primary);   /* a fade is palette changes only */
    return DD_OK;
}
static void* k_pal_vt[] = { any_QueryInterface, any_AddRef, any_Release, pal_GetCaps, pal_GetEntries,
                            pal_Initialize, pal_SetEntries };

/* ---- IDirectDrawSurface ---------------------------------------------------- */
static void pixfmt_out(DDPIXELFORMAT* pf, int bpp) {
    memset(pf, 0, sizeof *pf);
    pf->dwSize = sizeof *pf;
    pf->dwFlags = bpp == 8 ? DDPF_RGB | DDPF_PALETTEINDEXED8 : DDPF_RGB;
    pf->dwRGBBitCount = bpp;
    if (bpp == 16) pf->dwRBitMask = 0xF800, pf->dwGBitMask = 0x07E0, pf->dwBBitMask = 0x001F;
    else if (bpp >= 24) pf->dwRBitMask = 0xFF0000, pf->dwGBitMask = 0xFF00, pf->dwBBitMask = 0xFF;
}
static void desc_out(DDSURFACEDESC* d, surf_t* s) {
    memset(d, 0, sizeof *d);
    d->dwSize = sizeof *d;
    d->dwFlags = DDSD_CAPS | DDSD_HEIGHT | DDSD_WIDTH | DDSD_PITCH | DDSD_PIXELFORMAT | DDSD_LPSURFACE;
    d->dwHeight = s->h, d->dwWidth = s->w, d->lPitch = s->pitch, d->lpSurface = s->bits;
    pixfmt_out(&d->ddpfPixelFormat, s->bpp);
    d->ddsCaps.dwCaps = s->primary ? DDSCAPS_PRIMARYSURFACE : 0;
}
U2(s_AddAttachedSurface) U2(s_AddOverlayDirtyRect) U6(s_Blt) U4(s_BltBatch) U6(s_BltFast)
U3(s_DeleteAttachedSurface) U3(s_EnumAttachedSurfaces) U4(s_EnumOverlayZOrders) U2(s_GetBltStatus)
U2(s_GetCaps) U2(s_GetClipper) U3(s_GetColorKey) U2(s_GetDC) U2(s_GetFlipStatus) U3(s_GetOverlayPosition)
U2(s_GetPalette) U3(s_Initialize) U2(s_ReleaseDC) U2(s_SetClipper) U3(s_SetOverlayPosition)
U6(s_UpdateOverlay) U2(s_UpdateOverlayDisplay) U3(s_UpdateOverlayZOrder)
static HRESULT WINAPI s_Flip(surf_t* s, P with, DWORD fl) {
    (void)with, (void)fl;
    show(s->back ? s->back : s);
    return DD_OK;
}
static HRESULT WINAPI s_GetAttachedSurface(surf_t* s, DDSCAPS* caps, surf_t** out) {
    (void)caps;
    if (!s->back) return DDERR_NOTFOUND;
    *out = s->back;
    return DD_OK;
}
static HRESULT WINAPI s_GetPixelFormat(surf_t* s, DDPIXELFORMAT* pf) { pixfmt_out(pf, s->bpp); return DD_OK; }
static HRESULT WINAPI s_GetSurfaceDesc(surf_t* s, DDSURFACEDESC* d) { desc_out(d, s); return DD_OK; }
static HRESULT WINAPI s_IsLost(surf_t* s) { (void)s; return DD_OK; }
static HRESULT WINAPI s_Restore(surf_t* s) { (void)s; return DD_OK; }
static HRESULT WINAPI s_Lock(surf_t* s, RECT* r, DDSURFACEDESC* d, DWORD fl, HANDLE ev) {
    (void)r, (void)fl, (void)ev;
    desc_out(d, s);
    return DD_OK;
}
static HRESULT WINAPI s_Unlock(surf_t* s, P bits) {
    (void)bits;
    if (s->primary) show(s);
    return DD_OK;
}
static HRESULT WINAPI s_SetColorKey(surf_t* s, DWORD fl, P key) { (void)s, (void)fl, (void)key; return DD_OK; }
static HRESULT WINAPI s_SetPalette(surf_t* s, pal_t* p) { s->pal = p; return DD_OK; }
static void* k_surf_vt[] = {
    any_QueryInterface, any_AddRef, any_Release, s_AddAttachedSurface, s_AddOverlayDirtyRect, s_Blt,
    s_BltBatch, s_BltFast, s_DeleteAttachedSurface, s_EnumAttachedSurfaces, s_EnumOverlayZOrders, s_Flip,
    s_GetAttachedSurface, s_GetBltStatus, s_GetCaps, s_GetClipper, s_GetColorKey, s_GetDC, s_GetFlipStatus,
    s_GetOverlayPosition, s_GetPalette, s_GetPixelFormat, s_GetSurfaceDesc, s_Initialize, s_IsLost, s_Lock,
    s_ReleaseDC, s_Restore, s_SetClipper, s_SetColorKey, s_SetOverlayPosition, s_SetPalette, s_Unlock,
    s_UpdateOverlay, s_UpdateOverlayDisplay, s_UpdateOverlayZOrder,
};

static surf_t* surface_new(int w, int h, int bpp) {
    surf_t* s = (surf_t*)calloc(1, sizeof *s);
    s->vt = k_surf_vt;
    s->w = w, s->h = h, s->bpp = bpp, s->pitch = (w * bpp / 8 + 3) & ~3;
    s->bits = (uint8_t*)calloc((size_t)s->pitch, (size_t)h);
    return s;
}

/* ---- IDirectDraw ---------------------------------------------------------- */
U1(dd_Compact) U4(dd_CreateClipper) U3(dd_DuplicateSurface) U5(dd_EnumDisplayModes) U5(dd_EnumSurfaces)
U3(dd_GetFourCCCodes) U2(dd_GetGDISurface) U2(dd_GetMonitorFrequency) U2(dd_GetScanLine)
U2(dd_GetVerticalBlankStatus) U2(dd_Initialize)
static HRESULT WINAPI dd_CreatePalette(dd_t* dd, DWORD fl, const PALETTEENTRY* e, pal_t** out, P outer) {
    (void)dd, (void)fl, (void)outer;
    pal_t* p = (pal_t*)calloc(1, sizeof *p);
    p->vt = k_pal_vt;
    for (int k = 0; e && k < 256; k++) p->rgb[k] = (uint32_t)e[k].peRed << 16 | (uint32_t)e[k].peGreen << 8 | e[k].peBlue;
    *out = p;
    return DD_OK;
}
static HRESULT WINAPI dd_CreateSurface(dd_t* dd, DDSURFACEDESC* d, surf_t** out, P outer) {
    (void)dd, (void)outer;
    if (d->ddsCaps.dwCaps & DDSCAPS_PRIMARYSURFACE) {
        surf_t* p = surface_new(g_dd.w, g_dd.h, g_dd.bpp);
        p->primary = 1;
        if ((d->dwFlags & DDSD_BACKBUFFERCOUNT) && d->dwBackBufferCount) p->back = surface_new(g_dd.w, g_dd.h, g_dd.bpp);
        g_dd.primary = p;
        *out = p;
        fprintf(stderr, "[ddraw] primary %dx%dx%d, %s back buffer\n", g_dd.w, g_dd.h, g_dd.bpp, p->back ? "with" : "no");
        return DD_OK;
    }
    *out = surface_new(d->dwFlags & DDSD_WIDTH ? (int)d->dwWidth : g_dd.w, d->dwFlags & DDSD_HEIGHT ? (int)d->dwHeight : g_dd.h,
                       d->dwFlags & DDSD_PIXELFORMAT ? (int)d->ddpfPixelFormat.dwRGBBitCount : g_dd.bpp);
    return DD_OK;
}
static HRESULT WINAPI dd_FlipToGDISurface(dd_t* dd) { (void)dd; return DD_OK; }
static HRESULT WINAPI dd_GetCaps(dd_t* dd, DDCAPS* hw, DDCAPS* hel) {
    (void)dd;
    if (hw) memset((uint8_t*)hw + 4, 0, hw->dwSize - 4);
    if (hel) memset((uint8_t*)hel + 4, 0, hel->dwSize - 4);
    return DD_OK;
}
static HRESULT WINAPI dd_GetDisplayMode(dd_t* dd, DDSURFACEDESC* d) {
    surf_t s = { 0 };
    (void)dd;
    s.w = g_dd.w, s.h = g_dd.h, s.bpp = g_dd.bpp, s.pitch = g_dd.w * g_dd.bpp / 8;
    desc_out(d, &s);
    return DD_OK;
}
static HRESULT WINAPI dd_RestoreDisplayMode(dd_t* dd) { (void)dd; return DD_OK; }
static HRESULT WINAPI dd_SetCooperativeLevel(dd_t* dd, HWND w, DWORD fl) {
    (void)dd, (void)fl;
    g_dd.wnd = w;
    noct_window_ready(w);
    return DD_OK;
}
static HRESULT WINAPI dd_SetDisplayMode(dd_t* dd, DWORD w, DWORD h, DWORD bpp) {
    (void)dd;
    g_dd.w = (int)w, g_dd.h = (int)h, g_dd.bpp = (int)bpp;
    fprintf(stderr, "[ddraw] SetDisplayMode %lux%lux%lu\n", w, h, bpp);
    noct_mode_set((int)bpp);
    return DD_OK;
}
static HRESULT WINAPI dd_WaitForVerticalBlank(dd_t* dd, DWORD fl, HANDLE ev) { (void)dd, (void)fl, (void)ev; return DD_OK; }
static void* k_dd_vt[] = {
    any_QueryInterface, any_AddRef, any_Release, dd_Compact, dd_CreateClipper, dd_CreatePalette,
    dd_CreateSurface, dd_DuplicateSurface, dd_EnumDisplayModes, dd_EnumSurfaces, dd_FlipToGDISurface,
    dd_GetCaps, dd_GetDisplayMode, dd_GetFourCCCodes, dd_GetGDISurface, dd_GetMonitorFrequency,
    dd_GetScanLine, dd_GetVerticalBlankStatus, dd_Initialize, dd_RestoreDisplayMode,
    dd_SetCooperativeLevel, dd_SetDisplayMode, dd_WaitForVerticalBlank,
};

/* DirectDrawCreate(GUID*, LPDIRECTDRAW*, IUnknown*), bound in place of ddraw.dll's. */
HRESULT WINAPI noct_DirectDrawCreate(GUID* guid, void* out, void* outer) {
    static dd_t dd = { k_dd_vt };
    (void)guid, (void)outer;
    *(dd_t**)out = &dd;
    return DD_OK;
}
