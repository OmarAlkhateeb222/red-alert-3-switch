"""Check a private shader build and identify examples of unhandled Switch draws."""
import argparse
from collections import defaultdict
import json
import os
from pathlib import Path
import re
import sys


def inventory(owner, vertex_key):
    programs = owner / "programs"
    shaders = owner / "runtime-depth/romfs/shaders"
    effects = json.loads((programs / "effects.json").read_text())
    pixels = defaultdict(set)
    vertices = set()
    for name, stages in effects.items():
        for key in stages["frag"]:
            pixels[key].add(name.removesuffix(".fxo"))
        vertices.update(stages["vert"])
    if not pixels or not vertices:
        raise ValueError("Missing vertex or fragment inventory")
    layouts = {vertex_key(programs / "vs_g" / f"shader_{key}.ucode.bin.vert") for key in vertices}
    missing = []
    for key in sorted(layouts):
        path = shaders / f"shader_{key}.gmap"
        if not path.exists() or path.stat().st_size not in range(2, 33, 2):
            missing.append(path.name)
    for stage, keys in (("gvert", layouts), ("frag", pixels)):
        for key in sorted(keys):
            path = shaders / f"shader_{key}.{stage}.dksh"
            if not path.exists() or path.read_bytes()[:4] != b"DKSH":
                missing.append(path.name)
    if missing:
        raise ValueError("Missing or invalid shader files " + ", ".join(missing))
    print(f"Checked {len(effects)} effect files, {len(vertices)} vertex shaders, "
          f"{len(layouts)} vertex layouts and {len(pixels)} pixel shaders.")
    return pixels


def skipped(lines, pixels):
    for line in lines:
        if "[RA3 skip] " not in line:
            continue
        fields = dict(re.findall(r"(\w+)=([\w-]+)", line))
        if not all(k in fields for k in ("ps", "vs", "result", "primitive", "window", "mask")):
            continue
        key = fields["ps"].upper()
        names = ", ".join(sorted(pixels.get(key, ()))) or "unknown"
        yield f"{names}  {key}  {fields['result']}  {fields['window']}  " \
              f"primitive={fields['primitive']} mask={fields['mask']} vs={fields['vs']}"


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("owner", type=Path)
    parser.add_argument("--log", type=Path, help="Local ra3-scene.log from 0.26.0 or later")
    args = parser.parse_args()
    sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools/shader"))
    import build_shaders
    tools = Path(os.getenv("RA3_TRANSLATOR", build_shaders.DEFAULT_TOOLS))
    translator = build_shaders.external(tools, "vs_generic_key")
    catalog = inventory(args.owner, lambda p: f"{translator.key_of_bin(p)[0]:016X}")
    if args.log:
        with args.log.open(encoding="utf-8", errors="replace") as log:
            rows = list(skipped(log, catalog))
        print(f"Recorded {len(rows)} examples. Offscreen and depth passes may be intentional.")
        for row in rows:
            print(row)
