/*
 * sound.c - what the game plays, mixed down to a WAV (--wav FILE), so a
 * muted run can prove its sound (PCRECOMP_MUTE mutes the process's audio
 * session, not what the game hands DirectSound or waveOut).
 *
 * Nocturne imports DirectSoundCreate by ordinal (DSOUND.dll #1), so it is
 * shimmed by that name. The engine gives every sound its own secondary
 * buffer and lets DirectSound mix them, so there is no one stream to copy:
 * the tap mixes again, on a timeline that starts at the first sound. It
 * keeps a copy of each buffer, written at the game's own Lock and Unlock
 * (the tap never locks a buffer itself). A one-shot buffer's copy is mixed
 * in whole at its Play, at the volume, pan and frequency it was given; a
 * looping one (a stream the game refills) is followed by its play cursor at
 * each Unlock, Play and Stop, and what the cursor passed is laid down after
 * what came before. A sound stopped early still sounds to its end in the
 * WAV. What goes out through waveOut is laid down at each waveOutWrite.
 *
 * The WAV is 22050 Hz, 16-bit stereo, rewritten every few seconds and by the
 * watchdog: the run is stopped from outside.
 */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <mmsystem.h>
#include <mmreg.h>
#include <dsound.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "nocturne.h"

#define RATE 22050
#define MAX_S 900                     /* seconds of timeline */
static FILE* g_wav;
static short* g_mix;                  /* stereo frames, MAX_S * RATE */
static DWORD g_t0, g_end, g_flushed;  /* first Play; frames used; at the last flush */
static CRITICAL_SECTION g_cs;

typedef HRESULT (WINAPI *create_t)(const GUID*, void**, void*);
typedef HRESULT (WINAPI *csb_t)(void*, const void*, void**, void*);
typedef HRESULT (WINAPI *play_t)(void*, DWORD, DWORD, DWORD);
typedef HRESULT (WINAPI *stop_t)(void*);
typedef HRESULT (WINAPI *unlock_t)(void*, void*, DWORD, void*, DWORD);
typedef HRESULT (WINAPI *lock_t)(void*, DWORD, DWORD, void**, DWORD*, void**, DWORD*, DWORD);
typedef ULONG (WINAPI *release_t)(void*);
static csb_t g_csb;

/* The buffer class's methods, by vtable (the primary's and the secondary's
 * may differ), and the ones the hooks replaced. */
#define VT(b, i) ((*(void***)(b))[i])
static struct { void** vt; play_t play; stop_t stop; lock_t lock; unlock_t unlock; release_t release; } g_cls[4];
static int cls_of(void* b) {
    for (int i = 0; i < 4; i++) if (g_cls[i].vt == *(void***)b) return i;
    return 0;
}

/* The tap's memory, taken from the top of the address space down and never
 * given back, so the game's own allocations land where they would without
 * the tap (100 MB of timeline in the C heap would move them). */
static BYTE *g_arena, *g_arena_top, *g_arena_end, *g_arena_done;
static void* tap_alloc(size_t n) {
    n = (n + 15) & ~(size_t)15;
    if (!g_arena || n > (size_t)(g_arena_end - g_arena_top)) return NULL;
    BYTE* p = g_arena_top;
    g_arena_top += n;
    if (g_arena_top > g_arena_done) {   /* committed 1 MB at a time: zeroed */
        size_t c = ((size_t)(g_arena_top - g_arena_done) + 0xFFFFF) & ~(size_t)0xFFFFF;
        if (c > (size_t)(g_arena_end - g_arena_done)) c = (size_t)(g_arena_end - g_arena_done);
        if (!VirtualAlloc(g_arena_done, c, MEM_COMMIT, PAGE_READWRITE)) { g_arena_top = p; return NULL; }
        g_arena_done += c;
    }
    return p;
}

/* Each buffer's copy, and where its last Lock started. */
#define NBUF 4096   /* ponytail: slots are not reused after Release; past 4096 buffers the newest go untapped */
static struct { void* b; BYTE* copy; DWORD size, lock_at; } g_bufs[NBUF];
static int buf_of(void* b, int add) {
    unsigned h = (unsigned)(((uintptr_t)b >> 4) * 2654435761u) % NBUF;
    for (int n = 0; n < NBUF; n++, h = (h + 1) % NBUF) {
        if (g_bufs[h].b == b) return (int)h;
        if (!g_bufs[h].b) {
            if (!add) return -1;
            DSBCAPS caps = { sizeof caps };
            if (((HRESULT (WINAPI *)(void*, DSBCAPS*))VT(b, 3))(b, &caps) != S_OK) return -1;
            if (!(g_bufs[h].copy = (BYTE*)tap_alloc(caps.dwBufferBytes))) return -1;
            g_bufs[h].b = b, g_bufs[h].size = caps.dwBufferBytes;
            return (int)h;
        }
    }
    return -1;
}

/* A looping buffer the tap follows. */
static struct { void* b; DWORD size, last, at; WAVEFORMATEX f; } g_loop[32];

static void* vt_hook(void** vt, int i, void* fn) {
    DWORD old;
    void* was = vt[i];
    VirtualProtect(&vt[i], sizeof(void*), PAGE_READWRITE, &old);
    vt[i] = fn;
    VirtualProtect(&vt[i], sizeof(void*), old, &old);
    return was;
}

static DWORD now_frame(void) { return (DWORD)((GetTickCount() - g_t0) * (unsigned long long)RATE / 1000); }

static void flush(void) {
    if (!g_wav || g_end == g_flushed) return;
    DWORD data = g_end * 4, riff = 36 + data, fsize = 16;
    WAVEFORMATEX f = { WAVE_FORMAT_PCM, 2, RATE, RATE * 4, 4, 16, 0 };
    fseek(g_wav, 0, SEEK_SET);
    fwrite("RIFF", 1, 4, g_wav), fwrite(&riff, 4, 1, g_wav), fwrite("WAVEfmt ", 1, 8, g_wav);
    fwrite(&fsize, 4, 1, g_wav), fwrite(&f, 16, 1, g_wav), fwrite("data", 1, 4, g_wav), fwrite(&data, 4, 1, g_wav);
    fseek(g_wav, 44 + g_flushed * 4, SEEK_SET);
    fwrite(g_mix + g_flushed * 2, 4, g_end - g_flushed, g_wav);
    fflush(g_wav);
    g_flushed = g_end;
}

/* PCM in format f (8 or 16 bits, 1 or 2 channels, played at hz) mixed in
 * at frame `at` with gains l and r; returns the frames it took. */
static DWORD mix(const void* pcm, DWORD bytes, const WAVEFORMATEX* f, DWORD hz, DWORD at, float l, float r) {
    int ch = f->nChannels, b16 = f->wBitsPerSample == 16, step = f->nBlockAlign;
    DWORD n = bytes / step;
    double ratio = (double)hz / RATE;
    DWORD out = (DWORD)(n / ratio);
    if (at >= MAX_S * RATE) return out;
    if (at + out > MAX_S * RATE) out = MAX_S * RATE - at;
    for (DWORD i = 0; i < out; i++) {
        DWORD k = (DWORD)(i * ratio);
        if (k >= n) break;
        const BYTE* s = (const BYTE*)pcm + k * step;
        int a = b16 ? ((const short*)s)[0] : (s[0] - 128) << 8;
        int c = ch == 2 ? (b16 ? ((const short*)s)[1] : (s[1] - 128) << 8) : a;
        short* d = g_mix + (at + i) * 2;
        int x = d[0] + (int)(a * l), y = d[1] + (int)(c * r);
        d[0] = (short)(x > 32767 ? 32767 : x < -32768 ? -32768 : x);
        d[1] = (short)(y > 32767 ? 32767 : y < -32768 ? -32768 : y);
    }
    if (at + out > g_end) g_end = at + out;
    return out;
}

/* The gains and the rate a buffer plays at now. */
static void params(void* b, const WAVEFORMATEX* f, float* l, float* r, DWORD* hz) {
    LONG vol = 0, pan = 0;
    DWORD freq = 0;
    ((HRESULT (WINAPI *)(void*, LONG*))VT(b, 6))(b, &vol);
    ((HRESULT (WINAPI *)(void*, LONG*))VT(b, 7))(b, &pan);
    ((HRESULT (WINAPI *)(void*, DWORD*))VT(b, 8))(b, &freq);
    float g = powf(10.0f, vol / 2000.0f);
    *l = g * (pan > 0 ? powf(10.0f, -pan / 2000.0f) : 1.0f);
    *r = g * (pan < 0 ? powf(10.0f, pan / 2000.0f) : 1.0f);
    *hz = freq ? freq : f->nSamplesPerSec;
}

static int format(void* b, WAVEFORMATEX* f) {
    DWORD got;
    return ((HRESULT (WINAPI *)(void*, WAVEFORMATEX*, DWORD, DWORD*))VT(b, 5))(b, f, sizeof *f, &got) == S_OK &&
           f->wFormatTag == WAVE_FORMAT_PCM && (f->wBitsPerSample == 8 || f->wBitsPerSample == 16);
}

/* [from, to) of a buffer's copy, wrapping, mixed in at `at`; the frames it took. */
static DWORD mix_span(void* b, DWORD from, DWORD to, const WAVEFORMATEX* f, DWORD at) {
    int k = buf_of(b, 0);
    if (k < 0) return 0;
    DWORD size = g_bufs[k].size, n = to >= from ? to - from : size - from + to, took;
    if (!n || from >= size) return 0;
    float l, r;
    DWORD hz;
    params(b, f, &l, &r, &hz);
    DWORD n1 = n <= size - from ? n : size - from;
    took = mix(g_bufs[k].copy + from, n1, f, hz, at, l, r);
    if (n > n1) took += mix(g_bufs[k].copy, n - n1, f, hz, at + took, l, r);
    return took;
}

static DWORD g_n_once, g_n_loops, g_loop_frames;   /* what the log says at the end */

/* A followed loop: what its play cursor passed since the last look. */
static void follow(int i) {
    DWORD play, write;
    if (((HRESULT (WINAPI *)(void*, DWORD*, DWORD*))VT(g_loop[i].b, 4))(g_loop[i].b, &play, &write) != S_OK) return;
    if (play != g_loop[i].last) {
        DWORD at = g_loop[i].at, now = now_frame();
        if (at + RATE / 2 < now) at = now;   /* fell behind (a stall): from now */
        DWORD took = mix_span(g_loop[i].b, g_loop[i].last, play, &g_loop[i].f, at);
        g_loop[i].at = at + took, g_loop_frames += took;
        g_loop[i].last = play;
    }
}
static int loop_of(void* b) {
    for (int i = 0; i < 32; i++) if (g_loop[i].b == b) return i;
    return -1;
}

static void tick(void) {
    static DWORD said;
    if (GetTickCount() - said > 5000) flush(), said = GetTickCount();
}

static HRESULT WINAPI hook_Play(void* b, DWORD r1, DWORD prio, DWORD flags) {
    HRESULT hr = g_cls[cls_of(b)].play(b, r1, prio, flags);
    EnterCriticalSection(&g_cs);
    if (!g_t0) g_t0 = GetTickCount();
    WAVEFORMATEX f;
    DSBCAPS caps = { sizeof caps };
    if (hr == S_OK && format(b, &f) && ((HRESULT (WINAPI *)(void*, DSBCAPS*))VT(b, 3))(b, &caps) == S_OK) {
        if (flags & DSBPLAY_LOOPING) {
            int i = loop_of(b);
            if (i < 0) for (i = 0, g_n_loops++; i < 32 && g_loop[i].b; i++) {}
            if (i < 32) {
                DWORD play, write;
                ((HRESULT (WINAPI *)(void*, DWORD*, DWORD*))VT(b, 4))(b, &play, &write);
                g_loop[i].b = b, g_loop[i].size = caps.dwBufferBytes, g_loop[i].last = play;
                g_loop[i].at = now_frame(), g_loop[i].f = f;
                if (g_n_loops <= 8)
                    printf("[sound] looping stream at %.1f s: %lu bytes, %lu Hz, %u bits, %u channels\n", now_frame() / (double)RATE,
                           (unsigned long)caps.dwBufferBytes, (unsigned long)f.nSamplesPerSec, f.wBitsPerSample, f.nChannels);
            }
        } else {
            DWORD play, write;
            ((HRESULT (WINAPI *)(void*, DWORD*, DWORD*))VT(b, 4))(b, &play, &write);
            mix_span(b, play, play ? play : caps.dwBufferBytes, &f, now_frame());
            g_n_once++;
        }
    }
    tick();
    LeaveCriticalSection(&g_cs);
    return hr;
}

static HRESULT WINAPI hook_Stop(void* b) {
    EnterCriticalSection(&g_cs);
    int i = loop_of(b);
    if (i >= 0) follow(i), g_loop[i].b = NULL;
    LeaveCriticalSection(&g_cs);
    return g_cls[cls_of(b)].stop(b);
}

static HRESULT WINAPI hook_Lock(void* b, DWORD at, DWORD n, void** p1, DWORD* n1, void** p2, DWORD* n2, DWORD fl) {
    HRESULT hr = g_cls[cls_of(b)].lock(b, at, n, p1, n1, p2, n2, fl);
    EnterCriticalSection(&g_cs);
    int k = buf_of(b, 1);
    if (k >= 0) {
        DWORD play = 0, write = 0;
        if (fl & DSBLOCK_FROMWRITECURSOR)
            ((HRESULT (WINAPI *)(void*, DWORD*, DWORD*))VT(b, 4))(b, &play, &write), at = write;
        g_bufs[k].lock_at = fl & DSBLOCK_ENTIREBUFFER ? 0 : at;
    }
    LeaveCriticalSection(&g_cs);
    return hr;
}

static HRESULT WINAPI hook_Unlock(void* b, void* p1, DWORD n1, void* p2, DWORD n2) {
    EnterCriticalSection(&g_cs);
    int k = buf_of(b, 0);
    if (k >= 0 && p1) {   /* what the game wrote, into the copy, before it is let go */
        DWORD at = g_bufs[k].lock_at, size = g_bufs[k].size;
        if (at < size) memcpy(g_bufs[k].copy + at, p1, n1 <= size - at ? n1 : size - at);
        if (p2 && n2 <= size) memcpy(g_bufs[k].copy, p2, n2);
    }
    LeaveCriticalSection(&g_cs);
    HRESULT hr = g_cls[cls_of(b)].unlock(b, p1, n1, p2, n2);
    EnterCriticalSection(&g_cs);
    int i = loop_of(b);
    if (i >= 0) follow(i);
    tick();
    LeaveCriticalSection(&g_cs);
    return hr;
}

static ULONG WINAPI hook_Release(void* b) {
    release_t real = g_cls[cls_of(b)].release;
    ULONG n = real(b);
    if (!n) {   /* gone: its copy too, and the slot (the next probe chain stays whole: tombstone) */
        EnterCriticalSection(&g_cs);
        int k = buf_of(b, 0), i = loop_of(b);
        if (k >= 0) g_bufs[k].copy = NULL, g_bufs[k].size = 0, g_bufs[k].b = (void*)1;   /* ponytail: its copy is not reused */
        if (i >= 0) g_loop[i].b = NULL;
        LeaveCriticalSection(&g_cs);
    }
    return n;
}

static HRESULT WINAPI hook_CreateSoundBuffer(void* ds, const void* desc, void** out, void* outer) {
    HRESULT r = g_csb(ds, desc, out, outer);
    if (r != S_OK || !*out) return r;
    void** vt = *(void***)*out;
    int k;
    for (k = 0; k < 4 && g_cls[k].vt && g_cls[k].vt != vt; k++) {}
    if (k < 4 && !g_cls[k].vt) {
        g_cls[k].vt = vt;
        g_cls[k].play = (play_t)vt_hook(vt, 12, (void*)hook_Play);
        g_cls[k].stop = (stop_t)vt_hook(vt, 18, (void*)hook_Stop);
        g_cls[k].lock = (lock_t)vt_hook(vt, 11, (void*)hook_Lock);
        g_cls[k].unlock = (unlock_t)vt_hook(vt, 19, (void*)hook_Unlock);
        g_cls[k].release = (release_t)vt_hook(vt, 2, (void*)hook_Release);
        printf("[sound] tapping a buffer class (%d)\n", k);
    }
    return r;
}

static HRESULT WINAPI host_DirectSoundCreate(const GUID* dev, void** out, void* outer) {
    static create_t real;
    if (!real) real = (create_t)GetProcAddress(LoadLibraryA("dsound.dll"), "DirectSoundCreate");
    HRESULT r = real(dev, out, outer);
    if (r == S_OK && *out && g_wav && !g_csb) g_csb = (csb_t)vt_hook(*(void***)*out, 3, (void*)hook_CreateSoundBuffer);
    return r;
}

/* DSOUND.dll #1, DirectSoundCreate(guid, out, outer): stdcall. */
static void shim_DirectSoundCreate(void) {
    g_eax = (uint32_t)host_DirectSoundCreate((const GUID*)(uintptr_t)ARG(0), (void**)(uintptr_t)ARG(1),
                                             (void*)(uintptr_t)ARG(2));
    g_esp += 4 + 3 * 4;
}

/* waveOut: what the game streams that way (the music), tapped at each
 * waveOutWrite and laid down after the device's last block, then passed on. */
static struct { HWAVEOUT h; WAVEFORMATEX f; DWORD at; } g_wo[4];

static void shim_waveOutOpen(void) {
    HWAVEOUT* ph = (HWAVEOUT*)(uintptr_t)ARG(0);
    const WAVEFORMATEX* f = (const WAVEFORMATEX*)(uintptr_t)ARG(2);
    MMRESULT r = waveOutOpen(ph, ARG(1), f, ARG(3), ARG(4), ARG(5));
    if (r == MMSYSERR_NOERROR && ph && f && !(ARG(5) & WAVE_FORMAT_QUERY)) {
        static int said;
        if (said++ < 4)
            printf("[sound] waveOutOpen %lu Hz, %u bits, %u channels, callback %08lX\n", (unsigned long)f->nSamplesPerSec,
                   f->wBitsPerSample, f->nChannels, (unsigned long)ARG(5));
        EnterCriticalSection(&g_cs);
        for (int i = 0; i < 4; i++)
            if (!g_wo[i].h) { g_wo[i].h = *ph, g_wo[i].f = *f, g_wo[i].at = 0; break; }
        LeaveCriticalSection(&g_cs);
    }
    g_eax = r;
    g_esp += 4 + 6 * 4;
}

static void shim_waveOutWrite(void) {
    HWAVEOUT h = (HWAVEOUT)(uintptr_t)ARG(0);
    WAVEHDR* w = (WAVEHDR*)(uintptr_t)ARG(1);
    if (g_wav && w) {
        EnterCriticalSection(&g_cs);
        if (!g_t0) g_t0 = GetTickCount();
        for (int i = 0; i < 4; i++)
            if (g_wo[i].h == h && g_wo[i].f.wFormatTag == WAVE_FORMAT_PCM) {
                DWORD now = now_frame(), at = g_wo[i].at < now ? now : g_wo[i].at;
                g_wo[i].at = at + mix(w->lpData, w->dwBufferLength, &g_wo[i].f, g_wo[i].f.nSamplesPerSec, at, 1.0f, 1.0f);
            }
        tick();
        LeaveCriticalSection(&g_cs);
    }
    g_eax = waveOutWrite(h, w, ARG(2));
    g_esp += 4 + 3 * 4;
}

static void shim_waveOutClose(void) {
    HWAVEOUT h = (HWAVEOUT)(uintptr_t)ARG(0);
    EnterCriticalSection(&g_cs);
    for (int i = 0; i < 4; i++) if (g_wo[i].h == h) g_wo[i].h = NULL;
    LeaveCriticalSection(&g_cs);
    g_eax = waveOutClose(h);
    g_esp += 4 + 1 * 4;
}

const native32_shim_t g_sound_shims[] = {
    { "DSOUND.dll#1", shim_DirectSoundCreate },
    { "waveOutOpen", shim_waveOutOpen },
    { "waveOutWrite", shim_waveOutWrite },
    { "waveOutClose", shim_waveOutClose },
};
const int g_sound_nshims = (int)(sizeof g_sound_shims / sizeof g_sound_shims[0]);

void sound_init(const char* wav) {
    InitializeCriticalSection(&g_cs);
    if (!wav) return;
    for (size_t mb = 1024; !g_arena && mb >= 256; mb /= 2)
        g_arena = (BYTE*)VirtualAlloc(NULL, mb << 20, MEM_RESERVE | MEM_TOP_DOWN, PAGE_NOACCESS), g_arena_end = g_arena + (mb << 20);
    g_arena_top = g_arena_done = g_arena;
    if (!(g_mix = (short*)tap_alloc((size_t)MAX_S * RATE * 2 * sizeof(short)))) return;
    if (!(g_wav = fopen(wav, "wb"))) fprintf(stderr, "cannot write %s\n", wav);
}

/* The WAV as it stands: the watchdog's, before the process is ended. */
void sound_flush(void) {
    if (!g_wav) return;
    EnterCriticalSection(&g_cs);
    for (int i = 0; i < 32; i++) if (g_loop[i].b) follow(i);
    flush();
    LeaveCriticalSection(&g_cs);
    printf("[sound] %.1f s in the WAV: %lu one-shot sounds, %lu looping streams (%.1f s of them)\n", g_end / (double)RATE,
           (unsigned long)g_n_once, (unsigned long)g_n_loops, g_loop_frames / (double)RATE);
}
