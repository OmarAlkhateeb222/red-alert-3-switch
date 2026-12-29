#version 460
#include "receive_shadow.glsl"
// The second terrain pass fades road and ground detail with vertex alpha.
layout(location=0) in vec4 uv;
layout(location=7) in vec4 tint;
layout(binding=0) uniform sampler2D diffuse;
layout(location=0) out vec4 color;
void main() {
    vec4 texel=texture(diffuse,uv.xy);
    float opacity=clamp(texel.a*tint.a,0.0,1.0);
    if (opacity==0.0) discard;
    color=vec4(texel.rgb*sunlight(),opacity);
}
