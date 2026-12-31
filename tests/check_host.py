"""Build the native desktop overlay and run the controller + pixel regression tests."""
from pathlib import Path
import os
import subprocess
import sys

root = Path(__file__).resolve().parents[1]
os.chdir(root)
Path("out").mkdir(exist_ok=True)
if os.name == "nt":
    prefix = Path(os.environ.get("UCRT64", "C:/msys64/ucrt64"))
    os.environ["PATH"] = str(prefix / "bin") + os.pathsep + os.environ["PATH"]
    font = "C:/Windows/Fonts/segoeui.ttf"
    libs = ["-I" + str(prefix / "include/freetype2"), "-lfreetype", "-lpng16"]
    binary = "out/overlay_test.exe"
else:
    font = "/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf"
    libs = subprocess.check_output(["pkg-config", "--cflags", "--libs", "freetype2", "libpng"], text=True).split()
    binary = "out/overlay_test"
subprocess.run([os.environ.get("CXX", "g++"), "-std=c++23", "-O2", "-Wall", "-Wextra", "-Werror",
                "-DRA3_DISPLAY_TEST", "-Ira3_nvk/switch/host/include/rex", "-Ira3_nvk/src/gpu", "tests/overlay_test.cpp",
                "ra3_nvk/switch/host/ra3_menue.cpp", *libs, "-o", binary], check=True)
subprocess.run([root / binary, sys.argv[1] if len(sys.argv) > 1 else font], check=True, timeout=30)
scan = "out/parallel_scan_test" + (".exe" if os.name == "nt" else "")
subprocess.run([os.environ.get("CXX", "g++"), "-std=c++23", "-O2", "-Wall", "-Wextra", "-Werror",
                "-pthread", "-Ira3_nvk/src/gpu", "tests/parallel_scan_test.cpp", "-o", scan], check=True)
subprocess.run([root / scan], check=True, timeout=30)
