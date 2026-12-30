#version 460
// Fallback for an unresolved noise or visibility texture. The vertex
// program still supplies the animated path and endpoints of the beam.
layout(location=0) in vec4 a;
layout(location=1) in vec4 b;
layout(binding=0) uniform sampler2D diffuse;
layout(std140,binding=0) uniform Consts { vec4 c[256]; };
layout(std140,binding=1) uniform Sys { vec4 scale, offset, alpha; };
layout(location=0) out vec4 color;
void main() {
    vec4 tint=alpha.w==1. ? a : alpha.w==3. ? vec4(1.) : c[11];
    if (alpha.w==2.) tint=vec4(c[0].rgb,1.);
    vec4 texel=texture(diffuse,alpha.w==1. ? b.xy : a.xy);
    if (texel.a<=0. || max(texel.r,max(texel.g,texel.b))<=0.) discard;
    color=texel*tint;
}
