# futurama_nx

A Nintendo Switch (homebrew, `.nro`) port of **Futurama (Xbox, 2003)**, built on
[hiburn8/futurama-the-game-the-recomp](https://github.com/hiburn8/futurama-the-game-the-recomp), a full C++
decompilation of the original Xbox game (CC0).

Status: **M0**. The game core compiles for the Switch (with `patches/0001-xdsmath-no-sse.patch`); no `.nro` yet. See [docs/PORTING_PLAN.md](docs/PORTING_PLAN.md).

## Milestones (in order)

| # | Milestone | Done when |
|---|-----------|-----------|
| M0 | Toolchain | `.nro` builds in Docker (12 jobs) and runs through `nxlink` |
| M1 | Boot game | Splashes, intro movies, language and main menu navigable (Nintendo confirm on A) |
| M2 | Load game | New game into level 1-1, save, load, continue |
| M3 | Dev tool / trainer | Overlay: level select, cheats (the game's own `CheatRecorder`), frame step, perf overlay |
| M4 | Sound | Music, SFX, speech and movie audio through `audout` |
| M5 | Performance | Stable 60 fps handheld and docked |
| M6 | Widescreen | 16:9 Hor+ (854x480 logical) using the recomp's built-in support |

Details: [docs/PORTING_PLAN.md](docs/PORTING_PLAN.md).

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
