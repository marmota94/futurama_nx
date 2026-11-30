#version 460
// The rectangle clear's colour (fixedfunction.hlsl ClearPS).
layout(std140, binding = 1) uniform Quad {
    vec4 rect;
    vec4 color;
    vec4 z;
};

layout(location = 0) out vec4 outColor;

void main() { outColor = color; }
