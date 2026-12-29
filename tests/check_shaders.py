"""Exercise the translator with tiny hand-written inputs, without any game files."""
import os
import sys
import struct
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tools/shader"))
import build_shaders as pipeline
from texture_fixture import translate, FRAG
from game_shaders import program_id

dkp = Path(os.environ.get("DEVKITPRO", ROOT.parent / "deps/dkp/opt/devkitpro"))
uam = os.environ.get("UAM", str(dkp / "tools/bin" / ("uam.exe" if os.name == "nt" else "uam")))
tools = Path(os.environ.get("RA3_TRANSLATOR", pipeline.DEFAULT_TOOLS))

with tempfile.TemporaryDirectory() as tmp:
    base = Path(tmp)
    for d in ("named", "ps_n", "vs_g"):
        (base/d).mkdir()
    vs = "shader_0000000000000001.ucode.vert"
    ps = "shader_0000000000000002.ucode.frag"
    program = ("/* 0.0 */ exece\n"
               "/* 1 */ vfetch_full r1, r0.x, vf0, DataFormat=FMT_32_32_32_32_FLOAT, Stride=4\n"
               "/* 2 */ max oPos, r1, r1\n")
    (base/"named"/vs).write_text(program)
    (base/"vs_g"/vs).write_text(program)
    (base/"ps_n"/ps).write_text("/* 0.0 */ exece\n/* 1 */ max oC0, c0, c0\n")
    vertex_words = base/"vs_g"/vs.replace(".ucode.", ".ucode.bin.")
    # A single fetch to register 1 with all components enabled.
    vertex_words.write_bytes(struct.pack("<6I", 0x11001, 0x1000, 0, 1 << 12, 0x688, 0))
    target = base/"success"
    assert pipeline.build(base, target, tools, uam) == 3
    rom = target/"romfs/shaders"
    assert len(list(rom.glob("*.dksh"))) == 12
    assert next(rom.glob("*.gmap")).read_bytes() == bytes([1,15])
    for stage in ("vert", "geom", "gvert", "ggeom", "frag", "fast.frag"):
        path = next(rom.glob("shader_*." + stage + ".dksh"))
        assert path.read_bytes().startswith(b"DKSH")
    assert "discard;" not in next((target/"host").glob("*.fast.frag.glsl")).read_text()
    try:
        pipeline.build(base, target, tools, uam)
        raise AssertionError("existing output replaced")
    except FileExistsError:
        pass
    vertex_words.write_bytes(bytes(24))
    try:
        pipeline.build(base, base/"bad", tools, uam)
        raise AssertionError("invalid vertex input accepted")
    except ValueError as error:
        assert "Vertex input mismatch" in str(error)
        assert not (base/"bad").exists()
    print("PASS: 3 synthetic shaders, 12 DKSH files, generic map, invalid inputs and output protection.")
    try:
        translate(base/"overlap", uam, xenos=False, catalog=True)
        raise AssertionError("overlapping texture and vertex bindings accepted")
    except ValueError as error:
        assert "Unsupported indexed layout" in str(error) and not (base/"overlap").exists()
    print("PASS: declined invalid shader catalog without publishing partial outputs.")

    # Synthetic identities for a three-fetch template. No disc inputs needed.
    dumps = base/"templates"
    def write_stage(folder, extension, words, text):
        (dumps/folder).mkdir(parents=True,exist_ok=True)
        fmt = f"{len(words)}I"
        key = program_id(struct.pack(">"+fmt,*words))
        path = dumps/folder/f"shader_{key}.ucode.{extension}"
        path.write_text(text)
        path.with_suffix(".bin."+extension).write_bytes(struct.pack("<"+fmt,*words))
        return key

    v = write_stage("vs_g","vert",[0x153001,0x1000,0,4096,0x688,0,8192,0x688,0,12288,0x688,0],
                    """/* 0.0 */ exece
/* 1 */ vfetch_full r1, r0.x, vf0
/* 2 */ vfetch_full r2, r0.x, vf0
/* 3 */ vfetch_full r3, r0.x, vf0
/* 4 */ max oPos, r1, r1
/* 5 */ mul o0, r2, r3
""")
    p = write_stage("ps_n","frag",[1,2,3],FRAG)
    p2 = write_stage("ps_n","frag",[1,2,4],FRAG.replace("c0","c1"))
    pair = v+":"+p
    result = base/"generic"
    assert pipeline.build(dumps,result,tools,uam,generic_pairs=[pair,v+":"+p2]) == 3
    rom = result/"romfs/shaders"
    data = (rom/"indexed.bin").read_bytes()
    assert struct.unpack_from("<4sI",data)==(b"R3I2",2)
    assert data[8:16]==data[102:110] and data[16:24]!=data[110:118]
    assert struct.unpack_from("<III",data,24)==(0xffffffff,12,3)
    assert data[-6:]==bytes([1,15,2,15,3,15])
    def invalid(pairs, why):
        try:
            pipeline.generic_catalog(pipeline.indexed_catalog([],{}),pairs,dumps,rom,tools)
        except ValueError as error:
            assert why in str(error), error
            return
        raise AssertionError("Bad generic catalog accepted")
    invalid([pair,pair],"Duplicate pair")
    next(rom.glob("*.gmap")).write_bytes(bytes(6))
    invalid([pair],"Incompatible generic shader inputs")
    (dumps/"ps_n"/f"shader_{p}.ucode.bin.frag").write_bytes(bytes(12))
    invalid([pair],"Program ID mismatch")
    print("PASS: shared generic vertex, duplicate pair, damaged map and wrong binary.")
