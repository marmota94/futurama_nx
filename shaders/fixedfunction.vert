#version 460
// The D3D8 fixed-function vertex stage: base/src/render/xd3d/fixedfunction.hlsl VSMain, line for line. Row vectors
// (v * M with row_major matrices: the HLSL's mul(v, M)). The only addition: clip y is negated at the end, because
// deko3d's upper-left origin takes NDC y = -1 as the top row (as Vulkan) where D3D takes +1.
#include "draw.glsl"

layout(location = 0) in vec4 inPos;
layout(location = 1) in vec4 inNrm;
layout(location = 2) in vec4 inD0;
layout(location = 3) in vec4 inD1;
layout(location = 4) in vec4 inUv0;
layout(location = 5) in vec4 inUv1;
layout(location = 6) in vec4 inUv2;
layout(location = 7) in vec4 inUv3;

layout(location = 0) out vec4 oD0;
layout(location = 1) out vec4 oD1;
layout(location = 2) flat out vec4 oFd0;
layout(location = 3) flat out vec4 oFd1;
layout(location = 4) out vec4 oFog;
layout(location = 5) out vec4 oT0;
layout(location = 6) out vec4 oT1;
layout(location = 7) out vec4 oT2;
layout(location = 8) out vec4 oT3;

vec4 Source(int s, vec4 vertexColor, vec4 material) {
    return s == 1 && misc2.y > 0.5 ? vertexColor : s == 2 && misc2.z > 0.5 ? vertexColor : material;
}

vec4 TexCoord(int stage, vec4 uv[4], vec3 pv, vec3 nv) {
    ivec4 c = tci[stage];
    vec4 t;
    if (c.y == 1) t = vec4(nv, 1);
    else if (c.y == 2) t = vec4(pv, 1);
    else if (c.y == 3) { vec3 e = normalize(pv); t = vec4(e - 2 * dot(nv, e) * nv, 1); }
    else {
        t = uv[min(c.x, 3)];
        if (c.z > 0) {                                 // a passthrough set with a transform: (u, v, 1, 0) (L)
            int dim = stageMisc[stage].z;
            if (dim == 1) t = vec4(t.x, 1, 0, 0);
            else if (dim == 2) t = vec4(t.xy, 1, 0);
            else if (dim == 3) t = vec4(t.xyz, 1);
        }
    }
    if (c.z > 0) {
        vec4 r = t * texm[stage];
        vec4 o = vec4(0, 0, 0, 1);
        o.x = r.x;
        if (c.z >= 2) o.y = r.y;
        if (c.z >= 3) o.z = r.z;
        if (c.z >= 4) o.w = r.w;
        if (c.w != 0) {                                // PROJECTED: divided by the last component (in the FS)
            float q = c.z == 2 ? r.y : c.z == 3 ? r.z : r.w;
            o = vec4(o.xy, 0, q);
        } else {
            o.w = 1;
        }
        return o;
    }
    return vec4(t.xy, t.z, 1);
}

void main() {
    vec3 pv = vec3(0), nv = vec3(0, 0, 1);
    vec4 pos;
    // the screen-space offset: see fixedfunction.hlsl (0.53125 physical pixels plus the game's offset)
    if (misc2.w > 0.5) {                               // XYZRHW: screen pixels
        float w = inPos.w != 0 ? 1 / inPos.w : 1;
        vec2 s = inPos.xy + ssOffset.xy + 0.53125 * ssOffset.zw - vp.xy;
        pos = vec4((s.x / vp.z * 2 - 1) * w, (1 - s.y / vp.w * 2) * w, inPos.z * w, w);
        pv = vec3(inPos.xy, inPos.z);
    } else {
        precise vec4 pw = vec4(inPos.xyz, 1) * world;
        precise vec4 v = pw * view;
        precise vec4 c = v * proj;
        c.x += c.w / vp.z * 2 * (0.53125 * ssOffset.z + ssOffset.x);
        c.y -= c.w / vp.w * 2 * (0.53125 * ssOffset.w + ssOffset.y);
        pos = c;
        pv = v.xyz;
        if (misc2.x > 0.5) {
            nv = ((vec4(inNrm.xyz, 0) * world) * view).xyz;
            if (misc0.w > 0.5) nv = normalize(nv);
        }
    }
    vec4 cd = misc2.y > 0.5 ? inD0 : vec4(1, 1, 1, 1);
    vec4 cs = misc2.z > 0.5 ? inD1 : vec4(0, 0, 0, 0);
    if (misc0.y > 0.5 && misc2.w < 0.5) {
        bool cv = misc0.z > 0.5;
        vec4 md = cv ? Source(int(misc1.x), misc1.x == 2 ? cs : cd, matDiffuse) : matDiffuse;
        vec4 ma = cv ? Source(int(misc1.y), misc1.y == 2 ? cs : cd, matAmbient) : matAmbient;
        vec4 ms = cv ? Source(int(misc1.z), misc1.z == 2 ? cs : cd, matSpecular) : matSpecular;
        vec4 me = cv ? Source(int(misc1.w), misc1.w == 2 ? cs : cd, matEmissive) : matEmissive;
        vec3 a = ma.rgb * ambient.rgb, dif = vec3(0), spec = vec3(0);
        for (int k = 0; k < lightCount.x; ++k) {
            vec3 l;
            float att = 1, sp = 1;
            if (lights[k].pos.w > 2.5) {
                l = -normalize(lights[k].dir.xyz);
            } else {
                vec3 d = lights[k].pos.xyz - pv;
                float dist = length(d);
                l = d / max(dist, 1e-20);
                att = dist <= lights[k].dir.w
                    ? 1 / (lights[k].att.x + lights[k].att.y * dist + lights[k].att.z * dist * dist) : 0;
                if (lights[k].pos.w > 1.5) {
                    float rho = dot(-l, normalize(lights[k].dir.xyz));
                    sp = rho > lights[k].spot.x ? 1 : rho <= lights[k].spot.y ? 0
                       : pow(clamp((rho - lights[k].spot.y) / max(lights[k].spot.x - lights[k].spot.y, 1e-20), 0.0, 1.0),
                             lights[k].att.w);
                }
            }
            float k2 = att * sp;
            a += k2 * ma.rgb * lights[k].ambient.rgb;
            float nl = dot(nv, l);
            dif += k2 * max(0, nl) * lights[k].diffuse.rgb * md.rgb;
            if (misc3.x > 0.5 && nl > 0) {
                vec3 e = misc3.y > 0.5 ? normalize(-pv) : vec3(0, 0, 1);   // (L: the non-local viewer)
                vec3 h = normalize(e + l);
                spec += k2 * pow(max(0, dot(nv, h)), misc0.x) * lights[k].specular.rgb * ms.rgb;
            }
        }
        cd = vec4(clamp(me.rgb + a + dif, 0.0, 1.0), clamp(md.a, 0.0, 1.0));
        cs = vec4(misc3.x > 0.5 ? clamp(spec, 0.0, 1.0) : vec3(0), 0);
    }
    oD0 = cd; oD1 = cs; oFd0 = cd; oFd1 = cs;
    float f = 1;
    if (misc3.z > 0.5) {
        int gen = int(fogParams.w);
        float d = gen == 1 ? length(pv) : pv.z;
        int m = int(misc3.w);
        if (gen == 0) f = cs.a;                        // table mode NONE: the vertex specular alpha
        else if (m == 0) f = fogParams.x + fogParams.y * d - 1.0;
        else if (m == 1) f = fogParams.x + exp2(16.0 * fogParams.y * d) - 1.5;
        else f = fogParams.x + exp2(-32.0 * (fogParams.y * d) * (fogParams.y * d)) - 1.5;
    }
    oFog = vec4(f, 0, 0, 0);
    vec4 uv[4] = vec4[4](inUv0, inUv1, inUv2, inUv3);
    oT0 = TexCoord(0, uv, pv, nv);
    oT1 = TexCoord(1, uv, pv, nv);
    oT2 = TexCoord(2, uv, pv, nv);
    oT3 = TexCoord(3, uv, pv, nv);
    gl_Position = vec4(pos.x, -pos.y, pos.z, pos.w);
}
