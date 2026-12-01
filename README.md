# futurama_nx

A Nintendo Switch (homebrew, `.nro`) port of **Futurama (Xbox, 2003)**, built on
[hiburn8/futurama-the-game-the-recomp](https://github.com/hiburn8/futurama-the-game-the-recomp), a full C++
decompilation of the original Xbox game (CC0).

Status: **M6 done**. The game boots on the Switch and every level loads and plays, handheld (1280 x 720) and docked
(1920 x 1080), at 16:9 (854 x 480, Hor+, the HUD at the screen's edges) or 4:3, drawn by the deko3d backend, with
sound through audout (music, SFX, speech, movie audio). At stock clocks (CPU 1020 MHz) every level holds 60 fps
handheld once loaded (GPU 4-9 ms per frame, 1-6's peak 11.9 ms); the frames left over budget are the level loads'
transitions (open, see the plan's M6 state). The
trainer overlay (hold - and press R) has cheats, level select, the aspect and the perf overlay. See
[docs/PORTING_PLAN.md](docs/PORTING_PLAN.md). Install with the
[web installer](https://marmota94.github.io/futurama_nx_installer/) (see [Install](#install)).

## Pending

- **Load hitches:** the first frames after a level loads, a respawn or a skipped movie take up to about 0.55 s
  (the frames still dropped on entering 1-6 and on the first visit to 2-1).
- **Heap growth:** the heap grows from about 155 MB to about 550 MB over a tour of every level (a leak or caches
  the original keeps too: not known yet).
- **Docked re-check:** the faster shaders (2026-12-01) are measured handheld; the full level tour docked has not
  been run with them yet.
- **Image check:** the renderer's changes are checked by eye and on screenshots of some levels, not pixel by pixel
  in every level.

Details: the plan's M6 state, items 12-15 ([docs/PORTING_PLAN.md](docs/PORTING_PLAN.md)).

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

## Install

The easiest way: the **web installer**, <https://marmota94.github.io/futurama_nx_installer/>. It turns your own copy
of the game (an Xbox disc image, `.iso` Redump or XISO, or the extracted folder with `default.xbe`) into
`futurama_nx.zip`, the SD card package, inside the browser: your game files are not uploaded anywhere. Extract the
ZIP to the SD card's root (merged with the `switch/` folder already there), then start futurama_nx from the
Homebrew Menu or sphaira with **title takeover** (hold R while starting a game). To update, replace only
`switch/futurama_nx/futurama_nx.nro`; `game/` and `saves/` stay.

## On the Switch (by hand)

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

## Settings

`sdmc:/switch/futurama_nx/config.ini`, `key = value` lines (`#` or `;` start a comment). A missing file or key is
the default. The trainer's Dev page writes it, keeping the rest of the file.

| Key | Values | Default | |
|-----|--------|---------|---|
| `aspect` | `16:9`, `4:3` | `16:9` | The picture's shape, read at start (a change needs a restart). 16:9 shows more of the world at the sides (Hor+), with the HUD at the screen's edges; movies and the 4:3 menus' pictures are centred with black beside them. 4:3 is the original's picture, unchanged, with black bars on the Switch's screen. |

A launch argument `aspect=4:3` (or `16:9`) overrides the file for one run (`tools/deploy.sh --aspect 4:3`).

Widescreen and the levels: the levels were built for 4:3, so 16:9 may show what was meant to be off-screen at the
sides. At the start of all 22 level codes (screenshots of every one, two camera angles each) no edge of the world or
unfinished geometry shows; anything found while playing goes in this list.

## Legal

The upstream code is CC0. Futurama and its assets belong to their owners; you need your own copy of the game.
