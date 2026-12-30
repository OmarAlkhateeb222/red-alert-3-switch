#version 460
layout(location=0) in vec4 grid;
layout(std140,binding=0) uniform Consts { vec4 c[256]; };
layout(std140,binding=1) uniform Sys {
    vec4 ndc_scale, ndc_offset, alpha;
    uvec4 bools[2], loops[8];
    vec4 water, eye, sunlight;
};
layout(std140,binding=2) uniform VFetch { ivec4 vswz[32]; };
layout(location=0) out vec4 waves;
layout(location=1) out vec4 foamUV;
layout(location=2) out vec3 surface;
layout(location=3) out vec4 lightClip;
layout(location=4) flat out vec2 projection;
layout(location=5) flat out vec3 vertical;
layout(location=6) out vec3 mirrorUV;
layout(location=7) out vec3 wakeUV;

float pick(vec4 v,int s) { return s<4 ? v[s] : float(s-4); }
void main() {
    // The two ocean programs use different patch constants. Retain the map's
    // plane and camera without reading the unbound wave-height vertex texture.
    vec2 p=vec2(pick(grid,vswz[0].y),pick(grid,vswz[0].x));
    vec4 world=vec4(dot(c[PATCH_BASE].xy,p)+c[PATCH_BASE].w,
                    dot(c[PATCH_BASE+1].xy,p)+c[PATCH_BASE+1].w,
                    dot(c[PATCH_BASE+2].xy,p)+c[PATCH_BASE+2].w,1.);
    // The host supplies the two auxiliary cameras in otherwise unused
    // constants. Sample both on the undisturbed plane across patch seams.
    mirrorUV=vec3(dot(c[90],world),dot(c[91],world),dot(c[92],world));
    wakeUV=vec3(dot(c[93],world),dot(c[94],world),dot(c[95],world));
    float t=water.x;
    // Small continuous swells in place of the unavailable displacement pass.
    // Keep them in world space so adjacent ocean patches share the same edge.
    float swell=sin(dot(world.xy,vec2(.019,.028))+9.*t)
               +.42*sin(dot(world.xy,vec2(-.047,.021))-14.*t);
    world.z+=.42*swell;
    surface=world.xyz;
    vec4 clip=vec4(dot(c[119],world),dot(c[120],world),dot(c[121],world),dot(c[122],world));
    gl_Position=vec4(clip.xyz*ndc_scale.xyz+ndc_offset.xyz*clip.w,clip.w);
    lightClip=vec4(dot(c[113],world),dot(c[114],world),dot(c[115],world),dot(c[116],world));
    // Projected depth = a + b / clip.w. Recover camera-space distances
    // irrespective of whether the viewport uses forward or reversed depth.
    float ww=dot(c[122].xyz,c[122].xyz);
    float a=dot(c[121].xyz,c[122].xyz)/max(ww,1e-8);
    projection=vec2(a*ndc_scale.z+ndc_offset.z,(c[121].w-a*c[122].w)*ndc_scale.z);
    // Clip-space change per world unit of elevation. The captured scene
    // starts at the upper left, so its Y axis runs down the screen.
    vertical=vec3((vec2(c[119].z,c[120].z)*ndc_scale.xy+ndc_offset.xy*c[122].z)
                  *vec2(1.,-1.),c[122].z);
    // The Xbox ocean packs two opposing rotated ripple coordinates into o1.
    const vec2 axis=vec2(.00143397413,.0020478568);
    vec2 x=world.x*axis, y=world.y*axis;
    waves=vec4(x.x+y.y,y.x-x.y,x.x-y.y,y.x+x.y);
    float phase=t/6.2831853;
    vec2 drift=vec2(3.,2.)*phase;
    foamUV=world.xyxy*vec4(.005,.005,.004,.004)+vec4(phase,0.,-phase,0.);
#if PATCH_BASE == 124
    float time=c[127].x;
    float speed=c[17].x, spread=c[18].x;
    if (abs(time)<1e6 && abs(speed)>0.0001 && abs(speed)<100. && abs(spread)<10.)
        drift=.015*time*speed*vec2(1.+spread,1.-spread);
    vec2 scale=vec2(.005,.004)*vec2(c[14].x,c[15].x);
    if (all(greaterThan(scale,vec2(.00001))) && all(lessThan(scale,vec2(.2))) &&
        abs(time)<1e6 && abs(c[16].x)<100.)
        foamUV=world.xyxy*scale.xxyy+vec4(1.,0.,-1.,0.)*(time*.011*c[16].x);
#endif
    waves.xz+=drift;
}
