"""Cross-compile a private RA3 generated tree to a devkitA64 static library."""
import argparse
from concurrent.futures import ThreadPoolExecutor, as_completed
import hashlib
import json
from pathlib import Path
import re
import subprocess

from check_runtime import game_hooks, game_strings, new_files, runtime_flags


def build(work, jobs, movie_neon=False, mixer_locals=False, leaf_locals=False, block_locals=False,
          gameplay_cpu=False):
    gen = work / "ra3/generated/default"
    folder = work / "arm64"
    folder.mkdir(exist_ok=True)
    project = (gen / "sources.cmake").read_text()
    files = re.findall(r"/(ra3_(?:init|register|recomp\.\d+)\.cpp)", project)
    if len(files) < 3 or set(files) != {f.name for f in gen.glob("ra3_*.cpp")}:
        raise ValueError("Incomplete or stale Game source list")
    init = (gen / "ra3_init.cpp").read_text()
    rows = re.findall(r"\{\s*(0x[0-9A-Fa-f]+),\s*(\w+)\s*\}", init)
    if len(rows) != len(dict(rows)) or dict(rows).get("0x821CB3A8") != "xstart":
        raise ValueError("Missing EN/ES entry point or duplicate mapping")
    for hook in game_hooks | game_strings:
        if dict(rows).get("0x" + hook[4:]) != hook:
            raise ValueError("Missing hook dependency " + hook)
    print(f"Verified {len(rows)} dispatch entries including xstart and all nine required functions.", flush=True)

    sdk_dir = folder / "sdk"
    sdk_dir.mkdir(exist_ok=True)
    # The patch creates these files afresh. This private compiler cache
    # persists across translations, unlike the runtime test's temporary SDK.
    for name in new_files:
        generated = sdk_dir / name
        if not generated.resolve().is_relative_to(folder.resolve()):
            raise ValueError("Unexpected SDK cache path")
        generated.unlink(missing_ok=True)
    options = [a for a in runtime_flags(sdk_dir) if a not in ("-Wall", "-O2")] + ["-DNDEBUG", "-I", str(gen)]
    compiler = "aarch64-none-elf-g++"
    # The generated PCH is common to all recompilation units. Key the cache
    # on the actual compiler, headers and translation flags, independent of time.
    key = hashlib.sha256(subprocess.check_output([compiler, "--version"]))
    key.update(json.dumps(options).encode())
    for path in sorted([*gen.glob("*.h"), *sdk_dir.rglob("*.h")]):
        key.update(path.name.encode())
        key.update(re.sub(rb"^#define REXGLUE_BUILD_TIMESTAMP .*", b"", path.read_bytes(), flags=re.M))
    pch = folder / "ra3-precompiled.h"
    pch.write_text('#include "ra3_pch.h"\n')
    subprocess.run([compiler, *options, "-O1", "-x", "c++-header", pch, "-o", str(pch)+".gch"], check=True)

    tuned = {}
    if movie_neon:
        import movie_simd
        tuned = movie_simd.prepare(gen, files, folder)
    if mixer_locals:
        import mixer_locals as mixer
        mixer.prepare(gen, files, folder, tuned)
    if leaf_locals or block_locals or gameplay_cpu:
        import leaf_locals as leaves
        leaves.prepare(gen, files, folder, tuned, blocks=block_locals or gameplay_cpu)
    if gameplay_cpu:
        import gameplay_cpu as cpu
        cpu.prepare(gen, files, folder, tuned)

    def compile_one(name):
        src = tuned.get(name, gen / name)
        obj = folder / (name + ".o")
        stamp = obj.with_suffix(".key")
        flags = ["-O0"] if name == "ra3_register.cpp" else ["-O1", "-include", str(pch), "-Werror=invalid-pch"]
        digest = key.copy()
        digest.update(json.dumps(flags).encode())
        digest.update(src.read_bytes())
        if obj.exists() and stamp.exists() and stamp.read_text() == digest.hexdigest():
            return obj
        stamp.unlink(missing_ok=True)
        result = subprocess.run([compiler, *options, *flags, "-c", src, "-o", obj], capture_output=True)
        obj.with_suffix(".log").write_bytes(result.stderr)
        if result.returncode:
            print(name, result.stderr.decode(errors="replace")[:480], flush=True)
            return None
        stamp.write_text(digest.hexdigest())
        return obj

    objects = {}
    with ThreadPoolExecutor(max_workers=jobs) as pool:
        tasks = {pool.submit(compile_one, f): f for f in files}
        for future in as_completed(tasks):
            objects[tasks[future]] = future.result()
            if len(objects) % 10 == 0 or len(objects) == len(files):
                print(f"{len(objects)}/{len(files)} units processed", flush=True)
    if any(not obj for obj in objects.values()):
        raise SystemExit("Compilation failed. See arm64/*.log")
    # Short paths keep the command line within Windows limits.
    partial = folder / "game.partial.a"
    partial.unlink(missing_ok=True)
    subprocess.run(["aarch64-none-elf-ar", "rcs", partial.name, *[objects[f].name for f in files]],
                   cwd=folder, check=True)
    archive = folder / "ra3-game.a"
    partial.replace(archive)
    print("Built", archive, archive.stat().st_size, "bytes")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("work", type=Path)
    parser.add_argument("--jobs", type=int, default=7)
    parser.add_argument("--movie-neon", action="store_true", help="Use NEON for the profiled EN/ES movie workers")
    parser.add_argument("--mixer-locals", action="store_true", help="Cache profiled mixer registers between calls")
    parser.add_argument("--leaf-locals", action="store_true", help="Cache registers in call-free guest functions")
    parser.add_argument("--block-locals", action="store_true", help="Enable leaf locals and cache integer registers between calls")
    parser.add_argument("--gameplay-cpu", action="store_true", help="Tune verified CPU loops and large transfers")
    args = parser.parse_args()
    build(args.work.resolve(), args.jobs, args.movie_neon, args.mixer_locals, args.leaf_locals,
          args.block_locals, args.gameplay_cpu)
