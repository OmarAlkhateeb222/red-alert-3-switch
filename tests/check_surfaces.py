"""Compare the Xbox texture reader with desktop OpenGL's S3TC decoder."""
import os
from pathlib import Path
import subprocess
from tempfile import TemporaryDirectory
import xenos_build

os.chdir(Path(__file__).resolve().parents[1])
if os.name=="nt":
    os.environ["PATH"] = str(Path(os.getenv("UCRT64", "C:/msys64/ucrt64")) / "bin") + os.pathsep + os.environ["PATH"]
Path("out").mkdir(exist_ok=True)
with TemporaryDirectory(dir="out") as tmp:
    exe = Path(tmp).resolve() / ("surfaces.exe" if os.name=="nt" else "surfaces")
    subprocess.run([os.getenv("CXX","g++"), "-std=c++23", "-O2", "-Wall", "-Wextra", "-Werror",
                    "-Ira3_nvk/src/gpu", *xenos_build.options(), "tests/surface_test.cpp",
                    "-lSDL2", "-o", exe], check=True)
    subprocess.run([exe], check=True, timeout=30)
