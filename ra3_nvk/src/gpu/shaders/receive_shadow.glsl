layout(location=6) in vec4 light;
layout(binding=1) uniform sampler2D shadowMap;
layout(binding=2) uniform sampler2D movingMap;
layout(std140,binding=1) uniform Sys {
    vec4 ndc_scale; vec4 ndc_offset; vec4 alpha; uvec4 bools[2]; uvec4 loops[8];
};
float sunlight() {
    if (alpha.w<0.5 || light.w<=0.00001) return 1.0;
    vec3 p=light.xyz/light.w;
    if (any(lessThan(p,vec3(0.0))) || any(greaterThan(p,vec3(1.0)))) return 1.0;
    // Both maps share a projection and texel grid. Resolve the nearest
    // caster at each tap before filtering, even on adjacent silhouettes.
    vec2 uv=clamp(p.xy,vec2(.5/1024.),vec2(1.-.5/1024.));
    vec2 weight=fract(uv*1024.-.5);
    vec4 taps=vec4(1.);
    if ((int(alpha.w)&1)!=0) taps=textureGather(shadowMap,uv,0);
    if (alpha.w>=2.) taps=min(taps,textureGather(movingMap,uv,0));
    vec4 lit=step(vec4(p.z-0.0005),taps.wzxy);
    vec2 rows=mix(lit.xz,lit.yw,weight.x);
    return mix(.57,1.,mix(rows.x,rows.y,weight.y));
}
