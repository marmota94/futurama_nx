// The deko3d backend of the recorded D3D8 stream: base/src/render/xd3d/D3D11Device.h translated to the Switch's GPU
// API (docs/PORTING_PLAN.md 2). Every Clear / draw / Swap the decompiled renderer issues is executed from the library
// state at that moment, with one GLSL program pair (shaders/fixedfunction.vert / .frag, fixedfunction.hlsl line for
// line) reproducing the D3D8 fixed-function pipeline with the Xbox enum values. Same NOT PORTED list as D3D11Device:
// combiner pixel shader programs, bump-env ops, VERTEXBLEND, point sprites.
//
// The frame: the commands of one game frame go into one command list, submitted at Swap with the presentation (the
// back buffer drawn into the largest rectangle of its shape in the swap chain image, black around it). Two frames in
// flight: each has its command memory and a data ring (vertices, indices, texture uploads) and a fence; a ring that
// fills mid-frame submits what it has and waits for the GPU (rare). Textures and render targets live in chunks of image
// memory with descriptor slots; a resource's last Release (OnResourceFreed) gives both back once the GPU is done.
#pragma once

#include "render/xd3d/XD3DDevice.h"

#include <memory>
#include <string>
#include <string_view>

namespace fut::nx {

class DkDevice : public render::xd3d::XD3DDevice {
public:
    DkDevice();
    ~DkDevice() override;

    // The swap chain on the default window at width x height (1280 x 720 handheld). The shaders come from romfs
    // (romfsInit before). After SetCanvasSize; the targets are made at the render scale.
    bool Init(u32 width, u32 height, std::string& error);
    enum class Filter { Linear, Nearest };
    void SetFilter(Filter filter);
    // As D3D11Device::SetRenderScale: factor <= 0 = auto (the canvas fills the swap chain's rectangle of its shape, at
    // most 2x: 1280 x 960 docked).
    // The swap chain at another size (docked 1920 x 1080, handheld 1280 x 720: appletGetOperationMode), between
    // frames; the targets follow an auto render scale.
    bool SetWindowSize(u32 width, u32 height);
    void SetRenderScale(double factor);
    double RenderScale() const;
    u32 draws() const { return draws_; }
    // The next Swap also writes the presented image (the swap chain's size: the game's picture scaled into it, the
    // overlay on top) to `path` as a 32-bit TGA (the port's screenshots: remote checks with nobody at the Switch,
    // the trainer's screenshot key).
    void RequestScreenshot(const std::string& path);
    // Bring-up checks: the first frames' draws logged (format, primitive, state, first vertex), and every upload,
    // clear and draw submitted and waited for, so the first one after which the GPU queue faults is logged (slow).
    void SetDiagnostics(bool on);
    // The next frame profiled on the GPU: every clear, draw and the presentation serialized (a full barrier before
    // each), each followed by a timestamp and the fragment shader invocation count, then the frame waited for and
    // every operation's GPU time and fragments logged, with totals by kind (where a frame's GPU time goes; the
    // barriers add a few microseconds per operation, so the sum is above the frame's normal time).
    void RequestGpuProfile();
    void SetExperiment(int mode);                     // (GPU cost experiments: 0 none, 1 every draw's shader clear.frag)
    // Waits for the GPU (before quitting).
    void WaitIdle();

    // ---- the port's own drawing (the trainer, the perf overlay: NxTrainer.h) ----
    // Quads in a 1280 x 720 space (top-left origin) stretched over the swap chain, drawn over the presented image at
    // the next Swap or Present, then forgotten. Colours are 0xRRGGBBAA. Text: libnx's console font, 8 x 8 glyphs times `scale`.
    void OverlayRect(f32 x, f32 y, f32 w, f32 h, u32 rgba);
    void OverlayText(f32 x, f32 y, f32 scale, u32 rgba, std::string_view text);
    void OverlayClear();                              // (what was added since the last Swap / Present)
    u32 WindowWidth() const;
    u32 WindowHeight() const;
    // The last back buffer presented again with the overlay, without a game frame (the game paused).
    void Present();
    // Every game draw with its polygons as lines (the trainer's wireframe).
    void SetWireframe(bool on) { wireframe_ = on; }
    bool Wireframe() const { return wireframe_; }
    // The GPU time of the last finished frame (its first command to its presentation), ms; image memory in use.
    double GpuMilliseconds() const;
    // The CPU's time spent waiting (for a frame slot's fence, for a swap chain image: the GPU and the display's
    // vsync), cumulative system ticks: the frame time less these is the CPU's own work.
    u64 WaitTicks() const;
    // The last frame the GPU finished (two frames back): its GPU time and what it drew.
    struct FrameStats {
        double gpuMs = 0;
        u32 draws = 0, blended = 0, vertices = 0, targetBinds = 0, uploadBytes = 0;
        u32 simple = 0;                               // (draws with shaders/simple.frag)
    };
    FrameStats LastFrameStats() const;
    u64 ImageBytes() const;                           // (the live images', the swap chain's included)

    void Clear(u32 count, const render::xd3d::D3DRECT* rects, u32 flags, u32 color, f32 z, u32 stencil) override;
    void Swap(u32 flags) override;
    void DrawVertices(u32 primitive, u32 start, u32 count) override;
    void DrawIndexedVertices(u32 primitive, u32 count, const u16* data) override;

protected:
    void OnResourceFreed(render::xd3d::Resource* r) override;

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
    u32 draws_ = 0;
    bool diagnostics_ = false;
    bool wireframe_ = false;
    u32 swaps_ = 0;
    void Draw(u32 primitive, const u16* list, u32 count, u32 start);
};

}  // namespace fut::nx
