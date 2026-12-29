#version 460
// Unscaled single-sample RGBA copy. Multisampled surfaces must be resolved first.
layout(binding = 0) uniform sampler2D sourceImage;
layout(location = 0) in vec2 uv;
layout(location = 0) out vec4 color;
void main() {
    ivec2 extent = textureSize(sourceImage, 0);
    color = texelFetch(sourceImage, clamp(ivec2(uv * extent), ivec2(0), extent - 1), 0);
}
