# futurama_nx

A Nintendo Switch (homebrew, `.nro`) port of **Futurama (Xbox, 2003)**, built on
[hiburn8/futurama-the-game-the-recomp](https://github.com/hiburn8/futurama-the-game-the-recomp), a full C++
decompilation of the original Xbox game (CC0).

Status: **planning / documentation**. Nothing is built yet. See [docs/PORTING_PLAN.md](docs/PORTING_PLAN.md).

## Goals (in order)

| # | Goal | Done when |
|---|------|-----------|
| 1 | Boot to the main menu | Intro splashes and movies play, the front-end menu draws and reacts to the pad |
| 1b | Switch button layout | A/B and X/Y swapped relative to the Xbox positions (Nintendo-style confirm on A) |
| 2 | Audio | Music, SFX, speech and movie audio play through `audout`/`audren` |
| 3 | Widescreen | 16:9 canvas (854x480 logical) using the recomp's built-in Hor+ widescreen |
| 4 | Performance | Stable 60 fps handheld and docked (profiling, threading, GPU-side work) |

Extras: in-game settings menu (hold `-` + press `+`), docked 1080p / handheld 720p switching, FPS / perf overlay.

## Technical choices

- **Graphics:** deko3d (new backend replacing the recomp's D3D11 backend; shaders compiled with `uam`).
- **Platform:** native libnx (input, audio out, timing, filesystem). No SDL.
- **Build:** Docker image `devkitpro/devkita64` (GCC 15.2, libnx 4.12, deko3d 0.5, uam 1.1, CMake 3.31).
- **Game data:** user-supplied. Nothing from the disc is in this repo.

## Repository layout

```
futurama_nx/
├── README.md                  this file
├── docs/
│   └── PORTING_PLAN.md        architecture analysis and the plan per goal
├── base/                      upstream recomp, git submodule pinned to cb8a0aef
│                              (clone with: git clone --recursive, or git submodule update --init)
└── sdcard/                    mirror of what goes on the SD card
    └── switch/futurama_nx/
        ├── futurama_nx.nro    (build output, later)
        ├── config.ini         (created on first run, later)
        ├── log.txt            (written every run, later)
        ├── game/              your extracted disc (default.xbe + data)
        └── saves/             save games
```

## On the Switch

Working directory: `sdmc:/switch/futurama_nx/`.

1. Copy the extracted disc into `sdmc:/switch/futurama_nx/game/` (so `game/default.xbe` exists),
   or put a disc image at `sdmc:/switch/futurama_nx/futurama.iso`.
2. Copy `futurama_nx.nro` to `sdmc:/switch/futurama_nx/`.
3. Launch through **title takeover** (hold R while starting a game), not the album applet:
   applet mode has ~440 MB of memory, which is likely not enough.

## Building (planned)

```
docker run --rm -v "%cd%":/src -w /src devkitpro/devkita64 \
    bash -c "cmake -S . -B build -DCMAKE_TOOLCHAIN_FILE=/opt/devkitpro/cmake/Switch.cmake && cmake --build build -j"
```

## Legal

The upstream code is CC0. Futurama and its assets belong to their owners; you need your own copy of the game.
