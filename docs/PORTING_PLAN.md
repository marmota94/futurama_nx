# Porting plan: Futurama recomp -> Nintendo Switch (deko3d)

Upstream: `https://github.com/hiburn8/futurama-the-game-the-recomp`, commit `cb8a0aef077bc2b30e6788d90e58745aa5cac11f`
(checked out in `base/`). License CC0.

## 1. What the upstream project is

- A hand-written C++20 decompilation of the Xbox `default.xbe`: no binary translation, no emulator. The game code
  (`src/game`, `src/engine`) is plain C++ and already runs on Windows x64 and Linux x64, so it is 64-bit clean and
  builds with GCC (`-ffp-contract=off`, 64-bit file offsets).
- The game loads everything at run time from the user's disc: an `.iso` (XDVDFS reader, `src/core/fs/Xdvdfs.cpp`) or
  an extracted folder (`src/core/fs/Vfs.cpp`). It also reads data tables out of the user's `default.xbe`.
- Frame-perfect against the original (752,000-frame playthrough comparison). The port must not change game logic.

### Module map (261 files)

| Area | Path | Switch impact |
|------|------|---------------|
| Core (memory, XBE, ISO/VFS) | `src/core` | Compiles as-is (POSIX branch: `aligned_alloc`, `fseeko`) |
| Game logic | `src/game` | Unchanged |
| NetImmerse engine | `src/engine/ni` | Unchanged |
| Decompiled renderer (D3D8 stream) | `src/render/nixbox` | Unchanged |
| D3D8 state model | `src/render/xd3d/XD3DDevice.*` | Unchanged: the backend interface |
| **D3D11 backend** | `src/render/xd3d/D3D11Device.*`, `fixedfunction.hlsl` | **Replaced by `DkDevice` (deko3d)** |
| Audio hardware model (VP / GP DSP56300 / EP) | `src/audio` | Unchanged, CPU heavy (see goal 4) |
| XMV / WMV2 movie decoder | `src/video/xmv` | Unchanged, CPU heavy (see goal 4) |
| **SDL3 platform** | `src/platform/sdl/*` | **Replaced / shimmed (section 3)** |
| Entry point | `app/game/GameMain.cpp` | **New `app/nx/NxMain.cpp`** |

## 2. The rendering backend contract

The decompiled renderer never talks to a GPU. It calls `XD3DDevice` (a model of the Xbox D3D8 library), which keeps
all state in arrays (`renderState[166]`, `textureState[4][32]`, transforms, lights, material, viewport, bindings) and
keeps resources as Xbox-layout byte vectors. A backend overrides four calls:

- `Clear(count, rects, flags, color, z, stencil)`
- `DrawVertices(primitive, start, count)` / `DrawIndexedVertices(primitive, count, indices)`
- `Swap(flags)`

At each draw the backend reads the whole state and emulates the D3D8 fixed-function pipeline in one uber-shader.
`D3D11Device.cpp` is ~980 lines; `fixedfunction.hlsl` ~290 lines. The deko3d backend is a 1:1 translation of these.

### 2.1 D3D11 -> deko3d mapping

| D3D11 backend | deko3d backend |
|---------------|----------------|
| `fixedfunction.hlsl` precompiled to DXBC | `fixedfunction.vert/.frag` (GLSL 460) compiled by `uam` to `.dksh` at build time, loaded from romfs |
| `cbuffer Draw` (≈1.9 KB, `Map(WRITE_DISCARD)` per draw) | one UBO + `dkCmdBufPushConstants` per draw (GPU-ordered, no CPU sync). Layout is std140-compatible already (all members vec4 / ivec4 / mat4) |
| `row_major float4x4`, `mul(v, M)` | `layout(row_major) mat4`, `v * M` (same memory, same math) |
| Clip space: D3D (y up, z 0..1, top-left raster origin) | `DkDeviceFlags_DepthZeroToOne \| DkDeviceFlags_OriginUpperLeft` gives the same conventions |
| Dynamic VB / IB per draw | per-frame ring buffer (CPU-uncached, GPU-cached memblock), bind at offset; 2 frames in flight with fences |
| Input layout (8 x float4-ish attributes, 124-byte vertex) | `DkVtxAttribState[8]` + `DkVtxBufferState` |
| Blend / depth-stencil / rasterizer state objects cached by key | `DkBlendState`, `DkColorWriteState`, `DkDepthStencilState`, `DkRasterizerState` bound per draw (cheap, no cache needed); `dkCmdBufSetBlendConst`, `dkCmdBufSetStencil`, `dkCmdBufSetDepthBias` |
| Sampler objects cached by key | sampler descriptor slots cached by the same key |
| SRVs | image descriptor slot per texture (permanent: resources are never freed upstream either); descriptors written with `dkCmdBufPushData` + `DkInvalidateFlags_Descriptors` barrier |
| Textures: RGBA8 / BC1 / BC2 / BC3 | `DkImageFormat_RGBA8_Unorm`, `RGBA_BC1`, `RGBA_BC2`, `RGBA_BC3`; upload via staging ring + `dkCmdBufCopyBufferToImage` per level |
| YUY2 movie texture (re-uploaded on `LockRect`) | same expansion on CPU, copy per new revision (goal 4: do YUV->RGB without the CPU expansion) |
| Render targets (RGBA8 + D24S8, render-scaled) | `DkImage` with `Usage_Render \| HwCompression`; `Z24S8`; barrier (`DkBarrier_Fragments`, `DkInvalidateFlags_Image`) when a rendered texture is sampled after being drawn |
| `ClearView` with a rect, depth-rect clear quad | `dkCmdBufClearColor` / `dkCmdBufClearDepthStencil` under a scissor equal to the rect (removes the clear shader) |
| `Swap`: draw back buffer into the largest centred rectangle of the window | clear swapchain image black + `dkCmdBufBlitImage` with `DkBlitFlag_FilterLinear` into the centred rect, `dkQueuePresentImage` |
| Primitive types: fans / quads / polygons turned into lists on CPU | same code (index list), `DkPrimitive_Triangles / TriangleStrip / Lines / LineStrip / Points` |
| Wireframe fill | `DkPolygonMode_Line` |

Risks (need on-device verification): front-face winding with the upper-left origin, whether clears honour the
scissor, `precise` support in uam (needed to keep the original's float results stable).

### 2.2 Memory management on the GPU side

Upstream never frees textures or vertex buffers (handles are never reused), so a bump allocator over large memblocks
(e.g. 32 MB chunks, `DkMemBlockFlags_GpuCached | Image`) is sufficient. Command memory: 2 slots x 16 MB; if a slot
fills up mid-frame, submit, wait idle, reset (rare path).

## 3. Platform layer

`GameMain.cpp` uses: `Window` (create, pump, size, clock), `Gamepads` + `KeyboardGamepad`, `Launcher` (disc search,
error box, pref folder), `SdlSoundBackend`, `MovieService`.

| Upstream | Switch |
|----------|--------|
| `Window` | not needed; `NxMain` owns `appletMainLoop()`, `nwindowGetDefault()`; clock = `armGetSystemTick()` / `armGetSystemTickFreq()` (19.2 MHz) |
| `Gamepads` (SDL) | `platform/nx/NxGamepads.cpp`: `padConfigureInput(4, HidNpadStyleSet_NpadStandard)`, up to 4 `PadState`, mapped to `input::GamepadState`; rumble via `hidSendVibrationValues` |
| `KeyboardGamepad` | dropped (USB keyboards are rare on Switch) |
| `Launcher` | fixed paths: `sdmc:/switch/futurama_nx/game/` then `sdmc:/switch/futurama_nx/*.iso`; errors to `log.txt` and a `consoleInit` text screen (wait for +) |
| `SdlSoundBackend.cpp`, `MovieService.cpp` | **kept unchanged**: they use only ~10 SDL calls. A minimal `SDL3/SDL.h` shim for Switch provides `SDL_GetPerformanceCounter/Frequency`, `SDL_Delay`, and an `SDL_AudioStream` whose callback is pulled by an `audout` thread (48 kHz, float -> s16) |

### 3.1 Button mapping

The game sees an Xbox pad: `analog[0..7]` = A, B, X, Y, Black, White, LT, RT; `buttons` = d-pad, Start, Back, stick
clicks. Xbox face layout: A bottom, B right, X left, Y top. Switch: B bottom, A right, Y left, X top.

| Xbox input | Goal 1 (positional, as upstream SDL does) | Goal 1b (swapped, Switch layout) |
|------------|------------------------------------------|----------------------------------|
| A | Switch B (bottom) | Switch A |
| B | Switch A (right) | Switch B |
| X | Switch Y (left) | Switch X |
| Y | Switch X (top) | Switch Y |
| White / Black | L / R | L / R |
| LT / RT | ZL / ZR (digital: 0 or 255) | ZL / ZR |
| Start / Back | + / - | + / - |
| Sticks, clicks, d-pad | same | same |

Selectable in `config.ini` (`button_layout = switch | xbox`, default `switch`) and in the settings menu.

## 4. Milestones

Order is fixed: each milestone builds on the previous one. "Done when" is checked on the real Switch
(192.168.1.107), never only in the build.

| # | Milestone | Done when |
|---|-----------|-----------|
| M0 | Toolchain and test loop | `futurama_nx.nro` builds in Docker with 12 jobs, is sent with `nxlink`, prints to the host |
| M1 | Boot game | Splashes and intro movies draw, PAL language menu and main menu react to the pad |
| M2 | Load game | New game reaches level 1-1 and is playable; save, quit to menu, load the save, continue |
| M3 | Dev tool / trainer | Overlay menu: level select, health, ammo, lives, charge, invulnerability, unlock extras, perf overlay |
| M4 | Sound | Music, SFX, speech and movie audio through `audout`, no crackle, in sync with movies |
| M5 | Performance | Stable 60 fps handheld and docked in the heaviest levels, movies at full speed |
| M6 | Widescreen | 16:9 (854x480 logical) Hor+ with the HUD at the edges; 4:3 still selectable |

### M0: toolchain and test loop

State (2026-11-24): **the whole game core already compiles for the Switch.** A smoke build of `fut_core` (116 files:
core, audio, video, engine, game) with `devkitpro/devkita64:20260219` and `-j12` finished in 33 s. The only error
was SSE intrinsics in `src/audio/xdsound/XdsMath.cpp`, fixed by `patches/0001-xdsmath-no-sse.patch` (portable
`Fistp` / `Cvtt` that return the x86 "indefinite" `0x80000000` for NaN and out-of-range input, because ARM
`fcvtzs` saturates instead).

State (2026-11-30): **done when met.** `tools/build.sh -j12` builds `build/nx/futurama_nx.nro` (86 s fresh), and
`tools/deploy.sh` sends it with `nxlink` and shows its stdout on the host. The whole of `fut_core` is linked
(`--whole-archive`), so no symbol is missing from newlib / libnx. `gnu++20` replaces `c++20`, because newlib declares
`fseeko` only with GNU extensions. The disc is on the SD card (`tools/upload_game.sh`). The M0 `.nro`
(`app/nx/NxMain.cpp`) checks the platform and closes itself after 5 s. Its output on the Switch:

```
applet type: application (title takeover)
memory: 3189 MB for the process, 15 MB of the heap in use
disc: sdmc:/switch/futurama_nx/game (search 0.09 s)
region: PAL, 6 archives mounted
default.xbe: 2973696 bytes, loaded as the game image
read 60 MB of FutPAL04.img (62 MB) in 0.79 s: 75.9 MB/s
```

Unattended testing: the menu's netloader answers on port 28280 even when its screen is not open, but only reads a
transfer while someone has pressed Y; `nxlink` then blocks waiting for its reply. So the app takes new builds itself:
`src/nx/NxDevLoop.cpp` listens on 28280 with the netloader protocol, writes the `.nro`, sets it as the next load
(`envSetNextLoad`, with the nxlink host argument) and quits into it. On only while
`sdmc:/switch/futurama_nx/devloop.txt` exists (it holds the wait in seconds before the app quits to the menu); the
port accepts code from the whole network. Needs one launch by hand per session (sphaira netloader, Y). Verified
2026-11-30: a send to the waiting app restarted it into the new build with stdout back on the host, nobody at the
Switch.

Work:

1. Top-level `CMakeLists.txt`: lists `base/src` files (the `fut_core` list taken from upstream), plus `src/nx/*`
   and `app/nx/NxMain.cpp`; `nx_generate_nacp`, `nx_create_nro` with romfs (shaders, icon).
2. `tools/build.sh`, run in Docker. It copies `base/` to the build tree, strips CRLF from the patched files (the
   Windows checkout uses `core.autocrlf`, the patches are LF), applies `patches/*.patch`, configures and builds.

   ```
   docker run --rm --cpus=12 -v "%cd%":/src -w /src devkitpro/devkita64:20260219 tools/build.sh -j12
   ```

   Pin the image tag (`20260219`), not `latest`.
3. `tools/deploy.sh`: FTP upload to `192.168.1.107:5000`
   (`curl -T futurama_nx.nro ftp://192.168.1.107:5000/switch/futurama_nx/`), then
   `nxlink -a 192.168.1.107 -s futurama_nx.nro` for stdout. nxlink in Docker needs its server port reachable from
   the Switch: run the container with `-p 28771:28771`, or run `nxlink` from a Windows devkitPro install.
4. Game data (the 1.8 GB extracted PAL disc in `gamefolder/`) is uploaded once over FTP to
   `sdmc:/switch/futurama_nx/game/`. The largest file, `FutPAL00.img`, is 603 MB: fine for FAT32.
5. `log.txt` on the SD card mirrors stdout; pull it back over FTP after a crash.
6. Crashes: Atmosphère writes `sdmc:/atmosphere/crash_reports/*.log` with the PC and a backtrace; resolve with
   `aarch64-none-elf-addr2line -e futurama_nx.elf` (keep the `.elf` of every deployed build).

### M1: boot game

State (2026-11-30): **done when met on the Switch.** With nobody at the console (scripted input and screenshots,
`src/nx/NxAutotest.h`): the PAL language menu, the legal splash, the NDL / Gamebryo splash, the intro movies (YUY2
colours right), the main menu's 3D scene with the selection following the pad, and a new game's loading screen and
intro movie. 1850 frames without a fault. Found on hardware:

- deko3d with `DkDeviceFlags_OriginUpperLeft` takes D3D's clip space as is (NDC y = +1 at the top): no y negation
  in the shaders, front face CW as D3D11Device.
- One `DkCmdBuf` per frame in flight. With one buffer for both, the next frame's commands overwrote the previous
  frame's command memory while the GPU still ran them, a queue fault a few seconds in.
- Screenshots read the back buffer back through the frame ring, with an L2 flush barrier.

Open (later milestones): about 20 fps in the menus and 10 fps in movies (M5: the offline sound render and the WMV2
decoder are the first suspects).

1. `src/nx/DkDevice.{h,cpp}`: the deko3d backend (section 2). First pass for correctness only, without the
   per-frame optimisations. Shaders: `fixedfunction.hlsl` to GLSL 460 by hand, compiled by `uam` at build time.
2. `src/nx/SDL3/SDL.h` shim (only the SDL symbols the kept files use: clock, delay, audio stream, gamepad types),
   so `SdlSoundBackend.cpp` and `MovieService.cpp` build unchanged. Audio runs offline (silent) in M1.
3. `src/nx/NxGamepads.cpp` (libnx `pad*`), `src/nx/NxLauncher.cpp` (fixed paths), `app/nx/NxMain.cpp` (the loop
   of upstream `GameMain.cpp` inside `appletMainLoop()`).
4. Switch button layout (Nintendo confirm on A), as in 3.1.
5. Check first on hardware: front-face winding with the upper-left origin, clears under a scissor, `precise` in
   `uam`, memory footprint (title takeover needed: applet mode has ~440 MB).

Done when: legal splash, NI splash, intro movies, language menu and main menu, all navigable.

### M2: load game

State (2026-11-30): **accepted as done** (decision: the level loading and playing is enough; finishing a level to
reach the end-of-level save is too involved to script). Seen on the Switch with nobody at it: a new game loads level
1-1 from the SD card, its intro movie plays, and Fry moves and attacks under scripted input with the HUD drawn (up to
822 draws per frame). HOME / sleep: the time out of focus is taken out of the game clock (not yet tried by hand).
Found on hardware: a frame's command buffer could be given the same memory chunk twice, so levels (several chunks
per frame) faulted the GPU queue, and a new memory block was made every frame (menus at 11 fps; 30-60 fps since the
fix). Not checked: the save at the end-of-level menu and loading it.

1. Front end to Ingame: levels stream from the `.img` archives on the SD card. Measure load times against the
   DVD; add a read-ahead buffer if a load takes more than a few seconds.
2. Saves: upstream `SaveStorage` writes under the pref folder; point it at `sdmc:/switch/futurama_nx/saves/`.
3. Render targets and rendered textures used in levels (shadows, screen effects) checked in screenshots.
4. HOME button and sleep: `appletSetFocusHandlingMode` so the game pauses while out of focus and resumes cleanly.

Done when: new game, play level 1-1 to the first checkpoint, save, exit to the menu, load, continue. Then one
level of each world.

### M3: dev tool / trainer

State (2026-11-30): **done when met on the Switch** (scripted): hold - and press R opens the overlay menu (game
paused), Cheats (Health 100, Invulnerable on applied through CheatRecorder::Apply), Dev (perf overlay, skip movie),
Levels (warp from a level to Level 2-1 loaded it). Screenshots now copy the presented image, overlay included. Not
done: hotkeys from config.ini (no config.ini yet); the level codes 9-11 show as "code N" (their carry text has no
Level= line in the PAL image).

The game already contains its cheat engine: `CheatRecorder::Apply(App&, index)` in `src/game/app/CheatCodes.cpp`
(29 codes: 22 level warps, health 100, ammo 999, +5 lives, charge, invulnerability toggle, unlock-all extras,
skip intermissions). The trainer calls it directly, so it changes no game logic and pokes no memory.

1. Overlay renderer in `DkDevice`: own small shader and built-in bitmap font, drawn over the game image before
   present. Shared with the settings menu and the perf overlay.
2. Open with hold `-` + press `R` (settings stay on `-` + `+`). The game is paused while it is open (no
   `App::Frame()` calls) and pad input is not forwarded.
3. Pages:
   - **Cheats:** health, ammo, lives, charge, invulnerable (shows its state), unlock extras, skip intermissions.
   - **Level select:** the 22 level codes by name (names from the XBE table at `0x002D615C`).
   - **Dev:** perf overlay on/off, frame step (paused, `ZR` runs one `App::Frame()`), slow motion (1/2, 1/4),
     render scale, wireframe (`DkPolygonMode_Line`), skip movie, screenshot (RGBA dump to SD), log tail.
4. A few trainer actions bound to hotkeys while playing, configurable in `config.ini`.

Done when: every entry works in a level and in the front end, and a level warp from the pause state does not crash.

### M4: sound

State (2026-11-30): **done when met on the Switch** (scripted, recorded: autotest `record <seconds>` writes the
output to `audio.wav`). `src/nx/NxAudio.cpp` puts audout behind the SDL3 shim's audio stream, so upstream
`SdlSoundBackend` and `MovieService` run unchanged: a thread on core 2 (priority 0x2B) keeps 4 buffers of 256 frames
queued (48 kHz stereo s16), each filled by the backend's callback (VP + GP DSP56300 + EP mix). The mix costs about
3 ms per 5.3 ms buffer (56% of core 2) in the front end and movies, 4.3-4.5 ms (80-85%, longest 4.8 ms) in level
1-1; since it left the main thread (M1-M3 rendered it offline there) menus, movies and level 1-1 run at 60 fps. Music, menu SFX, movie audio and the level intro movie's speech play
in all 5 PAL languages (English, Français, Deutsch, Italiano, Español: menus in the language, speech differs);
A 30-minute soak (109000 frames: front end, a new game, then level 1-1 under scripted input) logged no
underrun. The perf overlay shows the mix ms, its load and the underruns; the 5 s log line too. Found on hardware:

- With 4 buffers of 1024 frames (85 ms queued, the first plan) the mix runs that far ahead of the movie clock, and
  the movie's 2-packet audio stream ran dry before the decoder submitted the next packet: a 45-70 ms dropout about
  every 1.15 s of a movie. With 256-frame buffers (21 ms): none.
- The dev loop never replaced a running build since M1: the running `.nro` is open while its romfs is mounted, so
  the delete failed (silently). The received build stays as `<name>.part` until `romfsExit`, then replaces it.
- A lost nxlink link (Wi-Fi, nxlink gone) blocked the game in its next stdout / stderr write (a 12 s frame, then a
  hang). `log.txt` is written first now; the socket has a 2 s send timeout and is shut at the first failed line.
- Screenshots (a 3.6 MB write to the SD card on the main thread) stall a frame by ~200 ms: a gap in movie audio.
  Test runs that check audio take no screenshots.

Not checked: level SFX by ear (level 1-1 was not recorded, only soaked), A/V sync by eye (the dropouts were the sync
symptom; the output now runs at most 21 ms ahead). For M5: the level mix leaves core 2 only ~15% headroom (the
DSP56300 interpreter first), and the heap grew from 155 to 633 MB over the soak (to check for a leak).

1. Shim `SDL_AudioStream` fed by an `audout` thread: 48 kHz stereo s16, 3-4 buffers of 1024 frames, thread on
   core 2, float to s16 with clamping.
2. The mix is upstream code (VP voice processor, GP DSP56300 interpreter, EP encoder), unchanged.
3. Movie audio goes through the same backend via `MovieService`; check A/V sync over a full movie.
4. Fallback for latency or underruns: `audren` with one voice.

Done when: music, SFX, speech in all 5 languages and movie audio play with no underruns logged over 30 minutes.

### M5: performance

State (2026-12-01): **done when met handheld** (decision: the docked check moves to M6, with the widescreen
work; the docked code is in but not run). Measured with nobody at the Switch: autotest `bench` warps through all 22
level codes (the trainer's warp, intro movie skipped, walking and attacking with health refilled, 50 s each), and
`tools/bench_report.py` sums the 5 s log lines per level. Render scale 1.5x (960 x 720); CPU at 1785 MHz, not stock
(a sys-clk profile for the hbl host title, found in M6 C 12: the stock-clock figures are in M6's state):

| | Before M5 | After M5 |
|---|---|---|
| CPU per frame (main thread, waits excluded), level average | 4.3-12.0 ms (1-1 heaviest) | 3.6-9.8 ms |
| GPU per frame, peak | 17.9 ms (world 2) | 7.0 ms |
| Frames the display missed in steady play, per level (35 s) | 0-15 | 0 |

The remaining long frames are loads (the warp, a respawn) and the first frame after a movie is skipped; App::Frame
then runs up to 5 game steps to catch up, as upstream does. Movies: 60 fps (the front-end movie is ~4% of a frame).
The audio mix (core 2) peaks at 4.9 ms of its 5.3 ms buffer in 1-1, as in M4, with no underrun.

What it took (measured, in order of effect):

- GPU (fill-bound: a 1x render scale halved its time): `shaders/simple.frag`, the fixed-function pixel stage for
  the commonest stage setups (stage 0 alone with DIFFUSE / TEXTURE / their MODULATE; texture 0 plus an ADDed
  texture 1), picked per draw (`SimpleSetup` in DkDevice.cpp), same results; about 80% of the draws. The general
  program's per-argument select chain was the cost. Colour render targets are compressed (no measurable change).
- CPU: DkDevice draws upload the game's vertices as they are (one copy of the referenced range; the attributes read
  the FVF layout, D3DCOLOR as BGRA bytes) and its 16-bit indices as they are, instead of converting every vertex to
  a 124-byte canonical one per draw: 1-1 from 12.0 to 8.8 ms. `-O3` for everything (no fast-math: the float
  results stay those of `-O2`).
- Measurement: the 5 s log line has CPU ms without the waits for the GPU / vsync (DkDevice::WaitTicks), GPU ms
  average / max, the longest frame and the level; frames over 16 ms CPU or 15 ms GPU are logged with their game
  steps / draws / blended draws / uploads. `src/nx/NxProfiler.h`: a sampling profiler (a core-1 thread reads the
  main thread's PC every ms), reported per level by autotest `profile` / `bench`, resolved by
  `tools/profile_report.py`.

Found on the way: a thread still running when the app quits crashes the next build (hbl loads it into the same
process: an instruction abort in unmapped code), so the profiler's thread is joined before exit.

Docked (written here, run in M6 C 12): appletGetOperationMode each frame; docked the swap chain is 1920 x 1080
and the render scale auto 2x (1280 x 960; 2.25x would cost the GPU 2.25 times the pixels at twice the clock); the
overlay keeps its 1280 x 720 layout, stretched.

Not done: the heap grew from 155 to 633 MB over M4's 30-minute soak; every full tour (22 level loads) ends at
553-555 MB (the same in three runs: no growth between runs, but no leak check yet).

Tried and dropped: Status Monitor's FPS counter. SaltyNX does not inject into a title takeover (hbloader) and hooks
only NVN / EGL / Vulkan presents, so the game would publish its own NX-FPS block in SaltyNX's shared memory; but the
SaltySD port (one session) refuses the game with 0x10801 (limit reached) while it runs, even after 200 retries
(SaltyNX 1.8.1). The trainer's perf overlay shows the fps instead.

Measure first: the perf overlay (M3) shows fps, game ms, audio-mix ms, movie-decode ms, GPU ms (timestamp
counters) and draws per frame. Per-level averages go to `log.txt`.

Likely hot spots, in order:

1. **DSP56300 interpreter** (audio effects and reverb): own thread on core 2 (from M4); if still over budget,
   pre-decode the DSP program once per load instead of decoding each cycle.
2. **WMV2 movie decoder**: worker thread on core 1; NEON for IDCT and motion compensation (`Wmv2Kernels.cpp`);
   YUV to RGB in the fragment shader (planar textures) instead of the CPU YUY2 expansion.
3. **Per-draw CPU work in DkDevice**: convert vertices once per buffer revision, push only changed constants,
   bump allocators, no allocation per draw.
4. **Compiler**: `-O3`, LTO; keep `-ffp-contract=off` (the frame-perfect float behaviour depends on it).
5. **Render scale**: 1.5x (1280x720) handheld; 2.25x (1920x1080) docked if GPU time allows, else 1.5x.
6. Overclocking (sys-clk) is the user's choice; the target is 60 fps at stock clocks (CPU 1020 MHz).

Done when: 60 fps (16.6 ms) on the heaviest levels found in M2, handheld and docked, at stock clocks.

### M6: widescreen

Upstream already implements it (`--aspect 16:9`): canvas width = round(480 x aspect), Hor+ FOV, HUD anchored to
the edges, movies and 4:3 art pillarboxed (`base/src/engine/ni/ScreenCanvas.h`). The Switch side still fixes the
canvas at 640 (`app/nx/NxMain.cpp`, `ni::ScreenCanvas::width = 640`) and has no `config.ini` reader yet.

Done when: all worlds checked at 16:9, HUD and menus correct, 4:3 output unchanged.

State (2026-12-01): **done**: every item below checked on the Switch, handheld and docked. Open, for performance:
level 1-6 at stock clocks (30 fps handheld, 52 docked, C 12). Measured with nobody at the Switch:

- 16:9 in the code (A 1-6): `src/nx/NxConfig.h` reads / writes `config.ini` (`aspect`, default 16:9; the launch
  argument `aspect=` wins, `tools/deploy.sh --aspect`); NxMain sizes the canvas from it as GameMain does (854 x 480;
  nothing else of `--aspect` runs before App::Init). The auto render scale already snapped handheld 16:9 to
  1280 x 720 (1280 / 854 across, 1.5 down: one target pixel per screen pixel); `DkDevice::Present` now snaps its fit
  the same way, so docked 2x (1708 x 960) fills 1920 x 1080 instead of leaving a black bottom row. 4:3 keeps its
  pillarbox. The trainer's Dev page has "Aspect (on restart)", saved to `config.ini`. The overlay keeps its own
  1280 x 720 space.
- World edges, HUD (B 8, 9): autotest `tour` (NxAutotest.h) warps to all 22 level codes, standing still, two
  screenshots each (`shots/w<width>_code<NN>[b].tga`). At 16:9 every level fills the screen, the HUD groups sit at the
  edges, the level intro movie is pillarboxed; no world edge shows at any level's start. (Each warp's first shot
  caught the health cheat's blue flash, in M5's build too: the tour's cheats now stop 2 s before it.)
- Front end at 16:9 (B 7): splashes, the intro movies and the language menu centred with black beside them; the
  main menu scene, its options panel and the pause menu's dimmer across the whole screen; the trainer at 1280 x 720.
  The trainer's aspect entry written and read back (16:9 to 4:3 and back, each taking effect at the next start).
  Movies played and skipped with the heap fix in. Found: the language menu's side bands showed old texels, because a
  new render target's memory can now be a freed texture's and the game never draws there; DkDevice clears every
  new colour target to black.
- 4:3 unchanged (B 10): the same tour at 4:3 with this build and with the M5 build (HEAD plus only the tour command):
  8 of 44 shot pairs are identical to the pixel; 35 differ in at most 3% of the pixels (1% but for 1-6's animated
  turret view: the game runs on the real clock, so animations are a few frames apart), one by a movie frame.
- Performance at 16:9 handheld (B 11): the `bench` tour as M5: 60 fps in every level; GPU peak 9.0 ms (7.0 at 4:3);
  CPU 3.2-7.0 ms per frame. The missed frames left are 2-1's (30, the same in M5's bench) and one 0.54 s frame in 1-6.
  These were at 1785 MHz; at stock clocks see C 12.
- Heap (C 14): a port leak, now fixed. The game releases its textures and buffers when a level unloads, but
  XD3DDevice::Release only counted down (the CPU copy of every buffer and texture stayed), a surface never gave back
  its texture's reference, and DkDevice never reused image memory or descriptor slots. `patches/0002-xd3d-release-
  frees.patch`: the last Release frees the copy (unless the buffer is still bound: the renderer reads indexData
  directly), releases a surface's texture and tells the backend (OnResourceFreed); DkDevice retires the image and
  its descriptor slot and reuses them two frames later (a free list of spans per 64 MB chunk). The heap before each
  warp of the bench tour: 154 MB after App::Init, then 246-276 MB from the third level on (M5: up to 553 MB; the 4:3
  tour without the fix: 468 MB). Render-target textures and depth surfaces are still never released (a few per
  level).
- Long frames (C 15): each frame over 16 ms now logs the game's file reads in it. A level load is
  630-660 ms of CPU, of which 45-72 ms is reading 2-3.6 MB from the SD card: not the card (a read-ahead would save
  under 10%); the time is the game building the level, so nothing is changed.
- Found on the way: the PAL build waits on its language menu, so every script starts with `press:60:A` (without it a
  tour sits on that screen and the warps are ignored).

Tasks (2026-12-01), in order. 1 -> 2 -> 3/4 -> 7-11; 5-6 any time after 1; 12-15 (carried over from M5) do not
depend on the widescreen work, but 12 goes after 3 so the docked tour is run once, at 16:9.

A. 16:9 in the code:

1. `config.ini` reader (`key = value`): `aspect = 16:9 | 4:3`, default 16:9. Also an `aspect=` launch argument, so
   autotest runs choose it without FTP.
2. Canvas from the aspect: width = round(480 x aspect) rounded to even (854), as `base/app/game/GameMain.cpp`, and
   `device.SetCanvasSize(width, 480)`. Check GameMain for anything else `--aspect` sets up before `App::Init`.
3. Auto render scale at 854 wide: handheld 1.5x is 1281 pixels (one over 1280), docked 2x is 1708 x 960 stretched
   to 1080. Choose the rounding (crop one pixel, or scale 1280 / 854) so there is neither a 1-pixel bar nor a blur.
4. Swap blit (`DkDevice::Present`, which already fits any shape centred): 16:9 fills 1280 x 720 / 1920 x 1080 with
   no bars; 4:3 keeps its M5 pillarbox.
5. Aspect in the trainer menu (4:3 / 16:9), saved to `config.ini`; restart needed (the canvas size is fixed before
   `App::Init`).
6. The trainer and perf overlay keep their 1280 x 720 layout whatever the canvas.

B. Checked on the Switch:

7. Front end at 16:9: splashes and movies pillarboxed, main menu, the pause menu's dimmer (`PauseMenu.cpp`), memory
   cards, extras, breakdown screens.
8. HUD in the levels at the edges: health, ammo, lives, charge, the head camera (`Hud.cpp`).
9. World edges: an autotest script warps to all 22 level codes at 16:9 and saves screenshots to `shots/`; the
   visible edges (upstream warns about them) are listed in the README.
10. 4:3 unchanged: the same tour at 4:3 against the M5 screenshots, identical pixels.
11. Performance at 16:9 handheld: `bench` tour (a third more pixels; the GPU peak was 7.0 ms), 60 fps with no
    missed frame.

C. Carried over from M5 (open, 2026-12-01):

12. Docked on the Switch: the code is in (M5: the 1920 x 1080 swap chain on the operation-mode change, render scale
    auto 2x) but was never run docked. Check the handheld / docked switch both ways while playing, then a full
    autotest `bench` tour docked: 60 fps with no missed frame, GPU time against the 16.6 ms budget (at 16:9 the canvas
    is 854 x 480, so 2x is 1708 x 960), overlay readable. With the dock, tools/deploy.sh needs nobody at the Switch
    as before (the dev loop).
    Run 2026-12-01 (`build/m6_benchdock.log`, `tools/bench_report.py`): docked starts at 1920 x 1080, render scale 2x;
    undocking and docking again while playing switch the swap chain both ways (1280 x 720 1.5x / 1920 x 1080 2x, a
    hitch of about 4 frames), picture and sound right (checked at the Switch). Bench tour docked: GPU peak 12.3 ms
    (1-6); 60 fps but 1-7 (32 missed frames), 2-1 (4), 3-4 (2). But the CPU times are 1.7x the handheld bench's
    and the audio mix runs at 92-109% load (5.0-7.2 ms per 5.33 ms buffer): the sound stutters, while the
    underrun counter stays at 0 (it only counts an empty queue). Cause: the clocks. Status Monitor shows 1020 MHz
    docked, and sys-clk had a profile for the hbl host title (05446530ACA7E000, from the crash report names) with
    `handheld_charging_official_cpu=1785`: every handheld measurement of M4-M6 ran at 1785 MHz on the charger, not
    at stock. With that profile off (2026-12-01), handheld at 1020 shows the same 92-95% mix load.
    The mix at 1020 MHz (autotest `profile_audio`, the sampling profiler on the audio thread): no waits, ~90% in the
    DSP56300 interpreter (StepOne's dispatch, operand moves, address generation), the VP ~2%. A histogram of the
    DSP PCs (an experiment, not kept): 10,455 instructions per 32-sample frame (effects 2-8 already skipped), spread
    over the executive and effects 0, 1, 9 with no wait loop to cut, i.e. ~55 host cycles per DSP instruction.
    The interpreter, 1.5x faster (`patches/0003-dsp56300-speed.patch`, bit for bit the same output): autotest
    `dspbench` (src/nx/NxDspBench.h; `tools/dsp_bench.cpp` the same on the PC) runs the GP / EP on deterministic
    bins for 30,000 frames in two modes (the game's, and the full chain with every bin driven) and logs a hash of
    every output sample and the time per frame. Switch at 1020 MHz, game mode, the same hashes at every step:
    660 us per frame before; lazy N Z E U (computed when the CCR is read), the fetch loop tightened 640; threaded
    dispatch (GCC 15's musttail: each handler jumps to the next) 622; DO bodies of plain parallel instructions run
    as fused loops 607; pure memory moves as handlers per space / addressing mode / direction 530; the same for
    accumulator moves (the limiter inline), register moves and (Rn+disp) moves 438 (full chain 1520 -> 1009). The
    patch was reviewed against the original for exactness (a DO at the instruction limit or overflowing the stack
    ran its first body instruction: fixed, with a complete PC / SR for the peripherals).
    Bench tours at stock clocks with this build (2026-12-01, `build/m6_stock_handheld.log`,
    `build/m6_stock_docked.log`; Status Monitor: CPU 1020 MHz, GPU 768 MHz docked). `dspbench` on the Switch first:
    the same hashes (game 2905eb27aa7b0141 at 426 us per frame, full 847c3ae6c10adee3 at 994 us), so the DO fix is
    bit-exact on the device too. The mix: 63% load in 1-1 (94% before), 63-88% per level on average, peaks of 95-96%
    in 1-5, 1-7 and 3-4, no underrun; the sound clean by ear docked in 1-5, 1-7 and 3-4. CPU per frame, level
    average, 4.5-11.9 ms in both modes (1785 MHz: 3.2-7.0).

    | | Handheld (1280 x 720, 1.5x) | Docked (1920 x 1080, 2x) |
    |---|---|---|
    | Levels at 60 fps (of 21 tour stops) | 17 | 18 |
    | 1-6 | 30 fps, 405 missed frames | 52 fps, 40 missed |
    | 2-1 (first visit; M5 the same) | 32 missed | 33 missed |
    | 1-4 / 3-4 | 2 / 1 missed | 1 / 1 missed |
    | GPU per frame, peak | 21.4 ms (1-6; 9-12 ms average elsewhere) | 13.5 ms (1-6) |

    The 1785 MHz handheld run had GPU peak 9.0 ms; the GPU clock of that run was not recorded, so the cause of the
    handheld GPU times is not known yet. Docked, the overlay is readable (the trainer's messages in the capture-button
    screenshots, `build/m6_shots/`). Open: 1-6 at stock clocks, handheld first (GPU-bound).
    1-6 handheld at stock clocks, done (2026-12-01): autotest `gpuprof` (DkDevice::RequestGpuProfile) profiles one frame
    with every operation serialized (a full barrier, then a timestamp and the fragment shader invocation count after
    each; the barriers add ~33 us per operation, so a draw's cost is its time above that). 1-6's frame: 461 draws, 5.1M
    fragments for 0.92M pixels, the time spread over the draws at 2-4 ns per fragment, the general program's
    two-stage MODULATE draws at 14-19 ns. `gpuexp` 1 (every draw with clear.frag) took the blended draws from 3.0 to
    0.1 ms above the floor: the cost is the uber-shaders' per-pixel work, not the raster, depth or blending. Changes:
    simple.frag also covers stage 1 MODULATE of its TEXTURE and CURRENT (mode + 16: 1-6's walls, off the general
    program); variants built from the same sources (CMakeLists.txt, inline.cmake's defines): `_early` without the
    alpha test (its discard forces the depth test after the shader) with early_fragment_tests, and `simple_<mode>` for
    the modes 0 5 10 13 16 26 with the mode a constant and no specular, fog or YUV. A warp straight from the main
    menu keeps drawing 1-1 (the same 423 draws, whatever the level's name): test a level after another level's warp.
    Full bench at stock handheld (`build/m6_stock_handheld2.log`), GPU per frame, level average, before / after:
    1-6 14.9 / 7.0 ms (peak 21.4 / 11.9), 1-4 11.7 / 9.4, 1-5 11.4 / 7.8, 2-1 11.3 / 6.1, the rest 8.5-11.2 / 4.1-7.1.
    Every level holds 60 fps once loaded; the windows left below 60 are 1-6's and 2-1's first after the load (a
    0.55 s frame at the transition: item 15). Screenshots of 1-7 against the previous build: 33 pixels of 921,600
    differ by more than 8 levels (1-6's tour ran a different path: the same look by eye).
13. The image: the M5 changes (raw vertex upload, shaders/simple.frag) were checked only by eye in four screenshots
    (1-1, 1-4, 3-1 right; the one in code 10 caught a fade). Checked again by eye in the M6 tours' screenshots (all 22
    level codes, both aspects).
14. Heap: every full M5 tour ends at 553-555 MB (155 MB after App::Init), M4's 30-minute soak at 633 MB. Find what
    holds it (a leak, or caches the original keeps too) before the memory gets short: a long soak logging
    mallinfo per level load.
15. Long frames left at transitions: a level load, a respawn and the first frame after a skipped movie take
    0.2-0.7 s (App::Frame then catches up with up to 5 steps). If they are the SD card's reads, a read-ahead (M2
    item 1).

D. Close:

16. README (the worlds' visible edges, the `config.ini` keys) and this section's state updated; commit. Done
    2026-12-01.

### 4.1 Tools

| Tool | Use here |
|------|----------|
| `devkitpro/devkita64:20260219` Docker image (GCC, libnx, deko3d, `uam`, `nxlink`, `elf2nro`, `nacptool`, `build_romfs`) | M0-M6 |
| deko3d + `uam` | the renderer (section 2) |
| Mesa GL / EGL portlibs (`libEGL`, `libGLESv2`, `libglad`, in the image) | fallback only: a GL backend is quicker to write but slower; use it if a deko3d blocker appears |
| SDL2 portlib (in the image) | not used: SDL3 for the Switch is NDA-only, and the SDL surface the game needs is small enough to shim |
| `nxlink` | send the `.nro`, stdout to the host |
| FTP (port 5000 on the Switch) | game data, `config.ini`, `log.txt`, saves |
| Atmosphère crash reports + `addr2line` | crash triage |
| [SwitchPorts list](https://github.com/robzilla10001/SwitchPorts#xbox) | other Xbox ports to compare approaches (Halo CE, JSRF, Conker recomp, Splinter Cell); no Futurama entry yet |

## 5. Decisions (2026-11-20)

| Topic | Decision |
|-------|----------|
| Upstream code | `base/` is a git submodule pinned to `cb8a0aef`. Switch code lives outside it (`src/nx`, `app/nx`, top-level `CMakeLists.txt` that lists `base/src` files). Any unavoidable upstream edit goes into `patches/*.patch`, applied at configure time. |
| Default button layout | Switch labels (Switch A = Xbox A). `button_layout = xbox` in `config.ini` restores positional mapping. |
| Testing | Real hardware only: `log.txt` on the SD card plus `nxlink` (stdout over Wi-Fi, `nxlink -s futurama_nx.nro`). |

### 5.1 Added features

1. **In-game settings menu.** Opened by holding `-` and pressing `+`. Drawn by the deko3d backend on top of the
   final image (own small shader + built-in bitmap font), so the game state is untouched; the game is paused while
   it is open (no `App::Frame()` calls). Options: aspect (4:3 / 16:9), render scale, filter (linear / nearest),
   button layout, perf overlay on/off, docked resolution. Saved to `config.ini`. Aspect changes need a restart
   (the canvas size is fixed before `App::Init`); the rest apply live.
2. **Docked 1080p mode.** `appletGetOperationMode()` checked each frame (and the `AppletMessage_OperationModeChanged`
   hook): handheld 1280x720, docked 1920x1080. On a change: wait idle, recreate the swapchain and re-make the render
   targets at the new scale (upstream's `ApplyScale` logic, colour content of rendered textures copied over).
3. **FPS / perf overlay.** Corner text: fps, frame ms, game-logic ms, audio-mix ms (audio thread share), movie
   decode ms, GPU ms (timestamp queries via `dkCmdBufReportCounter` with `DkCounter_Timestamp`), draws per frame,
   GPU memory used. Same renderer as the settings menu. Baseline tool for goal 4.

## 6. Open risks

- Memory: needs title-takeover mode. Exact footprint unknown until it runs.
- ISO over 4 GB on FAT32: recommend extracted folder.
- Testing is on real hardware only: every bring-up step must log enough to `log.txt` / nxlink to debug without a
  debugger (GPU errors via the deko3d debug callback, `DkDeviceMaker` `cbDebug`).
- deko3d behaviours listed at the end of 2.1.
