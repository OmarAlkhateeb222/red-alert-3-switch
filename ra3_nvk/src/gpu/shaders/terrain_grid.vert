#version 460
layout(location=0) in vec4 position;
layout(location=1) in vec4 base;
layout(location=2) in vec4 detail;
layout(std140,binding=0) uniform Consts { vec4 c[256]; };
layout(std140,binding=1) uniform Sys {
    vec4 ndc_scale; vec4 ndc_offset; vec4 alpha; uvec4 bools[2]; uvec4 loops[8];
};
layout(location=0) out vec4 tile;
layout(location=1) out vec4 neighbors;
layout(location=6) out vec4 light;
void main() {
    vec4 clip=vec4(dot(c[119],position),dot(c[120],position),
                   dot(c[121],position),dot(c[122],position));
    gl_Position=vec4(clip.xyz*ndc_scale.xyz+ndc_offset.xyz*clip.w,clip.w);
    tile=base;
    neighbors=detail;
    light=vec4(dot(c[113],position),dot(c[114],position),
               dot(c[115],position),dot(c[116],position));
}
