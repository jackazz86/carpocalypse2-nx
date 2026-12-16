# Carpocalypse 2 for Nintendo Switch (work in progress)

An unofficial Nintendo Switch homebrew port of
[Link4Electronics/Carpocalypse2](https://github.com/Link4Electronics/Carpocalypse2),
the decompilation of Carmageddon 2. This branch starts from upstream (merged up to its
`main` of 2026-11-15) and adds a Switch platform layer; it is not endorsed by the upstream author.

**State: it boots, shows the menus, plays music and starts a race, but it is slow (a few fps) and
crashes after a few seconds in some places.** The cause of the crashes is in game code that is
still being reconstructed upstream and assumes 32-bit pointers, while Switch homebrew is 64-bit.
Do not expect a playable game yet.

This work was written with the help of an AI assistant (Claude Code) and tested on one
Switch OLED only.

## What is here

- `src/carma2/platform/nx/`: the platform layer (SDL2 + libnx): window and OpenGL ES 3.0 context,
  controller input, a 48 kHz software audio mixer, file handling. It is a port of the upstream
  SDL3 platform to SDL2, because SDL3 is not packaged for devkitPro.
- Rendering uses upstream's `glrend` BRender driver over OpenGL ES (Mesa/nouveau).
- Small fixes in shared code, all guarded for the Switch (no `dlopen`, zero-filled allocations,
  diagnostics file opened once, GLES-only calls).
- Debug aids that write next to the NRO: `DIAGNOST.TXT` (with per-60-frame timing lines),
  `watchdog.txt` (where the main thread is when frames stop) and `profile.txt` (a sampling
  profile of the main thread).

## Building

devkitPro with devkitA64, libnx and the switch portlibs (SDL2, mesa, libdrm_nouveau), Ninja, CMake:

```sh
source $DEVKITPRO/switchvars.sh
cmake -B build_nx -G Ninja -DCMAKE_BUILD_TYPE=Release -DNINTENDO_SWITCH=ON \
      -DCARPOCALYPSE2_PLATFORM=NX -DCARPOCALYPSE2_VENDORED=ON \
      -DCMAKE_TOOLCHAIN_FILE=$DEVKITPRO/cmake/Switch.cmake
cmake --build build_nx
```

The result is `build_nx/carpocalypse2.nro`. No icon is included (see
`src/carma2/platform/CMakeLists.txt`).

## Running

This repository contains **no game data**. You need your own copy of Carmageddon 2. Copy the
`NRO` to `/switch/carpocalypse2/`, and the game's `data` folder as `DATA` and, optionally, its
music as `MUSIC` into the same folder.

The default pad mapping: left stick steers, ZR accelerates, ZL brakes and reverses, A is the
handbrake and confirms, the right stick moves the menu pointer (A or R3 clicks), the D-pad
moves in menus, B or Minus is Esc, Plus is Enter.

## License

GPLv3, as upstream.
