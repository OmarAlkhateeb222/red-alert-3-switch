layout(location=6) in vec4 light;
layout(binding=1) uniform sampler2D shadowMap;
layout(binding=2) uniform sampler2D movingMap;
layout(std140,binding=1) uniform Sys {
    vec4 ndc_scale; vec4 ndc_offset; vec4 alpha; uvec4 bools[2]; uvec4 loops[8];
};
float coverage(sampler2D map,vec3 p,float size) {
    // Compare before filtering to avoid averaging the caster and clear depth.
    vec2 uv=clamp(p.xy,vec2(.5/size),vec2(1.-.5/size));
    vec2 coord=uv*size-.5;
    vec4 taps=textureGather(map,uv,0).wzxy;
    vec4 lit=step(vec4(p.z-0.0005),taps);
    vec2 rows=mix(lit.xz,lit.yw,fract(coord.x));
    return mix(rows.x,rows.y,fract(coord.y));
}
float sunlight() {
    if (alpha.w<0.5 || light.w<=0.00001) return 1.0;
    vec3 p=light.xyz/light.w;
    if (any(lessThan(p,vec3(0.0))) || any(greaterThan(p,vec3(1.0)))) return 1.0;
    float lit=1.;
    if ((int(alpha.w)&1)!=0) lit=coverage(shadowMap,p,1024.);
    if (alpha.w>=2.) lit=min(lit,coverage(movingMap,p,512.));
    return mix(0.57,1.,lit);
}
