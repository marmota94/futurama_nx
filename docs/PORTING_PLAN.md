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

## 4. Goals in detail

### Goal 1: reach the menu

1. `CMakeLists.txt` for Switch (`Switch.cmake` toolchain): `fut_core` sources unchanged, new `fut_nx` (DkDevice,
   NxGamepads, SDL shim, audout), `nx_add_shader_program` for the two shaders, `nx_create_nro` with romfs (shaders,
   icon), NACP title "Futurama".
2. `DkDevice` (section 2) and `NxMain`.
3. Logging: stdout/stderr to `sdmc:/switch/futurama_nx/log.txt`; `FatalError` already writes to stderr then aborts.
4. Audio can run offline (silent) at first: upstream already has `InitOffline()` + `RenderFrames()`.
5. Exit on + held / HOME close: `appletMainLoop()` returning false.

Acceptance: legal splash, NI splash, intro movies, language menu (PAL), main menu navigable.

### Goal 2: audio

- `audout` 48 kHz stereo s16, 4 buffers of 512-1024 frames, a dedicated thread on core 2 calling the SDL shim's
  stream callback (which runs the VP/GP/EP mix exactly as on PC).
- Alternative if latency or CPU is a problem: `audren` (lower latency, more setup).

### Goal 3: widescreen

Upstream already supports it: `ni::ScreenCanvas::width` = round(480 x aspect), Hor+ field of view, HUD anchored to the
edges, movies and 4:3 art pillarboxed. On Switch: `aspect = 16:9` (854x480 logical), scaled to 1280x720 / 1920x1080.
Config option, default 16:9; 4:3 keeps the original picture with black bars.

### Goal 4: performance

Candidates, to be measured with a frame-time overlay and `log.txt` timings first:

- **CPU budget:** Switch A57 @ 1020 MHz (1785 MHz with overclock tools). Game logic is from a 733 MHz Pentium III,
  probably fine; the hot spots are likely the **DSP56300 interpreter** (`src/audio/dsp`, effects + reverb in software),
  the **WMV2 decoder** (movies) and the per-draw CPU work (vertex conversion, constant packing).
- **Threads:** game on core 0, audio mix on core 2, movie decode on core 1.
- **Render scale:** 1.0 (854x480) handheld or 1.5 (1280x720); docked 2.25 (1920x1080) only if GPU time allows.
- **Draw path:** convert vertices once per vertex-buffer revision instead of per draw; skip pushing unchanged
  constants; batch descriptor writes.
- **Compiler:** `-O3 -mcpu=cortex-a57`, LTO; keep `-ffp-contract=off` (determinism).
- **Movies:** YUV->RGB in the shader with planar textures, decode on a worker thread.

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
