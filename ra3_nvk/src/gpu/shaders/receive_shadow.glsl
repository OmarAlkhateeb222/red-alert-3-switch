layout(location=6) in vec4 light;
layout(binding=1) uniform sampler2D shadowMap;
layout(std140,binding=1) uniform Sys {
    vec4 ndc_scale; vec4 ndc_offset; vec4 alpha; uvec4 bools[2]; uvec4 loops[8];
};
float sunlight() {
    if (alpha.w<0.5 || light.w<=0.00001) return 1.0;
    vec3 p=light.xyz/light.w;
    if (any(lessThan(p,vec3(0.0))) || any(greaterThan(p,vec3(1.0)))) return 1.0;
    // Compare before filtering to avoid averaging the caster and clear depth.
    vec2 coord=p.xy*1024.0-0.5;
    ivec2 a=clamp(ivec2(floor(coord)),ivec2(0),ivec2(1022));
    vec4 taps=vec4(texelFetch(shadowMap,a,0).x,
                   texelFetch(shadowMap,a+ivec2(1,0),0).x,
                   texelFetch(shadowMap,a+ivec2(0,1),0).x,
                   texelFetch(shadowMap,a+ivec2(1,1),0).x);
    vec4 lit=step(vec4(p.z-0.0005),taps);
    vec2 rows=mix(lit.xz,lit.yw,fract(coord.x));
    return mix(0.57,1.0,mix(rows.x,rows.y,fract(coord.y)));
}
