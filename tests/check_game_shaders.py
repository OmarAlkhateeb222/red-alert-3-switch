"""Run synthetic archive/translation/lookup checks. With --local, check disc effects and draw the boot pair."""
import argparse
import hashlib
import io
import json
import mmap
import os
from pathlib import Path
import struct
import subprocess
import sys
from tempfile import TemporaryDirectory

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT/"tools/shader"))
import build_shaders as pipeline
from disc_inputs import Disc, SECTOR, expected_image, inspect_image
from effect_translation import loop_info, structured
import game_shaders as game
import schnell


def reject(fn, *args):
    try:
        fn(*args)
    except ValueError:
        return
    raise AssertionError(f"Accepted invalid input for {fn.__name__}")


def fixtures(work):
    head = bytearray(512)
    head[:4] = b"XEX2"
    struct.pack_into(">4I", head, 16, 64, 1, 0x3ff, 32)
    struct.pack_into(">IHH", head, 32, 8, 1, 2)
    head[64+0x114:64+0x128] = expected_image()
    assert inspect_image(bytes(head))["encryption"] == 1
    reject(inspect_image, head[:90])
    head[64+0x114] ^= 1
    reject(inspect_image, head)
    head[64+0x114] ^= 1
    struct.pack_into(">I", head, 28, 510)
    reject(inspect_image, head)
    image = bytearray(34*SECTOR)
    struct.pack_into("<20sII", image, 32*SECTOR, b"MICROSOFT*XBOX*MEDIA", 33, 32)
    struct.pack_into("<HHIIBB1s", image, 33*SECTOR, 0, 0, 0, 4, 0, 1, b"a")
    assert Disc(io.BytesIO(image)).root == {"a": (0,4,False)}
    struct.pack_into("<H", image, 33*SECTOR, 8)
    reject(Disc, io.BytesIO(image))
    reject(Disc, io.BytesIO(image[:1000]))

    def packed(n, data):
        return b"\x10\xfb"+n.to_bytes(3, "big")+data

    for count, command in ((4,b"\x01\x00"), (5,b"\x80\x40\x00"), (6,b"\xc1\x00\x00\x00")):
        assert game.unpack(packed(count, command+b"X\xfc")) == b"X"*count
    assert game.unpack(packed(6,b"\xe0abcd\xfeef")) == b"abcdef"
    for bad in (b"", packed(0,b"\xfd"), packed(3,b"\x00\x00\xfc"), packed(0,b"\xfc\xfc"),
                packed(3,b"\xc0\x00"), packed(0,b"\xfdA"), packed(2,b"\xfdA")):
        reject(game.unpack, bad)

    data = struct.pack(">9I",0x102a1101,36,12,0,0,0,28,0,12)+bytes(12)
    body = packed(48,b"\xeb"+data+b"\xfc")
    name = b"data\\shaders\\one.fxo\0"
    end = 24+len(name)
    archive = (b"BIG4"+struct.pack("<I",end+len(body))+struct.pack(">4I",1,end,end,len(body))
               +name+body)
    catalog, programs = game.inventory(archive)
    assert catalog["one.fxo"]["vert"] == [game.program_id(bytes(12))] and len(programs)==1
    assert not list(game.programs(data[:-1]))
    assert not list(game.programs(data[:24]+b"\xff"*4+data[28:]))
    reject(game.inventory, archive[:-1])
    reject(game.inventory, archive[:16]+bytes(4)+archive[20:])
    reject(game.inventory, archive[:end-1]+b"X"+archive[end:])

    reject(loop_info, "/* 0.0 */ loop i0, L2\n/* 0.1 */ endloop i1, L1")
    reject(structured, [{"kind":"jmp","index":0,"target":0}], {}, True)
    reject(structured, [{"kind":"jmp","index":0,"target":2},
                        {"kind":"loop","index":1,"loop":0},
                        {"kind":"exec","index":2},
                        {"kind":"endloop","index":3}], {3:None}, True)
    sample = work/"branches.ucode.frag"
    sample.write_text("""/* 0.0 */ cexec !b129
/* 5 */ max r1, c0, c0
/* 0.1 */ cjmp b0, L5
/* 1.0 */ loop i0, L5
/* 1.1 */ exec
/* 6 */ add r1, r1, c1
/* 2.0 */ (!p0) endloop i0, L3
/* 2.1 */ exece
/* 7 */ getGradients r2.xy__, r1.xy, tf0
/* 8 */ max oC0, r2, r2
""")
    with pipeline.translation_mode(False):
        tr = pipeline.external(Path(os.getenv("RA3_TRANSLATOR",pipeline.DEFAULT_TOOLS)),"xenos2glsl")
        glsl, meta = pipeline.translate_dump(tr,sample)
        assert meta["uses_bools"] and meta["has_jump"]
        for token in ("bools[1][0] >> 1u) & 1u) == 0u", "resume_cf = 5;", "resume_cf <= 2 ?",
                      "if (!p0) break;", "aL = saved;", "dFdx(", "dFdy(", ".xzwy;"):
            assert token in glsl, token


def startup_images(startup, source):
    """Verify the EN/ES archive indexes. Only decompress the localized startup TGAs."""
    data = startup / "switch/games/en-es/Data"
    if (data / "system.big").read_bytes() != source:
        raise ValueError("Staged game does not match the translated system archive")
    images = {}
    count = 0
    required = {
        "game.big": ["data/bootup"],
        "apt.big": ["data/aptui/feg_mainmenu", "data/aptui/feg_mainmenu3d"],
    }
    for name in ("English.big", "Spanish.big", "EnglishAudio.big", "system.big",
                 "game.big", "mapsMiscOfficial.big", "apt.big"):
        with (data / name).open("rb") as stream, mmap.mmap(stream.fileno(), 0, access=mmap.ACCESS_READ) as archive:
            entries = {key: (pos, size) for key, pos, size in game.big_entries(archive)}
            count += len(entries)
            for stem in required.get(name, []):
                for ext in (".bin", ".imp", ".manifest", ".relo"):
                    if not entries.get(stem + ext, (0, 0))[1]:
                        raise ValueError(f"Missing startup resource {stem + ext} in {name}")
            if name not in ("English.big", "Spanish.big"):
                continue
            if not entries.get("data/gamestrings.csf", (0, 0))[1]:
                raise ValueError("No strings in " + name)
            screens = ["bootupscreen.tga", "postbootupscreen.tga"]
            if "postbootupscreen_esrb.tga" in entries:
                screens.append("postbootupscreen_esrb.tga")
            for key in screens:
                pos, size = entries[key]
                images[name + "/" + key] = game.unpack(archive[pos:pos + size])
    print(f"PASS {count} BIG4 index entries, boot data, localized strings and both main menu bundles.", flush=True)
    return images


def check_local(local, compiler, work, checker, startup):
    inputs = local/"inputs"
    dumps = local/"programs"
    host = local/"translated/host"
    rom = local/"translated/romfs/shaders"
    report = json.loads((inputs/"disc.json").read_text())
    source = (inputs/"system.big").read_bytes()
    assert report["image_identifier"] == expected_image().hex()
    assert report["system_big_sha256"] == hashlib.sha256(source).hexdigest()
    effects, programs = game.inventory(source)
    assert effects == json.loads((dumps/"effects.json").read_text())
    assert not json.loads((dumps/"summary.json").read_text())["failures"]
    variants = 0
    for (stage, key), code in programs.items():
        if stage == "frag":
            full = (host/f"shader_{key}.frag.glsl").read_text()
            fast = (host/f"shader_{key}.fast.frag.glsl").read_text()
            assert fast == schnell.convert(full)
            variants += 1
        folder = dumps/("vs_g" if stage=="vert" else "ps_n")
        words = (folder/f"shader_{key}.ucode.bin.{stage}").read_bytes()
        assert list(struct.iter_unpack("<I",words)) == list(struct.iter_unpack(">I",code))
    print(f"PASS {variants} short shader variants match the alpha-test-only conversion.")
    subprocess.run([checker,dumps,rom],check=True,timeout=30)
    boot = effects["bootupscreen.fxo"]
    vs, = boot["vert"]
    ps, = boot["frag"]
    raw = dumps/"vs_g"/f"shader_{vs}.ucode.bin.vert"
    tool = pipeline.external(Path(os.getenv("RA3_TRANSLATOR",pipeline.DEFAULT_TOOLS)),"vs_generic_key")
    key, _ = tool.key_of_bin(raw)
    stem = f"shader_{key:016X}"
    assert (host/(stem+".gmap")).read_bytes() == (rom/(stem+".gmap")).read_bytes()
    exe = work/("boot.exe" if os.name=="nt" else "boot")
    subprocess.run([*compiler, "-DRA3_BOOT_TEST", ROOT/"tests/texture_host.cpp", "-lSDL2","-o",exe],check=True)
    images = startup_images(startup, source) if startup else {}
    for suffix in (".frag.glsl",".fast.frag.glsl"):
        command = [exe,host/(stem+".gvert.glsl"),host/("shader_"+ps+suffix),raw,rom/(stem+".gmap")]
        subprocess.run(command,check=True,timeout=30)
        for name, image in images.items():
            print("Checking", name, suffix, flush=True)
            subprocess.run([*command, "--boot-tga"], input=image, check=True, timeout=30)
    print("PASS boot-screen pair with two pixel shader variants and two tints.")
    if images:
        print(f"PASS {len(images)} localized startup images with both shaders, {2*len(images)*1280*720:,} pixels checked.")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--local",type=Path,help="Private folder containing inputs/, programs/ and translated/")
    parser.add_argument("--startup",type=Path,help="Also check staged BIG4 indexes and draw the original boot screens")
    args = parser.parse_args()
    if args.startup and not args.local:
        parser.error("--startup requires --local")
    if os.name == "nt":
        os.environ["PATH"] = str(game.UCRT)+os.pathsep+os.environ["PATH"]
    compiler = [os.getenv("CXX","g++"),"-std=c++23","-O2","-Wall","-Wextra","-Werror",
                "-I",ROOT/"ra3_nvk/src/gpu"]
    with TemporaryDirectory() as tmp:
        work = Path(tmp)
        fixtures(work)
        checker = work/("lookup.exe" if os.name=="nt" else "lookup")
        subprocess.run([*compiler, ROOT/"tests/effect_checks.cpp","-o",checker],check=True)
        subprocess.run([checker],check=True,timeout=10)
        print("PASS disc, BIG4, RefPack, microcode, control flow and generic vertex fixtures.",flush=True)
        if args.local:
            check_local(args.local,compiler,work,checker,args.startup)
