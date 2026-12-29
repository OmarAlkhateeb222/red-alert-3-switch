"""Original ReXGlue-style text fixtures shared by the desktop and Switch tests."""
from pathlib import Path
import os
import json
import shutil
import struct
import sys
from tempfile import TemporaryDirectory

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tools/shader"))
import build_shaders


# Each entry gives the disc effect, the expected vertex layout and its fragment variants.
EFFECTS = (
    ("bootupscreen.fxo", "boot", "BFB98BC31BD02A6B", 0x79BE1D4F8E27D074, 30,
     bytes([1,12,1,3,0,15]), (("boot","5782B410D6BC7335",15),)),
    ("render2d.fxo", "ui", "945BB9A92589527F", 0xA09D15C344237F6B, 39,
     bytes([2,15,1,3,0,15]), (("boot","5782B410D6BC7335",15),
                              ("gray","4D6188049A87787E",18), ("opaque","CD39BB0A46381CE9",15))),
    ("terraintracks.fxo", "track", "05C32E6F83FB6F93", 0x8B85C82194E92CDF, 39,
     bytes([2,15,1,3,0,15]), (("gamma","1E377F6A4E930920",39), ("boot","5782B410D6BC7335",15))),
)


def validate_catalog(data, private):
    """Return the byte offsets of the verified disc records in the diagnostic."""
    if not private:
        if len(data)!=60 or data[:8]!=b"R3I1\x01\0\0\0":
            raise ValueError("Invalid synthetic program catalog")
        return []
    if data[:8]!=b"R3I2\x07\0\0\0":
        raise ValueError("Invalid mixed program catalog")
    offset=60
    offsets=[]
    for effect, _, _, key, nw, layout, variants in EFFECTS:
        for _, ps, np in variants:
            offsets.append(offset)
            record=struct.unpack_from("<QQIII",data,offset)
            offset+=28+4*(nw+np)
            if record!=(key,int(ps,16),0xffffffff,nw,np) or data[offset:offset+6]!=layout:
                raise ValueError("Invalid generic program record for "+effect)
            offset+=6
    if offset!=len(data):
        raise ValueError("Invalid catalog size")
    return offsets


def stage_effects(local, dest):
    """Build the private diagnostic from the verified local disc inventory."""
    from game_shaders import inventory
    system = local/"inputs/system.big"
    if not system.exists():
        system = local/"startup/switch/games/en-es/Data/system.big"
    effects, codes = inventory(system.read_bytes())
    programs = local/"programs"
    if effects != json.loads((programs/"effects.json").read_text()):
        raise ValueError("Shader inventory does not match the staged disc")

    def verify(stage, code):
        folder = "vs_g" if stage=="vert" else "ps_n"
        raw = programs/folder/f"shader_{code}.ucode.bin.{stage}"
        expected = b"".join(struct.pack("<I",w) for w, in struct.iter_unpack(">I",codes[stage,code]))
        if raw.read_bytes()!=expected:
            raise ValueError("Program does not match system.big "+code)

    tools = Path(os.getenv("RA3_TRANSLATOR",build_shaders.DEFAULT_TOOLS))
    translated = local/"translated" if (local/"translated").exists() else local/"runtime-depth"
    src, dst = translated/"romfs/shaders", dest/"romfs/shaders"
    pairs, stages = [], {}
    for effect, name, vs, key, _, layout, variants in EFFECTS:
        if effects[effect] != {"vert":[vs],"frag":[p for _,p,_ in variants]}:
            raise ValueError("Unknown disc layout for "+effect)
        verify("vert",vs)
        stem = f"shader_{key:016X}"
        if (src/(stem+".gmap")).read_bytes()!=layout:
            raise ValueError("Unexpected vertex layout for "+effect)
        stages[stem+".gvert"]=name+".gvert"
        for alias, ps, _ in variants:
            verify("frag",ps)
            pairs.append(vs+":"+ps)
            for suffix in (".frag",".fast.frag"):
                stages["shader_"+ps+suffix]=alias+suffix
    catalog = dst/"indexed.bin"
    data=build_shaders.generic_catalog(catalog.read_bytes(),pairs,programs,src,tools)
    validate_catalog(data,True)
    catalog.write_bytes(data)
    for stage, alias in stages.items():
        shutil.copyfile(src/(stage+".dksh"),dst/(stage+".dksh"))
        shutil.copyfile(translated/"host"/(stage+".glsl"),dest/"host"/(alias+".glsl"))
    return list(stages)


VERT = """/* 0.0 */ exece
/* 1 */ vfetch_full r1, r0.x, vf0, DataFormat=FMT_32_32_32_32_FLOAT, Stride=8
/* 2 */ vfetch_mini r2, Offset=4, DataFormat=FMT_32_32_32_32_FLOAT
/* 3 */ max oPos, r1, r1
/* 4 */ max o0, r2, r2
"""
FRAG = """/* 0.0 */ exece
/* 1 */ tfetch2D r1, r0.xy, tf0
/* 2 */ mul oC0, r1, c0
"""
PREFIX = "shader_0000000000000030"


def translate(dest, uam, *, xenos=False, catalog=False):
    tools = Path(os.getenv("RA3_TRANSLATOR", build_shaders.DEFAULT_TOOLS))
    with TemporaryDirectory() as temporary:
        path = Path(temporary) / "named"
        path.mkdir()
        # tf0 occupies the same registers as vf0, vf1 and vf2.
        (path / f"{PREFIX}.ucode.vert").write_text(VERT.replace("vf0,", "vf3,") if xenos else VERT)
        (path / f"{PREFIX}.ucode.frag").write_text(FRAG)
        pairs = []
        if catalog:
            # Same two synthetic tags as pipeline_replay.h. These are lookup keys.
            (path / f"{PREFIX}.ucode.bin.vert").write_bytes(struct.pack("<III", 0x56455254, 0x30008, 4))
            (path / f"{PREFIX}.ucode.bin.frag").write_bytes(struct.pack("<III", 0x5049584c, 0, 1))
            pairs.append("0000000000000030:0000000000000030")
        if build_shaders.build(path.parent, dest, tools, uam, pairs) != 2:
            raise RuntimeError("Expected a single translated pair")
    for stage in ("vert", "frag"):
        for directory, ext in [("host", "glsl"), ("romfs/shaders", "dksh")]:
            if catalog and ext == "dksh":
                continue
            d = dest / directory
            (d / f"{PREFIX}.{stage}.{ext}").rename(d / f"quad.{stage}.{ext}")
