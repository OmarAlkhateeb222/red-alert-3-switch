#version 460
layout(location=0) in vec4 uv;
layout(location=1) in vec4 lightDepth;
layout(binding=0) uniform sampler2D diffuse;
layout(std140,binding=1) uniform Sys {
    vec4 ndc_scale; vec4 ndc_offset; vec4 alpha; uvec4 bools[2]; uvec4 loops[8];
};
layout(location=0) out float depth;
void main() {
    if (alpha.x>0.5 && texture(diffuse,uv.xy).a<alpha.z) discard;
    // The light vertex program exports its unmodified Z/W here. Hardware
    // depth uses the reverse viewport transform separately.
    depth=lightDepth.x;
}
