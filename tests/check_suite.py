"""Full desktop pass of the suite schedule, including reporting and presentation shaders."""
import argparse
import os
from pathlib import Path
import subprocess
from tempfile import TemporaryDirectory
from texture_fixture import ROOT, translate, stage_effects, validate_catalog
import xenos_build

os.chdir(ROOT)
parser=argparse.ArgumentParser(description=__doc__)
parser.add_argument("--renderer",action="store_true")
parser.add_argument("--effects",type=Path,help="Include boot, 2D and terrain track pairs and the full renderer schedule")
parser.add_argument("--runtime",type=Path,help="Also check a standalone game shader build from --generic-pair")
args=parser.parse_args()
if args.runtime and not args.effects:
    parser.error("--runtime requires --effects")
renderer=args.renderer or bool(args.effects)
dkp = Path(os.getenv("DEVKITPRO", ROOT.parent / "deps/dkp/opt/devkitpro"))
uam = os.getenv("UAM", str(dkp / "tools/bin" / ("uam.exe" if os.name == "nt" else "uam")))
if os.name=="nt":
    prefix = Path(os.getenv("UCRT64", "C:/msys64/ucrt64"))
    os.environ["PATH"] = str(prefix / "bin") + os.pathsep + os.environ["PATH"]
    font = "C:/Windows/Fonts/segoeui.ttf"
    libs = ["-I" + str(prefix / "include/freetype2"), "-lSDL2", "-lfreetype", "-lpng16"]
else:
    font = "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf"
    libs = subprocess.check_output(["pkg-config","--cflags","--libs","sdl2","freetype2","libpng"],text=True).split()
Path("out").mkdir(exist_ok=True)
with TemporaryDirectory(dir="out") as temp:
    work = Path(temp).resolve()
    translate(work / "translated",uam,xenos=True,catalog=True)
    if args.effects:
        stages=stage_effects(args.effects,work/"translated")
    catalog = (work / "translated/romfs/shaders/indexed.bin").read_bytes()
    records=validate_catalog(catalog,bool(args.effects))
    runtime=[]
    if args.runtime:
        rom=args.runtime/"romfs/shaders"
        if (rom/"indexed.bin").read_bytes()!=b"R3I2\x06\0\0\0"+catalog[records[0]:]:
            raise SystemExit("Standalone catalog differs from the tested disc programs")
        for name in stages:
            if (rom/(name+".dksh")).read_bytes()!=(work/"translated/romfs/shaders"/(name+".dksh")).read_bytes():
                raise SystemExit("Standalone DKSH differs from the tested program "+name)
        runtime=[rom]
    (work / "short.bin").write_bytes(catalog[:-1])
    (work / "extra.bin").write_bytes(catalog + b"!")
    if args.effects:
        # Mutate each field separately in the second record, after a valid fixed pair.
        boot,color,gray,opaque,track,_=records
        for name,offset in (("vs-key",boot),("ps-key",boot+8),("vs-code",boot+28),
                            ("ps-code",boot+28+30*4),("map",color-6)):
            altered=bytearray(catalog)
            altered[offset]^=1
            (work/(name+".bin")).write_bytes(altered)
        # A fetch stride affects the declaration but is omitted from the generic key.
        altered=bytearray(catalog)
        altered[gray+28+9*4+8]^=1
        (work/"conflict.bin").write_bytes(altered)
        (work/"duplicate.bin").write_bytes(catalog[:opaque]+catalog[color:gray]+catalog[track:])
    (work / "oversize.bin").write_bytes(catalog[:28] + b"\xff"*4 + catalog[32:])
    binary=work / ("check.exe" if os.name=="nt" else "check")
    subprocess.run([os.getenv("CXX","g++"),"-std=c++23","-O2","-Wall","-Wextra","-Werror",
                    "-DRA3_SUITE",*(["-DRA3_RENDERER_TEST"] if renderer else []),
                    *(["-DRA3_EFFECT_TEST"] if args.effects else []),
                    '-DRA3_TEST_VERSION="PC CHECK"',"-Itests",
                    "-Ira3_nvk/src/gpu","-Ira3_nvk/switch/host/include/rex",
                    *xenos_build.options(),*xenos_build.replay_options(work),
                    "tests/suite_host.cpp","ra3_nvk/switch/host/ra3_menue.cpp",*libs,"-o",binary],check=True)
    try:
        subprocess.run([binary,font,work / "translated/host",work,*runtime],check=True,timeout=60)
    finally:
        if args.effects:
            for log in work.glob("run-*.txt"):
                report=args.effects/("pc-"+log.name)
                with report.open("xb") as target:
                    target.write(log.read_bytes())
                print("PC report",report)
    logs=[file.read_text() for file in work.glob("run-*.txt")]
    if renderer:
        checks=88 if args.effects else 45
        if len(logs)!=1 or f"PASS {checks} passed" not in logs[0] or "PASS V2 final pattern" not in logs[0]:
            raise SystemExit("Incomplete renderer report")
        if args.effects and not all("PASS "+name in logs[0] for name in
                                    ("S4 boot program lookup",*(f"B{i} " for i in range(1,10)),
                                     *(f"I{i} " for i in range(1,12)),*(f"Z{i} " for i in range(1,23)))):
            raise SystemExit("Incomplete boot, 2D or depth checks")
        print("PASS: renderer schedule and report on the desktop OpenGL backend.")
        raise SystemExit(0)
    if len(logs)!=3 or not any("FAIL simulated" in log and "SKIP simulated" in log and
                               "INCOMPLETE 10 passed" in log for log in logs):
        raise SystemExit("Missing simulated failure report")
    if not any("PASS U1 repeated uploads" in log and "PASS premultiplied menu" in log for log in logs):
        raise SystemExit("Missing success report")
