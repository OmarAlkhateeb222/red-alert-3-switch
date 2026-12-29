#version 460
#include "receive_shadow.glsl"
layout(location=0) in vec4 tile;
layout(location=1) in vec4 neighbors;
layout(binding=0) uniform sampler2D diffuse;
layout(location=0) out vec4 color;
void main() {
    vec3 a=texture(diffuse,tile.xy).rgb;
    vec3 b=texture(diffuse,neighbors.xy).rgb;
    vec3 c=texture(diffuse,neighbors.wz).rgb;
    color=vec4(sunlight()*mix(mix(a,b,clamp(tile.w,0.,1.)),c,clamp(tile.z,0.,1.)),1.);
}
