#version 460
// The overlay's colour: the vertex colour times the font atlas (glyphs white with their coverage in alpha; glyph 0 is
// solid, for the rectangles).
layout(binding = 0) uniform sampler2D atlas;

layout(location = 0) in vec2 iUv;
layout(location = 1) in vec4 iColor;
layout(location = 0) out vec4 outColor;

void main() { outColor = iColor * texture(atlas, iUv); }
