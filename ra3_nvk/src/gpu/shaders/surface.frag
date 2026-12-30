#version 460
layout(location=0) in vec4 uv;
layout(binding=0) uniform sampler2D diffuse;
#ifdef INFANTRY
layout(location=1) in vec4 lighting;
#endif
#ifdef TEAM
layout(binding=1) uniform sampler2D maskMap;
#endif
layout(std140,binding=1) uniform SurfaceSys {
    vec4 ndc_scale;
    vec4 ndc_offset;
    vec4 alpha;
    uvec4 bools[2];
    uvec4 loops[8];
    vec4 teamColor;
    vec4 mirror;
} surface;
layout(location=0) out vec4 color;
void main() {
    vec4 texel=texture(diffuse,uv.xy);
#ifdef INFANTRY
    if ((surface.bools[1].x&1u)!=0u) {
        texel.rgb*=mix(vec3(1.0),2.0*surface.teamColor.rgb,texel.a);
        texel.a=1.0;
    }
    // The recolor mask replaces diffuse alpha only. The skinned vertex
    // program still supplies animated attachment visibility in o1.w.
    if (lighting.w<=0.0) discard;
    texel.a*=lighting.w;
#elif defined(TEAM)
    if ((surface.bools[1].x&1u)!=0u && surface.alpha.w>0.5) {
        float amount=texture(maskMap,uv.xy).b;
        texel.rgb*=mix(vec3(1.0),2.0*surface.teamColor.rgb,amount);
    }
#endif
    if (surface.alpha.x>0.5) {
        int f=int(surface.alpha.y);
        float a=texel.a, ref=surface.alpha.z;
        bool pass=f==7 || (f==1 && a<ref) || (f==2 && a==ref) || (f==3 && a<=ref) ||
                  (f==4 && a>ref) || (f==5 && a!=ref) || (f==6 && a>=ref);
        if (!pass) discard;
    }
    if (surface.mirror.x>.5) texel.a=1.;
#ifdef TEAM
    if (surface.mirror.y>.5) texel.a=1./255.;
#endif
    color=texel;
}
