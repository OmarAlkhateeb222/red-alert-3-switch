"""Prepare identical world fragment inputs for desktop tests and Switch packaging."""
from pathlib import Path

SOURCE = Path(__file__).resolve().parents[2] / "ra3_nvk/src/gpu/shaders"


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
