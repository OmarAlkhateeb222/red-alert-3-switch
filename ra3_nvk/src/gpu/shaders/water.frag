#version 460
layout(location=0) in vec4 waves;
layout(location=1) in vec4 foamUV;
layout(location=2) in vec3 surface;
layout(location=3) in vec4 lightClip;
layout(location=4) flat in vec2 projection;
layout(std140,binding=1) uniform Sys {
    vec4 ndc_scale, ndc_offset, alpha;
    uvec4 bools[2], loops[8];
    vec4 water, eye, sunlight;
};
#ifdef WATER_DETAIL
layout(binding=0) uniform sampler2D ripples;
#endif
#ifdef WATER_COAST
layout(binding=1) uniform sampler2D foamMap;
layout(binding=2) uniform sampler2D scene;
layout(binding=3) uniform sampler2D floorZ;
layout(binding=4) uniform sampler2D shadows;
#ifdef WATER_SKY
layout(binding=5) uniform samplerCube environment;
#endif
float waterDepth(float z) {
    if (abs(projection.y)<.00001) return abs(z-gl_FragCoord.z)*500.;
    return abs(projection.y)*abs(z-gl_FragCoord.z)/
           max(abs((z-projection.x)*(gl_FragCoord.z-projection.x)),1e-10);
}
#endif
layout(location=0) out vec4 color;
void main() {
    vec2 swell=vec2(sin(dot(surface.xy,vec2(.019,.028))+9.*water.x),
                    sin(dot(surface.xy,vec2(-.047,.021))-14.*water.x));
    vec3 normal=normalize(vec3(.12*swell,1.));
#ifdef WATER_DETAIL
    vec3 n=texture(ripples,waves.xy).rgb+texture(ripples,waves.zw).rgb-1.;
    normal=normalize(vec3(n.xy+.025*swell,max(.15,n.z+.01)));
#endif
    vec3 toEye=eye.xyz-surface;
    vec3 v=toEye.z>1. && dot(toEye,toEye)<1e12 ? normalize(toEye) : vec3(0.,-.6,.8);
    vec3 sun=all(greaterThan(sunlight.rgb,vec3(.01))) && all(lessThan(sunlight.rgb,vec3(5.)))
        ? clamp(sunlight.rgb,vec3(.5),vec3(1.5)) : vec3(1.);
    vec3 r=reflect(-v,normal);
    float facing=clamp(dot(normal,v),0.,1.);
    vec3 sky=vec3(.43,.68,.83);
    float depth=50., shadow=1., foam=0.;
    vec3 seabed=vec3(.17,.48,.48);
#ifdef WATER_COAST
    vec2 size=vec2(textureSize(scene,0));
    vec2 screen=gl_FragCoord.xy/size;
    depth=waterDepth(texelFetch(floorZ,ivec2(gl_FragCoord.xy),0).r);
    vec2 bend=normal.xy*vec2(.024,.043)*smoothstep(.5,24.,depth);
    vec2 refractUV=clamp(screen+bend,.5/size,1.-.5/size);
    vec3 base=texture(scene,screen).rgb;
    vec3 bent=texture(scene,refractUV).rgb;
    // Suppress distortion across foreground units or the skyline.
    seabed=mix(base,bent,1.-smoothstep(.10,.30,length(base-bent)));
    // Advance crests down the depth gradient, towards the sand. Derive
    // their phase from the same world coordinates across all four patches.
    if (depth<24.) {
        vec2 f=textureLod(foamMap,foamUV.xy,0.).rg*textureLod(foamMap,foamUV.zw,0.).rg;
        float froth=water.y>.5 ? dot(f,vec2(.5)) : .35+.22*swell.x;
        float phase=depth*.0625+water.x*(20./6.2831853)+dot(swell,vec2(.054,.027))+.09*froth;
        float front=fract(phase+.2)-.2;
        float crest=smoothstep(-.09,0.,front)*(1.-smoothstep(0.,.15,front));
        float wash=smoothstep(0.,.10,front)*(1.-smoothstep(.10,.51,front));
        float shore=1.-smoothstep(1.,7.+1.5*swell.y,depth);
        float surf=(.78*crest+.32*wash)*(1.-smoothstep(12.,24.,depth));
        foam=mix(surf,.78+.14*crest,shore)*(.56+.44*smoothstep(.01,.92,froth));
    }
    if (water.z>.5 && lightClip.w>1e-5) {
        vec3 q=lightClip.xyz/lightClip.w;
        if (all(greaterThanEqual(q,vec3(0.))) && all(lessThanEqual(q,vec3(1.))))
            shadow=mix(.60,1.,step(q.z-.0005,texelFetch(shadows,ivec2(q.xy*1023.),0).r));
    }
#ifdef WATER_SKY
    // Sample the map's linear HDR sky. Bound highlights without flattening
    // the reflected clouds into a solid band at grazing angles.
    vec3 reflection=clamp(texture(environment,r).rgb,0.,8.)*sun;
    sky=mix(sky,reflection/(.65+.55*reflection),.84);
#endif
#endif
    float glint=pow(max(0.,dot(r,normalize(vec3(.32,.53,.79)))),92.);
    vec3 deep=vec3(.015,.17,.30), shallow=vec3(.065,.56,.57);
    vec3 sea=mix(shallow,deep,1.-exp2(-depth*.028));
    sea*=1.+.33*normal.x+.18*normal.y+.035*swell.x;
    sea=mix(seabed,sea,clamp(1.-exp2(-depth*.067),.13,.98));
    float fresnel=.12+.72*(1.-facing)*(1.-facing);
    vec3 lit=mix(sea,sky,fresnel)+sun*glint*.62;
    color=vec4(shadow*mix(lit,vec3(.88,.96,1.)*sun,foam),
#ifdef WATER_COAST
               .98);
#else
               .83);
#endif
}
