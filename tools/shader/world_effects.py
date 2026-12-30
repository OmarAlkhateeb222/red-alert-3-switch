"""Prepare identical world fragment inputs for desktop tests and Switch packaging."""
from pathlib import Path
import re
import struct

SOURCE = Path(__file__).resolve().parents[2] / "ra3_nvk/src/gpu/shaders"


def constant_pages(source):
    """Find 256-byte pages touched by literal accesses in the generic translator's output."""
    declaration = "layout(std140, binding = 0) uniform Consts { vec4 c[256]; };"
    if (source.count(declaration) != 1 or source.count("#") != 1 or
            not source.startswith("#version 460\n") or "\\" in source):
        return 0xffff
    body = source.replace(declaration, "")
    # In the translator's multiply-add helpers, c is a local parameter.
    # Ignore only these complete definitions, never an arbitrary use of c.
    body = re.sub(r"^(vec4|float) xmads?\(\1 a, \1 b, \1 c\) \{ return a \* b \+ c; \}$",
                  "", body, flags=re.MULTILINE)
    # Any other use of the array (including relative bone addresses)
    # requires the entire bank. Never infer a limit from one frame.
    mask = 0
    for token in re.finditer(r"\bc\b", body):
        index = re.match(r"\[(0|[1-9][0-9]{0,2})\]", body[token.end():])
        if not index or int(index[1]) >= 256:
            return 0xffff
        mask |= 1 << (int(index[1]) // 16)
    return mask


def annotate_maps(host, shaders, scratch):
    """Attach footprints only to exact matches of the packaged vertex programs."""
    import presentation
    verified = 0
    check = scratch / "verify.dksh"
    for mapping in shaders.glob("*.gmap"):
        source = host / (mapping.stem + ".gvert.glsl")
        if not source.is_file():
            continue
        mask = constant_pages(source.read_text(encoding="utf-8"))
        if mask == 0xffff:
            continue
        # Custom vertex replacements and stale host sources must not inherit
        # assumptions about the original translation.
        presentation.compile_dksh("uam", source, "vert", check)
        if check.read_bytes() != (shaders / (mapping.stem + ".gvert.dksh")).read_bytes():
            continue
        with mapping.open("ab") as stream:
            stream.write(struct.pack("<2sHH", b"C1", mask, mask ^ 0xffff))
        verified += 1
    return verified


def ocean_vertices(folder, shaders):
    version, body = (SOURCE / "ocean.vert").read_text().split("\n", 1)
    for key, base in (("949B771EE8BB41AF", 124), ("CE973FA0556DCC08", 33)):
        stem = "shader_" + key
        if (shaders / (stem + ".gmap")).read_bytes() != bytes.fromhex("0203"):
            raise ValueError("Unexpected ocean input map for " + stem)
        dest = folder / (stem + ".gvert")
        dest.write_text(f"{version}\n#define PATCH_BASE {base}\n{body}")
        yield dest


def generate(folder):
    paths = {}
    lighting = (SOURCE / "receive_shadow.glsl").read_text()
    for name in ("surface", "terrain", "terrain_overlay", "shadow", "shadow_solid"):
        dest = folder / (name + ".frag")
        shader = (SOURCE / dest.name).read_text()
        dest.write_text(shader.replace('#include "receive_shadow.glsl"', lighting))
        paths[name] = dest
    version, body = paths["surface"].read_text().split("\n", 1)
    for name in ("infantry", "team"):
        dest = folder / (name + ".frag")
        dest.write_text(f"{version}\n#define {name.upper()}\n{body}")
        paths[name] = dest
    version, body = (SOURCE / "effect.frag").read_text().split("\n", 1)
    for name in ("tracks", "sprite", "trail", "flash", "particle", "distort", "wake"):
        dest = folder / (name + ".frag")
        dest.write_text(f"{version}\n#define {name.upper()}\n{body}")
        paths[name] = dest
    paths["beam"] = SOURCE / "beam.frag"
    paths["water"] = SOURCE / "water.frag"
    version, body = paths["water"].read_text().split("\n", 1)
    for name in ("water_detail", "water_coast", "water_sky"):
        body = f"#define {name.upper()}\n{body}"
        paths[name] = folder / (name + ".frag")
        paths[name].write_text(f"{version}\n{body}")
    return paths
