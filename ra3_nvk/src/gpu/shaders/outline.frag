#version 460
layout(binding=0) uniform usampler2D ids;
layout(std140,binding=0) uniform Highlights { uvec4 colors[64]; };
layout(location=0) out vec4 color;

uint highlight(ivec2 p) {
    uint id=texelFetch(ids,clamp(p,ivec2(0),textureSize(ids,0)-1),0).r;
    return colors[id>>2u][id&3u];
}
void main() {
    ivec2 p=ivec2(gl_FragCoord.xy);
    if (highlight(p)!=0u) discard;
    uint edge=max(max(highlight(p+ivec2(-1,0)),highlight(p+ivec2(1,0))),
                  max(highlight(p+ivec2(0,-1)),highlight(p+ivec2(0,1))));
    if (edge==0u) discard;
    color=unpackUnorm4x8(edge);
}
