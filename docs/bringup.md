# Bring-up on pcrecomp main

The second lift. The first (PHASE0-7) ran Nocturne 1.01 from a repack through
an IDA-seeded x64 pipeline of this repo's own. This one starts again from the
user's own discs, on the shared toolkit, with no IDA anywhere: pcrecomp's
`disasm32` catalogs the exe, `drive32` lifts it, `runtime/native32` runs it as
a 32-bit process with the guest mapped 1:1 at its own addresses. Each wall
below is one thing that stopped it, and what moved it.

## The copy

The two discs of the 1999 Gathering of Developers release, as Alcohol 120%
images (`.mdf`: raw 2448-byte sectors, 2048 bytes of user data at offset 16).
The game is an InstallShield 5 cabinet set: `DATA1.HDR` and `DATA1.CAB` on
disc 1, `DATA2.CAB` on disc 2. `tools/discs.py` finds the three in the images
(pcrecomp `tools/assets/iso_peek.py` walks the ISO 9660 tree through a reader
that strips the raw sector framing) and unpacks every file with pcrecomp's
`tools/assets/isextract.py`. The discs' `SETUP.EXE` never runs.

The language is a separate cabinet: `ENGLISH.POD` (the subtitles and the
database that matches each line of speech to its text) sits in disc 1's
`_USER1.CAB` beside the French, German, Italian, Spanish and Japanese ones, and
the installer copies the one picked. Without it the HQ's cinematic shows
`[Can't find a1s1_colonel03.wav in database]` where the Colonel's line should
be. `discs.py` unpacks `_USER1` to `work/discs/languages` and copies the
English one.

| | the discs | the old repack |
|---|---|---|
| version | 1.0, built 1999-10-13 | 1.01, built 1999-11-02 |
| `nocturne.exe` | 1,942,016 bytes | 1,948,160 bytes |
| SHA-1 | `b73ee147bd0a56f61042ab586e38b0c3284672ef` | `c07307239723bd6db62acecde9d92f0597190d89` |

Not the same file: the repack carries the 1.01 patch (it also changed
`ACT1.POD`, `ACT2.POD`, `ACT4.POD`, `act2snd.pod`, `enemy.pod` and
`SOUND.POD`). The disc exe has no disc check: it calls no drive or
volume API and holds no such string; a full install reads everything from the
hard disk. Nothing is patched or unwrapped. The lift targets the disc exe only.

## Catalog: the init table moved

Watcom's static initializers are a table of 6-byte `{type, priority, fn}`
records in DGROUP that `__InitRtns` walks. The first lift hard-coded where the
1.01 table starts; 1.0's is 0x1290 bytes earlier. `tools/catalog.py` now finds
it as the longest run of well-formed records, then seeds every target with the
code pointers stored as data or pushed as immediates. 169 records, 1459 code
pointers; `disasm32` finds 13,243 functions covering 93.8% of the code.
`run_lift.py`: 13,245 entries, 5,383 lifted bodies, 7,862 alias stubs,
**0 errors**, one unimplemented instruction (`cli`, in dead code).

## WinMain ran off the bottom of its stack

The first run faulted inside WinMain reading below the guest stack. WinMain
probes 256 KB of stack downward, but the loop's exit test compares the probe
address with the word it just read (a Watcom codegen slip: `eax` is both the
limit and the load). On Windows the stack sits below the image, so the first
stale return address it meets (0x004xxxxx or higher) is above the probe and
stops it. native32 put its 4 MB guest stack wherever VirtualAlloc liked, above
the image: every stale word was lower, and the loop walked off the end.

Fix, in pcrecomp (`native32_guest_stack(below, size)`): the first guest
thread's stack goes as high as it fits below a given address. Placing it at
run time found nothing free (WOW64 and the heaps fill the low 4 MB first), so
`native32_hold_image` reserves it in the relaunched child while it is still
suspended, and tells the child where through a variable at the same address
in both. Nocturne asks for 896 KB under 0x00400000 (what fits beside WOW64's
own reservation at 0x00200000; the PE asked for 1 MB).

## "Please copy Nocturne to your hard drive"

`SYSTEM/nocturne.ini` is written by the installer, not unpacked from the
cabinets, and the engine refuses to start without it. The host writes one if
it is missing: the renderer DLL, the mode, and the hero. The engine fills in
everything else with its defaults and saves the file on exit.

The hero: missing, `heroNumber` is 0, and the opening script stops at
`HQ-ACT1.scr` line 290, `setmodelstate($, sitting)`: "Model gabriela.dfm does
not have state sitting". The Stranger is 2.

## 0.0 MB of RAM

On a machine with more than 4 GB `GlobalMemoryStatus` saturates at
0xFFFFFFFF, which the engine reads as signed: a warning box, "Windows is
reporting 0.0MB of system RAM". The host reports 256 MB and a 1 GB swap file.

## The command line overflowed argc

WinMain copies the command line into a 256-byte buffer that sits right before
its `argc`. The host's own arguments (`--game`, `--key`, `--shot` ...) ran past
it, `argc` became an address, and the argv store faulted. The game takes no
arguments: `GetCommandLineA` answers `nocturne.exe`.

## The host's log went into stderr.txt

The engine reopens stderr as `stderr.txt`, which closes the handle it was
given: the host's own. After that the host's messages landed in the game's
file. The guest now gets duplicates of stdout and stderr.

## Driving it headless

Keys are posted to the window (`--key VK@S[+MS]`), never typed into the
desktop, with `WM_ACTIVATEAPP` first (the engine sleeps while inactive) and
held 300 ms (it polls held keys once a frame). Start-up on a shared VM took
from 2 to 17 seconds before the first frame, so key and shot times count from
the first frame shown after the game sets its own display mode, not from
launch. The intro's length still varies from run to run, so the scripted runs
press Enter every 3 seconds for the first 30 (past the logos, the intro, the
menu, Volume 1) and then leave the opening cinematic to play out.

The default bindings differ from the old repack's ini: walk is the Up arrow,
not W.

A run started over SSH is in session 0. There Direct3D 9 finds no adapter at
all (`CreateDevice` fails, "adapters 0"), the engine falls back to its own
software renderer, and the presenter's Direct3D 11 swap chain is refused on
the headless desktop, so it shows frames through GDI. The first proof runs
were all like that without saying so. `tools/vm.sh` with `DESKTOP=1` starts
the run on the VM's logged-on desktop through a scheduled task instead: there
the renderer gets its Direct3D 9 device and the presenter Direct3D 11, both on
WARP (Microsoft Basic Render Driver; no GPU on the farm), about 4.7 frames a
second in the HQ. The pictures match. The 3D frames carry faint vertical
stripes in both, not yet looked into.

The proof run (`DESKTOP=1 tools/vm.sh`, 200 s): Enter every 3 s to 30 s; the cinematic
with the Colonel's subtitles; at 150 s the Up arrow held 4 s, Left 1.5 s, Up
3 s. The Stranger walks out of the Colonel's office, the camera cuts to the
next room's fixed angle, then to the secretary's desk.

## Sound: no one stream to tap

`PCRECOMP_MUTE=1` mutes the process's audio session, so a test run's sound is
proved by what the game hands the system, written to a WAV (`--wav FILE`).
The engine makes several DirectSound buffers, so the tap mixes whatever is
played again on its own timeline: each buffer's contents copied at the game's own `Unlock`, a one-shot
laid down whole at its `Play` with its volume, pan and frequency, a looping
stream followed by its play cursor. The first version tapped only the first
buffer it saw and wrote nothing. In the event every sound went through two
looping 44,544-byte stereo streams (22,050 Hz, 16-bit) that the engine mixes
itself, music and effects together, and no one-shot buffer was ever played.

In the proof run's WAV (177 s): silence through the menus, then from the
loading screen to the end a sustained tonal bed under the HQ (the score and
the room's ambience) with broadband events on top (the Colonel's lines, the
door, the steps). Being one mix, the WAV cannot label them apart. Short gaps
where the stream ran dry line up with the frame stalls at 4.7 fps on WARP.

## A span 65,535 pixels long

About one HQ run in three faulted in `sub_00463829`, the span filler both
renderers call: a span came in with x near 0 and a length near 65,535, and it
read into an unmapped page. A probe on it logged each bad polygon with its
vertices, and traced them back:

- The clipper (0x55CEB0) marks a vertex it made with sx = -1, meaning "project
  me" (the rasterizer at 0x561720 projects those), and leaves sy as it was.
- Watcom copies the 0x30-byte vertices 8 bytes at a time, `fild qword` then
  `fistp qword`. pcrecomp keeps a `fild qword` value's 64 bits in a shadow
  beside the double, so that copy is exact, and the `fistp` used the shadow
  only when st0 still equalled `(double)shadow`.
- clang-cl for i686 builds the host for the x87, not SSE2, so `(double)shadow`
  stayed in a register with all 64 bits and never equalled the rounded st0
  past 2^53. The copy rounded: sy:sx = 0x007FFFFF:FFFFFFFF came out as
  0x00800000:00000000, sx = 0 and the flag gone.
- Unprojected, the edge ended at x = 0, outside the 1-pixel guard band; a
  fraction below zero went through the routine's unsigned `shr 16` as 65,535.

pcrecomp #255 puts the shadow through a double in memory before the compare.
A probe on the `fistp` then found a second loss: `fld st(i)` pushed the value
without its shadow, and Watcom's `memset` stores its 8-byte pattern with
`fld st(0); fistp qword`, so every eighth byte of a fill came out 0x00 (a
0x0C fill as 0x0C0C0C0C0C0C0C00). That was the 16-pixel vertical stripes on
every 3D frame, and the half-transparent figures. #255 copies the shadow on
`fld st(i)` and `fcmovcc` too. After it: 11 HQ runs in a row on the desktop
path with a walk in each, no fault, and no stripes.

## --classic

The original 640x480 window, without the presenter or the pad. Started by a
scheduled task the window is not in the foreground, and the engine sleeps
while it is inactive: an unattended run (`--key`, `--shot`) now tells the
window it is active as soon as it exists. Checked on the VM's desktop: the
logos play through the engine's own MCI movie window, then the menus at about
160 frames a second (2D, no Direct3D).
