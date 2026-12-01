#version 460
// The D3D8 fixed-function pixel stage: base/src/render/xd3d/fixedfunction.hlsl PSMain, line for line.
#include "draw.glsl"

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
layout(location = 7) in vec4 iT2;
layout(location = 8) in vec4 iT3;

layout(binding = 0) uniform sampler2D tex0;
layout(binding = 1) uniform sampler2D tex1;
layout(binding = 2) uniform sampler2D tex2;
layout(binding = 3) uniform sampler2D tex3;

layout(location = 0) out vec4 outColor;

// (`a` is uniform per draw: branches, not a select chain - a select chain evaluates every source for every
// argument, the GPU's largest cost in the levels)
vec4 Arg(int a, vec4 diffuse, vec4 current, vec4 tex, vec4 spec, vec4 temp) {
    int s = a & 15;
    vec4 v;
    if (s == 0) v = diffuse;
    else if (s == 1) v = current;
    else if (s == 2) v = tex;
    else if (s == 3) v = tfactor;
    else if (s == 4) v = spec;
    else v = temp;
    if ((a & 0x20) != 0) v = v.aaaa;
    if ((a & 0x10) != 0) v = 1 - v;
    return v;
}

// The texture-stage ops (Xbox numbering).
vec4 Op(int op, vec4 a1, vec4 a2, vec4 a0, vec4 diffuse, vec4 current, vec4 tex, vec4 tfac) {
    if (op == 2) return a1;
    if (op == 3) return a2;
    if (op == 4) return a1 * a2;
    if (op == 5) return a1 * a2 * 2;
    if (op == 6) return a1 * a2 * 4;
    if (op == 7) return a1 + a2;
    if (op == 8) return a1 + a2 - 0.5;
    if (op == 9) return (a1 + a2 - 0.5) * 2;
    if (op == 10) return a1 - a2;
    if (op == 11) return a1 + a2 - a1 * a2;
    if (op == 12) return mix(a2, a1, diffuse.a);
    if (op == 13) return mix(a2, a1, current.a);
    if (op == 14) return mix(a2, a1, tex.a);
    if (op == 15) return mix(a2, a1, tfac.a);
    if (op == 16) return a1 + a2 * (1 - tex.a);
    if (op == 18) return vec4(a1.rgb + a1.a * a2.rgb, a1.a);
    if (op == 19) return vec4(a1.rgb * a2.rgb + a1.a, a1.a * a2.a);
    if (op == 20) return vec4((1 - a1.a) * a2.rgb + a1.rgb, a1.a);
    if (op == 21) return vec4((1 - a1.rgb) * a2.rgb + a1.a, a1.a);
    if (op == 22) { float d = clamp(dot(a1.rgb - 0.5, a2.rgb - 0.5) * 4, 0.0, 1.0); return vec4(d, d, d, d); }
    if (op == 23) return a0 + a1 * a2;
    if (op == 24) return mix(a2, a1, a0);
    return a1;
}

// D3DRS_YUVENABLE's conversion of a YUY2 texel (r = Y, g = Cb, b = Cr): see fixedfunction.hlsl YuvToRgb.
vec4 YuvToRgb(vec4 c) {
    float y = (c.r * 255 - 16) * 38139, u = c.g * 255 - 128, v = c.b * 255 - 128;
    vec3 rgb = vec3(y + 52298 * v, y - 12812 * u - 26640 * v, y + 66126 * u) / 32768;
    return vec4(clamp(rgb / 255, 0.0, 1.0), c.a);
}

vec4 Sample(int s, vec4 t) {
    vec2 uv = t.w != 0 && t.w != 1 ? t.xy / t.w : t.xy;
    uv *= texScale[s].xy;
    vec4 c;
    if (s == 0) c = texture(tex0, uv);
    else if (s == 1) c = texture(tex1, uv);
    else if (s == 2) c = texture(tex2, uv);
    else c = texture(tex3, uv);
    return texScale[s].z > 0.5 ? YuvToRgb(c) : c;
}

void main() {
    vec4 diffuse = alphaTest.w > 0.5 ? iFd0 : iD0;
    vec4 spec = alphaTest.w > 0.5 ? iFd1 : iD1;
    vec4 current = diffuse, temp = vec4(0);
    vec4 t[4] = vec4[4](iT0, iT1, iT2, iT3);
    for (int s = 0; s < 4; ++s) {
        ivec4 c = colorOp[s], a = alphaOp[s];
        if (c.x == 1) break;                           // DISABLE
        vec4 tex = stageMisc[s].y != 0 ? Sample(s, t[s]) : vec4(0, 0, 0, 1);
        vec4 cr = Op(c.x, Arg(c.y, diffuse, current, tex, spec, temp), Arg(c.z, diffuse, current, tex, spec, temp),
                     Arg(c.w, diffuse, current, tex, spec, temp), diffuse, current, tex, tfactor);
        vec4 ar = a.x == 1 ? current
                : Op(a.x, Arg(a.y | 0x20, diffuse, current, tex, spec, temp),
                     Arg(a.z | 0x20, diffuse, current, tex, spec, temp), Arg(a.w | 0x20, diffuse, current, tex, spec, temp),
                     diffuse, current, tex, tfactor);
        vec4 r = clamp(vec4(cr.rgb, ar.a), 0.0, 1.0);
        if (stageMisc[s].x == 5) temp = r; else current = r;
    }
    vec4 c = current;
    if (misc3.x > 0.5) c.rgb = clamp(c.rgb + spec.rgb, 0.0, 1.0);
    if (misc3.z > 0.5) c.rgb = mix(fogColor.rgb, c.rgb, clamp(iFog.x, 0.0, 1.0));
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
