#version 460
layout(location = 0) in vec2 uv;
layout(binding = 0) uniform sampler2D luma;
layout(binding = 1) uniform sampler2D chromaU;
layout(binding = 2) uniform sampler2D chromaV;
layout(std140, binding = 0) uniform Conversion { vec4 red; vec4 green; vec4 blue; };
layout(location = 0) out vec4 color;
void main() {
    vec4 sampleYuv = vec4(texture(luma, uv).r, texture(chromaU, uv).r, texture(chromaV, uv).r, 1.0);
    color = vec4(dot(red, sampleYuv), dot(green, sampleYuv), dot(blue, sampleYuv), 1.0);
}
