#version 460
layout(location=0) in vec4 waves;
layout(location=1) in vec4 foamUV;
layout(location=2) in vec3 surface;
layout(location=3) in vec4 lightClip;
layout(location=4) flat in vec2 projection;
layout(location=5) flat in vec3 vertical;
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
layout(binding=6) uniform sampler2D mirrorMap;
layout(binding=7) uniform sampler2D wakeMap;
layout(binding=8) uniform sampler2D movingShadows;
layout(location=6) in vec3 mirrorUV;
layout(location=7) in vec3 wakeUV;

bool inside(vec3 p) {
    return p.z>1e-6 && all(greaterThanEqual(p.xy,vec2(0.))) && all(lessThanEqual(p.xy,p.zz));
}

// Reflect visible geometry from the existing pre-water snapshot. Project
// the view ray mirrored about the water plane instead of flipping the
// screen around a fixed horizon. Three depth probes, at most one color tap.
vec4 localReflection(vec2 screen,vec2 size,float height,vec2 ripple) {
    float z=gl_FragCoord.z-projection.x;
    if (!(height>1. && height<1e6) || abs(projection.y)<1e-5 || abs(z)<1e-6)
        return vec4(0.);
    float invW=gl_FragCoord.w;
    vec2 slope=(vertical.xy-(2.*screen-1.)*vertical.z)*invW;
    float dw=1./height+2.*vertical.z*invW;
    // At elevation h the reflected point is the original view ray
    // extended by h/height, then raised by 2h in world space.
    for (int i=0;i<3;++i) {
        float h=i==0 ? 6. : (i==1 ? 18. : 42.);
        float w=1.+h*dw;
        if (w<.5) break;
        vec2 uv=screen+slope*(h/w)+ripple*min(h*.0008,.016);
        vec2 edge=min(uv,1.-uv)*size;
        float margin=min(edge.x,edge.y);
        if (margin<.5) break;
        // z-a = b/W. The ratio is independent of the depth convention.
        float d=texelFetch(floorZ,ivec2(uv*size),0).r;
        float hit=(d-projection.x)*w/z-1.;
        if (hit>=0.) {
            float weight=(1.-smoothstep(.05,.16,hit))*smoothstep(.5,3.,margin);
            return vec4(textureLod(scene,uv,0.).rgb,weight);
        }
    }
    return vec4(0.);
}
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
    float wake=0.;
#ifdef WATER_SKY
    if (water.w>=2. && inside(wakeUV)) {
        vec3 trail=textureLod(wakeMap,wakeUV.xy/wakeUV.z,0.).rgb;
        wake=clamp(trail.b+.36*max(trail.r,trail.g),0.,1.);
        normal=normalize(normal+vec3(.32*(trail.r-trail.g),.13*wake*swell.y,0.));
    }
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
    vec4 underside=texelFetch(scene,ivec2(gl_FragCoord.xy),0);
    vec3 base=underside.rgb;
    bool hull=abs(underside.a-1./255.)<.5/255.;
    vec3 bent=texture(scene,refractUV).rgb;
    // Suppress distortion across foreground units or the skyline.
    seabed=hull ? base : mix(base,bent,1.-smoothstep(.10,.30,length(base-bent)));
    // Advance crests down the depth gradient, towards the sand. Derive
    // their phase from the same world coordinates across all four patches.
    if (!hull && depth<24.) {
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
        if (all(greaterThanEqual(q,vec3(0.))) && all(lessThanEqual(q,vec3(1.)))) {
            float z=1.;
            if ((int(water.z)&1)!=0) z=texelFetch(shadows,ivec2(q.xy*1023.),0).r;
#ifdef WATER_SKY
            if (water.z>=2.) z=min(z,texelFetch(movingShadows,ivec2(q.xy*1023.),0).r);
#endif
            shadow=mix(.60,1.,step(q.z-.0005,z));
        }
    }
#endif
    vec3 deep=vec3(.015,.17,.30), shallow=vec3(.065,.56,.57);
    vec3 sea=mix(shallow,deep,1.-exp2(-depth*.028));
    sea*=1.+.33*normal.x+.18*normal.y+.035*swell.x;
    sea=mix(seabed,sea,clamp(1.-exp2(-depth*.067),.13,.98));
#ifdef WATER_SKY
    // Retain a sky response at the steep camera angles used in gameplay.
    // The guest can bind a cleared environment while its sky pass is unavailable.
    vec3 env=clamp(texture(environment,r).rgb,0.,8.);
    float grazing=1.-facing;
    float glint=max(0.,dot(r,normalize(vec3(.32,.53,.79))));
    glint*=glint;
    glint*=glint;
    glint*=glint;
    glint*=glint;
    float horizon=1.-clamp(r.z,0.,1.);
    vec3 ambient=sky*(.17+.33*horizon);
    vec3 shine=(max(env*env,ambient)*(.14+1.35*grazing*grazing)
                +glint*(.11+.92*glint*glint*glint))*sun;
    vec3 lit=sea+(1.-sea)*shine/(1.+shine);
    // A submitted mirror pass can cover just a few models. Test coverage
    // per pixel so holes still reflect nearby piers and shoreline geometry.
    vec4 image=vec4(0.);
    if ((int(water.w)&1)!=0 && inside(mirrorUV)) {
        vec2 uv=mirrorUV.xy/mirrorUV.z+.009*normal.xy;
        image=textureLod(mirrorMap,clamp(uv,0.,1.),0.);
    }
    if (image.a>0.) {
        // Linear filtering against transparent black already weights RGB.
        lit+=(image.rgb-lit*image.a)*(.57+.23*grazing);
    } else {
        vec4 local=localReflection(screen,size,toEye.z,normal.xy);
        lit=mix(lit,local.rgb,local.a*(.33+.32*grazing));
    }
    foam=max(foam,wake*(.76+.18*swell.x));
#else
    float glint=pow(max(0.,dot(r,normalize(vec3(.32,.53,.79)))),92.);
    float fresnel=.12+.72*(1.-facing)*(1.-facing);
    vec3 lit=mix(sea,sky,fresnel)+sun*glint*.62;
#endif
#ifdef WATER_COAST
    // Keep the model visible through the surface, including under its own wake.
    if (hull) {
        float amount=1.-exp2(-min(depth,160.)*.019);
        vec3 submerged=mix(base*vec3(.55,.85,.94),vec3(.015,.20,.31),.20+.76*amount);
        lit=mix(submerged,lit,.09+.14*amount);
        foam=min(foam,.08);
    }
#endif
    color=vec4(shadow*mix(lit,vec3(.88,.96,1.)*sun,foam),
#ifdef WATER_COAST
               .98);
#else
               .83);
#endif
}
