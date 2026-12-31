"""Check the Switch link and optionally keep the private, fully linked ARM64 file."""
import argparse
from pathlib import Path
import os
import re
import shutil
import struct
import subprocess
from tempfile import TemporaryDirectory

from switch_build import dkp, source
from check_runtime import game_hooks, game_strings
from code_layout import section_order

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("--game-archive", type=Path, help="Precompiled ARM64 ReXGlue game archive or relocatable object")
parser.add_argument("--elf", type=Path, help="Keep the final ELF in the private build folder")
parser.add_argument("--sdk-library", action="append", default=[], type=Path, help="Additional ARM64 SDK library (repeatable)")
args = parser.parse_args()
if args.elf and (not args.game_archive or args.elf.suffix.lower() != ".elf" or
                 args.elf.resolve().parent != args.game_archive.resolve().parent):
    parser.error("Keep the ELF next to the supplied private game archive")
runtime = Path("out/runtime.o")
if not runtime.is_file() or runtime.stat().st_mtime_ns < Path("out/startup.o").stat().st_mtime_ns:
    raise SystemExit("Run python tests/check_runtime.py after building the launcher")

game_symbols = {"PPCImageConfig"} | {"__imp__" + name for name in game_hooks | game_strings}
libraries = ([args.game_archive] if args.game_archive else []) + args.sdk_library
for lib in libraries:
    if not lib.is_file() or lib.suffix.lower() not in (".a", ".o"):
        parser.error(f"Expected a precompiled Switch .a or .o file: {lib}")
    info = subprocess.run(["aarch64-none-elf-objdump", "-f", lib.resolve()], capture_output=True,
                          text=True, errors="replace")
    if info.returncode or set(re.findall(r"file format (\S+)", info.stdout)) != {"elf64-littleaarch64"}:
        parser.error(f"Expected ARM64 Switch objects in {lib}")
if args.game_archive:
    symbols = subprocess.check_output(["aarch64-none-elf-gcc-nm", "--defined-only", "--extern-only",
                                       args.game_archive.resolve()], text=True, errors="replace")
    required = game_symbols | {"PPCFuncMappings"}
    absent = required - set(re.findall(r" [A-Z] (\w+)$", symbols, re.M))
    if absent:
        parser.error("Incomplete game archive, missing " + ", ".join(sorted(absent)))

# GCC's specs input treats spaces in the expansion of DEVKITPRO as argument separators.
try:
    prefix = Path(os.path.relpath(dkp))
except ValueError:
    prefix = dkp
env = dict(os.environ, DEVKITPRO=prefix.as_posix(), LC_ALL="C")
sdk_config = source("cmake/rexglue_switch.cmake").read_text()
wrappers = re.findall(r"--wrap=(\w+)", sdk_config)
if args.game_archive:
    wrappers.append("xstart")
if not {"threadCreate", "threadClose", "nwindowQueueBuffer"}.issubset(wrappers):
    raise SystemExit("Switch runtime linker wrappers missing")
with TemporaryDirectory(dir="out") as tmp:
    # switch.specs enables --gc-sections. Without the guest dispatch table
    # the linker would otherwise discard every hook and hide its dependencies.
    command = ["aarch64-none-elf-g++", "-fPIE", "-march=armv8-a+crc+crypto", "-mtune=cortex-a57",
               "-mtp=soft", "-mearly-ra=none", "-specs=" + (prefix / "libnx/switch.specs").as_posix(),
               "-L" + (dkp / "libnx/lib").as_posix(), *["-Wl,--wrap=" + name for name in wrappers],
               *["-Wl,--require-defined=" + name for name in sorted(game_hooks)],
               runtime, "-Wl,--start-group", *[p.resolve() for p in libraries],
               "-lnx", "-lstdc++", "-lm", "-lc", "-lgcc", "-Wl,--end-group",
               "-o", Path(tmp) / "link-check.elf"]
    if args.game_archive:
        order = Path(tmp) / "game-order.ld"
        order.write_text(section_order(), encoding="ascii")
        command.insert(1, "-Wl,--section-ordering-file=" + order.as_posix())
    link = subprocess.run(command, env=env, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                          encoding="utf-8", errors="replace")
    Path("out/link-diagnostics.log").write_text(link.stdout, encoding="utf-8")
    missing = sorted(set(re.findall(r"undefined reference to [\x60'](.*?)'", link.stdout)))
    Path("out/link-missing.txt").write_text("".join(name + "\n" for name in missing), encoding="utf-8")
    if link.returncode:
        game = set(missing) & game_symbols
        loader = {name for name in missing if name.startswith("rex::runtime::XexModule::")}
        for label, group in (("Generated game", game), ("SDK executable loader", loader),
                             ("Other dependencies", set(missing) - game - loader)):
            if group:
                print(f"{label} ({len(group)})")
                for name in sorted(group):
                    print("  " + name)
        if not missing:
            print(link.stdout[-1500:])
        raise SystemExit(f"BLOCKED: final link failed with {len(missing)} distinct missing symbols. "
                         "See out/link-diagnostics.log for all errors.")
    if args.elf:
        built = Path(tmp) / "link-check.elf"
        with built.open("rb") as stream:
            header = stream.read(32)
        if header[:6] != b"\x7fELF\x02\x01" or struct.unpack_from("<Q", header, 24)[0] != 0:
            raise SystemExit("Expected a little-endian ELF64 image with the Switch entry at offset zero")
        subprocess.run(["aarch64-none-elf-size", built], check=True)
        pending = subprocess.check_output(["aarch64-none-elf-nm", "-u", built], text=True)
        if pending.strip():
            raise SystemExit("Unresolved symbols: " + pending[:500])
        staging = args.elf.with_suffix(".elf.tmp")
        shutil.copyfile(built, staging)
        staging.replace(args.elf)
        print(f"Kept private Switch executable at {args.elf}")
    print("The runtime passed the platform link. Game execution still requires separate testing.")
