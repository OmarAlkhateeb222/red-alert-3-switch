#version 460
layout(binding = 0) uniform sampler2D frame;
layout(location = 0) in vec2 uv;
layout(location = 0) out vec4 color;

#ifdef FXAA
// Contrast-adaptive directional filter. The overlay is composited in a separate pass.
float luminance(vec3 c) { return dot(c, vec3(0.299, 0.587, 0.114)); }
vec3 sampleAt(vec2 p) { return textureLod(frame, p, 0.0).rgb; }
vec3 filterEdges(vec3 center) {
    vec2 stepUV = 1.0 / vec2(textureSize(frame, 0));
    float a = luminance(sampleAt(uv - stepUV));
    float b = luminance(sampleAt(uv + vec2(stepUV.x, -stepUV.y)));
    float c = luminance(sampleAt(uv + vec2(-stepUV.x, stepUV.y)));
    float d = luminance(sampleAt(uv + stepUV));
    float l = luminance(center);
    float lo = min(l, min(min(a,b), min(c,d)));
    float hi = max(l, max(max(a,b), max(c,d)));
    if (hi - lo < max(0.04, 0.125 * hi)) return center;
    vec2 along = vec2(c+d-a-b, a+c-b-d);
    vec2 span = clamp(along / (min(abs(along.x), abs(along.y)) + max(0.008, (a+b+c+d)*0.03125)), -6.0, 6.0) * stepUV;
    vec3 mid = (sampleAt(uv - span/6.0) + sampleAt(uv + span/6.0)) * 0.5;
    vec3 wide = mid * 0.5 + (sampleAt(uv - span*0.5) + sampleAt(uv + span*0.5)) * 0.25;
    float value = luminance(wide);
    return value < lo || value > hi ? mid : wide;
}
#endif

void main() {
    vec3 rgb = texture(frame, uv).rgb;
#ifdef FXAA
    rgb = filterEdges(rgb);
#endif
    color = vec4(rgb, 1.0);
}
