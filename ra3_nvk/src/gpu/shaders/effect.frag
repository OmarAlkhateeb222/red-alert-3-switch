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
layout(binding=1) uniform sampler2D adjacent;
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
vec4 unmatte(vec4 texel) {
    // Some fire atlases store black margins with opaque alpha. Clear the
    // matte before blending animation cells. Preserve translucent smoke.
    float peak=max(texel.r,max(texel.g,texel.b));
    if (texel.a>=.995 && peak<.055) texel*=smoothstep(.006,.055,peak);
    return texel;
}
void main() {
    vec4 texel=texture(diffuse,uv.xy);
#ifdef WAKE
    // The ocean disturbance atlas encodes displacement in RG and the
    // foamy crest in B. Keep its original lifetime fade and footprint.
    color=vec4(texel.rgb*clamp(tint.a,0.,1.),0.);
    return;
#endif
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
    texel=unmatte(texel*texture(diffuse,maskUV.xy));
    color=vec4(texel.rgb*tint.rgb,texel.a);
#else
#if defined(PARTICLE) || defined(DISTORT)
    texel=mix(unmatte(texel),unmatte(texture(adjacent,nextFrame.xy)),clamp(nextFrame.z,0.0,1.0));
#elif defined(SPRITE) || defined(TRAIL)
    texel=unmatte(texel);
#endif
    color=texel*tint;
#endif
}
