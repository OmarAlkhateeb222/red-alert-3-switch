#version 460
// Opaque casters need only the original light-space Z/W.
layout(location=1) in vec4 lightDepth;
layout(location=0) out float depth;
void main() {
    depth=lightDepth.x;
}
