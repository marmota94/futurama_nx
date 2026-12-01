// The deko3d backend; see DkDevice.h. The draw logic (vertex conversion, primitives, constants, state mapping) is
// base/src/render/xd3d/D3D11Device.cpp's, kept in the same order so the two can be compared side by side; only the
// API calls differ.
#include "nx/DkDevice.h"

#include "engine/ni/NiObjects.h"
#include "nx/NxLog.h"
#include "render/TextureDecode.h"

#include <deko3d.h>
#include <switch.h>

#include <algorithm>
#include <bit>
#include <cstdarg>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <map>
#include <set>
#include <unordered_map>
#include <vector>

namespace fut::nx {

using namespace render::xd3d;
using render::DecodedTexture;

namespace {

void NotPorted(const char* what) {
    static std::set<std::string> seen;
    if (seen.insert(what).second) Log("NOT PORTED reached: %s", what);
}

std::string Format(const char* fmt, ...) __attribute__((format(printf, 1, 2)));
std::string Format(const char* fmt, ...) {
    char buffer[512];
    std::va_list args;
    va_start(args, fmt);
    std::vsnprintf(buffer, sizeof buffer, fmt, args);
    va_end(args);
    return buffer;
}

struct LightCB {
    f32 diffuse[4], specular[4], ambient[4], pos[4], dir[4], att[4], spot[4];
};
struct DrawCB {                                       // shaders/draw.glsl (std140: vec4 / ivec4 / mat4 only)
    D3DMATRIX world, view, proj, texm[4];
    f32 vp[4], ssOffset[4];
    f32 matDiffuse[4], matAmbient[4], matSpecular[4], matEmissive[4];
    f32 ambient[4], misc0[4], misc1[4], misc2[4], misc3[4], fogParams[4], fogColor[4], tfactor[4], alphaTest[4];
    s32 tci[4][4], colorOp[4][4], alphaOp[4][4], stageMisc[4][4], lightCount[4];
    LightCB lights[8];
    f32 texScale[4][4];
};
struct QuadCB {                                       // shaders/quad.vert
    f32 rect[4], color[4], z[4];
};

struct OverlayVertex {                                // shaders/overlay.vert (pixels, atlas uv, colour)
    f32 x, y, u, v;
    u32 rgba;                                         // (R in the lowest byte: the attribute reads 4 x unorm8)
};

void Color(u32 argb, f32 out[4]) {
    out[0] = f32((argb >> 16) & 0xFF) / 255.0f, out[1] = f32((argb >> 8) & 0xFF) / 255.0f;
    out[2] = f32(argb & 0xFF) / 255.0f, out[3] = f32(argb >> 24) / 255.0f;
}
// shaders/simple.frag's case: stage 0 only (stage 1 DISABLE), into CURRENT, its colour and its alpha each DIFFUSE,
// TEXTURE or their MODULATE (args unmodified; at stage 0 CURRENT is the diffuse). Returns the colour's source times
// 4 plus the alpha's (0 diffuse, 1 texture, 2 both), or -1: the general program. Colour source 3: stage 0 SELECTARG1
// TEXTURE (colour and alpha), stage 1 ADD of TEXTURE and CURRENT with SELECTARG2 CURRENT's alpha, stage 2 DISABLE.
// Plus 16: stage 0 as above, then stage 1 MODULATE of its TEXTURE and CURRENT (colour and alpha) into CURRENT, stage
// 2 DISABLE.
int SimpleSetup(const DrawCB& cb) {
    if (cb.stageMisc[0][0] != 1) return -1;
    const s32 *c1 = cb.colorOp[1], *a1 = cb.alphaOp[1];
    if (cb.colorOp[0][0] == 2 && cb.colorOp[0][1] == 2 && cb.alphaOp[0][0] == 2 && (cb.alphaOp[0][1] & ~0x20) == 2 &&
        cb.stageMisc[0][1] == 1 && c1[0] == 7 && ((c1[1] == 2 && c1[2] == 1) || (c1[1] == 1 && c1[2] == 2)) &&
        a1[0] == 3 && (a1[2] & ~0x20) == 1 && cb.stageMisc[1][0] == 1 && cb.stageMisc[1][1] == 1 &&
        cb.colorOp[2][0] == 1)
        return 3 * 4 + 1;
    int stage1 = 0;
    if (cb.colorOp[1][0] != 1) {
        auto modulate = [](const s32* op, s32 ignore) {
            const s32 x = op[1] & ~ignore, y = op[2] & ~ignore;
            return op[0] == 4 && ((x == 2 && y == 1) || (x == 1 && y == 2));
        };
        if (!modulate(c1, 0) || !modulate(a1, 0x20) || cb.stageMisc[1][0] != 1 || cb.stageMisc[1][1] != 1 ||
            cb.colorOp[2][0] != 1)
            return -1;
        stage1 = 16;
    }
    auto source = [](s32 arg) { return (arg & 0x10) ? -1 : (arg & 0xF) <= 1 ? 0 : (arg & 0xF) == 2 ? 1 : -1; };
    auto pick = [&](const s32* op, bool alpha) {
        switch (op[0]) {
        case 1: return alpha ? 0 : -1;                // (DISABLE: the alpha stays CURRENT's)
        case 2: return (op[1] & 0x20) && !alpha ? -1 : source(op[1]);
        case 3: return (op[2] & 0x20) && !alpha ? -1 : source(op[2]);
        case 4: {
            if (!alpha && ((op[1] | op[2]) & 0x20)) return -1;
            const int x = source(op[1]), y = source(op[2]);
            return x >= 0 && y >= 0 && x != y ? 2 : -1;
        }
        default: return -1;
        }
    };
    const int c = pick(cb.colorOp[0], false), a = pick(cb.alphaOp[0], true);
    if (c < 0 || a < 0) return -1;
    if ((c > 0 || a > 0) && cb.stageMisc[0][1] != 1) return -1;   // (the texture's without one bound: the general)
    return c * 4 + a + stage1;
}

f32 AsFloat(u32 v) {
    f32 f;
    std::memcpy(&f, &v, 4);
    return f;
}

DkBlendFactor Blend(u32 v) {                          // the Xbox D3DBLEND values (GL)
    switch (v) {
    case 0: return DkBlendFactor_Zero;
    case 1: return DkBlendFactor_One;
    case 0x300: return DkBlendFactor_SrcColor;
    case 0x301: return DkBlendFactor_InvSrcColor;
    case 0x302: return DkBlendFactor_SrcAlpha;
    case 0x303: return DkBlendFactor_InvSrcAlpha;
    case 0x304: return DkBlendFactor_DstAlpha;
    case 0x305: return DkBlendFactor_InvDstAlpha;
    case 0x306: return DkBlendFactor_DstColor;
    case 0x307: return DkBlendFactor_InvDstColor;
    case 0x308: return DkBlendFactor_SrcAlphaSaturate;
    case 0x8001: case 0x8003: return DkBlendFactor_ConstColor;
    case 0x8002: case 0x8004: return DkBlendFactor_InvConstColor;
    default: return DkBlendFactor_One;
    }
}
DkBlendFactor AlphaBlend(DkBlendFactor b) {
    switch (b) {
    case DkBlendFactor_SrcColor: return DkBlendFactor_SrcAlpha;
    case DkBlendFactor_InvSrcColor: return DkBlendFactor_InvSrcAlpha;
    case DkBlendFactor_DstColor: return DkBlendFactor_DstAlpha;
    case DkBlendFactor_InvDstColor: return DkBlendFactor_InvDstAlpha;
    default: return b;
    }
}
DkBlendOp BlendOp(u32 v) {
    switch (v) {
    case 0x800A: return DkBlendOp_Sub;
    case 0x800B: return DkBlendOp_RevSub;
    case 0x8007: return DkBlendOp_Min;
    case 0x8008: return DkBlendOp_Max;
    default: return DkBlendOp_Add;                    // 0x8006
    }
}
DkCompareOp Compare(u32 v) {                          // D3DCMP 0x200 NEVER .. 0x207 ALWAYS: deko3d's order
    return DkCompareOp(DkCompareOp_Never + ((v - 0x200) & 7));
}
DkStencilOp StencilOp(u32 v) {
    switch (v) {
    case 0: return DkStencilOp_Zero;
    case 0x1E01: return DkStencilOp_Replace;
    case 0x1E02: return DkStencilOp_Incr;             // (GL INCR: saturating)
    case 0x1E03: return DkStencilOp_Decr;
    case 0x150A: return DkStencilOp_Invert;
    case 0x8507: return DkStencilOp_IncrWrap;
    case 0x8508: return DkStencilOp_DecrWrap;
    default: return DkStencilOp_Keep;                 // 0x1E00
    }
}
DkWrapMode Address(u32 v) {
    switch (v) {
    case 2: return DkWrapMode_MirroredRepeat;
    case 3: return DkWrapMode_ClampToEdge;            // (L: clamp to edge)
    case 4: return DkWrapMode_ClampToBorder;
    default: return DkWrapMode_Repeat;
    }
}

// The texture's Xbox texels as levels (D3D11Device.cpp DecodeXboxTexels, unchanged): the 16 / 32-bit formats
// deswizzled and expanded to RGBA8, DXT1 / DXT3 / DXT5 as BC1 / BC2 / BC3. False for the formats not handled.
bool DecodeXboxTexels(const Resource& r, DecodedTexture& out) {
    struct Masks { u32 a, r, g, b, bytes; };
    Masks m{};
    switch (r.format) {
    case 0x02: m = {0x8000, 0x7C00, 0x03E0, 0x001F, 2}; break;   // A1R5G5B5
    case 0x03: m = {0, 0x7C00, 0x03E0, 0x001F, 2}; break;        // X1R5G5B5
    case 0x04: m = {0xF000, 0x0F00, 0x00F0, 0x000F, 2}; break;   // A4R4G4B4
    case 0x05: m = {0, 0xF800, 0x07E0, 0x001F, 2}; break;        // R5G6B5
    case 0x06: m = {0xFF000000u, 0xFF0000, 0xFF00, 0xFF, 4}; break;   // A8R8G8B8
    case 0x07: m = {0, 0xFF0000, 0xFF00, 0xFF, 4}; break;        // X8R8G8B8
    case 0x0C: case 0x0E: case 0x0F: break;
    default: return false;
    }
    out = DecodedTexture();
    out.width = r.width, out.height = r.height;
    const bool block = r.format == 0x0C || r.format == 0x0E || r.format == 0x0F;
    if (block) out.kind = r.format == 0x0C ? DecodedTexture::Kind::BC1 : r.format == 0x0E ? DecodedTexture::Kind::BC2
                                                                                        : DecodedTexture::Kind::BC3;
    auto channel = [](u32 v, u32 mask, u8 empty) {
        if (!mask) return empty;
        u32 shift = 0;
        while (!((mask >> shift) & 1)) ++shift;
        u32 bits = 0;
        for (u32 k = mask >> shift; k & 1; k >>= 1) ++bits;
        const u32 max = (1u << bits) - 1, x = (v & mask) >> shift;
        return static_cast<u8>((x * 255 + max / 2) / max);
    };
    size_t at = 0;
    for (u32 l = 0, w = r.width, h = r.height; l < std::max(r.levels, 1u); ++l, w = std::max(w / 2, 1u),
                                                                          h = std::max(h / 2, 1u)) {
        const size_t bytes = LevelBytes(r.format, w, h);
        if (at + bytes > r.data.size()) return false;
        const u8* src = r.data.data() + at;
        if (block) {
            out.levels.emplace_back(src, src + bytes);
        } else {
            u32 xmask = 0, ymask = 0;                 // (0x001556F0)
            for (u32 k = 1, bit = 1;; k <<= 1) {
                bool used = false;
                if (k < w) xmask |= bit, bit <<= 1, used = true;
                if (k < h) ymask |= bit, bit <<= 1, used = true;
                if (!used) break;
            }
            std::vector<u8> rgba(size_t(w) * h * 4);
            u32 yoff = 0;
            for (u32 y = 0; y < h; ++y) {
                u32 xoff = 0;
                for (u32 x = 0; x < w; ++x) {
                    const u8* p = src + size_t(xoff | yoff) * m.bytes;
                    const u32 v = m.bytes == 2 ? u32(p[0] | p[1] << 8) : u32(p[0] | p[1] << 8 | p[2] << 16 | u32(p[3]) << 24);
                    u8* d = &rgba[(size_t(y) * w + x) * 4];
                    d[0] = channel(v, m.r, 0), d[1] = channel(v, m.g, 0), d[2] = channel(v, m.b, 0);
                    d[3] = channel(v, m.a, 0xFF);
                    xoff = (xoff - xmask) & xmask;
                }
                yoff = (yoff - ymask) & ymask;
            }
            out.levels.push_back(std::move(rgba));
        }
        at += bytes;
    }
    return true;
}

}  // namespace

extern "C" const u8 default_font_bin[];               // (libnx: the console's font, the overlay's glyphs)

namespace {

void DebugCallback(void*, const char* context, DkResult result, const char* message) {
    Log("deko3d: %s: %s (result %d)", context ? context : "", message ? message : "", int(result));
}

constexpr u32 kMaxImages = 16384;                     // image descriptor slots (textures, targets; freed ones reused)
constexpr u32 kMaxSamplers = 1024;
constexpr u32 kRingSize = 32u << 20;                  // per frame in flight: vertices, indices, texture uploads
constexpr u32 kCmdChunk = 4u << 20;                   // command memory, added as needed
constexpr u32 kImageChunk = 64u << 20;
constexpr u32 kOverlayWidth = 1280, kOverlayHeight = 720;   // (the overlay's coordinates, at any swap chain size)
constexpr double kMaxAutoScale = 2.0;
constexpr u32 kFrames = 2;

// Sampler slots the device itself uses.
constexpr u32 kSamplerDefault = 0, kSamplerLinearClamp = 1, kSamplerNearestClamp = 2, kFirstGameSampler = 3;
constexpr u32 kImageWhite = 0;                        // a white 1x1 texture (an unloadable source)
// SimpleSetup's results with a variant of their own (shaders/simple.frag MODE; CMakeLists.txt builds the same list)
constexpr int kSimpleModes[] = {0, 5, 10, 13, 16, 26};
constexpr u32 kSimpleVariants = sizeof kSimpleModes / sizeof kSimpleModes[0];

}  // namespace

struct DkDevice::Impl {
    DkDevice* self = nullptr;
    ::DkDevice device = nullptr;
    DkQueue queue = nullptr;
    DkCmdBuf cmd = nullptr;                           // (the current frame's: frames[slot].cmd)
    DkSwapchain swapchain = nullptr;
    DkImage swapImages[2];
    u32 windowWidth = 1280, windowHeight = 720;
    // (the swap chain images of each size, made when first used and kept: 0 handheld 1280 x 720, 1 docked)
    DkImage swapSets[2][2];
    bool swapSetMade[2] = {};
    bool MakeSwapchain(u32 width, u32 height);
    Filter filter = Filter::Linear;

    // ---- memory ----
    DkMemBlock codeMem = nullptr, uniformMem = nullptr, descMem = nullptr;
    DkShader vs, fs, quadVs, clearFs, blitFs;
    DkShader simpleFs;                                // (fs for the commonest stage setups: shaders/simple.frag)
    DkShader fsEarly, simpleFsEarly;                  // (the two without the alpha test: the depth test first)
    DkShader modeFs[kSimpleVariants][2];              // (simple_<mode>, [1] _early: kSimpleModes)
    DkGpuAddr drawUbo = 0, quadUbo = 0;
    u32 drawUboSize = 0, quadUboSize = 0;
    DkGpuAddr imageDescAddr = 0, samplerDescAddr = 0;
    DkImageDescriptor* imageDescs = nullptr;
    DkSamplerDescriptor* samplerDescs = nullptr;
    u32 nextImage = 1, nextSampler = kFirstGameSampler;
    bool descriptorsDirty = true;
    // Image memory: chunks of kImageChunk (or of one image's size), destroyed only with the device; an image takes
    // the first free span it fits in (aligned). A freed resource's image and descriptor slot wait in `retired` until
    // the GPU is done with the frames that may use them (kFrames presents), then go back to `freeSpans` /
    // `freeImages` (the levels repeat their texture sizes: the memory stays near one level's high-water mark).
    std::vector<DkMemBlock> imageChunks;
    struct ImageMem {
        u32 chunk = 0, offset = 0, size = 0;          // (size 0: none)
    };
    std::vector<ImageMem> freeSpans;                  // (by chunk and offset; neighbours merged)
    struct Retired {
        ImageMem mem;
        u32 imageId;                                  // (kImageWhite: none)
        u64 frame;                                    // (frameNo when retired)
    };
    std::vector<Retired> retired;
    std::vector<u32> freeImages;
    u64 frameNo = 0;                                  // (presents so far: the number of the frame being recorded)
    struct Frame {
        // its own command buffer: a frame's command memory is reused only after its fence (with one buffer for
        // both frames, the next frame's commands overwrote the previous one's while the GPU ran them: a queue fault
        // a few seconds in, gone when every command was waited for)
        DkCmdBuf cmd = nullptr;
        DkMemBlock ring = nullptr;
        u8* ringCpu = nullptr;
        DkGpuAddr ringGpu = 0;
        u32 ringUsed = 0;
        std::vector<DkMemBlock> cmdChunks;
        u32 cmdChunksUsed = 0;
        DkFence fence{};
        bool submitted = false;
        FrameStats stats;                             // (what it recorded: reported with its GPU time)
    };
    Frame frames[kFrames];
    u32 slot = 0;
    bool recording = false;

    // ---- the render scale (as D3D11Device) ----
    double scaleX = 1.0, scaleY = 1.0;
    bool autoScale = true;
    double fixedScale = 1.0;
    struct Target {
        DkImage image;
        u32 imageId = 0;                              // (colour: its descriptor, for sampling as a texture)
        ImageMem mem;
        u32 width = 0, height = 0;                    // logical (the resource's)
        u32 physicalWidth = 0, physicalHeight = 0;
        bool depth = false;
    };
    std::unordered_map<const Resource*, Target> targets;
    static u32 Physical(u32 logical, double scale) { return std::max(u32(std::lround(logical * scale)), 1u); }
    const DkImage* boundColor = nullptr;
    const DkImage* boundDepth = nullptr;

    struct Tex {
        DkImage image;
        u32 imageId = kImageWhite;
        u32 revision = 0;
        u32 width = 0, height = 0;
        bool made = false;
        ImageMem mem;
    };
    std::unordered_map<const Resource*, Tex> textures;
    std::map<std::vector<u32>, u32> samplers;
    std::vector<u32> idx;
    std::string screenshot;
    // the overlay: its shaders, its uniform (the screen size), the font atlas, this frame's quads
    DkShader overlayVs, overlayFs;
    DkGpuAddr overlayUbo = 0;
    u32 overlayUboSize = 0;
    u32 atlasImage = kImageWhite;
    std::vector<OverlayVertex> overlay;
    void DrawOverlay();
    // GPU time: a timestamp at a frame's first command and before its presentation, per frame slot
    DkMemBlock timeMem = nullptr;
    double gpuMs = 0;
    u64 imageBytes = 0;
    u64 waitTicks = 0;                                // (the CPU's waits for the GPU and the display, cumulative)
    FrameStats stats, lastStats;                      // (the frame being recorded; the last one the GPU finished)
    void ReadFrameTime(u32 slotIndex);
    // RequestGpuProfile: the profiled frame's reports (a timestamp and the fragment count per operation, 32 bytes)
    // and what each operation was; Mark after each operation, ReportProfile once the frame is done
    static constexpr u32 kMaxProfiled = 4096;
    DkMemBlock profMem = nullptr;
    bool profileArmed = false, profiling = false;
    int experiment = 0;                               // (SetExperiment: 1 every draw with clear.frag)
    std::vector<std::string> profOps;
    void Mark(std::string what);
    void ReportProfile();

    bool Init(u32 width, u32 height, std::string& error);
    bool LoadShader(DkShader& shader, const char* path, u32& codeOffset, std::string& error);
    // `mem` (when given) receives the range, for Retire; without it the image is never freed (the swap chain's).
    bool AllocImage(DkImage& image, const DkImageLayout& layout, ImageMem* mem = nullptr);
    void FreeSpan(const ImageMem& mem);
    // A freed image and descriptor slot (kImageWhite: none), reused once the frames that may use them are done.
    void Retire(const ImageMem& mem, u32 imageId);
    void Reclaim();                                   // (after the slot's fence: the frame kFrames back is done)
    void Forget(const Resource* r);                   // (its texture / target: OnResourceFreed)
    void MakeLayout(DkImageLayout& layout, DkImageFormat format, u32 flags, u32 width, u32 height, u32 levels);
    u32 NewImageDescriptor(const DkImage& image);
    void WriteImageDescriptor(u32 id, const DkImage& image);
    u32 NewSamplerDescriptor(const DkSampler& sampler);
    // Data for the GPU this frame: the ring's bytes (CPU pointer and GPU address).
    u8* Reserve(u32 bytes, u32 align, DkGpuAddr& gpu);
    void Begin();                                     // (the frame's command list, after the slot's fence)
    void Submit();                                    // (what was recorded, then the recording continues)
    void FlushAndWait();                              // (submits, waits for the GPU, restarts this frame's ring)
    static void AddCmdMemory(void* user, DkCmdBuf, size_t minReqSize);
    // The command buffer emptied and given its frame's first chunk again. (After dkCmdBufClear the buffer may keep
    // its last chunk; counting from zero then attached that chunk a second time when the frame needed another, and
    // later commands overwrote earlier ones of the same frame - a queue fault in levels, whose frames need several
    // chunks. Attaching chunk 0 here keeps the order 0, 1, 2 ... within a frame.)
    void RestartCommands();
    void Barrier(bool images);
    void BindTarget(const Target* color, const Target* depth);
    bool MakeTarget(const Resource* key, bool depth, Target& t);
    Target* ColorTarget(Resource* r);
    Target* DepthTarget(Resource* r);
    void ApplyScale(double sx, double sy);
    void DrawQuad(const QuadCB& q, const DkShader& fragment, u32 imageId, u32 samplerId);
    void SetViewport(f32 x, f32 y, f32 w, f32 h, f32 minZ, f32 maxZ, u32 targetWidth, u32 targetHeight);
    u32 Texture(Resource* r);
    u32 Yuy2Texture(Resource& r);
    bool UploadLevels(Tex& tex, const DecodedTexture& dt);
    u32 Sampler(const u32* ts);
    void WriteScreenshot(const Target& bb);
    // diag: submit, wait, and log the first operation after which the queue is in its error state
    bool sync = false, faulted = false;
    void Check(const char* what, u32 a = 0, u32 b = 0, u32 c = 0);
};

void DkDevice::Impl::Check(const char* what, u32 a, u32 b, u32 c) {
    if (!sync || faulted || !recording) return;
    Submit();
    dkQueueWaitIdle(queue);
    if (dkQueueIsInErrorState(queue)) {
        faulted = true;
        Log("diag: GPU queue error after %s (%u %u %u)", what, a, b, c);
    }
}

DkDevice::DkDevice() : impl_(std::make_unique<Impl>()) { impl_->self = this; }

DkDevice::~DkDevice() {
    Impl& d = *impl_;
    if (!d.device) return;
    dkQueueWaitIdle(d.queue);
    dkSwapchainDestroy(d.swapchain);
    for (auto& f : d.frames) dkCmdBufDestroy(f.cmd);
    dkQueueDestroy(d.queue);
    for (auto& f : d.frames) {
        for (DkMemBlock m : f.cmdChunks) dkMemBlockDestroy(m);
        if (f.ring) dkMemBlockDestroy(f.ring);
    }
    for (DkMemBlock m : d.imageChunks) dkMemBlockDestroy(m);
    dkMemBlockDestroy(d.descMem);
    if (d.timeMem) dkMemBlockDestroy(d.timeMem);
    if (d.profMem) dkMemBlockDestroy(d.profMem);
    dkMemBlockDestroy(d.uniformMem);
    dkMemBlockDestroy(d.codeMem);
    dkDeviceDestroy(d.device);
}

bool DkDevice::Init(u32 width, u32 height, std::string& error) {
    Impl& d = *impl_;
    if (!d.Init(width, height, error)) return false;
    if (!d.ColorTarget(backBuffer()) || !d.DepthTarget(depthBuffer())) {
        error = "deko3d: the back buffer could not be made";
        return false;
    }
    SetRenderScale(d.autoScale ? 0.0 : d.fixedScale);
    return true;
}

bool DkDevice::Impl::LoadShader(DkShader& shader, const char* path, u32& codeOffset, std::string& error) {
    // a .dksh: the control section (with the header) then the code, which goes into the code memory block
    struct Header { u32 magic, headerSize, controlSize, codeSize, programsOffset, numPrograms; };
    std::FILE* f = std::fopen(path, "rb");
    if (!f) {
        error = std::string("shader missing: ") + path;
        return false;
    }
    Header h{};
    std::vector<u8> control;
    bool ok = std::fread(&h, sizeof h, 1, f) == 1;
    if (ok) {
        control.resize(h.controlSize);
        ok = std::fseek(f, 0, SEEK_SET) == 0 && std::fread(control.data(), 1, h.controlSize, f) == h.controlSize &&
             codeOffset + h.codeSize <= dkMemBlockGetSize(codeMem) &&
             std::fread(static_cast<u8*>(dkMemBlockGetCpuAddr(codeMem)) + codeOffset, 1, h.codeSize, f) == h.codeSize;
    }
    std::fclose(f);
    if (!ok) {
        error = std::string("shader unreadable: ") + path;
        return false;
    }
    DkShaderMaker sm;
    dkShaderMakerDefaults(&sm, codeMem, codeOffset);
    sm.control = control.data();                      // (read during dkShaderInitialize only)
    sm.programId = 0;
    dkShaderInitialize(&shader, &sm);
    codeOffset = (codeOffset + h.codeSize + DK_SHADER_CODE_ALIGNMENT - 1) & ~(DK_SHADER_CODE_ALIGNMENT - 1);
    return true;
}

bool DkDevice::Impl::Init(u32 width, u32 height, std::string& error) {
    windowWidth = width, windowHeight = height;
    DkDeviceMaker dm;
    dkDeviceMakerDefaults(&dm);
    dm.cbDebug = DebugCallback;
    dm.flags = DkDeviceFlags_DepthZeroToOne | DkDeviceFlags_OriginUpperLeft;   // (D3D's z range and raster origin)
    device = dkDeviceCreate(&dm);
    if (!device) {
        error = "deko3d: no device";
        return false;
    }
    // the shaders (romfs:/shaders/*.dksh, built by uam from shaders/)
    DkMemBlockMaker mm;
    dkMemBlockMakerDefaults(&mm, device, 256u << 10);
    mm.flags = DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuCached | DkMemBlockFlags_Code;
    codeMem = dkMemBlockCreate(&mm);
    u32 code = 0;
    if (!LoadShader(vs, "romfs:/shaders/fixedfunction.vert.dksh", code, error) ||
        !LoadShader(fs, "romfs:/shaders/fixedfunction.frag.dksh", code, error) ||
        !LoadShader(simpleFs, "romfs:/shaders/simple.frag.dksh", code, error) ||
        !LoadShader(fsEarly, "romfs:/shaders/fixedfunction_early.frag.dksh", code, error) ||
        !LoadShader(simpleFsEarly, "romfs:/shaders/simple_early.frag.dksh", code, error) ||
        ![&] {
            for (u32 i = 0; i < kSimpleVariants; ++i)
                for (u32 e = 0; e < 2; ++e) {
                    const std::string path = Format("romfs:/shaders/simple_%d%s.frag.dksh", kSimpleModes[i],
                                                    e ? "_early" : "");
                    if (!LoadShader(modeFs[i][e], path.c_str(), code, error)) return false;
                }
            return true;
        }() ||
        !LoadShader(quadVs, "romfs:/shaders/quad.vert.dksh", code, error) ||
        !LoadShader(clearFs, "romfs:/shaders/clear.frag.dksh", code, error) ||
        !LoadShader(blitFs, "romfs:/shaders/blit.frag.dksh", code, error) ||
        !LoadShader(overlayVs, "romfs:/shaders/overlay.vert.dksh", code, error) ||
        !LoadShader(overlayFs, "romfs:/shaders/overlay.frag.dksh", code, error))
        return false;
    // the uniform buffers (written in command order with dkCmdBufPushConstants)
    drawUboSize = (sizeof(DrawCB) + DK_UNIFORM_BUF_ALIGNMENT - 1) & ~(DK_UNIFORM_BUF_ALIGNMENT - 1);
    quadUboSize = (sizeof(QuadCB) + DK_UNIFORM_BUF_ALIGNMENT - 1) & ~(DK_UNIFORM_BUF_ALIGNMENT - 1);
    overlayUboSize = DK_UNIFORM_BUF_ALIGNMENT;
    dkMemBlockMakerDefaults(&mm, device, (drawUboSize + quadUboSize + overlayUboSize + DK_MEMBLOCK_ALIGNMENT - 1) &
                                         ~(DK_MEMBLOCK_ALIGNMENT - 1));
    mm.flags = DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuCached;
    uniformMem = dkMemBlockCreate(&mm);
    drawUbo = dkMemBlockGetGpuAddr(uniformMem);
    quadUbo = drawUbo + drawUboSize;
    overlayUbo = quadUbo + quadUboSize;
    // the frames' timestamps (two reports of 16 bytes per frame slot)
    dkMemBlockMakerDefaults(&mm, device, DK_MEMBLOCK_ALIGNMENT);
    mm.flags = DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuCached;
    timeMem = dkMemBlockCreate(&mm);
    std::memset(dkMemBlockGetCpuAddr(timeMem), 0, DK_MEMBLOCK_ALIGNMENT);
    // the descriptor sets
    const u32 imageBytes = kMaxImages * sizeof(DkImageDescriptor), samplerBytes = kMaxSamplers * sizeof(DkSamplerDescriptor);
    dkMemBlockMakerDefaults(&mm, device, (imageBytes + samplerBytes + DK_MEMBLOCK_ALIGNMENT - 1) & ~(DK_MEMBLOCK_ALIGNMENT - 1));
    mm.flags = DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuCached;
    descMem = dkMemBlockCreate(&mm);
    imageDescs = static_cast<DkImageDescriptor*>(dkMemBlockGetCpuAddr(descMem));
    samplerDescs = reinterpret_cast<DkSamplerDescriptor*>(static_cast<u8*>(dkMemBlockGetCpuAddr(descMem)) + imageBytes);
    imageDescAddr = dkMemBlockGetGpuAddr(descMem);
    samplerDescAddr = imageDescAddr + imageBytes;
    // the frames' rings
    for (auto& f : frames) {
        dkMemBlockMakerDefaults(&mm, device, kRingSize);
        mm.flags = DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuCached;
        f.ring = dkMemBlockCreate(&mm);
        f.ringCpu = static_cast<u8*>(dkMemBlockGetCpuAddr(f.ring));
        f.ringGpu = dkMemBlockGetGpuAddr(f.ring);
    }
    DkQueueMaker qm;
    dkQueueMakerDefaults(&qm, device);
    qm.flags = DkQueueFlags_Graphics;
    queue = dkQueueCreate(&qm);
    DkCmdBufMaker cm;
    dkCmdBufMakerDefaults(&cm, device);
    cm.userData = this;
    cm.cbAddMem = &Impl::AddCmdMemory;
    for (auto& f : frames) f.cmd = dkCmdBufCreate(&cm);
    cmd = frames[slot].cmd;
    if (!MakeSwapchain(width, height)) {
        error = "deko3d: no memory for the swap chain";
        return false;
    }
    // the device's own descriptors: a white texture, the default / presentation samplers
    {
        Tex& white = textures[nullptr];
        DecodedTexture dt;
        dt.width = dt.height = 1;
        dt.levels.push_back({0xFF, 0xFF, 0xFF, 0xFF});
        nextImage = kImageWhite;
        Begin();
        if (!UploadLevels(white, dt)) {
            error = "deko3d: the white texture could not be made";
            return false;
        }
    }
    {   // the overlay's font atlas: libnx's console font (256 glyphs of 16 x 16, 1 bit, rows of 2 bytes, little-endian, the
        // high bit the left pixel, as seen on the Switch; an 8 x 8 font drawn at twice its size) sampled
        // to 8 x 8, 16 x 16 glyphs in 128 x 128; glyph 0 solid
        Tex& atlas = textures[reinterpret_cast<const Resource*>(&atlasImage)];
        DecodedTexture dt;
        dt.width = dt.height = 128;
        std::vector<u8> rgba(128 * 128 * 4, 0xFF);
        for (u32 c = 0; c < 256; ++c)
            for (u32 y = 0; y < 8; ++y)
                for (u32 x = 0; x < 8; ++x) {
                    const u8* row = default_font_bin + c * 32 + y * 2 * 2;
                    const bool on = c == 0 || (((row[0] | row[1] << 8) >> ((7 - x) * 2)) & 1);
                    rgba[(((c / 16) * 8 + y) * 128 + (c % 16) * 8 + x) * 4 + 3] = on ? 0xFF : 0;
                }
        dt.levels.push_back(std::move(rgba));
        if (!UploadLevels(atlas, dt)) {
            error = "deko3d: the overlay font could not be made";
            return false;
        }
        atlasImage = atlas.imageId;
    }
    DkSampler s;
    dkSamplerDefaults(&s);
    nextSampler = kSamplerDefault;
    NewSamplerDescriptor(s);                          // kSamplerDefault: linear, repeat
    s.wrapMode[0] = s.wrapMode[1] = s.wrapMode[2] = DkWrapMode_ClampToEdge;
    s.minFilter = s.magFilter = DkFilter_Linear;
    NewSamplerDescriptor(s);                          // kSamplerLinearClamp
    s.minFilter = s.magFilter = DkFilter_Nearest;
    NewSamplerDescriptor(s);                          // kSamplerNearestClamp
    Log("deko3d: device ready, swap chain %ux%u", width, height);
    return true;
}

bool DkDevice::Impl::MakeSwapchain(u32 width, u32 height) {
    const int set = height > 720;
    if (!swapSetMade[set]) {
        DkImageLayout layout;
        MakeLayout(layout, DkImageFormat_RGBA8_Unorm,
                   DkImageFlags_UsageRender | DkImageFlags_UsagePresent | DkImageFlags_Usage2DEngine, width, height, 1);
        // (not compressed: the screenshots copy the presented image, overlay included, out with the copy engine)
        for (DkImage& img : swapSets[set])
            if (!AllocImage(img, layout)) return false;
        swapSetMade[set] = true;
    }
    if (swapchain) dkQueueWaitIdle(queue), dkSwapchainDestroy(swapchain);
    swapImages[0] = swapSets[set][0], swapImages[1] = swapSets[set][1];
    const DkImage* list[2] = {&swapSets[set][0], &swapSets[set][1]};
    DkSwapchainMaker sm;
    dkSwapchainMakerDefaults(&sm, device, nwindowGetDefault(), list, 2);
    swapchain = dkSwapchainCreate(&sm);
    windowWidth = width, windowHeight = height;
    return true;
}

void DkDevice::Impl::MakeLayout(DkImageLayout& layout, DkImageFormat format, u32 flags, u32 width, u32 height,
                                u32 levels) {
    DkImageLayoutMaker lm;
    dkImageLayoutMakerDefaults(&lm, device);
    lm.flags = flags;
    lm.format = format;
    lm.dimensions[0] = width, lm.dimensions[1] = height;
    lm.mipLevels = std::max(levels, 1u);
    dkImageLayoutInitialize(&layout, &lm);
}

bool DkDevice::Impl::AllocImage(DkImage& image, const DkImageLayout& layout, ImageMem* mem) {
    const u64 size = dkImageLayoutGetSize(&layout);
    const u32 align = dkImageLayoutGetAlignment(&layout);
    auto aligned = [align](u32 offset) { return u64(offset + align - 1) & ~u64(align - 1); };
    size_t i = 0;                                     // the first free span it fits in
    while (i < freeSpans.size() && aligned(freeSpans[i].offset) + size > u64(freeSpans[i].offset) + freeSpans[i].size)
        ++i;
    if (i == freeSpans.size()) {                      // none: a new chunk, the last span
        DkMemBlockMaker mm;
        const u32 bytes = u32(std::max<u64>(kImageChunk, (size + DK_MEMBLOCK_ALIGNMENT - 1) & ~u64(DK_MEMBLOCK_ALIGNMENT - 1)));
        dkMemBlockMakerDefaults(&mm, device, bytes);
        mm.flags = DkMemBlockFlags_GpuCached | DkMemBlockFlags_Image;
        DkMemBlock m = dkMemBlockCreate(&mm);
        if (!m) return false;
        imageChunks.push_back(m);
        freeSpans.push_back({u32(imageChunks.size() - 1), 0, bytes});
    }
    const ImageMem span = freeSpans[i];
    const u32 at = u32(aligned(span.offset)), end = span.offset + span.size;
    freeSpans.erase(freeSpans.begin() + i);           // (what is left of it: the tail, then the alignment's gap)
    if (at + size < end) freeSpans.insert(freeSpans.begin() + i, {span.chunk, u32(at + size), u32(end - at - size)});
    if (at > span.offset) freeSpans.insert(freeSpans.begin() + i, {span.chunk, span.offset, at - span.offset});
    dkImageInitialize(&image, &layout, imageChunks[span.chunk], at);
    imageBytes += size;
    if (mem) *mem = {span.chunk, at, u32(size)};
    return true;
}

void DkDevice::Impl::FreeSpan(const ImageMem& mem) {
    if (!mem.size) return;
    auto it = std::lower_bound(freeSpans.begin(), freeSpans.end(), mem, [](const ImageMem& a, const ImageMem& b) {
        return a.chunk != b.chunk ? a.chunk < b.chunk : a.offset < b.offset;
    });
    it = freeSpans.insert(it, mem);
    if (it + 1 != freeSpans.end() && (it + 1)->chunk == it->chunk && it->offset + it->size == (it + 1)->offset) {
        it->size += (it + 1)->size;                   // (the next span joined)
        freeSpans.erase(it + 1);
    }
    if (it != freeSpans.begin() && (it - 1)->chunk == it->chunk && (it - 1)->offset + (it - 1)->size == it->offset) {
        (it - 1)->size += it->size;                   // (joined to the previous span)
        freeSpans.erase(it);
    }
    imageBytes -= mem.size;
}

void DkDevice::Impl::Retire(const ImageMem& mem, u32 imageId) {
    if (mem.size || imageId != kImageWhite) retired.push_back({mem, imageId, frameNo});
}

void DkDevice::Impl::Reclaim() {
    // (Begin waited for this slot's fence: every frame up to frameNo - kFrames is done, the one retiring it included;
    // no later frame uses the image - its resource was gone)
    size_t kept = 0;
    for (const Retired& r : retired) {
        if (r.frame + kFrames > frameNo) {
            retired[kept++] = r;
            continue;
        }
        FreeSpan(r.mem);
        if (r.imageId != kImageWhite) freeImages.push_back(r.imageId);
    }
    retired.resize(kept);
}

void DkDevice::Impl::Forget(const Resource* r) {
    if (auto it = textures.find(r); it != textures.end()) {
        Retire(it->second.mem, it->second.made ? it->second.imageId : kImageWhite);
        textures.erase(it);
    }
    if (auto it = targets.find(r); it != targets.end()) {
        // (bound: forgotten - a new target's node may get the same address)
        if (boundColor == &it->second.image || boundDepth == &it->second.image) boundColor = boundDepth = nullptr;
        Retire(it->second.mem, it->second.depth ? kImageWhite : it->second.imageId);
        targets.erase(it);
    }
}

void DkDevice::OnResourceFreed(Resource* r) { impl_->Forget(r); }

void DkDevice::Impl::WriteImageDescriptor(u32 id, const DkImage& image) {
    DkImageView view;
    dkImageViewDefaults(&view, &image);
    dkImageDescriptorInitialize(&imageDescs[id], &view, false, false);
    descriptorsDirty = true;
}

u32 DkDevice::Impl::NewImageDescriptor(const DkImage& image) {
    if (freeImages.empty() && nextImage >= kMaxImages) {
        NotPorted("DkDevice: more image descriptors than kMaxImages (white)");
        return kImageWhite;
    }
    u32 id = 0;
    if (!freeImages.empty()) id = freeImages.back(), freeImages.pop_back();
    else id = nextImage++;
    WriteImageDescriptor(id, image);
    return id;
}

u32 DkDevice::Impl::NewSamplerDescriptor(const DkSampler& sampler) {
    if (nextSampler >= kMaxSamplers) return kSamplerDefault;
    const u32 id = nextSampler++;
    dkSamplerDescriptorInitialize(&samplerDescs[id], &sampler);
    descriptorsDirty = true;
    return id;
}

void DkDevice::Impl::AddCmdMemory(void* user, DkCmdBuf cmdbuf, size_t minReqSize) {
    Impl& d = *static_cast<Impl*>(user);
    Frame& f = d.frames[d.slot];
    const u32 size = u32(std::max<size_t>(kCmdChunk, (minReqSize + DK_MEMBLOCK_ALIGNMENT - 1) & ~size_t(DK_MEMBLOCK_ALIGNMENT - 1)));
    DkMemBlock m = nullptr;
    if (f.cmdChunksUsed < f.cmdChunks.size() && dkMemBlockGetSize(f.cmdChunks[f.cmdChunksUsed]) >= size) {
        m = f.cmdChunks[f.cmdChunksUsed];
    } else {
        DkMemBlockMaker mm;
        dkMemBlockMakerDefaults(&mm, d.device, size);
        mm.flags = DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuCached;
        m = dkMemBlockCreate(&mm);
        f.cmdChunks.insert(f.cmdChunks.begin() + f.cmdChunksUsed, m);
    }
    ++f.cmdChunksUsed;
    dkCmdBufAddMemory(cmdbuf, m, 0, dkMemBlockGetSize(m));
}

void DkDevice::Impl::RestartCommands() {
    dkCmdBufClear(cmd);
    frames[slot].cmdChunksUsed = 0;
    AddCmdMemory(this, cmd, kCmdChunk);
}

void DkDevice::Impl::Begin() {
    if (recording) return;
    Frame& f = frames[slot];
    if (f.submitted) {
        const u64 t = armGetSystemTick();
        dkFenceWait(&f.fence, -1);                    // (the GPU is done with this slot's memory)
        waitTicks += armGetSystemTick() - t;
        ReadFrameTime(slot);
    }
    Reclaim();
    cmd = f.cmd;
    f.submitted = false;
    f.ringUsed = 0;
    RestartCommands();
    recording = true;
    dkCmdBufBindImageDescriptorSet(cmd, imageDescAddr, kMaxImages);
    dkCmdBufBindSamplerDescriptorSet(cmd, samplerDescAddr, kMaxSamplers);
    descriptorsDirty = true;
    boundColor = boundDepth = nullptr;
    if (timeMem) dkCmdBufReportCounter(cmd, DkCounter_Timestamp, dkMemBlockGetGpuAddr(timeMem) + slot * 32);
    if (profileArmed) {
        profileArmed = false, profiling = true;
        if (!profMem) {
            DkMemBlockMaker mm;
            dkMemBlockMakerDefaults(&mm, device, kMaxProfiled * 32);
            mm.flags = DkMemBlockFlags_CpuUncached | DkMemBlockFlags_GpuCached;
            profMem = dkMemBlockCreate(&mm);
        }
        profOps.clear();
        Mark("start");
    }
}

void DkDevice::Impl::Mark(std::string what) {
    if (!profiling || profOps.size() >= kMaxProfiled) return;
    const DkGpuAddr at = dkMemBlockGetGpuAddr(profMem) + profOps.size() * 32;
    dkCmdBufBarrier(cmd, DkBarrier_Full, 0);
    dkCmdBufReportCounter(cmd, DkCounter_Timestamp, at);
    dkCmdBufReportCounter(cmd, DkCounter_FragmentShaderInvocations, at + 16);
    profOps.push_back(std::move(what));
}

void DkDevice::Impl::ReportProfile() {
    // (a report: the counter's value, then the timestamp; per operation the timestamp's report, then the count's)
    const u64* r = static_cast<const u64*>(dkMemBlockGetCpuAddr(profMem));
    struct Op {
        double us;
        u64 frags;
        u32 index;
    };
    std::vector<Op> ops;
    double total = 0;
    u64 frags = 0;
    for (u32 i = 1; i < profOps.size(); ++i) {
        const u64 t = r[i * 4 + 1] - r[(i - 1) * 4 + 1], f = r[i * 4 + 2] - r[(i - 1) * 4 + 2];
        ops.push_back({double(dkTimestampToNs(t)) / 1e3, f, i});
        total += ops.back().us, frags += f;
    }
    Log("gpu profile: %zu operations, %.2f ms serialized, %llu fragments", ops.size(), total / 1e3,
        (unsigned long long)frags);
    for (const Op& o : ops) Log("gpu op %u: %7.1f us %8llu frags  %s", o.index, o.us, (unsigned long long)o.frags,
                                profOps[o.index].c_str());
    // totals by kind: the description up to its first ';' (the shader, blending, target)
    std::map<std::string, Op> kinds;
    for (const Op& o : ops) {
        const std::string& s = profOps[o.index];
        Op& k = kinds[s.substr(0, s.find(';'))];
        k.us += o.us, k.frags += o.frags, ++k.index;
    }
    std::vector<std::pair<std::string, Op>> sorted(kinds.begin(), kinds.end());
    std::sort(sorted.begin(), sorted.end(), [](const auto& a, const auto& b) { return a.second.us > b.second.us; });
    for (const auto& [k, o] : sorted)
        Log("gpu kind %-40s %4u ops %8.1f us %9llu frags", k.c_str(), o.index, o.us, (unsigned long long)o.frags);
}

void DkDevice::Impl::ReadFrameTime(u32 slotIndex) {
    // (a report: the counter's value, then the timestamp; the frame's first report and the one before its present)
    const u64* r = static_cast<const u64*>(dkMemBlockGetCpuAddr(timeMem)) + slotIndex * 4;
    if (r[1] && r[3] > r[1]) gpuMs = double(dkTimestampToNs(r[3] - r[1])) / 1e6;
    lastStats = frames[slotIndex].stats;
    lastStats.gpuMs = gpuMs;
}

void DkDevice::Impl::Submit() {
    if (!recording) return;
    dkQueueSubmitCommands(queue, dkCmdBufFinishList(cmd));
    // (the list keeps its memory: the next commands continue in the same chunks)
    dkCmdBufBindImageDescriptorSet(cmd, imageDescAddr, kMaxImages);
    dkCmdBufBindSamplerDescriptorSet(cmd, samplerDescAddr, kMaxSamplers);
    boundColor = boundDepth = nullptr;
}

void DkDevice::Impl::FlushAndWait() {
    Submit();
    dkQueueWaitIdle(queue);
    Frame& f = frames[slot];
    f.ringUsed = 0;
    RestartCommands();
    dkCmdBufBindImageDescriptorSet(cmd, imageDescAddr, kMaxImages);
    dkCmdBufBindSamplerDescriptorSet(cmd, samplerDescAddr, kMaxSamplers);
    descriptorsDirty = true;
    boundColor = boundDepth = nullptr;
}

u8* DkDevice::Impl::Reserve(u32 bytes, u32 align, DkGpuAddr& gpu) {
    Begin();
    if (bytes > kRingSize) return nullptr;
    Frame* f = &frames[slot];
    u32 at = (f->ringUsed + align - 1) & ~(align - 1);
    if (at + bytes > kRingSize) {
        FlushAndWait();
        at = 0;
    }
    f->ringUsed = at + bytes;
    gpu = f->ringGpu + at;
    return f->ringCpu + at;
}

void DkDevice::Impl::Barrier(bool images) {
    dkCmdBufBarrier(cmd, DkBarrier_Fragments, images ? DkInvalidateFlags_Image : 0);
}

void DkDevice::Impl::BindTarget(const Target* color, const Target* depth) {
    const DkImage* c = color ? &color->image : nullptr;
    const DkImage* z = depth ? &depth->image : nullptr;
    if (c == boundColor && z == boundDepth) return;
    ++stats.targetBinds;
    // (another target: what was drawn before is finished and visible to sampling - a rendered texture used next)
    Barrier(true);
    DkImageView cv, zv;
    if (c) dkImageViewDefaults(&cv, c);
    if (z) dkImageViewDefaults(&zv, z);
    const DkImageView* colors[1] = {&cv};
    dkCmdBufBindRenderTargets(cmd, colors, c ? 1 : 0, z ? &zv : nullptr);
    boundColor = c, boundDepth = z;
}

bool DkDevice::Impl::MakeTarget(const Resource* key, bool depth, Target& t) {
    t.depth = depth;
    t.width = std::max(key->width, 1u), t.height = std::max(key->height, 1u);
    t.physicalWidth = Physical(t.width, scaleX), t.physicalHeight = Physical(t.height, scaleY);
    DkImageLayout layout;
    if (depth) {
        MakeLayout(layout, DkImageFormat_Z24S8, DkImageFlags_UsageRender | DkImageFlags_HwCompression,
                   t.physicalWidth, t.physicalHeight, 1);
        return AllocImage(t.image, layout, &t.mem);
    }
    // (compressed: less bandwidth for the GPU, the levels' limit after the CPU; nothing copies a target out with the
    // copy engine - the screenshots copy the swap chain image)
    MakeLayout(layout, DkImageFormat_RGBA8_Unorm, DkImageFlags_UsageRender | DkImageFlags_HwCompression,
               t.physicalWidth, t.physicalHeight, 1);
    if (!AllocImage(t.image, layout, &t.mem)) return false;
    t.imageId = NewImageDescriptor(t.image);
    // (cleared to black: the memory may be a freed texture's, and the game never draws into the 16:9 canvas's side
    // bands on some screens - the language menu showed old texels there. Every caller binds its own target and sets
    // its viewport after this; `t` is the caller's stack object, so nothing stays bound to it)
    Begin();
    boundColor = boundDepth = nullptr;
    BindTarget(&t, nullptr);
    SetViewport(0, 0, f32(t.physicalWidth), f32(t.physicalHeight), 0, 1, t.physicalWidth, t.physicalHeight);
    dkCmdBufClearColorFloat(cmd, 0, DkColorMask_RGBA, 0, 0, 0, 0);
    boundColor = boundDepth = nullptr;
    return true;
}

DkDevice::Impl::Target* DkDevice::Impl::ColorTarget(Resource* r) {
    if (!r) return nullptr;
    Resource* key = r->parent ? r->parent : r;        // a texture's surface: the texture
    auto it = targets.find(key);
    if (it != targets.end()) return &it->second;
    Target t;
    if (!MakeTarget(key, false, t)) return nullptr;
    return &(targets[key] = t);
}

DkDevice::Impl::Target* DkDevice::Impl::DepthTarget(Resource* r) {
    if (!r) return nullptr;
    auto it = targets.find(r);
    if (it != targets.end()) return &it->second;
    Target t;
    if (!MakeTarget(r, true, t)) return nullptr;
    return &(targets[r] = t);
}

void DkDevice::Impl::ApplyScale(double sx, double sy) {
    if ((sx == scaleX && sy == scaleY) || !device) return;
    scaleX = sx, scaleY = sy;
    Begin();
    for (auto& [key, old] : targets) {               // (in place: the map's nodes, and so the pointers, stay)
        Target t;
        const u32 keepId = old.imageId;
        if (!MakeTarget(key, old.depth, t)) continue;
        if (!old.depth) {                             // a rendered texture's content, at the new size; the old slot
            boundColor = boundDepth = nullptr;        // keeps its id so the texture bindings follow (and `t` is a
            BindTarget(&t, nullptr);                  // stack object: never take its address as already bound)
            QuadCB q{};
            q.rect[0] = -1, q.rect[1] = 1, q.rect[2] = 1, q.rect[3] = -1;
            SetViewport(0, 0, f32(t.physicalWidth), f32(t.physicalHeight), 0, 1, t.physicalWidth, t.physicalHeight);
            DrawQuad(q, blitFs, old.imageId, kSamplerLinearClamp);
            FlushAndWait();                           // (the old image's descriptor is rewritten next)
            WriteImageDescriptor(keepId, t.image);
            freeImages.push_back(t.imageId);          // (the new descriptor MakeTarget took is not needed: never used)
            t.imageId = keepId;
        }
        Retire(old.mem, kImageWhite);                 // (the old image; a colour target's slot stays its own)
        old = t;
    }
    boundColor = boundDepth = nullptr;
}

void DkDevice::Impl::SetViewport(f32 x, f32 y, f32 w, f32 h, f32 minZ, f32 maxZ, u32 targetWidth, u32 targetHeight) {
    const DkViewport v{x, y, w, h, minZ, maxZ};
    dkCmdBufSetViewports(cmd, 0, &v, 1);
    const DkScissor s{0, 0, targetWidth, targetHeight};
    dkCmdBufSetScissors(cmd, 0, &s, 1);
}

void DkDevice::Impl::DrawQuad(const QuadCB& q, const DkShader& fragment, u32 imageId, u32 samplerId) {
    // None of the pipeline's state is kept for it (every Draw / Clear sets all of its own).
    if (descriptorsDirty) dkCmdBufBarrier(cmd, DkBarrier_None, DkInvalidateFlags_Descriptors), descriptorsDirty = false;
    const DkShader* shaders[2] = {&quadVs, &fragment};
    dkCmdBufBindShaders(cmd, DkStageFlag_GraphicsMask, shaders, 2);
    dkCmdBufBindUniformBuffer(cmd, DkStage_Vertex, 1, quadUbo, quadUboSize);
    dkCmdBufBindUniformBuffer(cmd, DkStage_Fragment, 1, quadUbo, quadUboSize);
    dkCmdBufPushConstants(cmd, quadUbo, quadUboSize, 0, sizeof q, &q);
    dkCmdBufBindTexture(cmd, DkStage_Fragment, 0, dkMakeTextureHandle(imageId, samplerId));
    DkRasterizerState rs;
    dkRasterizerStateDefaults(&rs);
    rs.cullMode = DkFace_None;
    dkCmdBufBindRasterizerState(cmd, &rs);
    DkColorState cs;
    dkColorStateDefaults(&cs);
    dkCmdBufBindColorState(cmd, &cs);
    DkColorWriteState cw;
    dkColorWriteStateDefaults(&cw);
    dkCmdBufBindColorWriteState(cmd, &cw);
    DkDepthStencilState ds;
    dkDepthStencilStateDefaults(&ds);
    ds.depthTestEnable = false, ds.depthWriteEnable = false;
    dkCmdBufBindDepthStencilState(cmd, &ds);
    dkCmdBufBindVtxAttribState(cmd, nullptr, 0);
    dkCmdBufBindVtxBufferState(cmd, nullptr, 0);
    dkCmdBufDraw(cmd, DkPrimitive_TriangleStrip, 4, 1, 0, 0);
}

void DkDevice::Impl::WriteScreenshot(const Target& bb) {
    const u32 w = bb.physicalWidth, h = bb.physicalHeight, bytes = w * h * 4;
    DkGpuAddr gpu;
    const u8* p = Reserve(bytes, 256, gpu);
    if (!p) return;
    DkImageView view;
    dkImageViewDefaults(&view, &bb.image);
    const DkImageRect rect{0, 0, 0, w, h, 1};
    const DkCopyBuf dst{gpu, 0, 0};
    Barrier(true);
    dkCmdBufCopyImageToBuffer(cmd, &view, &rect, &dst, 0);
    dkCmdBufBarrier(cmd, DkBarrier_Full, DkInvalidateFlags_L2Cache);   // (the copy in RAM, not in the GPU's L2)
    Submit();
    dkQueueWaitIdle(queue);
    u32 lit = 0;                                      // (pixels that are not black: a quick check in the log)
    for (u32 i = 0; i < w * h; i += 7) lit += (p[i * 4] | p[i * 4 + 1] | p[i * 4 + 2]) != 0;
    std::FILE* f = std::fopen(screenshot.c_str(), "wb");
    if (f) {
        const u8 header[18] = {0, 0, 2, 0, 0, 0, 0, 0, 0, 0, 0, 0, u8(w), u8(w >> 8), u8(h), u8(h >> 8), 32, 0x28};
        std::fwrite(header, 1, sizeof header, f);   // (0x28: top-left origin, 8 alpha bits)
        std::vector<u8> row(size_t(w) * 4);
        for (u32 y = 0; y < h; ++y) {
            const u8* s = p + size_t(y) * w * 4;
            for (u32 x = 0; x < w; ++x) row[x * 4] = s[x * 4 + 2], row[x * 4 + 1] = s[x * 4 + 1],
                                        row[x * 4 + 2] = s[x * 4], row[x * 4 + 3] = 0xFF;
            std::fwrite(row.data(), 1, row.size(), f);
        }
        std::fclose(f);
        Log("screenshot: %s (%ux%u, %u of %u samples not black)", screenshot.c_str(), w, h, lit, (w * h + 6) / 7);
    }
    screenshot.clear();
}

bool DkDevice::Impl::UploadLevels(Tex& tex, const DecodedTexture& dt) {
    DkImageFormat fmt = DkImageFormat_RGBA8_Unorm;
    u32 block = 0;
    switch (dt.kind) {
    case DecodedTexture::Kind::BC1: fmt = DkImageFormat_RGBA_BC1, block = 8; break;
    case DecodedTexture::Kind::BC2: fmt = DkImageFormat_RGBA_BC2, block = 16; break;
    case DecodedTexture::Kind::BC3: fmt = DkImageFormat_RGBA_BC3, block = 16; break;
    default: break;
    }
    if (block && (dt.width % 4 || dt.height % 4)) return false;
    u32 levels = 0;
    for (u32 i = 0, w = dt.width, h = dt.height; i < dt.levels.size(); ++i, ++levels) {
        if (block && (w < 4 || h < 4) && i > 0) break;   // (BC levels below 4 texels: the chain is cut)
        w = std::max(1u, w / 2), h = std::max(1u, h / 2);
    }
    DkImageLayout layout;
    MakeLayout(layout, fmt, 0, dt.width, dt.height, std::max(levels, 1u));
    Retire(tex.mem, kImageWhite);                     // (an image it had: replaced)
    tex.mem = {};
    if (!AllocImage(tex.image, layout, &tex.mem)) return false;
    tex.width = dt.width, tex.height = dt.height;
    for (u32 i = 0, w = dt.width, h = dt.height; i < std::max(levels, 1u); ++i) {
        const std::vector<u8>& src = dt.levels[i];
        DkGpuAddr gpu;
        u8* p = Reserve(u32(src.size()), 256, gpu);
        if (!p) return false;
        std::memcpy(p, src.data(), src.size());
        stats.uploadBytes += u32(src.size());
        DkImageView view;
        dkImageViewDefaults(&view, &tex.image);
        view.mipLevelOffset = u8(i);
        view.mipLevelCount = 1;
        const DkImageRect rect{0, 0, 0, w, h, 1};
        const DkCopyBuf cb{gpu, 0, 0};
        dkCmdBufCopyBufferToImage(cmd, &cb, &view, &rect, 0);
        w = std::max(1u, w / 2), h = std::max(1u, h / 2);
    }
    dkCmdBufBarrier(cmd, DkBarrier_Full, DkInvalidateFlags_Image);   // (the copies done before any sampling)
    Check("texture upload", dt.width, dt.height, u32(dt.kind) * 100 + std::max(levels, 1u));
    if (!tex.made) tex.imageId = NewImageDescriptor(tex.image);
    else WriteImageDescriptor(tex.imageId, tex.image);
    tex.made = true;
    return true;
}

u32 DkDevice::Impl::Texture(Resource* r) {
    if (!r || r->freed) return kImageWhite;           // (a released texture still bound: nothing to draw from)
    if (r->rendered) {                                // a render target's texture: its target
        Target* t = ColorTarget(r);
        return t ? t->imageId : kImageWhite;
    }
    if (r->format == 0x24) return Yuy2Texture(*r);    // (its texels change every movie frame)
    auto it = textures.find(r);
    if (it != textures.end()) return it->second.imageId;
    Tex& tex = textures[r];
    const auto* src = static_cast<const ni::NiObject*>(r->source);
    const auto* st = dynamic_cast<const ni::NiSourceTexture*>(src);
    DecodedTexture dt;
    // the Xbox texels the texture manager wrote; a texture made at its first use has none: the source's NiPixelData
    const bool xbox = r->levels && !std::all_of(r->data.begin(), r->data.end(), [](u8 v) { return v == 0; }) &&
                      DecodeXboxTexels(*r, dt);
    if (!xbox && (!st || !st->pixelDataObj || !render::DecodePixelData(*st->pixelDataObj, dt))) {
        NotPorted("DkDevice: a texture without decodable pixel data (white)");
        return tex.imageId = kImageWhite;
    }
    if (!UploadLevels(tex, dt)) {
        NotPorted("DkDevice: a texture the device cannot create (white)");
        tex.imageId = kImageWhite;
    }
    return tex.imageId;
}

// D3DFMT_YUY2 (the movie player's texture): as D3D11Device::Yuy2Texture, expanded to RGBA8 (r = Y, g = U, b = V)
// and re-uploaded when LockRect was called since the last upload; the conversion is the shader's YuvToRgb.
u32 DkDevice::Impl::Yuy2Texture(Resource& r) {
    Tex& tex = textures[&r];
    const u32 w = r.width & ~1u, h = r.height;
    if (!w || !h || r.data.size() < size_t(w) * h * 2) return kImageWhite;
    if (!tex.made || tex.width != w || tex.height != h) {
        DkImageLayout layout;
        MakeLayout(layout, DkImageFormat_RGBA8_Unorm, 0, w, h, 1);
        Retire(tex.mem, kImageWhite);                 // (the last movie's size: replaced)
        tex.mem = {};
        if (!AllocImage(tex.image, layout, &tex.mem)) return kImageWhite;
        tex.width = w, tex.height = h;
        if (!tex.made) tex.imageId = NewImageDescriptor(tex.image);
        else WriteImageDescriptor(tex.imageId, tex.image);
        tex.made = true;
        tex.revision = r.revision - 1;
    }
    if (tex.revision != r.revision) {
        tex.revision = r.revision;
        DkGpuAddr gpu;
        u8* rgba = Reserve(w * h * 4, 256, gpu);
        if (!rgba) return tex.imageId;
        for (u32 y = 0; y < h; ++y) {
            const u8* s = r.data.data() + size_t(y) * w * 2;
            u8* d = rgba + size_t(y) * w * 4;
            for (u32 x = 0; x < w; x += 2, s += 4, d += 8) {
                d[0] = s[0], d[1] = s[1], d[2] = s[3], d[3] = 0xFF;
                d[4] = s[2], d[5] = s[1], d[6] = s[3], d[7] = 0xFF;
            }
        }
        DkImageView view;
        dkImageViewDefaults(&view, &tex.image);
        const DkImageRect rect{0, 0, 0, w, h, 1};
        const DkCopyBuf cb{gpu, 0, 0};
        dkCmdBufCopyBufferToImage(cmd, &cb, &view, &rect, 0);
        dkCmdBufBarrier(cmd, DkBarrier_Full, DkInvalidateFlags_Image);
        stats.uploadBytes += w * h * 4;
        Check("yuy2 upload", w, h);
    }
    return tex.imageId;
}

u32 DkDevice::Impl::Sampler(const u32* ts) {
    std::vector<u32> key = {ts[TSS_ADDRESSU], ts[TSS_ADDRESSV], ts[TSS_ADDRESSW], ts[TSS_MAGFILTER], ts[TSS_MINFILTER],
                            ts[TSS_MIPFILTER], ts[TSS_MIPMAPLODBIAS], ts[TSS_MAXMIPLEVEL], ts[TSS_BORDERCOLOR]};
    auto it = samplers.find(key);
    if (it != samplers.end()) return it->second;
    DkSampler s;
    dkSamplerDefaults(&s);
    s.magFilter = ts[TSS_MAGFILTER] >= 2 ? DkFilter_Linear : DkFilter_Nearest;
    s.minFilter = ts[TSS_MINFILTER] >= 2 ? DkFilter_Linear : DkFilter_Nearest;
    s.mipFilter = ts[TSS_MIPFILTER] == 0 ? DkMipFilter_None : ts[TSS_MIPFILTER] >= 2 ? DkMipFilter_Linear
                                                                                      : DkMipFilter_Nearest;
    s.wrapMode[0] = Address(ts[TSS_ADDRESSU]), s.wrapMode[1] = Address(ts[TSS_ADDRESSV]);
    s.wrapMode[2] = Address(ts[TSS_ADDRESSW]);
    s.lodBias = AsFloat(ts[TSS_MIPMAPLODBIAS]);
    s.lodClampMin = f32(ts[TSS_MAXMIPLEVEL]);
    s.lodClampMax = ts[TSS_MIPFILTER] == 0 ? s.lodClampMin : 1000.0f;   // MIPFILTER NONE: the top level
    f32 border[4];
    Color(ts[TSS_BORDERCOLOR], border);
    for (int c = 0; c < 4; ++c) s.borderColor[c].value_f = border[c];
    s.maxAnisotropy = 1.0f;
    const u32 id = NewSamplerDescriptor(s);
    samplers[key] = id;
    return id;
}

void DkDevice::RequestScreenshot(const std::string& path) { impl_->screenshot = path; }

void DkDevice::SetDiagnostics(bool on) {
    diagnostics_ = on;
    impl_->sync = on;
}

void DkDevice::RequestGpuProfile() { impl_->profileArmed = true; }
void DkDevice::SetExperiment(int mode) { impl_->experiment = mode; }

void DkDevice::WaitIdle() {
    if (impl_->queue) dkQueueWaitIdle(impl_->queue);
}

void DkDevice::Clear(u32 count, const D3DRECT* rects, u32 flags, u32 color, f32 z, u32 stencil) {
    XD3DDevice::Clear(count, rects, flags, color, z, stencil);
    Impl& d = *impl_;
    if (!d.device) return;
    Impl::Target* ct = d.ColorTarget(renderTarget);
    Impl::Target* dt = d.DepthTarget(depthStencil);
    if (!ct) return;
    d.Begin();
    f32 c[4];
    Color(color, c);
    // the rect: the given one, else the viewport (L: the XDK clears the viewport without rects)
    D3DRECT r{s32(viewport.X), s32(viewport.Y), s32(viewport.X + viewport.Width), s32(viewport.Y + viewport.Height)};
    if (rects && count) r = rects[0];
    if (count > 1) NotPorted("DkDevice::Clear: more than one rectangle");
    const bool whole = r.x1 <= 0 && r.y1 <= 0 && u32(r.x2) >= ct->width && u32(r.y2) >= ct->height;
    const bool colour = (flags & 0xF0) != 0, depth = (flags & 3) && dt;
    d.BindTarget(ct, dt);
    d.SetViewport(0, 0, f32(ct->physicalWidth), f32(ct->physicalHeight), 0, 1, ct->physicalWidth, ct->physicalHeight);
    if (whole) {
        if (colour) dkCmdBufClearColorFloat(d.cmd, 0, DkColorMask_RGBA, c[0], c[1], c[2], c[3]);
        if (depth) dkCmdBufClearDepthStencil(d.cmd, (flags & 1) != 0, z, (flags & 2) ? 0xFF : 0, u8(stencil));
        d.Check("whole clear", flags, ct->physicalWidth, ct->physicalHeight);
        if (d.profiling) d.Mark(Format("clear; %ux%u flags 0x%x", ct->physicalWidth, ct->physicalHeight, flags));
        return;
    }
    if (!colour && !depth) return;
    // a rectangle: a quad at z (the depth test always passing, stencil replaced) writing what the flags select
    QuadCB q{};
    q.rect[0] = f32(r.x1) / ct->width * 2 - 1, q.rect[1] = 1 - f32(r.y1) / ct->height * 2;
    q.rect[2] = f32(r.x2) / ct->width * 2 - 1, q.rect[3] = 1 - f32(r.y2) / ct->height * 2;
    std::memcpy(q.color, c, sizeof c);
    q.z[0] = z;
    if (d.descriptorsDirty) dkCmdBufBarrier(d.cmd, DkBarrier_None, DkInvalidateFlags_Descriptors), d.descriptorsDirty = false;
    const DkShader* shaders[2] = {&d.quadVs, &d.clearFs};
    dkCmdBufBindShaders(d.cmd, DkStageFlag_GraphicsMask, shaders, 2);
    dkCmdBufBindUniformBuffer(d.cmd, DkStage_Vertex, 1, d.quadUbo, d.quadUboSize);
    dkCmdBufBindUniformBuffer(d.cmd, DkStage_Fragment, 1, d.quadUbo, d.quadUboSize);
    dkCmdBufPushConstants(d.cmd, d.quadUbo, d.quadUboSize, 0, sizeof q, &q);
    DkRasterizerState rs;
    dkRasterizerStateDefaults(&rs);
    rs.cullMode = DkFace_None;
    dkCmdBufBindRasterizerState(d.cmd, &rs);
    DkColorState cs;
    dkColorStateDefaults(&cs);
    dkCmdBufBindColorState(d.cmd, &cs);
    DkColorWriteState cw;
    dkColorWriteStateDefaults(&cw);
    dkColorWriteStateSetMask(&cw, 0, colour ? DkColorMask_RGBA : 0);
    dkCmdBufBindColorWriteState(d.cmd, &cw);
    DkDepthStencilState ds;
    dkDepthStencilStateDefaults(&ds);
    ds.depthTestEnable = depth && (flags & 1), ds.depthWriteEnable = depth && (flags & 1);
    ds.depthCompareOp = DkCompareOp_Always;
    ds.stencilTestEnable = depth && (flags & 2);
    ds.stencilFrontFailOp = ds.stencilFrontPassOp = ds.stencilFrontDepthFailOp = DkStencilOp_Replace;
    ds.stencilBackFailOp = ds.stencilBackPassOp = ds.stencilBackDepthFailOp = DkStencilOp_Replace;
    ds.stencilFrontCompareOp = ds.stencilBackCompareOp = DkCompareOp_Always;
    dkCmdBufBindDepthStencilState(d.cmd, &ds);
    dkCmdBufSetStencil(d.cmd, DkFace_FrontAndBack, 0xFF, u8(stencil), 0xFF);
    dkCmdBufBindVtxAttribState(d.cmd, nullptr, 0);
    dkCmdBufBindVtxBufferState(d.cmd, nullptr, 0);
    dkCmdBufDraw(d.cmd, DkPrimitive_TriangleStrip, 4, 1, 0, 0);
    d.Check("rect clear", flags);
    if (d.profiling) d.Mark(Format("rect clear; %dx%d flags 0x%x", r.x2 - r.x1, r.y2 - r.y1, flags));
}

void DkDevice::Swap(u32 flags) {
    Impl& d = *impl_;
    if (false && diagnostics_ && d.device && renderTarget) {   // (the red test rect; the clear path is verified)
        Resource* target = renderTarget;
        renderTarget = backBuffer();
        const D3DRECT r{0, 0, s32(backBuffer()->width / 2), s32(backBuffer()->height / 2)};
        Clear(1, &r, 0xF0, 0xFFFF0000u, 1.0f, 0);
        renderTarget = target;
    }
    XD3DDevice::Swap(flags);
    ++swaps_;
    Present();
}

void DkDevice::Present() {
    Impl& d = *impl_;
    if (!d.device) return;
    Impl::Target* bb = d.ColorTarget(backBuffer());
    if (!bb) return;
    d.Begin();
    d.Check("before present", swaps_);
    // The presentation: the swap chain image cleared to black, the back buffer drawn into the largest rectangle of
    // its own shape that fits, centred, with the chosen filter.
    const u64 t = armGetSystemTick();
    const int image = dkQueueAcquireImage(d.queue, d.swapchain);
    d.waitTicks += armGetSystemTick() - t;
    Impl::Target window;                              // (a stack object: forget the last binding first)
    window.image = d.swapImages[image];
    d.boundColor = d.boundDepth = nullptr;
    window.width = window.physicalWidth = d.windowWidth, window.height = window.physicalHeight = d.windowHeight;
    d.BindTarget(&window, nullptr);
    d.SetViewport(0, 0, f32(d.windowWidth), f32(d.windowHeight), 0, 1, d.windowWidth, d.windowHeight);
    dkCmdBufClearColorFloat(d.cmd, 0, DkColorMask_RGBA, 0, 0, 0, 1);
    const double fit = std::min(double(d.windowWidth) / bb->physicalWidth, double(d.windowHeight) / bb->physicalHeight);
    // (within a pixel of the window on an axis: the window's size, as SetRenderScale's snap - docked 16:9, 1708 x 960
    // fits to 1920 x 1079, which would leave a black row)
    u32 w = std::max(u32(std::lround(bb->physicalWidth * fit)), 1u);
    u32 h = std::max(u32(std::lround(bb->physicalHeight * fit)), 1u);
    if (d.windowWidth - w <= 1) w = d.windowWidth;
    if (d.windowHeight - h <= 1) h = d.windowHeight;
    d.SetViewport(f32((d.windowWidth - w) / 2), f32((d.windowHeight - h) / 2), f32(w), f32(h), 0, 1, d.windowWidth,
                  d.windowHeight);
    QuadCB q{};
    q.rect[0] = -1, q.rect[1] = 1, q.rect[2] = 1, q.rect[3] = -1;
    d.DrawQuad(q, d.blitFs, bb->imageId, d.filter == Filter::Nearest ? kSamplerNearestClamp : kSamplerLinearClamp);
    if (d.profiling) d.Mark(Format("present blit; %ux%u from %ux%u", w, h, bb->physicalWidth, bb->physicalHeight));
    d.DrawOverlay();
    if (d.profiling) d.Mark("overlay");
    if (!d.screenshot.empty()) d.WriteScreenshot(window);   // (what the screen shows: the overlay too)
    Impl::Frame& f = d.frames[d.slot];
    dkCmdBufReportCounter(d.cmd, DkCounter_Timestamp, dkMemBlockGetGpuAddr(d.timeMem) + d.slot * 32 + 16);
    dkCmdBufSignalFence(d.cmd, &f.fence, true);
    f.stats = d.stats, d.stats = {};
    dkQueueSubmitCommands(d.queue, dkCmdBufFinishList(d.cmd));
    dkQueuePresentImage(d.queue, d.swapchain, image);
    if (d.profiling) dkQueueWaitIdle(d.queue), d.ReportProfile(), d.profiling = false;
    f.submitted = true;
    d.recording = false;
    d.boundColor = d.boundDepth = nullptr;
    d.slot = (d.slot + 1) % kFrames;
    ++d.frameNo;
}

void DkDevice::Impl::DrawOverlay() {
    if (overlay.empty()) return;
    const u32 bytes = u32(overlay.size() * sizeof(OverlayVertex));
    DkGpuAddr gpu;
    u8* p = Reserve(bytes, 16, gpu);
    if (!p) {
        overlay.clear();
        return;
    }
    std::memcpy(p, overlay.data(), bytes);
    SetViewport(0, 0, f32(windowWidth), f32(windowHeight), 0, 1, windowWidth, windowHeight);
    if (descriptorsDirty) dkCmdBufBarrier(cmd, DkBarrier_None, DkInvalidateFlags_Descriptors), descriptorsDirty = false;
    const DkShader* shaders[2] = {&overlayVs, &overlayFs};
    dkCmdBufBindShaders(cmd, DkStageFlag_GraphicsMask, shaders, 2);
    const f32 size[4] = {f32(kOverlayWidth), f32(kOverlayHeight), 0, 0};   // (the overlay's space, stretched)
    dkCmdBufBindUniformBuffer(cmd, DkStage_Vertex, 2, overlayUbo, overlayUboSize);
    dkCmdBufPushConstants(cmd, overlayUbo, overlayUboSize, 0, sizeof size, size);
    dkCmdBufBindTexture(cmd, DkStage_Fragment, 0, dkMakeTextureHandle(atlasImage, kSamplerNearestClamp));
    DkRasterizerState rs;
    dkRasterizerStateDefaults(&rs);
    rs.cullMode = DkFace_None;
    dkCmdBufBindRasterizerState(cmd, &rs);
    DkColorState cs;
    dkColorStateDefaults(&cs);
    dkColorStateSetBlendEnable(&cs, 0, true);
    dkCmdBufBindColorState(cmd, &cs);
    DkBlendState bs;
    dkBlendStateDefaults(&bs);
    dkBlendStateSetFactors(&bs, DkBlendFactor_SrcAlpha, DkBlendFactor_InvSrcAlpha, DkBlendFactor_One,
                           DkBlendFactor_InvSrcAlpha);
    dkBlendStateSetOps(&bs, DkBlendOp_Add, DkBlendOp_Add);
    dkCmdBufBindBlendState(cmd, 0, &bs);
    DkColorWriteState cw;
    dkColorWriteStateDefaults(&cw);
    dkCmdBufBindColorWriteState(cmd, &cw);
    DkDepthStencilState ds;
    dkDepthStencilStateDefaults(&ds);
    ds.depthTestEnable = false, ds.depthWriteEnable = false;
    dkCmdBufBindDepthStencilState(cmd, &ds);
    static const DkVtxAttribState attribs[3] = {
        {0, 0, offsetof(OverlayVertex, x), DkVtxAttribSize_2x32, DkVtxAttribType_Float, 0},
        {0, 0, offsetof(OverlayVertex, u), DkVtxAttribSize_2x32, DkVtxAttribType_Float, 0},
        {0, 0, offsetof(OverlayVertex, rgba), DkVtxAttribSize_4x8, DkVtxAttribType_Unorm, 0},
    };
    static const DkVtxBufferState buffer = {sizeof(OverlayVertex), 0};
    dkCmdBufBindVtxAttribState(cmd, attribs, 3);
    dkCmdBufBindVtxBufferState(cmd, &buffer, 1);
    dkCmdBufBindVtxBuffer(cmd, 0, gpu, bytes);
    dkCmdBufDraw(cmd, DkPrimitive_Triangles, u32(overlay.size()), 1, 0, 0);
    overlay.clear();
}

namespace {

// 0xRRGGBBAA as the vertex's bytes R, G, B, A (little-endian u32)
u32 VertexColor(u32 rgba) { return __builtin_bswap32(rgba); }

void Quad(std::vector<OverlayVertex>& out, f32 x, f32 y, f32 w, f32 h, f32 u0, f32 v0, f32 u1, f32 v1, u32 c) {
    const OverlayVertex a{x, y, u0, v0, c}, b{x + w, y, u1, v0, c}, e{x + w, y + h, u1, v1, c}, d{x, y + h, u0, v1, c};
    out.insert(out.end(), {a, b, e, a, e, d});
}

}  // namespace

void DkDevice::OverlayRect(f32 x, f32 y, f32 w, f32 h, u32 rgba) {
    // (glyph 0 of the atlas is solid: its centre texel)
    Quad(impl_->overlay, x, y, w, h, 4 / 128.0f, 4 / 128.0f, 4 / 128.0f, 4 / 128.0f, VertexColor(rgba));
}

void DkDevice::OverlayText(f32 x, f32 y, f32 scale, u32 rgba, std::string_view text) {
    const u32 c = VertexColor(rgba);
    const f32 g = 8 * scale;
    for (unsigned char ch : text) {
        if (ch != ' ' && ch != 0) {
            const f32 u = f32(ch % 16) * 8 / 128.0f, v = f32(ch / 16) * 8 / 128.0f;
            Quad(impl_->overlay, x, y, g, g, u, v, u + 8 / 128.0f, v + 8 / 128.0f, c);
        }
        x += g;
    }
}

void DkDevice::OverlayClear() { impl_->overlay.clear(); }

u32 DkDevice::WindowWidth() const { return kOverlayWidth; }
u32 DkDevice::WindowHeight() const { return kOverlayHeight; }

bool DkDevice::SetWindowSize(u32 width, u32 height) {
    Impl& d = *impl_;
    if (!d.device || (width == d.windowWidth && height == d.windowHeight)) return true;
    if (d.recording) d.Submit();                      // (nothing of this frame refers to the swap chain yet)
    if (!d.MakeSwapchain(width, height)) return false;
    for (auto& f : d.frames) f.submitted = false;     // (MakeSwapchain waited for the GPU)
    SetRenderScale(d.autoScale ? 0.0 : d.fixedScale);
    Log("deko3d: swap chain %ux%u, render scale %.3f", width, height, d.scaleX);
    return true;
}
double DkDevice::GpuMilliseconds() const { return impl_->gpuMs; }
u64 DkDevice::WaitTicks() const { return impl_->waitTicks; }

DkDevice::FrameStats DkDevice::LastFrameStats() const { return impl_->lastStats; }
u64 DkDevice::ImageBytes() const { return impl_->imageBytes; }

void DkDevice::SetFilter(Filter filter) { impl_->filter = filter; }

void DkDevice::SetRenderScale(double factor) {
    Impl& d = *impl_;
    d.autoScale = factor <= 0;
    d.fixedScale = d.autoScale ? 1.0 : factor;
    if (!d.device) return;
    if (!d.autoScale) {
        d.ApplyScale(d.fixedScale, d.fixedScale);
        return;
    }
    // the swap chain's rectangle of the canvas's shape, in canvas units (the snap: as D3D11Device)
    const Resource* bb = backBuffer();
    const u32 w = std::max(bb->width, 1u), h = std::max(bb->height, 1u);
    // (at most kMaxAutoScale: docked, 2.25 would cost the GPU 2.25 times the pixels at twice the clock)
    const double s = std::min({double(d.windowWidth) / w, double(d.windowHeight) / h, kMaxAutoScale});
    const bool snapX = std::labs(std::lround(w * s) - long(d.windowWidth)) <= 1;
    const bool snapY = std::labs(std::lround(h * s) - long(d.windowHeight)) <= 1;
    d.ApplyScale(snapX ? double(d.windowWidth) / w : s, snapY ? double(d.windowHeight) / h : s);
}

double DkDevice::RenderScale() const { return impl_->scaleX; }

void DkDevice::DrawVertices(u32 primitive, u32 start, u32 count) {
    XD3DDevice::DrawVertices(primitive, start, count);
    Draw(primitive, nullptr, count, start);
}

void DkDevice::DrawIndexedVertices(u32 primitive, u32 count, const u16* data) {
    XD3DDevice::DrawIndexedVertices(primitive, count, data);
    Draw(primitive, data, count, 0);
}

void DkDevice::Draw(u32 primitive, const u16* list, u32 count, u32 start) {
    Impl& d = *impl_;
    if (!d.device || !count || !streamSource || !streamStride) return;
    if (pixelShader) NotPorted("DkDevice: a combiner pixel shader program (the texture stages are used)");
    const u32 fvf = vertexShader;
    if (fvf & 0xFFFF0000u & ~0x00FF0000u) NotPorted("DkDevice: an FVF beyond the texture-coordinate sizes");
    // the referenced vertex range
    u32 lo = start, hi = start + count - 1;
    if (list) {
        lo = 0xFFFFFFFFu, hi = 0;
        for (u32 i = 0; i < count; ++i) lo = std::min<u32>(lo, list[i]), hi = std::max<u32>(hi, list[i]);
        lo += baseVertex, hi += baseVertex;
    }
    const u32 n = hi - lo + 1;
    const std::vector<u8>& src = streamSource->data;
    if (size_t(hi + 1) * streamStride > src.size()) return;
    // the FVF layout (D3D8: XYZ 0x002 / XYZRHW 0x004, NORMAL 0x010, DIFFUSE 0x040, SPECULAR 0x080, TEXCOUNT << 8,
    // the coordinate sizes at bit 16 + 2i: 0 two, 1 three, 2 four, 3 one float)
    const u32 posKind = fvf & 0x00E;
    const bool rhw = posKind == 0x004, hasN = (fvf & 0x010) != 0, hasD = (fvf & 0x040) != 0, hasS = (fvf & 0x080) != 0;
    const u32 texCount = (fvf >> 8) & 0xF;
    u32 dims[8] = {};
    for (u32 i = 0; i < texCount && i < 8; ++i) {
        const u32 sz = (fvf >> (16 + 2 * i)) & 3;
        dims[i] = sz == 0 ? 2 : sz == 1 ? 3 : sz == 2 ? 4 : 1;
    }
    // The vertices go to the GPU as the game wrote them (the referenced range, one copy): the attributes read the
    // FVF layout (D3DCOLOR as BGRA bytes). An element the FVF lacks is a fixed attribute; the shader reads one only
    // behind its misc2 flags, or as a texture set past the FVF's count (zero, as before).
    const u32 pc = rhw ? 4 : 3;
    DkVtxAttribState attribs[8] = {};
    u32 offset = pc * 4;
    attribs[0] = {0, 0, 0, rhw ? DkVtxAttribSize_4x32 : DkVtxAttribSize_3x32, DkVtxAttribType_Float, 0};
    if (fvf & 0x020) offset += 4;                     // (PSIZE)
    auto fixed = [](DkVtxAttribState& a) { a = {0, 1, 0, DkVtxAttribSize_4x32, DkVtxAttribType_Float, 0}; };
    if (hasN) attribs[1] = {0, 0, offset, DkVtxAttribSize_3x32, DkVtxAttribType_Float, 0}, offset += 12;
    else fixed(attribs[1]);
    if (hasD) attribs[2] = {0, 0, offset, DkVtxAttribSize_4x8, DkVtxAttribType_Unorm, 1}, offset += 4;
    else fixed(attribs[2]);
    if (hasS) attribs[3] = {0, 0, offset, DkVtxAttribSize_4x8, DkVtxAttribType_Unorm, 1}, offset += 4;
    else fixed(attribs[3]);
    static constexpr DkVtxAttribSize kUvSize[5] = {DkVtxAttribSize_1x32, DkVtxAttribSize_1x32, DkVtxAttribSize_2x32,
                                                   DkVtxAttribSize_3x32, DkVtxAttribSize_4x32};
    for (u32 t = 0; t < 4; ++t) {
        if (t < texCount) attribs[4 + t] = {0, 0, offset, kUvSize[dims[t]], DkVtxAttribType_Float, 0}, offset += dims[t] * 4;
        else fixed(attribs[4 + t]);
    }
    // the primitive (Xbox numbering): lists and strips draw the game's indices as they are (16-bit, the range's
    // first vertex as the base); fans, polygons and quads become lists
    d.idx.clear();
    DkPrimitive topo = DkPrimitive_Triangles;
    bool direct = true;
    switch (primitive) {
    case PT_POINTLIST: topo = DkPrimitive_Points; break;
    case PT_LINELIST: topo = DkPrimitive_Lines; break;
    case PT_LINESTRIP: topo = DkPrimitive_LineStrip; break;
    case PT_TRIANGLELIST: break;
    case PT_TRIANGLESTRIP: topo = DkPrimitive_TriangleStrip; break;
    case PT_TRIANGLEFAN:
    case PT_POLYGON:
    case PT_QUADLIST: {
        direct = false;
        auto at = [&](u32 i) -> u32 { return list ? u32(list[i]) + baseVertex - lo : start + i - lo; };
        if (primitive == PT_QUADLIST) {
            d.idx.resize(count / 4 * 6);
            u32* o = d.idx.data();
            for (u32 i = 0; i + 3 < count; i += 4, o += 6)
                o[0] = at(i), o[1] = at(i + 1), o[2] = at(i + 2), o[3] = at(i), o[4] = at(i + 2), o[5] = at(i + 3);
        } else {
            d.idx.resize(count > 2 ? (count - 2) * 3 : 0);
            u32* o = d.idx.data();
            for (u32 i = 2; i < count; ++i, o += 3) o[0] = at(0), o[1] = at(i - 1), o[2] = at(i);
        }
        if (d.idx.empty()) return;
        break;
    }
    default: NotPorted("DkDevice: a primitive type (line loops, quad strips)"); return;
    }
    if (diagnostics_ && swaps_ < 3) {
        const f32* p = reinterpret_cast<const f32*>(src.data() + size_t(lo) * streamStride);
        Log("diag draw %u: frame %u fvf 0x%x prim %u count %u verts %u target %s %ux%u vp %u,%u %ux%u z %u zw %u "
            "cull 0x%x cw 0x%x blend %u alphatest %u colorop0 %u tex0 %s v0 (%.2f %.2f %.4f %.4f)",
            draws_, swaps_, fvf, primitive, count, n, renderTarget == backBuffer() ? "back" : "other",
            renderTarget ? renderTarget->width : 0, renderTarget ? renderTarget->height : 0, viewport.X, viewport.Y,
            viewport.Width, viewport.Height, renderState[RS_ZENABLE], renderState[RS_ZWRITEENABLE],
            renderState[RS_CULLMODE], renderState[RS_COLORWRITEENABLE], renderState[RS_ALPHABLENDENABLE],
            renderState[RS_ALPHATESTENABLE], textureState[0][TSS_COLOROP], textures[0] ? "yes" : "no", p[0], p[1],
            p[2], p[3]);
    }
    Impl::Target* ct = d.ColorTarget(renderTarget);
    Impl::Target* dt = d.DepthTarget(depthStencil);
    if (!ct) return;
    d.Begin();

    // ---- the constants (as D3D11Device) ----
    DrawCB cb{};
    cb.world = transforms[TS_WORLD], cb.view = transforms[TS_VIEW], cb.proj = transforms[TS_PROJECTION];
    for (u32 s = 0; s < 4; ++s) cb.texm[s] = transforms[TS_TEXTURE0 + s];
    cb.vp[0] = f32(viewport.X), cb.vp[1] = f32(viewport.Y), cb.vp[2] = f32(std::max(viewport.Width, 1u));
    cb.vp[3] = f32(std::max(viewport.Height, 1u));
    cb.ssOffset[0] = screenSpaceOffset[0], cb.ssOffset[1] = screenSpaceOffset[1];
    cb.ssOffset[2] = f32(ct->width) / ct->physicalWidth;
    cb.ssOffset[3] = f32(ct->height) / ct->physicalHeight;
    std::memcpy(cb.matDiffuse, material.diffuse, 16), std::memcpy(cb.matAmbient, material.ambient, 16);
    std::memcpy(cb.matSpecular, material.specular, 16), std::memcpy(cb.matEmissive, material.emissive, 16);
    const u32* rs = renderState;
    Color(rs[RS_AMBIENT], cb.ambient);
    cb.misc0[0] = material.power, cb.misc0[1] = f32(rs[RS_LIGHTING] != 0), cb.misc0[2] = f32(rs[RS_COLORVERTEX] != 0);
    cb.misc0[3] = f32(rs[RS_NORMALIZENORMALS] != 0);
    cb.misc1[0] = f32(rs[RS_DIFFUSEMATERIALSOURCE]), cb.misc1[1] = f32(rs[RS_AMBIENTMATERIALSOURCE]);
    cb.misc1[2] = f32(rs[RS_SPECULARMATERIALSOURCE]), cb.misc1[3] = f32(rs[RS_EMISSIVEMATERIALSOURCE]);
    cb.misc2[0] = f32(hasN), cb.misc2[1] = f32(hasD), cb.misc2[2] = f32(hasS), cb.misc2[3] = f32(rhw);
    cb.misc3[0] = f32(rs[RS_SPECULARENABLE] != 0), cb.misc3[1] = f32(rs[RS_LOCALVIEWER] != 0);
    cb.misc3[2] = f32(rs[RS_FOGENABLE] != 0);
    {   // orig: 0x0023D5C0, the XDK's lazy fog flush (x87 in the game's 53-bit precision: doubles, F() at the stores)
        const f32 fogStart = AsFloat(rs[RS_FOGSTART]), end = AsFloat(rs[RS_FOGEND]), dens = AsFloat(rs[RS_FOGDENSITY]);
        u32 gen = rs[RS_RANGEFOGENABLE] == 0 ? 2u : 1u, mode = 0;   // 2 PLANAR, 1 RADIAL; mode 0 = 0x2601 LINEAR
        f32 k0 = 1.0f, k1 = 1.0f;
        switch (rs[RS_FOGTABLEMODE]) {
        case 0:                                       // NONE: the vertex's specular alpha (SPEC_ALPHA)
            gen = 0;
            break;
        case 3: {                                     // LINEAR
            const double sc = end == fogStart ? 8192.0 : 1.0 / (double(end) - double(fogStart));
            k0 = f32(double(end) * sc + 1.0);
            k1 = f32(-sc);
            break;
        }
        case 1:                                       // EXP: [0x002A5F9C]
            k0 = 1.5f, k1 = f32(double(dens) * double(std::bit_cast<f32>(0xBDB8AA0Au))), mode = 1;
            break;
        default:                                      // EXP2: [0x002A5F98]
            k0 = 1.5f, k1 = f32(double(dens) * double(std::bit_cast<f32>(0xBE596D0Bu))), mode = 2;
            break;
        }
        cb.misc3[3] = f32(mode);
        cb.fogParams[0] = k0, cb.fogParams[1] = k1, cb.fogParams[2] = 0, cb.fogParams[3] = f32(gen);
    }
    Color(rs[RS_FOGCOLOR], cb.fogColor);
    Color(rs[RS_TEXTUREFACTOR], cb.tfactor);
    cb.alphaTest[0] = f32(rs[RS_ALPHATESTENABLE] != 0), cb.alphaTest[1] = f32((rs[RS_ALPHAFUNC] - 0x200) & 7);
    cb.alphaTest[2] = f32(rs[RS_ALPHAREF] & 0xFF) / 255.0f, cb.alphaTest[3] = f32(rs[RS_SHADEMODE] == 0x1D00);
    DkResHandle handles[4];
    for (u32 s = 0; s < 4; ++s) {
        const u32* ts = textureState[s];
        const u32 tci = ts[TSS_TEXCOORDINDEX], ttf = ts[TSS_TEXTURETRANSFORMFLAGS];
        cb.tci[s][0] = s32(tci & 0xFFFF), cb.tci[s][1] = s32((tci >> 16) & 0xF);
        if ((tci >> 16) > 3) NotPorted("DkDevice: a texture-coordinate generation mode above 3");
        cb.tci[s][2] = s32(ttf & 0xFF), cb.tci[s][3] = (ttf & 0x100) != 0;
        cb.colorOp[s][0] = s32(ts[TSS_COLOROP]), cb.colorOp[s][1] = s32(ts[TSS_COLORARG1]);
        cb.colorOp[s][2] = s32(ts[TSS_COLORARG2]), cb.colorOp[s][3] = s32(ts[TSS_COLORARG0]);
        cb.alphaOp[s][0] = s32(ts[TSS_ALPHAOP]), cb.alphaOp[s][1] = s32(ts[TSS_ALPHAARG1]);
        cb.alphaOp[s][2] = s32(ts[TSS_ALPHAARG2]), cb.alphaOp[s][3] = s32(ts[TSS_ALPHAARG0]);
        if (ts[TSS_COLOROP] == 25 || ts[TSS_COLOROP] == 26) NotPorted("DkDevice: the bump-env ops");
        cb.stageMisc[s][0] = s32(ts[TSS_RESULTARG]);
        cb.stageMisc[s][2] = s32((tci & 0xFFFF) < 8 ? dims[tci & 0xFFFF] : 2);
        cb.texScale[s][0] = cb.texScale[s][1] = 1.0f, cb.texScale[s][2] = 0.0f;
        u32 image = kImageWhite, sampler = kSamplerDefault;
        if (Resource* t = textures[s]) {
            image = d.Texture(t);
            cb.stageMisc[s][1] = 1;
            if (t->format == 0x24 && t->width && t->height) {   // linear: texel coordinates (L: the NV2A convention)
                cb.texScale[s][0] = 1.0f / f32(t->width), cb.texScale[s][1] = 1.0f / f32(t->height);
                cb.texScale[s][2] = rs[RS_YUVENABLE] != 0 ? 1.0f : 0.0f;   // NV097_SET_CONTROL0 bit 28
            }
            sampler = d.Sampler(ts);
        }
        handles[s] = dkMakeTextureHandle(image, sampler);
    }
    u32 nl = 0;
    for (u32 index : activeLights) {                  // orig: the lazy flush 0x0023E015: the list's first eight
        if (nl == 8) break;
        const D3DLIGHT8& l = lights.at(index);
        LightCB& o = cb.lights[nl++];
        std::memcpy(o.diffuse, l.diffuse, 16), std::memcpy(o.specular, l.specular, 16);
        std::memcpy(o.ambient, l.ambient, 16);
        const D3DMATRIX& V = transforms[TS_VIEW];
        for (int c = 0; c < 3; ++c) {
            o.pos[c] = l.position[0] * V.m[0][c] + l.position[1] * V.m[1][c] + l.position[2] * V.m[2][c] + V.m[3][c];
            o.dir[c] = l.direction[0] * V.m[0][c] + l.direction[1] * V.m[1][c] + l.direction[2] * V.m[2][c];
        }
        o.pos[3] = f32(l.type), o.dir[3] = l.range;
        o.att[0] = l.attenuation0, o.att[1] = l.attenuation1, o.att[2] = l.attenuation2, o.att[3] = l.falloff;
        o.spot[0] = std::cos(l.theta * 0.5f), o.spot[1] = std::cos(l.phi * 0.5f);
    }
    cb.lightCount[0] = s32(nl);

    // ---- the data: vertices and indices in this frame's ring ----
    const u32 vbytes = n * streamStride;
    const u32 ibytes = direct ? (list ? count * 2 : 0) : u32(d.idx.size() * 4);
    const u32 ioffset = (vbytes + 15) & ~15u;         // (one reservation: a ring flush never separates the two)
    DkGpuAddr vgpu;
    u8* vp = d.Reserve(ioffset + ibytes, 16, vgpu);
    if (!vp) {
        NotPorted("DkDevice: a draw larger than the data ring");
        return;
    }
    const DkGpuAddr igpu = vgpu + ioffset;
    std::memcpy(vp, src.data() + size_t(lo) * streamStride, vbytes);
    ++d.stats.draws, d.stats.vertices += n, d.stats.blended += rs[RS_ALPHABLENDENABLE] != 0;
    if (ibytes) std::memcpy(vp + ioffset, direct ? static_cast<const void*>(list) : d.idx.data(), ibytes);

    // ---- the fixed state ----
    d.BindTarget(ct, dt);
    // (the hardware viewport in the target's physical pixels; the shader's cb.vp stays logical)
    const f32 sx = f32(ct->physicalWidth) / ct->width, sy = f32(ct->physicalHeight) / ct->height;
    d.SetViewport(viewport.X * sx, viewport.Y * sy, viewport.Width * sx, viewport.Height * sy, viewport.MinZ,
                  viewport.MaxZ, ct->physicalWidth, ct->physicalHeight);
    DkColorState cs;
    dkColorStateDefaults(&cs);
    dkColorStateSetBlendEnable(&cs, 0, rs[RS_ALPHABLENDENABLE] != 0);
    dkCmdBufBindColorState(d.cmd, &cs);
    DkBlendState bs;
    dkBlendStateDefaults(&bs);
    const DkBlendFactor sf = Blend(rs[RS_SRCBLEND]), df = Blend(rs[RS_DESTBLEND]);
    dkBlendStateSetFactors(&bs, sf, df, AlphaBlend(sf), AlphaBlend(df));
    dkBlendStateSetOps(&bs, BlendOp(rs[RS_BLENDOP]), BlendOp(rs[RS_BLENDOP]));
    dkCmdBufBindBlendState(d.cmd, 0, &bs);
    DkColorWriteState cw;
    dkColorWriteStateDefaults(&cw);
    const u32 cwe = rs[RS_COLORWRITEENABLE];          // Xbox: red 1 << 16, green 1 << 8, blue 1, alpha 1 << 24
    dkColorWriteStateSetMask(&cw, 0, ((cwe & 0x10000) ? DkColorMask_R : 0) | ((cwe & 0x100) ? DkColorMask_G : 0) |
                                     ((cwe & 1) ? DkColorMask_B : 0) | ((cwe & 0x1000000) ? DkColorMask_A : 0));
    dkCmdBufBindColorWriteState(d.cmd, &cw);
    f32 bf[4];
    Color(rs[RS_BLENDCOLOR], bf);
    dkCmdBufSetBlendConst(d.cmd, bf[0], bf[1], bf[2], bf[3]);
    DkDepthStencilState ds;
    dkDepthStencilStateDefaults(&ds);
    ds.depthTestEnable = rs[RS_ZENABLE] != 0 && dt;
    ds.depthWriteEnable = rs[RS_ZWRITEENABLE] != 0 && dt;
    ds.depthCompareOp = Compare(rs[RS_ZFUNC]);
    ds.stencilTestEnable = rs[RS_STENCILENABLE] != 0 && dt;
    ds.stencilFrontFailOp = ds.stencilBackFailOp = StencilOp(rs[RS_STENCILFAIL]);
    ds.stencilFrontDepthFailOp = ds.stencilBackDepthFailOp = StencilOp(rs[RS_STENCILZFAIL]);
    ds.stencilFrontPassOp = ds.stencilBackPassOp = StencilOp(rs[RS_STENCILPASS]);
    ds.stencilFrontCompareOp = ds.stencilBackCompareOp = Compare(rs[RS_STENCILFUNC]);
    dkCmdBufBindDepthStencilState(d.cmd, &ds);
    dkCmdBufSetStencil(d.cmd, DkFace_FrontAndBack, u8(rs[RS_STENCILWRITEMASK]), u8(rs[RS_STENCILREF]),
                       u8(rs[RS_STENCILMASK]));
    DkRasterizerState rz;
    dkRasterizerStateDefaults(&rz);
    rz.polygonModeFront = rz.polygonModeBack =
        rs[RS_FILLMODE] == 0x1B01 || wireframe_ ? DkPolygonMode_Line : DkPolygonMode_Fill;
    // CULLMODE 0x900 culls clockwise, 0x901 counter-clockwise triangles (screen space; FRONTFACE 0x901 swaps, L);
    // front = clockwise on screen, as D3D11Device's FrontCounterClockwise = FALSE
    const bool swap = rs[RS_FRONTFACE] == 0x901;
    rz.frontFace = DkFrontFace_CW;
    rz.cullMode = rs[RS_CULLMODE] == 0 ? DkFace_None : (rs[RS_CULLMODE] == 0x900) != swap ? DkFace_Front : DkFace_Back;
    if (rs[RS_SOLIDOFFSETENABLE]) {
        rz.depthBiasEnableMask = DkPolygonFlag_All;
        dkCmdBufSetDepthBias(d.cmd, f32(s32(AsFloat(rs[RS_POLYGONOFFSETZOFFSET]))), 0.0f,
                             AsFloat(rs[RS_POLYGONOFFSETZSLOPESCALE]));
    }
    dkCmdBufBindRasterizerState(d.cmd, &rz);

    // ---- the draw ----
    if (d.descriptorsDirty) dkCmdBufBarrier(d.cmd, DkBarrier_None, DkInvalidateFlags_Descriptors), d.descriptorsDirty = false;
    const int simple = SimpleSetup(cb);
    if (simple >= 0) cb.stageMisc[0][3] = simple, ++d.stats.simple;
    const bool early = rs[RS_ALPHATESTENABLE] == 0;   // (no discard: the depth test before the shader)
    const DkShader* fs = simple >= 0 ? (early ? &d.simpleFsEarly : &d.simpleFs) : (early ? &d.fsEarly : &d.fs);
    // a mode's own variant: without the specular add, fog or a YUV texture (the variants leave them out)
    if (simple >= 0 && cb.misc3[0] == 0 && cb.misc3[2] == 0 && cb.texScale[0][2] == 0 && cb.texScale[1][2] == 0)
        for (u32 i = 0; i < kSimpleVariants; ++i)
            if (kSimpleModes[i] == simple) fs = &d.modeFs[i][early];
    if (d.experiment == 1) fs = &d.clearFs, dkCmdBufBindUniformBuffer(d.cmd, DkStage_Fragment, 1, d.quadUbo, d.quadUboSize);
    const DkShader* shaders[2] = {&d.vs, fs};
    dkCmdBufBindShaders(d.cmd, DkStageFlag_GraphicsMask, shaders, 2);
    dkCmdBufBindUniformBuffer(d.cmd, DkStage_Vertex, 0, d.drawUbo, d.drawUboSize);
    dkCmdBufBindUniformBuffer(d.cmd, DkStage_Fragment, 0, d.drawUbo, d.drawUboSize);
    dkCmdBufPushConstants(d.cmd, d.drawUbo, d.drawUboSize, 0, sizeof cb, &cb);
    dkCmdBufBindTextures(d.cmd, DkStage_Fragment, 0, handles, 4);
    const DkVtxBufferState buffer = {streamStride, 0};
    dkCmdBufBindVtxAttribState(d.cmd, attribs, 8);
    dkCmdBufBindVtxBufferState(d.cmd, &buffer, 1);
    dkCmdBufBindVtxBuffer(d.cmd, 0, vgpu, vbytes);
    if (!direct) {
        dkCmdBufBindIdxBuffer(d.cmd, DkIdxFormat_Uint32, igpu);
        dkCmdBufDrawIndexed(d.cmd, topo, u32(d.idx.size()), 1, 0, 0, 0);
    } else if (list) {                                // (index + baseVertex - lo: the vertex in the copied range)
        dkCmdBufBindIdxBuffer(d.cmd, DkIdxFormat_Uint16, igpu);
        dkCmdBufDrawIndexed(d.cmd, topo, count, 1, 0, s32(baseVertex) - s32(lo), 0);
    } else {
        dkCmdBufDraw(d.cmd, topo, count, 1, 0, 0);
    }
    d.Check("draw", draws_, fvf, primitive);
    if (d.profiling) {
        // kind (shader, blending, target); then the state: alpha test, depth, fog, vertices, viewport, the stages
        std::string s = Format("%s %s %ux%u; at%u z%u%u fog%u fvf 0x%x prim %u n %u vp %ux%u", simple >= 0 ?
                               Format("simple%d", simple).c_str() : "general", rs[RS_ALPHABLENDENABLE] ?
                               Format("blend %x/%x", rs[RS_SRCBLEND], rs[RS_DESTBLEND]).c_str() : "opaque",
                               ct->physicalWidth, ct->physicalHeight, rs[RS_ALPHATESTENABLE] != 0,
                               rs[RS_ZENABLE] != 0, rs[RS_ZWRITEENABLE] != 0, rs[RS_FOGENABLE] != 0, fvf, primitive,
                               count, viewport.Width, viewport.Height);
        for (u32 st = 0; st < 4 && cb.colorOp[st][0] != 1; ++st) {
            const Resource* t = textures[st];
            s += Format(" | %d %x,%x,%x / %d %x,%x", cb.colorOp[st][0], cb.colorOp[st][1], cb.colorOp[st][2],
                        cb.colorOp[st][3], cb.alphaOp[st][0], cb.alphaOp[st][1], cb.alphaOp[st][2]);
            if (t) s += Format(" tex %ux%u f%x%s", t->width, t->height, t->format,
                               d.targets.count(t->parent ? t->parent : t) ? " rt" : "");
        }
        d.Mark(std::move(s));
    }
    ++draws_;
}

}  // namespace fut::nx
