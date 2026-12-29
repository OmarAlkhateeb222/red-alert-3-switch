"""Exercise the Switch program reader on PC against the translator and SDK."""
from pathlib import Path
import argparse
import json
import os
import re
import subprocess
from switch_build import source

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("work", type=Path)
parser.add_argument("program", type=Path)
args = parser.parse_args()
if os.name == "nt":
    os.environ["PATH"] = str(Path(os.getenv("UCRT64", "C:/msys64/ucrt64")) / "bin") + os.pathsep + os.environ["PATH"]
binary = Path("out/program_test.exe" if os.name == "nt" else "out/program_test").resolve()
subprocess.run([os.getenv("CXX", "g++"), "-std=c++23", "-Wall", "-Wextra", "-Werror", "-O2",
                "tests/program_test.cpp", "-lcrypto", "-o", binary], check=True)
lines = subprocess.check_output([binary, args.program], text=True).splitlines()
layout = json.loads((args.work / "ra3/layout.json").read_text())
functions, variables, sections, exports = [], set(), [], []
for line in lines:
    kind, *values = line.split()
    if kind == "section":
        name, off, size, flags = values
        sections.append(dict(name=name, rva=int(off), size=int(size), executable=bool(int(flags) & 0x20000000),
                             writable=bool(int(flags) & 0x80000000)))
    elif kind == "import":
        lib, ordinal, addr = values
        if int(addr):
            functions.append((lib.split(".")[0], int(ordinal), int(addr)))
        else:
            variables.add((lib, int(ordinal)))
    elif kind == "export":
        exports.append(int(values[0]))
assert sections == layout["sections"]
assert functions == [(row["lib"], row["ordinal"], row["address"]) for row in layout["imports"]]
src = "".join(source(f"src/kernel/xboxkrnl/xboxkrnl_{name}.cpp").read_text() for name in ("module", "video"))
registered = {(lib, int(n, 16)) for lib, n in re.findall(r'SetVariableMapping\(\s*"([^"]+)",\s*(0x\w+)', src)}
assert len(variables) == 13 and variables <= registered, variables - registered
text = (args.work / "ra3/generated/default/ra3_init.cpp").read_text()
mapped = {int(k, 16) for k in re.findall(r"\{\s*(0x[0-9A-Fa-f]+),\s*\w+\s*\}", text)}
assert len(exports) == 494 and set(exports) <= mapped, sorted(set(exports) - mapped)
assert len(mapped) >= 46491 and layout["entry"] in mapped
assert all(0x821b0000 <= k < 0x821b0000 + 0x8d14ac and not k % 4 for k in mapped)
print("PASS: exact program, damage/truncation rejection, entry, TLS, stack, pages, 13 sections and exception data.")
print(f"PASS: {len(functions)} import addresses match the translator and {len(variables)} SDK variable mappings exist.")
print(f"Ordinal exports with translated addresses: {sum(pc in mapped for pc in exports)}/{len(exports)}.")
print(f"PASS: all {len(mapped)} dispatch addresses in range.")
