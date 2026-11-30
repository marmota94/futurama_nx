#version 460
// A rectangle in clip space (D3D's: y up) at depth z, with uv (0, 0) at its top left: the depth / stencil rectangle
// clears (fixedfunction.hlsl ClearVS), the presentation and the render scale's copies (BlitVS). Four vertices as a
// triangle strip; the y negation as in fixedfunction.vert.
layout(std140, binding = 1) uniform Quad {
    vec4 rect;     // x0, y0, x1, y1 (clip space)
    vec4 color;    // the clear's colour
    vec4 z;        // x: depth
};

layout(location = 0) out vec2 oUv;

void main() {
    int id = gl_VertexID;
    vec2 uv = vec2(id & 1, id >> 1);
    vec2 p = vec2((id & 1) != 0 ? rect.z : rect.x, (id & 2) != 0 ? rect.w : rect.y);
    oUv = uv;
    gl_Position = vec4(p.x, -p.y, z.x, 1);
}
