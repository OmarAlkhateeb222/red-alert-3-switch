#version 460
layout(location = 0) out vec2 uv;
void main() {
    // A single oversize triangle avoids a diagonal seam. The texture starts at top left.
    const vec2 p[3] = vec2[3](vec2(-1, 1), vec2(3, 1), vec2(-1, -3));
    vec2 xy = p[gl_VertexID];
    gl_Position = vec4(xy, 0, 1);
    uv = xy * vec2(0.5, -0.5) + 0.5;
}
