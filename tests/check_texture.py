"""Compile and actually draw with translated shaders on a hidden desktop OpenGL context."""
import argparse
import os
from pathlib import Path
import subprocess
from tempfile import TemporaryDirectory
from texture_fixture import ROOT, translate

os.chdir(ROOT)
parser = argparse.ArgumentParser(description=__doc__)
mode=parser.add_mutually_exclusive_group()
mode.add_argument("--xenos", action="store_true", help="Replay synthetic Xbox packets before drawing")
mode.add_argument("--pipeline", action="store_true", help="Use SDK packet handlers and shader binding")
args = parser.parse_args()
dkp = Path(os.getenv("DEVKITPRO", ROOT.parent / "deps/dkp/opt/devkitpro"))
uam = os.getenv("UAM", str(dkp / "tools/bin" / ("uam.exe" if os.name == "nt" else "uam")))
if os.name == "nt":
    prefix = Path(os.getenv("UCRT64", "C:/msys64/ucrt64"))
    os.environ["PATH"] = str(prefix / "bin") + os.pathsep + os.environ["PATH"]
Path("out").mkdir(exist_ok=True)
with TemporaryDirectory(dir="out") as tmp:
    dest = Path(tmp).resolve() / "texture"
    translate(dest, uam, xenos=args.xenos or args.pipeline)
    binary = dest / ("texture_test.exe" if os.name=="nt" else "texture_test")
    compiler = [os.getenv("CXX","g++"), "-std=c++23", "-O2", "-Wall", "-Wextra", "-Werror"]
    if args.xenos or args.pipeline:
        import xenos_build
        compiler.extend(["-Ira3_nvk/src/gpu", *xenos_build.options()])
        if args.pipeline:
            compiler.extend(xenos_build.replay_options(dest))
        checks = dest / ("draw_checks.exe" if os.name=="nt" else "draw_checks")
        test = "tests/pipeline_test.cpp" if args.pipeline else "tests/xenos_test.cpp"
        subprocess.run([*compiler, test, "-o", checks], check=True)
        subprocess.run([checks], check=True, timeout=20)
        if args.pipeline:
            fast = dest / "constants"
            fast.mkdir()
            fast_compiler = compiler[:compiler.index("-DRA3_PIPELINE_TEST")]
            subprocess.run([*fast_compiler, *xenos_build.replay_options(fast, switch_constants=True),
                            test, "-o", checks], check=True)
            subprocess.run([checks], check=True, timeout=20)
    subprocess.run([*compiler, "tests/texture_host.cpp", "-lSDL2", "-o", binary], check=True)
    for frag in ("quad.frag.glsl", "shader_0000000000000030.fast.frag.glsl"):
        subprocess.run([binary, dest / "host/quad.vert.glsl", dest / "host" / frag], check=True, timeout=20)
