# Nocturne: Static Recompilation

Static recompilation of **Nocturne** (Terminal Reality, 1999) from its
shipping `nocturne.exe` to native C. The exe is lifted whole by the
[pcrecomp](https://github.com/sp00nznet/pcrecomp) toolchain (its `main`
branch, no IDA), and one 32-bit host runs it with the game's image at its own
addresses. The renderer DLL the engine loads (`tridx7.dll`) is answered by a
Direct3D 9 port of its 37-call API, and DirectDraw by a small object of the
host's own. No emulator, no wrapper DLLs. It builds from **your own two CDs**,
without running their installer.

## Status

**v0.1.0 (unreleased), pre-alpha.** The recompiled game boots to its menus,
starts Volume 1 and plays its opening in the Spookhouse HQ: the intro
cinematic with subtitles, then the Stranger under the player's control,
walked from the Colonel's office to the front desk. Tested only on netlab VMs
without a GPU (Direct3D on WARP, about 5 frames a second), not yet on real
hardware. Needs pcrecomp main with #255 (exact 8-byte x87 copies); without it
the HQ crashed about one run in three and the 3D frames had vertical stripes
(docs/bringup.md, "A span 65,535 pixels long").

![The main menu](docs/img/menu.png)
![Volume 1's opening in the Spookhouse HQ, recompiled](docs/img/hq.png)
![The Stranger walked from the Colonel's office to the front desk (Direct3D 9 on WARP)](docs/img/hq-walk.png)

| Stage | State |
|---|---|
| Version recompiled | 1.0 from the two 1999 CDs (`nocturne.exe` SHA-1 `b73ee147...`, Watcom C/C++ 32); no disc check |
| Lift | 13,245 functions in the dispatch table (5,383 lifted bodies, 7,862 aliases into them), **0 errors**; pcrecomp `disasm32` and `drive32`, seeded from Watcom's static-initializer table |
| Host | pcrecomp `native32`, 32-bit, the guest mapped 1:1 at 0x00400000; every import bound |
| Boot | the engine's own start-up to the TRI logo, the main menu and the story menu |
| In game | Volume 1: the loading screen, the HQ cinematic with subtitles, the HQ under keyboard control; 11 HQ runs in a row with no fault |
| Renderer | `tridx7.dll`'s API on Direct3D 9; with no D3D9 device (or `--software`) the engine's own software renderer |
| Window | pcrecomp's shared presenter: resizable, any size, the 4:3 picture kept whole; Alt+Enter full screen, F10 settings; `--classic` the original window |
| Pad | an Xbox controller as the game's default keys (`controller.ini`, F10 to edit); not yet tried with a real pad |
| Sound | DirectSound, the engine's own mixer (music and effects in one stream); `--wav FILE` writes what it plays, proved in muted runs |
| Setup | `Setup.cmd` from the discs' images, a disc drive, or an install made from them |

Not yet: widescreen. The rooms are pre-rendered 4:3 backgrounds, so a wider
window shows bars at the sides rather than more of the room. Nocturne 1.01 (the
patch) is not supported: the lift is built from the discs' 1.0.

[docs/bringup.md](docs/bringup.md) is the log of each wall and its fix.

## Getting Started

You need **your own Nocturne CDs** (the 1999 two-disc release), as the discs
in a drive, images of them (`.mdf`, `.iso` or `.bin`; Alcohol 120%'s raw
`.mdf` works), or a full install made from them without the 1.01 patch.
Nothing from the game is in this repository or downloaded for you, and no
generated source: the lifted C is made on your machine into the gitignored
`src/recomp/gen/`. Windows only.

### The installer

Download the installer from the
[latest release](https://github.com/sp00nznet/nocturne/releases/latest) and run
it. It asks for the folder holding your disc images (or a drive, or an
install), downloads this repository and builds it with the setup script below,
so the result is the same.

### The setup script

1. Download this repository (the green **Code** button, then **Download ZIP**)
   and unzip it somewhere with 4 GB free.
2. Double-click **`Setup.cmd`**.
3. Play with the **`Nocturne`** shortcut in that folder.

The script checks for Python 3.10+ (`pefile`, `capstone`), git and the Visual
Studio 2022 C++ tools and **asks** before installing any of them. It clones
pcrecomp beside the repo (`main`) and asks where the game is (a disc in a
drive is found by itself). Discs or their images are unpacked into `game\`
by `tools\discs.py`, which reads the InstallShield cabinets directly (with one
drive it asks for disc 2); an install is linked as `game\`. Then it checks
`nocturne.exe` is the 1.0 build, catalogs, lifts and builds
`build\nocturne_recomp.exe`: 15 to 40 minutes the first time.
`Setup.cmd -GameDir D:\Discs\Nocturne` skips the question, `-Yes` answers every
install question. A rerun skips finished steps; if it stops, it says why, with
the details in `setup.log`. `setup.sh` (Linux, macOS) only says there is no
build there yet.

### Step by step

With Python 3.10+ (`pefile`, `capstone`), Visual Studio 2022's C++ x86 tools
and pcrecomp cloned beside this folder as `pcrecomp`:

```
py -3 tools\discs.py game D:\Discs\Nocturne   & rem the folder with both images; or a drive, or: mklink /J game <install>
py -3 tools\catalog.py                        & rem the function catalog, about 5 minutes
py -3 run_lift.py                             & rem the C, about a minute
build.cmd                                     & rem build\nocturne_recomp.exe
build\nocturne_recomp.exe --run
```

Expected: `discs.py` ends with `done: game\nocturne.exe`; `catalog.py` with
`[*] Functions: 13243`; `run_lift.py` with `13245 functions in the dispatch
table, lift errors 0`. `build\nocturne_recomp.exe` without `--run` maps and
binds the exe and stops (`0 unresolved`).

The usual trip-ups: `py` is the Python launcher (`python` may be the Microsoft
Store's placeholder, which opens the Store); a PATH change needs a new window;
`build.cmd` finds Visual Studio itself and needs no developer prompt.

## Usage

```
build\nocturne_recomp.exe --run                    the game, in a window (Alt+Enter: full screen)
build\nocturne_recomp.exe --run --classic          the original 640x480 window, no presenter or pad
build\nocturne_recomp.exe --run --software         the engine's own software renderer
build\nocturne_recomp.exe --run --game D:\Nocturne another copy than game\
```

F10 opens the settings (scaling, full screen, the pad). F11 and F12 stay the
game's own gamma keys. For unattended runs: `--headless` (a desktop of its
own), `--mute`, `--key VK@S[+MS]` (a key posted S seconds after the first
frame, held MS), `--shot S FILE.bmp`, `--wav FILE`, `--fps`, `--watchdog S`.
`tools\vm.sh` runs one on a netlab test VM.

## Building from source

`build.cmd` configures and builds with CMake and Ninja from Visual Studio
2022's `amd64_x86` environment (`BUILD_DIR`, `BUILD_TYPE` and `CMAKE_ARGS`
override; `-DPCRECOMP=<path>` if pcrecomp is not beside this folder). The
netlab farm builds it with clang-cl the same way (`netlab build nocturne`).

How it works, and the history: [docs/bringup.md](docs/bringup.md) (this
lift); [docs/PHASE0.md](docs/PHASE0.md) to [docs/PHASE7.md](docs/PHASE7.md)
(the first lift, from a 1.01 copy through an older pipeline); the renderer
DLL's API in [docs/RENDERER_API.md](docs/RENDERER_API.md); the POD archives in
[docs/ASSETS.md](docs/ASSETS.md) (`tools\pod.py` reads both formats).

## License

MIT for this repository's own code ([LICENSE](LICENSE)). Nocturne is
© 1999 Terminal Reality; none of its files, and nothing generated from them,
is in this repository.
