"""Translate ReXGlue text dumps with external tools and build host + Switch artifacts.

The two upstream modules stay external. Inputs are *.ucode.vert / *.ucode.frag
in named/, ps_n/ or vs_g/. For generic vertex shaders supply the matching
little-endian *.ucode.bin.vert so the output key can be checked.
"""
import argparse
from contextlib import contextmanager
import hashlib
import importlib.util
import os
from pathlib import Path
import re
import struct
import subprocess
import sys
import tempfile

import flach
import presentation
import schnell
from game_shaders import program_id
from effect_translation import translate_dump

HERE = Path(__file__).resolve().parent
DEFAULT_TOOLS = HERE.parents[2] / "deps/legobatman-recomp/tools/scripts"
# surblazer/legobatman-recomp 1f08fa20099f9bbe287e184ab2821af5afa43ee8, LF normalization.
DIGESTS = {
    "xenos2glsl": "0cc0542b3d8b47fb997c88590a11e5fdcc4fb1f4641290d47c7f4aa377b1c49c",
    "vs_generic_key": "ffb6872cc51087f4fcf13ebe8273c7c6c20e4d54f8ed63e056b19744584dddff",
}


def external(root, module):
    path = root / (module + ".py")
    source = path.read_bytes().replace(b"\r\n", b"\n")
    if hashlib.sha256(source).hexdigest() != DIGESTS[module]:
        raise ValueError(f"Unexpected upstream revision of {path}")
    spec = importlib.util.spec_from_file_location(module, path)
    result = importlib.util.module_from_spec(spec)
    exec(compile(source, str(path), "exec"), result.__dict__)
    return result


@contextmanager
def translation_mode(generic):
    flags = {"XENOS_GENERIC_FETCH": str(int(generic)), "XENOS_EXACT_MULS": "1", "XENOS_FINITE_SPECIAL": "0"}
    previous = {k: os.getenv(k) for k in flags}
    os.environ.update(flags)
    try:
        yield
    finally:
        for k, v in previous.items():
            if v is None:
                os.environ.pop(k, None)
            else:
                os.environ[k] = v


def indexed_catalog(pairs, named):
    """Explicit pairs only. Never infer shader compatibility from a filename."""
    if len(pairs) > 64 or len(set(pairs)) != len(pairs):
        raise ValueError("Expected at most 64 distinct indexed pairs")
    data = bytearray(struct.pack("<4sI", b"R3I1", len(pairs)))
    keys = {}
    for pair in pairs:
        if not re.fullmatch(r"[0-9a-fA-F]{16}:[0-9a-fA-F]{16}", pair):
            raise ValueError(f"Expected VS:PS as two 16-digit hexadecimal IDs, got {pair}")
        v, p = pair.upper().split(":")
        try:
            (vp, vs), (pp, ps) = named[v, "vert"], named[p, "frag"]
        except KeyError as err:
            raise ValueError(f"Missing named program for {pair}") from err
        attrs = vs["attributes"]
        if (len(attrs) != 2 or not 3 <= attrs[0]["slot"] < 96 or
                any(a["slot"] != attrs[0]["slot"] or a["stride_words"] != 8 or
                    a["offset_words"] != i * 4 or a["format"] != "FMT_32_32_32_32_FLOAT" or
                    a["integer"] or a["exp_adjust"] for i, a in enumerate(attrs)) or
                vs["textures"] or ps["textures"] != {"0": "2D"} or ps["colors"] != [0] or
                not set(ps["inputs"]).issubset(vs["interpolators"])):
            raise ValueError(f"Unsupported indexed layout for {pair}")
        words = []
        for stage, key, path in (("vert", v, vp), ("frag", p, pp)):
            raw = path.with_name(path.name.replace(".ucode.", ".ucode.bin.")).read_bytes()
            if not raw or len(raw) % 4 or len(raw) > 65535 * 4:
                raise ValueError(f"Invalid binary size for {path}")
            if keys.setdefault((stage, raw), key) != key:
                raise ValueError(f"Conflicting IDs for the same {stage} program")
            words.append(raw)
        data.extend(struct.pack("<QQIII", int(v, 16), int(p, 16), attrs[0]["slot"],
                                len(words[0]) // 4, len(words[1]) // 4))
        data.extend(words[0])
        data.extend(words[1])
        if len(data) > 4 * 1024 * 1024:
            raise ValueError("Indexed shader catalog exceeds 4 MiB")
    return data


def generic_catalog(base, pairs, dumps, rom, tools=DEFAULT_TOOLS):
    """Add approved three-input programs to an R3I1 catalog. Retain unbound code for matching."""
    def read_words(path, expected):
        binary = path.read_bytes()
        if not binary or len(binary)>65535*4 or len(binary)%12:
            raise ValueError(f"Invalid instruction count for {path}")
        fmt = f"{len(binary)//4}I"
        words = struct.unpack("<"+fmt,binary)
        if program_id(struct.pack(">"+fmt,*words)) != expected:
            raise ValueError(f"Program ID mismatch for {path}")
        return binary, words

    tag, count = struct.unpack_from("<4sI",base)
    if tag != b"R3I1" or not pairs or count+len(pairs)>64:
        raise ValueError("Invalid base catalog or program count")
    data = bytearray(struct.pack("<4sI",b"R3I2",count+len(pairs))) + base[8:]
    registered = set()
    templates = {}
    key_tool = external(tools,"vs_generic_key")
    for pair in pairs:
        if not re.fullmatch(r"[0-9a-fA-F]{16}:[0-9a-fA-F]{16}",pair):
            raise ValueError(f"Invalid generic shader IDs {pair}")
        v,p = pair.upper().split(":")
        vs = dumps/"vs_g"/f"shader_{v}.ucode.vert"
        ps = dumps/"ps_n"/f"shader_{p}.ucode.frag"
        raw = vs.with_suffix(".bin.vert")
        vb, words = read_words(raw,v)
        pb, _ = read_words(ps.with_suffix(".bin.frag"),p)
        key, fetches = key_tool.generic_key(words)
        slots = key_tool.fetch_slots(words)
        written = {}
        for reg, mask in fetches:
            if not mask or (written.get(reg,0) & mask):
                raise ValueError(f"Empty or overlapping vertex write in {pair}")
            written[reg] = written.get(reg,0) | mask
        if len(slots)!=3 or slots[-1]-slots[0]!=2 or len(fetches)!=3:
            raise ValueError(f"Unsupported generic vertex layout in {pair}")
        if (key,p) in registered or templates.setdefault(key,vb)!=vb:
            raise ValueError(f"Duplicate pair or inconsistent vertex template in {pair}")
        registered.add((key,p))
        with translation_mode(True):
            _, vm = translate_dump(external(tools,"xenos2glsl"),vs)
        with translation_mode(False):
            _, pm = translate_dump(external(tools,"xenos2glsl"),ps)
        stem = f"shader_{key:016X}"
        mapping = (rom/(stem+".gmap")).read_bytes()
        attrs = [(a["reg"],a["mask"]) for a in vm["attributes"]]
        if (sorted(attrs)!=sorted(fetches) or len(mapping)!=6 or list(struct.iter_unpack("BB",mapping))!=attrs or
                vm["textures"] or pm["textures"]!={"0":"2D"} or pm["colors"]!=[0] or
                not set(pm["inputs"]).issubset(vm["interpolators"])):
            raise ValueError(f"Incompatible generic shader inputs in {pair}")
        for name in (stem+".gvert.dksh",f"shader_{p}.frag.dksh"):
            if (rom/name).read_bytes()[:4]!=b"DKSH":
                raise ValueError(f"Missing compiled program {name}")
        data.extend(struct.pack("<QQIII",key,int(p,16),0xffffffff,len(vb)//4,len(pb)//4))
        data.extend(vb+pb+mapping)
        if len(data)>4*1024*1024:
            raise ValueError("Combined shader catalog exceeds 4 MiB")
    return data


def build(dumps, dest, tools, uam, pairs=(), generic_pairs=()):
    if dest.exists():
        raise FileExistsError(f"Choose a new output folder, {dest} exists")
    dest.parent.mkdir(exist_ok=True, parents=True)
    with tempfile.TemporaryDirectory(dir=dest.parent) as tmp:
        base = Path(tmp) / "stage"
        rom = base / "romfs/shaders"
        host = base / "host"
        host.mkdir(parents=True)
        presentation.build(uam, rom)
        key_tool = external(tools, "vs_generic_key")
        count = 0
        outputs = {}
        named = {}

        def emit(stem, stage, source, simplify=False, prefix=""):
            name = stem + "." + prefix + stage
            path = host / (name + ".glsl")
            if path.exists():
                if path.read_text(encoding="utf-8") != source:
                    raise ValueError(f"Conflicting shader output {name}")
                return
            path.write_text(source, encoding="utf-8", newline="\n")
            if simplify and "float frcp(" not in source:
                subprocess.run([sys.executable, "-I", "-X", "utf8", HERE / "endlich.py", path, path], check=True)
            presentation.compile_dksh(uam, path, stage, rom / (name + ".dksh"))

        emit("empty", "frag", "#version 460\nvoid main() {}\n")
        for folder, generic in (("named", False), ("ps_n", False), ("vs_g", True)):
            with translation_mode(generic):
                tr = external(tools, "xenos2glsl")
                for path in sorted((dumps / folder).glob("*.ucode.*")):
                    match = re.fullmatch(r"shader_([0-9a-fA-F]{16})\.ucode\.(vert|frag)", path.name)
                    if not match:
                        if ".bin." in path.name or ".be." in path.name:
                            continue
                        raise ValueError(f"Unrecognized dump: {path}")
                    stage = match[2]
                    if (generic and stage != "vert") or (folder == "ps_n" and stage != "frag"):
                        raise ValueError(f"Wrong shader stage in {path}")
                    glsl, meta = translate_dump(tr, path)
                    stem = "shader_" + match[1].upper()
                    prefix = ""
                    if generic:
                        raw = path.with_name(path.name.replace(".ucode.vert", ".ucode.bin.vert"))
                        key, fetches = key_tool.key_of_bin(raw)
                        attrs = [(a["reg"], a["mask"]) for a in meta["attributes"]]
                        if sorted(attrs) != sorted(fetches):
                            raise ValueError(f"Vertex input mismatch for {path}")
                        stem = f"shader_{key:016X}"
                        prefix = "g"
                    identity = (stem, prefix, stage)
                    # The same named shader can be present in both dump folders.
                    if identity in outputs:
                        if not generic and outputs[identity] != glsl:
                            raise ValueError(f"Inconsistent shader dumps: {identity}")
                        continue
                    outputs[identity] = glsl
                    if not generic:
                        named[match[1].upper(), stage] = (path, meta)
                    if generic:
                        mapping = bytes(b for pair in attrs for b in pair)
                        for target in (host, rom):
                            (target / (stem + ".gmap")).write_bytes(mapping)
                    if stage == "vert":
                        emit(stem, "vert", flach.flatten(glsl), True, prefix)
                        emit(stem, "geom", tr.geometry_glsl(meta["name"], meta["interpolators"]), prefix=prefix)
                    else:
                        emit(stem, "frag", glsl, True)
                        if "// Alpha test (RB_COLORCONTROL)" in glsl:
                            emit(stem + ".fast", "frag", schnell.convert(glsl), True)
                    count += 1
        if not count:
            raise ValueError(f"No shader dumps in {dumps}")
        if pairs or generic_pairs:
            catalog = indexed_catalog([s.upper() for s in pairs], named)
            if generic_pairs:
                catalog = generic_catalog(catalog,generic_pairs,dumps,rom,tools)
            (rom / "indexed.bin").write_bytes(catalog)
        base.rename(dest)
        return count


if __name__ == "__main__":
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument("dumps", type=Path)
    ap.add_argument("output", type=Path)
    ap.add_argument("--tools", type=Path, default=DEFAULT_TOOLS)
    ap.add_argument("--uam", default=os.getenv("UAM", "uam"))
    ap.add_argument("--indexed-pair", action="append", default=[], metavar="VS:PS",
                    help="Bind two named 16-digit IDs with matching little-endian .ucode.bin files")
    ap.add_argument("--generic-pair", action="append", default=[], metavar="VS:PS",
                    help="Pair three-input vs_g and ps_n programs by original disc ID")
    args = ap.parse_args()
    print("Translated", build(args.dumps, args.output, args.tools, args.uam,
                              args.indexed_pair, args.generic_pair), "shaders")
