# futurama_nx

A Nintendo Switch (homebrew, `.nro`) port of **Futurama (Xbox, 2003)**, built on
[hiburn8/futurama-the-game-the-recomp](https://github.com/hiburn8/futurama-the-game-the-recomp), a full C++
decompilation of the original Xbox game (CC0).

Status: **M5 done (handheld)**. The game boots on the Switch and every level loads and plays at 60 fps handheld at
stock clocks (all 22 level codes measured: no dropped frame in steady play), drawn by the deko3d backend, with sound
through audout (music, SFX, speech, movie audio). The trainer overlay (hold - and press R) has cheats, level select
and the perf overlay. Docked 1080p is written, to be checked with M6. See [docs/PORTING_PLAN.md](docs/PORTING_PLAN.md).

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
├── CMakeLists.txt             the Switch build (lists base/src files, src/nx, app/nx)
├── app/nx/, src/nx/          the Switch code
├── tools/                     build.sh, deploy.sh, upload_game.sh (run in Docker)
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

## Building

From the repository root (Windows cmd), with Docker:

```
docker run --rm --cpus=12 -v "%cd%":/src -w /src devkitpro/devkita64:20260219 tools/build.sh -j12
```

Output: `build/nx/futurama_nx.nro` (and the `.elf` for crash reports). `base/` is not edited: `tools/build.sh`
copies it to `build/base` and applies `patches/*.patch`.

## Testing on the Switch

1. Once: start an FTP server on the Switch (port 5000), then upload the disc from `gamefolder/`:
   `docker run --rm -v "%cd%":/src -w /src devkitpro/devkita64:20260219 tools/upload_game.sh`
2. Each build: open hbmenu, press Y (netloader), then
   `docker run --rm -it -p 28771:28771 -v "%cd%":/src -w /src devkitpro/devkita64:20260219 tools/deploy.sh`.
   The `.nro` is sent and started; its output shows in the terminal and goes to `sdmc:/switch/futurama_nx/log.txt`.

## Legal

The upstream code is CC0. Futurama and its assets belong to their owners; you need your own copy of the game.
