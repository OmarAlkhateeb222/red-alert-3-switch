"""Run the actual SDK register and save helpers on the PC and verify hook dispatch."""
import os
from pathlib import Path
import re
import subprocess
import sys
from tempfile import TemporaryDirectory

from switch_build import fmt, overlay, root, sdk, simde, spdlog

if os.name == "nt":
    os.environ["PATH"] = str(Path(os.getenv("UCRT64", "C:/msys64/ucrt64")) / "bin") + os.pathsep + os.environ["PATH"]
out = root / "out"
out.mkdir(exist_ok=True)
binary = out / ("game_hooks_test.exe" if os.name == "nt" else "game_hooks_test")
includes = [sdk / "include", overlay / "include", fmt / "include", simde, spdlog / "include"]
subprocess.run([os.getenv("CXX", "g++"), "-std=c++23", "-fno-char8_t", "-O2", "-Wall", "-Wextra", "-Werror",
                "-DSPDLOG_COMPILED_LIB", "-DSPDLOG_FMT_EXTERNAL", "-Ira3_nvk/src",
                *[s for p in includes for s in ("-isystem", str(p))],
                "tests/game_hooks_test.cpp", "-o", binary], check=True)
subprocess.run([binary], check=True, timeout=15)

# Follow the documented layout, where the generated tree has no adjacent hook sources.
hooks = sorted(name for f in Path("ra3_nvk/src").glob("ra3_*.cpp")
               for name in re.findall(r"REX_HOOK_RAW\((\w+)\)", f.read_text(encoding="utf-8")))
assert len(set(hooks)) == 6
with TemporaryDirectory(dir=out) as tmp:
    folder = Path(tmp) / "ra3/generated/default"
    folder.mkdir(parents=True)
    unit = folder / "ra3_recomp.0.cpp"
    table = folder / "ra3_register.cpp"
    init = folder / "ra3_init.cpp"
    calls = "".join(f"{hook}(ctx, base);\n" for hook in hooks)
    plain = "sub_82FEDCBA(ctx, base);\n"
    original = calls + plain
    optimized = calls + "__imp__" + plain
    stale = original.replace("sub_", "__imp__sub_")
    command = [sys.executable, "-I", "tools/llamadas_directas.py", "--gen", folder]
    for file in (table, init):
        file.write_text(original)
    for before, expected in ((original, optimized), (optimized, optimized), (stale, optimized)):
        unit.write_text(before)
        subprocess.run(command, check=True, stdout=subprocess.PIPE)
        assert unit.read_text() == expected
    subprocess.run([*command, "--deshacer"], check=True, stdout=subprocess.PIPE)
    assert all(file.read_text() == original for file in (unit, table, init))
print("PASS: all six hooks retained, stale calls repaired, unhooked calls optimized, undo and tables verified.")
