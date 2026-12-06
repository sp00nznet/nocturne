/*
 * Nocturne (Terminal Reality, 1999; v1.01) - static recompilation host.
 *
 * A 32-bit host on pcrecomp's runtime/native32. The game is one Watcom C/C++
 * executable, nocturne.exe, mapped at its own base 0x00400000 (with its 42 MB
 * of BSS) and lifted whole. Windows' DLLs are the real ones, called through
 * native32's bridge; three things are answered here instead:
 *
 *   DirectDraw   ddraw.c: plain-memory surfaces the engine draws into itself
 *   tridx7.dll   renderer.c: the 37 APIDLL* exports on Direct3D 9, so the
 *                original renderer DLL is never loaded
 *   the window   pcrecomp's shared presenter (runtime/present): every frame
 *                from either goes through noct_show
 *
 * docs/bringup.md has each wall on the way and its fix.
 */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "nocturne.h"
#include "recomp_trace.h"

#define EXE_BASE 0x00400000u
#define FAKE_RENDERER 0x7FFE0000u    /* LoadLibrary("tridx7.dll"): never a real module */

static native32_module_t g_mods[] = { { "nocturne.exe", EXE_BASE } };
static char g_game_dir[MAX_PATH];
static DWORD g_watchdog_s, g_t0;
static int g_headless;
HWND g_noct_wnd;
int g_noct_classic, g_noct_software;

present_hooks present_title = {
    .name = "Nocturne", .section = "display", .scale = PRESENT_SHARP,
    /* F11 and F12 are the game's gamma keys */
    .game_keys = PRESENT_KEY_F11 | PRESENT_KEY_F12,
};

static void shim_MessageBoxA(void) {
    fprintf(stderr, "[messagebox] %s: %s\n", (char*)(uintptr_t)ARG(2), (char*)(uintptr_t)ARG(1));
    recomp_dump_trace("messagebox");
    g_eax = IDOK;
    g_esp += 4 + 4 * 4;
}

/* ---- the window ------------------------------------------------------------
 * The engine makes a 640x480 popup for an exclusive full screen mode. The
 * first frame hands it to the presenter: resizable, F10's menu, Alt+Enter
 * for borderless full screen, the picture scaled on the GPU. The game's own
 * moves of it are ignored then, and the sizing messages go to Windows, while
 * the game is told its client is still its frame. --classic keeps the plain
 * window, drawn with GDI. */
static WNDPROC g_game_proc;
static int g_frame_w = 640, g_frame_h = 480;

static LRESULT CALLBACK game_side(HWND h, UINT m, WPARAM wp, LPARAM lp) {
    switch (m) {
    case WM_WINDOWPOSCHANGING: case WM_GETMINMAXINFO: case WM_SIZING: case WM_NCHITTEST:
    case WM_NCCALCSIZE: case WM_STYLECHANGING:
        return DefWindowProcA(h, m, wp, lp);
    case WM_SIZE:
        lp = MAKELPARAM(g_frame_w, g_frame_h);
        break;
    }
    return CallWindowProcA(g_game_proc, h, m, wp, lp);
}

/* An unattended run (--key, --shot) may start without the foreground (a
 * scheduled task, a desktop of its own), and the engine sleeps while it is
 * inactive: told it is active from the start. */
static int g_unattended;
void noct_window_ready(HWND wnd) {
    if (g_noct_wnd) return;
    g_noct_wnd = wnd;
    if (g_unattended) PostMessageA(wnd, WM_ACTIVATEAPP, TRUE, 0);
}

#define OWNED(h) (!g_noct_classic && g_present_owns_window && (HWND)(uintptr_t)(h) == g_noct_wnd)

static void shim_CreateWindowExA(void) {
    HWND parent = (HWND)(uintptr_t)ARG(8);
    if (!g_noct_classic) present_dpi_aware();   /* the picture at the window's real pixels */
    g_eax = (uint32_t)(uintptr_t)CreateWindowExA(ARG(0), (LPCSTR)(uintptr_t)ARG(1), (LPCSTR)(uintptr_t)ARG(2), ARG(3),
                                                 ARG(4), ARG(5), ARG(6), ARG(7), parent, (HMENU)(uintptr_t)ARG(9),
                                                 (HINSTANCE)(uintptr_t)ARG(10), (LPVOID)(uintptr_t)ARG(11));
    if (g_eax && !parent) noct_window_ready((HWND)(uintptr_t)g_eax);
    g_esp += 4 + 12 * 4;
}

static void shim_MoveWindow(void) {
    if (OWNED(ARG(0))) g_eax = TRUE;
    else g_eax = MoveWindow((HWND)(uintptr_t)ARG(0), ARG(1), ARG(2), ARG(3), ARG(4), ARG(5));
    g_esp += 4 + 6 * 4;
}

/* F9, F10, Alt+Enter and the menu's right-click are the presenter's alone. */
static void shim_PeekMessageA(void) {
    MSG* m = (MSG*)(uintptr_t)ARG(0);
    for (;;) {
        g_eax = PeekMessageA(m, (HWND)(uintptr_t)ARG(1), ARG(2), ARG(3), ARG(4));
        if (g_noct_classic || !g_eax || !(ARG(4) & PM_REMOVE) || !present_takes_message(m)) break;
        TranslateMessage(m);
        DispatchMessageA(m);
    }
    g_esp += 4 + 5 * 4;
}

/* ---- the renderer DLL ------------------------------------------------------
 * nocturne.ini's rendererDLLPath (tridx7.dll, tridx6.dll, trid3d.dll or
 * tri3dfx.dll) is never loaded: a token comes back, and GetProcAddress on it
 * (pcrecomp's loader shim) finds the APIDLL* shims of renderer.c by name. */
static int is_renderer(const char* path) {
    const char* p = path;
    for (const char* s = path; *s; s++) if (*s == '\\' || *s == '/' || *s == ':') p = s + 1;
    return !_strnicmp(p, "tri", 3) && strchr(p, '.') && !_stricmp(strchr(p, '.'), ".dll");
}

static void shim_LoadLibraryA(void) {
    const char* nm = (const char*)(uintptr_t)ARG(0);
    if (is_renderer(nm)) {
        fprintf(stderr, "[renderer] LoadLibrary(%s): the Direct3D 9 renderer\n", nm);
        g_eax = FAKE_RENDERER;
    } else {
        g_eax = (uint32_t)(uintptr_t)LoadLibraryA(nm);
    }
    g_esp += 8;
}

static void shim_FreeLibrary(void) {
    g_eax = ARG(0) == FAKE_RENDERER ? TRUE : FreeLibrary((HMODULE)(uintptr_t)ARG(0));
    g_esp += 8;
}

static void shim_DirectDrawCreate(void) {
    g_eax = (uint32_t)noct_DirectDrawCreate((GUID*)(uintptr_t)ARG(0), (void*)(uintptr_t)ARG(1), (void*)(uintptr_t)ARG(2));
    g_esp += 4 + 3 * 4;
}

/* Past 4 GB GlobalMemoryStatus saturates at 0xFFFFFFFF, which the engine reads
 * as signed: "Windows is reporting 0.0MB of system RAM". A 1999 machine with
 * 256 MB and a 1 GB swap file instead (it warns under 64 MB, and under 200 MB
 * of free swap); the address space as it is. */
static void shim_GlobalMemoryStatus(void) {
    MEMORYSTATUS* m = (MEMORYSTATUS*)(uintptr_t)ARG(0);
    GlobalMemoryStatus(m);
    m->dwMemoryLoad = 25;
    m->dwTotalPhys = 256u << 20, m->dwAvailPhys = 192u << 20;
    m->dwTotalPageFile = m->dwAvailPageFile = 1u << 30;
    g_esp += 8;
}

/* WinMain copies the command line into a 256-byte buffer with argc right
 * after it: the host's own arguments overran it. The game takes none. */
static void shim_GetCommandLineA(void) {
    static char line[] = "nocturne.exe";
    g_eax = (uint32_t)(uintptr_t)line;
    g_esp += 4;
}

static const native32_shim_t g_host_shims[] = {
    { "GetCommandLineA", shim_GetCommandLineA },
    { "GlobalMemoryStatus", shim_GlobalMemoryStatus },
    { "MessageBoxA", shim_MessageBoxA },
    { "CreateWindowExA", shim_CreateWindowExA },
    { "MoveWindow", shim_MoveWindow },
    { "PeekMessageA", shim_PeekMessageA },
    { "LoadLibraryA", shim_LoadLibraryA },
    { "FreeLibrary", shim_FreeLibrary },
    { "DirectDrawCreate", shim_DirectDrawCreate },
};

/* ---- frames: the presenter, --shot S FILE, --fps -------------------------- */
static DWORD g_shot_s[16];
static char g_shot_file[16][MAX_PATH];
static int g_shots, g_shot_next, g_fps;
static DWORD g_fps_t0, g_fps_n;

static uint32_t px_rgb(const present_frame* f, int x, int y) {
    const uint8_t* row = (const uint8_t*)f->px + (size_t)y * f->pitch;
    if (f->bpp == 8) return f->pal ? f->pal[row[x]] : row[x] * 0x010101u;
    if (f->bpp == 16) {
        uint16_t p = ((const uint16_t*)row)[x];
        return (uint32_t)(p >> 11) << 19 | (uint32_t)((p >> 5) & 63) << 10 | (uint32_t)(p & 31) << 3;
    }
    return ((const uint32_t*)row)[x];
}

static void write_bmp(const char* file, const present_frame* f) {
    DWORD stride = ((DWORD)f->w * 3 + 3) & ~3u;
    BITMAPINFOHEADER bh = { sizeof bh, f->w, f->h, 1, 24, BI_RGB };
    BITMAPFILEHEADER fh = { 0x4D42, (DWORD)(sizeof fh + sizeof bh + stride * f->h), 0, 0, sizeof fh + sizeof bh };
    uint8_t* out = (uint8_t*)calloc(stride, (size_t)f->h);
    FILE* fp = fopen(file, "wb");
    for (int y = 0; y < f->h; y++)
        for (int x = 0; x < f->w; x++) {
            uint32_t c = px_rgb(f, x, y);
            uint8_t* o = out + (size_t)(f->h - 1 - y) * stride + x * 3;
            o[0] = (uint8_t)c, o[1] = (uint8_t)(c >> 8), o[2] = (uint8_t)(c >> 16);
        }
    if (fp) {
        fwrite(&fh, sizeof fh, 1, fp);
        fwrite(&bh, sizeof bh, 1, fp);
        fwrite(out, stride, (size_t)f->h, fp);
        fclose(fp);
        printf("[shot] %dx%dx%d -> %s at %lu ms\n", f->w, f->h, f->bpp, file, GetTickCount() - g_t0);
    }
    free(out);
}

static void show_gdi(HWND wnd, const present_frame* f) {
    struct { BITMAPINFOHEADER h; DWORD c[256]; } bi;
    RECT rc;
    memset(&bi, 0, sizeof bi);
    bi.h.biSize = sizeof bi.h, bi.h.biWidth = f->pitch * 8 / f->bpp, bi.h.biHeight = -f->h;
    bi.h.biPlanes = 1, bi.h.biBitCount = (WORD)f->bpp, bi.h.biCompression = BI_RGB;
    if (f->bpp == 8) { if (f->pal) memcpy(bi.c, f->pal, sizeof bi.c); bi.h.biClrUsed = 256; }
    if (f->bpp == 16) { bi.h.biCompression = BI_BITFIELDS; bi.c[0] = 0xF800, bi.c[1] = 0x07E0, bi.c[2] = 0x001F; }
    GetClientRect(wnd, &rc);
    HDC dc = GetDC(wnd);
    SetStretchBltMode(dc, COLORONCOLOR);
    StretchDIBits(dc, 0, 0, rc.right, rc.bottom, 0, 0, f->w, f->h, f->px, (BITMAPINFO*)&bi, DIB_RGB_COLORS, SRCCOPY);
    ReleaseDC(wnd, dc);
}

/* --key times count from the first frame after the game's own display mode
 * (16 or 32 bits; the logos before it are 8): start-up and the intro took
 * from 2 to 20 seconds on a busy VM, and swallowed keys sent too soon. */
static volatile DWORD g_first_frame, g_game_mode;
void noct_mode_set(int bpp) { if (bpp >= 16 && !g_game_mode) g_first_frame = 0, g_game_mode = 1; }

void noct_show(HWND wnd, const present_frame* f) {
    DWORD now = GetTickCount();
    if (!g_first_frame && g_game_mode) g_first_frame = now;
    if (!wnd) wnd = g_noct_wnd;
    if (g_fps) {
        if (!g_fps_t0) g_fps_t0 = now;
        if (++g_fps_n, now - g_fps_t0 >= 10000) {
            printf("[fps] %.1f at %dx%dx%d\n", g_fps_n * 1000.0 / (now - g_fps_t0), f->w, f->h, f->bpp);
            g_fps_t0 = now, g_fps_n = 0;
        }
    }
    while (g_shot_next < g_shots && g_first_frame && now - g_first_frame >= g_shot_s[g_shot_next] * 1000)   /* as --key counts */
        write_bmp(g_shot_file[g_shot_next++], f);
    if (!wnd) return;
    g_frame_w = f->w, g_frame_h = f->h;
    if (!g_noct_classic) {
        int first = !g_game_proc;
        if (present_show(wnd, f)) {
            if (first) g_game_proc = (WNDPROC)present_swap_game_proc((void*)game_side);
            return;
        }
    }
    show_gdi(wnd, f);
}

/* ---- --key VK@S[+MS]: keys posted to the game's window ---------------------
 * Posted, not SendInput: under --headless the window is on a desktop of its
 * own, and SendInput would type into the user's session. The engine reads
 * WM_KEYDOWN's scan code (lParam bits 16-24, the extended bit included), polls
 * held keys once a frame (so a key is held MS, 300 by default: a slow
 * software frame misses a shorter one), and ignores input while inactive.
 * S counts from the first frame in the game's own display mode (below). */
static struct { WORD vk; DWORD at, hold; } g_input[96];
static int g_ninput;

static DWORD WINAPI input_thread(LPVOID unused) {
    (void)unused;
    while (!g_first_frame) Sleep(20);
    printf("[key] times count from %lu ms\n", g_first_frame - g_t0);
    for (int i = 0; i < g_ninput; i++) {
        DWORD at = g_first_frame + g_input[i].at, now = GetTickCount();
        if (at > now) Sleep(at - now);
        HWND w = g_noct_wnd;
        if (!w) { printf("[key] no window yet\n"); continue; }
        UINT vk = g_input[i].vk, sc = MapVirtualKeyA(vk, MAPVK_VK_TO_VSC);
        if ((vk >= VK_PRIOR && vk <= VK_DOWN) || vk == VK_INSERT || vk == VK_DELETE) sc |= 0x100;
        PostMessageA(w, WM_ACTIVATEAPP, TRUE, 0);
        PostMessageA(w, WM_KEYDOWN, vk, 1 | (sc << 16));
        Sleep(g_input[i].hold);
        PostMessageA(w, WM_KEYUP, vk, 1 | (sc << 16) | 0xC0000000u);
        printf("[key] 0x%02X at %lu ms\n", vk, GetTickCount() - g_t0);
    }
    return 0;
}

static int add_key(const char* spec) {
    const char* at = strchr(spec, '@');
    if (!at || g_ninput >= 96) return 0;
    g_input[g_ninput].vk = (WORD)strtoul(spec, NULL, 0);
    g_input[g_ninput].at = (DWORD)(atof(at + 1) * 1000);
    g_input[g_ninput].hold = strchr(at, '+') ? strtoul(strchr(at, '+') + 1, NULL, 0) : 300;
    g_ninput++;
    return 1;
}

/* ---- diagnostics ---------------------------------------------------------- */

void recomp_not_lifted(uint32_t va) {
    fprintf(stderr, "\n[not-lifted] sub_%08X  (called from 0x%08X)\n", va, g_cur_func);
    recomp_dump_trace("not-lifted");
    native32_dump_icalls(8);
    fflush(stderr);
    TerminateProcess(GetCurrentProcess(), 2);
}

recomp_func_t recomp_lookup_manual(uint32_t va) { (void)va; return NULL; }

static LONG CALLBACK crash(EXCEPTION_POINTERS* ep) {
    static volatile LONG once;
    EXCEPTION_RECORD* r = ep->ExceptionRecord;
    HMODULE hm;
    if ((r->ExceptionCode & 0xF0000000u) != 0xC0000000u) return EXCEPTION_CONTINUE_SEARCH;
    /* A fault inside a Windows DLL is its own business first (they probe
     * with __try); only the host (lifted code) and code outside any module. */
    if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                           (LPCSTR)r->ExceptionAddress, &hm) && hm != GetModuleHandleA(NULL))
        return EXCEPTION_CONTINUE_SEARCH;
    if (InterlockedExchange(&once, 1)) { Sleep(5000); TerminateProcess(GetCurrentProcess(), 3); }
    fprintf(stderr, "\n=== fault 0x%08lX at %p, thread %lu ===\n", r->ExceptionCode, r->ExceptionAddress,
            GetCurrentThreadId());
    if (r->ExceptionCode == EXCEPTION_ACCESS_VIOLATION && r->NumberParameters >= 2)
        fprintf(stderr, "  %s of 0x%08X\n", r->ExceptionInformation[0] == 0 ? "read" :
                r->ExceptionInformation[0] == 1 ? "write" : "execute", (uint32_t)r->ExceptionInformation[1]);
    fprintf(stderr, "  in lifted sub_%08X, last native call %s\n", g_cur_func, g_cur_import);
    fprintf(stderr, "  eax=%08X ecx=%08X edx=%08X ebx=%08X esp=%08X ebp=%08X esi=%08X edi=%08X\n",
            g_eax, g_ecx, g_edx, g_ebx, g_esp, g_ebp, g_esi, g_edi);
    native32_dump_icalls(12);
    recomp_trace_flush();
    TerminateProcess(GetCurrentProcess(), 3);
    return EXCEPTION_CONTINUE_SEARCH;
}

static DWORD WINAPI watchdog(LPVOID unused) {
    (void)unused;
    Sleep(g_watchdog_s * 1000);
    fprintf(stderr, "\n[watchdog] %lu s: in sub_%08X, last native call %s, %u indirect calls\n",
            g_watchdog_s, g_cur_func, g_cur_import, g_icall_count);
    native32_dump_icalls(8);
    recomp_trace_flush();
    sound_flush();
    fflush(stderr);
    TerminateProcess(GetCurrentProcess(), 4);
    return 0;
}

/* ---- main ----------------------------------------------------------------- */

/* SYSTEM/nocturne.ini is written by the discs' installer, not unpacked from
 * the cabinets, and the engine stops without it ("Please copy Nocturne to
 * your hard drive"). Made here if missing: the renderer to load and the mode;
 * the engine fills in the rest of its defaults and saves them on exit. */
static void ensure_ini(void) {
    char path[MAX_PATH];
    _snprintf(path, sizeof path - 1, "%s\\SYSTEM\\nocturne.ini", g_game_dir);
    path[MAX_PATH - 1] = 0;
    if (GetFileAttributesA(path) != INVALID_FILE_ATTRIBUTES) return;
    FILE* f = fopen(path, "w");
    if (!f) { fprintf(stderr, "cannot write %s\n", path); return; }
    fputs("; Nocturne settings (written by the recomp: no installer ran)\n\n"
          "[Graphics]\nrendererDLLPath=tridx7.dll\nuseDirect3D=1\n"
          "gamePIXX=640\ngamePIXY=480\ngameBPP=32\n"
          /* The hero, the Stranger: missing, the engine takes 0, a model the
           * opening script cannot seat ("gabriela.dfm does not have state
           * sitting", HQ-ACT1.scr line 290). */
          "heroNumber=2\n\n"
          /* Software mixing into one stream: Windows has had no hardware
           * mixing since Vista, and the --wav tap reads that stream. */
          "[Sound]\nHwMixingEnabled=0\n", f);
    fclose(f);
    printf("  wrote %s\n", path);
}

static int usage(void) {
    printf("usage: nocturne_recomp [--run] [--game DIR] [--classic] [--software]\n"
           "                       [--fullscreen] [--windowed] [--scale sharp|smooth|crt|nearest|integer]\n"
           "                       [--look natural|vivid] [--vsync 0|1] [--gdi] [--no-pad]\n"
           "       testing:        [--headless] [--mute] [--watchdog S] [--fps] [--shot S FILE.bmp] [--wav FILE]\n"
           "                       [--key VK@S[+MS]] [--native-trace] [--callbacks]\n");
    recomp_trace_help();
    return 1;
}

static int host_main(int argc, char** argv) {
    const char* game = "game";
    const char* wav = NULL;
    int run = 0;
    setvbuf(stderr, NULL, _IONBF, 0);
    setvbuf(stdout, NULL, _IONBF, 0);
    /* Silent test runs: --mute, and --headless unless PCRECOMP_MUTE says
     * otherwise (native32_init mutes the audio session). Set before the
     * relaunches, which inherit it. */
    for (int i = 1; i < argc; i++)
        if (!strcmp(argv[i], "--mute") ||
            (!strcmp(argv[i], "--headless") && !GetEnvironmentVariableA("PCRECOMP_MUTE", NULL, 0)))
            SetEnvironmentVariableA("PCRECOMP_MUTE", "1");
    for (int i = 1; i < argc; i++) {
        int rc;
        if (!strcmp(argv[i], "--classic")) g_noct_classic = 1;
        if (!strcmp(argv[i], "--headless")) g_headless = 1;
        if (!strcmp(argv[i], "--headless") && (rc = native32_headless()) >= 0) return rc;
    }
    if (!g_noct_classic) present_load_settings();   /* nocturne_recomp.ini; the command line wins */
    for (int i = 1; i < argc; i++) {
        int n = recomp_trace_arg(argc, argv, i);
        if (n) { i += n - 1; continue; }
        if (!strcmp(argv[i], "--run")) run = 1;
        else if (!strcmp(argv[i], "--headless") || !strcmp(argv[i], "--mute") || !strcmp(argv[i], "--classic")) ;
        else if (!g_noct_classic && present_arg(argc, argv, &i)) ;
        else if (!strcmp(argv[i], "--software")) g_noct_software = 1;
        else if (!strcmp(argv[i], "--game") && i + 1 < argc) game = argv[++i];
        else if (!strcmp(argv[i], "--watchdog") && i + 1 < argc) g_watchdog_s = strtoul(argv[++i], NULL, 0);
        else if (!strcmp(argv[i], "--shot") && i + 2 < argc && g_shots < 16) {
            g_unattended = 1;
            g_shot_s[g_shots] = (DWORD)atof(argv[++i]);
            GetFullPathNameA(argv[++i], MAX_PATH, g_shot_file[g_shots++], NULL);
        }
        else if (!strcmp(argv[i], "--key") && i + 1 < argc) { g_unattended = 1; if (!add_key(argv[++i])) return usage(); }
        else if (!strcmp(argv[i], "--fps")) g_fps = 1;
        else if (!strcmp(argv[i], "--wav") && i + 1 < argc) wav = argv[++i];
        else if (!strcmp(argv[i], "--native-trace")) native32_trace_native = 1;
        else if (!strcmp(argv[i], "--callbacks")) native32_trace_callbacks = 1;
        else return usage();
    }
    GetFullPathNameA(game, MAX_PATH, g_game_dir, NULL);
    {
        char exe[MAX_PATH];
        _snprintf(exe, sizeof exe - 1, "%s\\nocturne.exe", g_game_dir);
        exe[MAX_PATH - 1] = 0;
        /* The game's stack below its image, where Windows put it: WinMain
         * touches 256 KB of it downward and stops at the first word higher
         * than its own address (a stale return address, on Windows). Above
         * the image none ever was, and it ran off the bottom. 896 KB of its
         * 1 MB reserve: what fits under 0x400000 beside WOW64's own. */
        native32_guest_stack(EXE_BASE, 0x000E0000u);
        native32_hold_image(exe, EXE_BASE);
    }

    native32_init();
    AddVectoredExceptionHandler(0, crash);
    printf("Nocturne recomp host\n  lifted functions in dispatch: %u\n  %s\n", recomp_dispatch_count,
           g_noct_classic ? "classic window" : "presenter");
    if (native32_modules_map(g_game_dir, g_game_dir, g_mods, 1) != 1) {
        fprintf(stderr, "cannot map %s\\nocturne.exe at 0x%08X\n", g_game_dir, EXE_BASE);
        return 1;
    }
    int nh = (int)(sizeof g_host_shims / sizeof g_host_shims[0]);
    int ns = nh + g_renderer_nshims + g_sound_nshims;
    native32_shim_t* shims = (native32_shim_t*)calloc(ns, sizeof *shims);
    memcpy(shims, g_host_shims, sizeof g_host_shims);
    memcpy(shims + nh, g_renderer_shims, g_renderer_nshims * sizeof *shims);
    memcpy(shims + nh + g_renderer_nshims, g_sound_shims, g_sound_nshims * sizeof *shims);
    sound_init(wav);
    int missing = native32_modules_bind(shims, ns);
    if (missing) fprintf(stderr, "warning: %d imports unresolved\n", missing);
    IMAGE_NT_HEADERS32* nt = (IMAGE_NT_HEADERS32*)(uintptr_t)(EXE_BASE + MEM32(EXE_BASE + 0x3C));
    uint32_t entry = EXE_BASE + nt->OptionalHeader.AddressOfEntryPoint;
    if (!run) {
        printf("\n(dry run: mapped and bound; --run enters 0x%08X)\n", entry);
        return missing ? 1 : 0;
    }
    /* An Xbox controller as the keys of the game's default layout (they are
     * read by scan code, so the game's Controls page still decides what each
     * does). The menus move with the stick. */
    if (!g_noct_classic)
        present_pad_keys("; Nocturne's default keys, pressed by the pad (F10 > Edit controller.ini)\r\n"
                         "stick_up = UPARROW      ; walk\r\nstick_down = DOWNARROW  ; back up\r\n"
                         "stick_left = LEFTARROW  ; turn\r\nstick_right = RIGHTARROW\r\n"
                         "rt = SPACE              ; fire\r\nlt = D                  ; draw the weapon\r\n"
                         "lb = Z                  ; strafe left\r\nrb = X                  ; strafe right\r\n"
                         "a = ENTER               ; use, and pick in menus\r\nb = SHIFT               ; run\r\n"
                         "x = G                   ; jump\r\ny = F                   ; flashlight\r\n"
                         "dpad_up = =             ; next weapon\r\ndpad_down = -           ; previous weapon\r\n"
                         "dpad_right = [          ; next item\r\ndpad_left = ]           ; previous item\r\n"
                         "left_stick = Q          ; aim up\r\nright_stick = A         ; aim down\r\n"
                         "start = ESCAPE          ; menu\r\nback = I                ; infrared\r\n");
    if (!SetCurrentDirectoryA(g_game_dir)) { fprintf(stderr, "cannot enter %s\n", g_game_dir); return 1; }
    ensure_ini();
    g_t0 = GetTickCount();
    if (g_watchdog_s) CloseHandle(CreateThread(NULL, 0, watchdog, NULL, 0, NULL));
    if (g_ninput) CloseHandle(CreateThread(NULL, 0, input_thread, NULL, 0, NULL));
    if (!native32_attach_imports(EXE_BASE)) return 1;
    printf("  entering 0x%08X\n\n", entry);
    /* The game reopens stderr as stderr.txt, closing the handle it was given:
     * ours, and the host's log went into stderr.txt after it. It gets copies. */
    static const DWORD std_ids[2] = { STD_OUTPUT_HANDLE, STD_ERROR_HANDLE };
    for (int i = 0; i < 2; i++) {
        HANDLE h = GetStdHandle(std_ids[i]), d;
        if (h && h != INVALID_HANDLE_VALUE &&
            DuplicateHandle(GetCurrentProcess(), h, GetCurrentProcess(), &d, 0, FALSE, DUPLICATE_SAME_ACCESS))
            SetStdHandle(std_ids[i], d);
    }
    native32_call_guest(entry, 0, NULL);
    printf("\nentry returned eax=%08X\n", g_eax);
    return (int)g_eax;
}

/* Lifted code runs on the host's C stack and nests deeply, so it gets 16 MB on
 * a thread of its own; the first thread is linked with 256 KB (CMakeLists.txt)
 * so its stack fits below nocturne.exe (native32_hold_image). */
static int g_argc;
static char** g_argv;
static DWORD WINAPI host_thread(LPVOID unused) { (void)unused; return (DWORD)host_main(g_argc, g_argv); }

int main(int argc, char** argv) {
    DWORD code = 1;
    g_argc = argc;
    g_argv = argv;
    HANDLE t = CreateThread(NULL, 16u << 20, host_thread, NULL, STACK_SIZE_PARAM_IS_A_RESERVATION, NULL);
    if (!t) return 1;
    WaitForSingleObject(t, INFINITE);
    GetExitCodeThread(t, &code);
    return (int)code;
}
