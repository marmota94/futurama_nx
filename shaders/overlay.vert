#version 460
// The port's overlay (src/nx/DkDevice.h Overlay*: the trainer, the perf overlay): quads in the swap chain's pixels,
// top-left origin, drawn over the presented image. Clip space as D3D's (y up), as every shader of the device.
layout(std140, binding = 2) uniform Screen {
    vec4 size;     // width, height of the swap chain image
};

layout(location = 0) in vec2 inPos;
layout(location = 1) in vec2 inUv;
layout(location = 2) in vec4 inColor;

layout(location = 0) out vec2 oUv;
layout(location = 1) out vec4 oColor;

void main() {
    oUv = inUv;
    oColor = inColor;
    gl_Position = vec4(inPos.x / size.x * 2 - 1, 1 - inPos.y / size.y * 2, 0, 1);
}
