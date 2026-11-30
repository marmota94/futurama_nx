#version 460
// The presentation and the render scale's copies (fixedfunction.hlsl BlitPS): the source image, opaque.
layout(binding = 0) uniform sampler2D src;

layout(location = 0) in vec2 iUv;
layout(location = 0) out vec4 outColor;

void main() { outColor = vec4(texture(src, iUv).rgb, 1); }
