#version 460
layout(location=0) in vec4 uv;
layout(binding=0) uniform sampler2D diffuse;
#ifdef TRACKS
layout(std140,binding=1) uniform Sys {
    vec4 ndc_scale, ndc_offset, alpha;
    uvec4 bools[2], loops[8];
};
#endif
#if defined(FLASH)
layout(location=1) in vec4 maskUV;
layout(location=3) in vec4 tint;
#elif defined(PARTICLE) || defined(DISTORT)
layout(location=3) in vec4 nextFrame;
#ifdef DISTORT
layout(location=7) in vec4 tint;
#else
layout(location=6) in vec4 tint;
#endif
#elif defined(TRAIL)
layout(location=2) in vec4 tint;
#else
layout(location=1) in vec4 tint;
#endif
layout(location=0) out vec4 color;
void main() {
    vec4 texel=texture(diffuse,uv.xy);
#ifdef TRACKS
    if (alpha.w>1.) {
        // TerrainTracks uses c255.x = 2.2 on the gamma-corrected variant.
        // Mirror the left band's coverage, retaining the strip's vertex fade.
        if (all(equal(textureSize(diffuse,0),ivec2(32)))) {
            vec4 pair=texture(diffuse,vec2(1.-uv.x,uv.y));
            texel.rgb=(texel.rgb*texel.a+pair.rgb*pair.a)/max(texel.a+pair.a,1e-5);
            float intensity=dot(clamp(tint.rgb,0.,1.),vec3(.299,.587,.114));
            float coverage=uv.x>.5 ? pair.a : texel.a;
            color=vec4(pow(texel.rgb,vec3(alpha.w))*intensity,coverage*tint.a);
            return;
        }
        texel.rgb=pow(texel.rgb,vec3(alpha.w));
    }
#endif
#if defined(FLASH)
    // Two coordinates in the same atlas shape the flash.
    texel*=texture(diffuse,maskUV.xy);
    color=vec4(texel.rgb*tint.rgb,texel.a);
#else
#if defined(PARTICLE) || defined(DISTORT)
    // Use the adjacent animation cell in the diffuse atlas. The separate
    // distortion field and scene-depth fade are not sampled in this pass.
    texel=mix(texel,texture(diffuse,nextFrame.xy),clamp(nextFrame.z,0.0,1.0));
#endif
    color=texel*tint;
#endif
}
