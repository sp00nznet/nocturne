# Changelog

All notable changes to this project. Format: [Keep a Changelog](https://keepachangelog.com/en/1.1.0/);
versions follow [SemVer](https://semver.org/).

## [Unreleased]

## [0.1.0] - 2026-12-06

### Added

- Setup from your own two CDs: `Setup.cmd` (and `tools/setup.ps1`) takes the folder holding both
  disc images, a disc drive, or an install made from the discs. `tools/discs.py` unpacks the
  InstallShield cabinets with pcrecomp's `isextract.py`, so the discs' installer never runs.
  `nocturne.exe` is checked against the 1.0 build on the discs.
- `launcher/launcher.json` and `.github/workflows/installer.yml`: a recomp-launcher installer
  built on every push to main.
- The host writes `SYSTEM/nocturne.ini` if it is missing (the installer wrote it, and the
  engine stops without it).
- `--key VK@S[+MS]`, `--shot S FILE.bmp`, `--wav FILE`, `--fps`, `--watchdog S`, `--headless`
  and `--mute` for unattended runs; `tools/vm.sh` runs one on a netlab test VM (`DESKTOP=1` on
  its logged-on desktop, where Direct3D 9 has an adapter).
- `--wav FILE` (`src/runtime/sound.c`): what the game plays through DirectSound or waveOut,
  mixed down to a WAV, so a muted run can prove its sound.
- An Xbox controller as the game's default keys, through the presenter (`controller.ini`).
- `docs/bringup.md`: each wall of the second lift and what moved it.

### Changed

- Lifted again from scratch on pcrecomp main with no IDA: `tools/catalog.py` seeds pcrecomp's
  `disasm32` (Watcom's static-initializer table, code pointers in data and immediates) and
  `run_lift.py` drives `drive32`. 13,245 entries, 0 errors.
- The target is the 1.0 `nocturne.exe` from the original discs, not the 1.01 build from a
  repack.
- 32-bit host on pcrecomp `runtime/native32`, with the guest mapped 1:1 at 0x00400000,
  replacing the x64 host with its simulated memory and 171 generated import bridges.
- DirectDraw is a small native COM object (`src/runtime/ddraw.c`). The `tridx7.dll` API is
  still answered by the Direct3D 9 port (`src/runtime/renderer.c`). Frames from both go
  through pcrecomp's shared presenter (a window, or full screen with Alt+Enter; F10 for settings; F11 and F12 stay the game's gamma keys).

### Fixed

- The HQ crash (about one run in three) and the vertical stripes on 3D frames: both were 8-byte
  `fild`/`fistp` copies rounding through a double, fixed in pcrecomp #255; Setup now asks for
  a pcrecomp that has it.

### Removed

- The IDA scripts (`tools/ida_name_from_asserts.py`, and `tools/mine_symbols.py` that fed it), `gen_imports.py` and the x64 runtime
  (`recomp_runtime.c`, `shims_impl.c`, `video.c`, `imports.h`).
