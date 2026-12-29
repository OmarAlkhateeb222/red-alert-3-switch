"""Package the native grid program. Keep the dependent fetch path for PC comparison."""
from pathlib import Path
import re

STEM = "shader_EC5C33A4EFA29CA8"
MAPPING = bytes.fromhex("0703070c04050103140c01070207")

# Slot 94 holds five signed scaled short2s per cell. Slot 95 contains signed
# scaled short4 positions and unsigned byte4 normals per shared grid corner.
# Dynamic indices are calculated by the original vertex program.
TABLES = """
layout(std140,binding=3) uniform PatchTables { uvec4 patchWords[544]; };
uint wordAt(int i) { return patchWords[i >> 2][i & 3]; }
vec2 shortPair(uint x) {
    return vec2(bitfieldExtract(int(x),0,16), bitfieldExtract(int(x),16,16));
}
vec4 cellWord(int base,int field) {
    return vec4(shortPair(wordAt(base+field)),0.,1.);
}
"""


def specialize(source, mapping):
    if mapping != MAPPING:
        raise ValueError("Unexpected terrain input map")
    source, count = re.subn(r"^layout\(location = \d\) in vec4 in_\d;[^\n]*\n", "", source, flags=re.M)
    if count != 7:
        raise ValueError("Expected seven terrain attributes")
    def replace(needle, replacement):
        nonlocal source
        if source.count(needle) != 1:
            raise ValueError("Unexpected terrain translation near " + needle)
        source = source.replace(needle, replacement)

    replace("void main() {", TABLES + "\nvoid main() {")
    replace("vec4 r0 = vec4(0.0);", "vec4 r0 = vec4(float(uint(gl_VertexID) + patchWords[543].w),0.,0.,0.);")
    before = "r7.x = vsel(in_0,"
    replace(before, """int cell = clamp(int(floor(r0.x)),0,255)*5;
  vec4 in_0 = cellWord(cell,0);
  vec4 in_1 = cellWord(cell,1);
  vec4 in_2 = cellWord(cell,2);
  vec4 in_3 = cellWord(cell,3);
  vec4 in_4 = cellWord(cell,4);
  """ + before)
    before = "r1.x = vsel(in_5,"
    replace(before, """int corner = 1280 + clamp(int(floor(r0.w)),0,288)*3;
  vec4 in_5 = vec4(shortPair(wordAt(corner)),shortPair(wordAt(corner+1)));
  uint normalBits = wordAt(corner+2);
  vec4 in_6 = vec4(uvec4(normalBits,normalBits>>8,normalBits>>16,normalBits>>24) & uvec4(255u));
  """ + before)
    return source


def generate(shaders):
    import presentation
    mapping = (shaders / (STEM + ".gmap")).read_bytes()
    if mapping != MAPPING:
        raise ValueError("Unexpected terrain input map")
    vertex = presentation.SOURCE / "terrain_grid.vert"
    presentation.compile_dksh("uam", vertex, "vert", shaders / (STEM + ".gvert.dksh"))
