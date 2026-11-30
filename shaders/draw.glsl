// The constants of a fixed-function draw (src/nx/DkDevice.cpp DrawCB): fixedfunction.hlsl's cbuffer Draw, std140
// (every member a vec4 / ivec4 / mat4, so the layout is the HLSL one). Included by fixedfunction.vert / .frag.
struct Light {
    vec4 diffuse, specular, ambient;
    vec4 pos;      // view space, w: type (1 point, 2 spot, 3 directional)
    vec4 dir;      // view space, w: range
    vec4 att;      // a0, a1, a2, falloff
    vec4 spot;     // cos(theta / 2), cos(phi / 2)
};
layout(std140, binding = 0) uniform Draw {
    layout(row_major) mat4 world;
    layout(row_major) mat4 view;
    layout(row_major) mat4 proj;
    layout(row_major) mat4 texm[4];
    vec4 vp;            // x, y, width, height of the viewport
    vec4 ssOffset;      // the screen-space offset (xy); zw: logical / physical pixels of the target
    vec4 matDiffuse, matAmbient, matSpecular, matEmissive;
    vec4 ambient;       // RS AMBIENT
    vec4 misc0;         // power, lighting, colorVertex, normalizeNormals
    vec4 misc1;         // diffuse / ambient / specular / emissive material sources (0 material, 1 COLOR1, 2 COLOR2)
    vec4 misc2;         // hasNormal, hasDiffuse, hasSpecular, rhw
    vec4 misc3;         // specularEnable, localViewer, fogEnable, fog mode (0 linear, 1 exp, 2 exp2)
    vec4 fogParams;     // K0, K1, -, generation (0 specular alpha, 1 radial, 2 planar)
    vec4 fogColor;
    vec4 tfactor;
    vec4 alphaTest;     // enable, func (0 never .. 7 always), ref, flat shading
    ivec4 tci[4];       // coordinate set, generation (0 pass, 1 normal, 2 position, 3 reflection), count, projected
    ivec4 colorOp[4];   // op, arg1, arg2, arg0
    ivec4 alphaOp[4];
    ivec4 stageMisc[4]; // resultArg (1 current, 5 temp), texture bound, set dimension
    ivec4 lightCount;
    Light lights[8];
    vec4 texScale[4];   // uv scale (a linear texture's texel coordinates: 1 / size), z: the YUV conversion
};
