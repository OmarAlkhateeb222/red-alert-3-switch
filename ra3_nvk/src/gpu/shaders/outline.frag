#version 460
layout(binding=0) uniform usampler2D ids;
layout(binding=1) uniform sampler2D sceneDepth;
layout(binding=2) uniform sampler2D shroud;
layout(std140,binding=0) uniform Highlights { uvec4 colors[64]; };
layout(std140,binding=1) uniform View { vec4 mapX,mapY,mapW,enabled; };
layout(location=0) out vec4 color;

uint highlight(ivec2 p) {
    uint id=texelFetch(ids,clamp(p,ivec2(0),textureSize(ids,0)-1),0).r;
    return colors[id>>2u][id&3u];
}
void main() {
    ivec2 p=ivec2(gl_FragCoord.xy);
    float visibility=1.;
    if (enabled.y>.5) {
        vec2 ndc=gl_FragCoord.xy/vec2(textureSize(sceneDepth,0))*vec2(2.,-2.)+vec2(-1.,1.);
        vec4 clip=vec4(ndc,texelFetch(sceneDepth,p,0).r,1.);
        float w=dot(mapW,clip);
        if (w>0.) {
            vec2 uv=vec2(dot(mapX,clip),dot(mapY,clip))/w;
            // The extra scenery around a map must never sample a visible
            // edge texel or inherit an outline from the playable side.
            bool inside=all(greaterThanEqual(uv,vec2(0.))) && all(lessThanEqual(uv,vec2(1.)));
            visibility=inside ? textureLod(shroud,uv,0.).r : 0.;
            if (visibility==0.) { color=vec4(0.,0.,0.,1.); return; }
        }
    }
    if (enabled.x>.5 && highlight(p)==0u) {
        uint edge=max(max(highlight(p+ivec2(-1,0)),highlight(p+ivec2(1,0))),
                      max(highlight(p+ivec2(0,-1)),highlight(p+ivec2(0,1))));
        if (edge!=0u) { color=unpackUnorm4x8(edge); return; }
    }
    if (visibility>=1.) discard;
    // Match the terrain shader's RGB multiplication in the composite pass.
    color=vec4(0.,0.,0.,1.-visibility);
}
