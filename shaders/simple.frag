#version 460
// fixedfunction.frag for its commonest stage setups (M5: the levels are fill-bound on the GPU), with the same
// results: stage 0 only, into CURRENT, its colour and its alpha each DIFFUSE, TEXTURE or their MODULATE; or (colour
// source 3) stage 0 SELECTARG1 TEXTURE, stage 1 ADD of its TEXTURE and CURRENT with CURRENT's alpha. DkDevice::Draw
// picks it (stageMisc[0].w: the colour's source times 4 plus the alpha's, 0 diffuse, 1 texture, 2 both; plus 16: stage
// 1 MODULATE of its TEXTURE and CURRENT, colour and alpha, as 1-6's lit walls) and the general program for everything
// else. The sampling and YuvToRgb as fixedfunction.frag.
//
// MODE (the simple_<mode> variants: the levels' commonest setups, DkDevice::Draw's choice): stageMisc[0].w fixed at
// compile time, and no specular add, fog or YUV texture. The GPU's time in the levels is this program's per-pixel
// work (a constant-colour program in its place took 1-6's blended draws from 3.0 to 0.1 ms): a variant drops the
// branches and the registers of what it never does.
#include "draw.glsl"

#ifdef MODE
const int kMode = MODE;
#else
#define kMode stageMisc[0].w
#endif

// EARLY_Z (the _early variant, for draws without the alpha test): no discard, so the depth test runs before the shader
#ifdef EARLY_Z
layout(early_fragment_tests) in;
#endif

layout(location = 0) in vec4 iD0;
layout(location = 1) in vec4 iD1;
layout(location = 2) flat in vec4 iFd0;
layout(location = 3) flat in vec4 iFd1;
layout(location = 4) in vec4 iFog;
layout(location = 5) in vec4 iT0;
layout(location = 6) in vec4 iT1;

layout(binding = 0) uniform sampler2D tex0;
layout(binding = 1) uniform sampler2D tex1;

layout(location = 0) out vec4 outColor;

vec4 YuvToRgb(vec4 c) {
    float y = (c.r * 255 - 16) * 38139, u = c.g * 255 - 128, v = c.b * 255 - 128;
    vec3 rgb = vec3(y + 52298 * v, y - 12812 * u - 26640 * v, y + 66126 * u) / 32768;
    return vec4(clamp(rgb / 255, 0.0, 1.0), c.a);
}

vec4 Sample(int s, vec4 t) {
    vec2 uv = t.w != 0 && t.w != 1 ? t.xy / t.w : t.xy;
    uv *= texScale[s].xy;
    vec4 c = s == 0 ? texture(tex0, uv) : texture(tex1, uv);
#ifdef MODE
    return c;
#else
    return texScale[s].z > 0.5 ? YuvToRgb(c) : c;
#endif
}

void main() {
    vec4 diffuse = alphaTest.w > 0.5 ? iFd0 : iD0;
    int cm = (kMode >> 2) & 3, am = kMode & 3;
    vec4 tex = cm != 0 || am != 0 ? Sample(0, iT0) : vec4(0, 0, 0, 1);
    vec3 rgb = cm == 0 ? diffuse.rgb : cm == 1 || cm == 3 ? tex.rgb : tex.rgb * diffuse.rgb;
    float a = am == 0 ? diffuse.a : am == 1 ? tex.a : tex.a * diffuse.a;
    vec4 c = clamp(vec4(rgb, a), 0.0, 1.0);
    if (cm == 3) c.rgb = clamp(Sample(1, iT1).rgb + c.rgb, 0.0, 1.0);   // (stage 1: ADD, the alpha CURRENT's)
    if ((kMode & 16) != 0) c *= Sample(1, iT1);                         // (stage 1: MODULATE; both in 0..1)
#ifndef MODE
    vec4 spec = alphaTest.w > 0.5 ? iFd1 : iD1;
    if (misc3.x > 0.5) c.rgb = clamp(c.rgb + spec.rgb, 0.0, 1.0);
    if (misc3.z > 0.5) c.rgb = mix(fogColor.rgb, c.rgb, clamp(iFog.x, 0.0, 1.0));
#endif
#ifndef EARLY_Z
    if (alphaTest.x > 0.5) {
        int f = int(alphaTest.y);
        float r = alphaTest.z, v = floor(c.a * 255 + 0.5) / 255;   // (HLSL round: c.a is never negative)
        bool ok = f == 7 || (f == 1 && v < r) || (f == 2 && v == r) || (f == 3 && v <= r) || (f == 4 && v > r) ||
                  (f == 5 && v != r) || (f == 6 && v >= r);
        if (!ok) discard;
    }
#endif
    outColor = c;
}
