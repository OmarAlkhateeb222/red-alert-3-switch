"""Stage the private first boot application outside the repository. No device I/O."""
import argparse
import hashlib
import json
import os
import re
from pathlib import Path
import shutil
import struct
import subprocess
import sys
from tempfile import TemporaryDirectory

from switch_build import dkp, root
from check_runtime import unsupported_services
from nro_check import validate

NAME = "ra3-first-boot"
TITLE = "Command & Conquer: Red Alert 3"
VERSION = "0.26.21"
PLAIN = "fef867d5f6c0f02188aa29df563aea952983a73d27478fb12c9b728baa003462"


def info(file):
    with file.open("rb") as stream:
        return {"bytes": file.stat().st_size, "sha256": hashlib.file_digest(stream, "sha256").hexdigest()}


def data_folder(owner, plain, app):
    source = owner / "startup/switch/games/en-es"
    files = json.loads((owner / "startup/verified.json").read_text())["files"]
    if len(files) != 1106 or "default.xex" not in files or info(plain)["sha256"] != PLAIN:
        raise ValueError("Unexpected program or incomplete EN/ES inventory")
    files["default.xex"] = info(plain)
    dest = app / "game"
    create = not dest.exists()
    # Only publish a complete, verified folder. Existing installations are read-only.
    with TemporaryDirectory(dir=app) as tmp:
        folder = Path(tmp) / "game" if create else dest
        for number, (name, record) in enumerate(files.items(), 1):
            src = plain if name == "default.xex" else source / name
            dst = folder / name
            if (not dst.resolve().is_relative_to(folder.resolve()) or
                    (name != "default.xex" and not src.resolve().is_relative_to(source.resolve()))):
                raise ValueError("Unexpected data path")
            if create:
                dst.parent.mkdir(parents=True, exist_ok=True)
                shutil.copyfile(src, dst)
            if info(dst) != record:
                raise ValueError("Game file differs from inventory " + name)
            if number % 300 == 0:
                print(f"Verified {number}/{len(files)} files", flush=True)
        if {p.relative_to(folder).as_posix() for p in folder.rglob("*") if p.is_file()} != set(files):
            raise ValueError("Unexpected game files")
        if create:
            folder.rename(dest)
    print("Verified all", len(files), "program and data files,", sum(f["bytes"] for f in files.values()), "bytes.")
    with TemporaryDirectory() as tmp:
        config = Path(tmp) / "ra3.toml"
        binary = root / ("out/startup_test.exe" if os.name == "nt" else "out/startup_test")
        for language, profile in [("english", "english 1 english"), ("spanish", "spanish 5 english")]:
            if language == "spanish":
                config.write_text('ra3_sprache = "spanish"\n')
            result = subprocess.check_output([binary, app, config], text=True, timeout=30).splitlines()
            if result != [profile, str(dest)]:
                raise ValueError("Unexpected launcher result " + str(result))
            print("PASS: startup selection", profile)
    return files


def check_dispatch(nro, symbols, entries):
    # With the Switch RELR linker the unrelocated pointers are image-relative
    # offsets. Check the actual NRO, including the entry trace and terminator.
    ptr = {name: int(addr, 16) for addr, name in re.findall(r"^(\w+) [A-Z] (\w+)$", symbols, re.M)}
    data = nro.read_bytes()
    text, text_size, _, _, writable, data_size = struct.unpack_from("<6I", data, 0x20)
    table = ptr["PPCFuncMappings"]
    descriptor = struct.unpack_from("<4IQ", data, ptr["PPCImageConfig"])
    if descriptor != (0x821b0000, 0x8d14ac, 0x82000000, 0xc30000, table):
        raise ValueError("Incorrect image descriptor")
    end = table + len(entries) * 16
    if table < writable or end + 16 > writable + data_size or any(data[end:end+16]):
        raise ValueError("Invalid mapping bounds or sentinel")
    for (address, name), (guest, native) in zip(entries, struct.iter_unpack("<QQ", data[table:end]), strict=True):
        target = "__wrap_xstart" if name == "xstart" else name
        if (guest != int(address, 16) or native != ptr[target] or native % 4 or
                not text <= native < text + text_size):
            raise ValueError("Incorrect ARM64 dispatch target " + name)
    print(f"PASS: read back {len(entries)} guest addresses and their ARM64 targets from the NRO.")


def package(work, arm, app, owner, files):
    elf = arm / (NAME + ".elf")
    game = arm / "ra3-game.a"
    if elf.stat().st_mtime_ns < max(p.stat().st_mtime_ns for p in (game, root / "out/runtime.o")):
        raise ValueError("Relink with check_link.py --elf after rebuilding either input")
    dispatch = json.loads((arm / "dispatch.json").read_text())
    if dispatch["sdk_missing"] or set(dispatch["unsupported_services"]) != unsupported_services:
        raise ValueError("Rerun the dispatch audit on this build")
    # Check the final, garbage-collected executable as well as the archive.
    symbols = subprocess.check_output(["aarch64-none-elf-nm", "--defined-only", "-g", elf], text=True)
    found = set(re.findall(r"^\w+ [A-Z] (\w+)$", symbols, re.M))
    init = (work / "ra3/generated/default/ra3_init.cpp").read_text()
    entries = re.findall(r"\{\s*(0x[0-9A-Fa-f]+),\s*(\w+)\s*\}", init)
    targets = [name for _, name in entries]
    required = set(targets) | {"main", "PPCFuncMappings", "PPCImageConfig", "xstart", "__wrap_xstart",
                               "rex_gpu_create", "rex_gpu_extra_backend", "Ra3SpeicherPruefen"}
    if len(targets) != dispatch["dispatch_targets"] or required - found:
        raise ValueError(f"Missing final ARM64 entry points: {sorted(required - found)[:10]}")
    # newlib may retain unrelated pthread stubs in the same object. Inspect
    # what the exact routine from the 0.11.0 crash calls in this build.
    worker, = [name for name in found if name.endswith("18ThreadStartRoutineEPv") and "PosixCondition" in name]
    routine = subprocess.check_output(["aarch64-none-elf-objdump", "-d", "--disassemble=" + worker, elf],
                                      text=True, errors="replace")
    if "pthread_setcanceltype" in routine or not all(target in routine for target in
            ("<RexSwitchRegisterCurrentThread>", "<RexSwitchUnregisterCurrentThread>", "<__assert_func>")):
        raise ValueError("Switch worker startup regression in final ELF")
    print("PASS: Switch thread registration and cleanup linked, asynchronous cancellation setup absent.")
    print(f"PASS: {len(targets)} dispatch entries retained after final link.")
    notes = subprocess.check_output(["aarch64-none-elf-readelf", "-n", elf], text=True)
    build = re.search(r"Build ID: ([0-9a-f]{40})", notes)[1]
    romfs = owner / "runtime-depth/romfs"
    shaders = romfs / "shaders"
    names = [f.stem for f in shaders.glob("*.dksh")]
    if (len(names) != 454 or len(list(shaders.glob("*.gmap"))) != 98 or
            (shaders / "indexed.bin").read_bytes()[:8] != b"R3I2\x06\0\0\0"):
        raise ValueError("Expected the verified six-pair game shader build")
    with TemporaryDirectory(dir=work) as tmp:
        # Keep the regression suite's shader tree unchanged.
        sys.path.insert(0, str(root / "tools/shader"))
        import presentation
        import terrain_grid
        import world_effects
        romfs = shutil.copytree(romfs, Path(tmp) / "romfs")
        shaders = romfs / "shaders"
        terrain_grid.generate(shaders)
        for source in world_effects.ocean_vertices(Path(tmp), shaders):
            presentation.compile_dksh("uam", source, "vert", shaders / (source.name + ".dksh"))
        verified = world_effects.annotate_maps(owner / "runtime-depth/host", shaders, Path(tmp))
        print(f"Verified static constant pages for {verified} packaged vertex shaders.")
        fragments = world_effects.generate(Path(tmp))
        for source in (presentation.SOURCE / "movie.frag", presentation.SOURCE / "outline.frag", *fragments.values()):
            presentation.compile_dksh("uam", source, "frag", shaders / (source.name + ".dksh"))
            names.append(source.name)
        stripped = Path(tmp) / "game.elf"
        nacp = Path(tmp) / "game.nacp"
        nro = Path(tmp) / (NAME + ".nro")
        subprocess.run(["aarch64-none-elf-strip", "--strip-all", "-o", stripped, elf], check=True)
        subprocess.run(["nacptool", "--create", TITLE, "Local development", VERSION, nacp], check=True)
        # Keep the owner's cover outside the checkout. HOME forwarders read
        # this icon and the display name from the NRO asset section.
        icon = work / "ra3-icon.jpg"
        icon_args = ["--icon=" + str(icon)] if icon.is_file() else []
        subprocess.run(["elf2nro", stripped, nro, "--nacp=" + str(nacp), *icon_args, "--romfsdir=" + str(romfs)],
                       check=True, stdout=subprocess.DEVNULL)
        size = validate(nro, shaders, TITLE, VERSION, names, game=True)
        if icon_args:
            data = nro.read_bytes()
            asset = struct.unpack_from("<I", data, 0x18)[0]
            pos, length = struct.unpack_from("<QQ", data, asset + 8)
            jpeg = icon.read_bytes()
            if (not 0 < length <= 0x20000 or not jpeg.startswith(b"\xff\xd8") or
                    b"\xff\xc0\x00\x11\x08\x01\x00\x01\x00" not in jpeg or
                    data[asset+pos:asset+pos+length] != jpeg):
                raise ValueError("Expected the local 256x256 baseline JPEG in the launcher")
            print("PASS: embedded 256x256 HOME icon matches the private cover file.")
        check_dispatch(nro, symbols, entries)
        if nro.read_bytes()[64:84].hex() != build:
            raise ValueError("NRO and ELF build IDs differ")
        report = {"title": TITLE, "version": VERSION, "build_id": build,
                  "unsupported_services": sorted(unsupported_services),
                  "files": {nro.name: info(nro), **{"game/" + name: f for name, f in files.items()}}}
        saved = arm / (NAME + "-" + build + ".elf")
        if not saved.exists():
            shutil.copyfile(elf, saved)
        if info(saved) != info(elf):
            raise ValueError("Private debug executable differs")
        nro.replace(app / nro.name)
        (work / "first-boot.json").write_text(json.dumps(report, indent=2) + "\n")
    print(f"PASS: {size} bytes, NRO, metadata, {len(names)} DKSH, 98 maps, six catalog pairs. Build {build}")
    print("Total SD bytes:", sum(f["bytes"] for f in report["files"].values()))
    print("Private package:", app)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("work", type=Path)
    parser.add_argument("plain", type=Path, help="Folder with the supplied plain program")
    parser.add_argument("--owner", type=Path, default=Path("out/owner-en-es"))
    parser.add_argument("--data-only", action="store_true")
    args = parser.parse_args()
    work = args.work.resolve()
    plain = args.plain.resolve() / "default_decrypted.xex"
    arm = work / "arm64"
    app = work / "sd/switch" / NAME
    if not (arm / "ra3-game.a").is_file() or work.is_relative_to(root) or not app.resolve().is_relative_to(work):
        parser.error("Use the private compiler output folder outside the source tree")
    os.environ["PATH"] = os.pathsep.join([str(dkp / "tools/bin"), str(Path(os.getenv("UCRT64", "C:/msys64/ucrt64")) / "bin"),
                                         os.environ["PATH"]])
    subprocess.run([sys.executable, "tests/check_program.py", work, plain], check=True)
    app.mkdir(exist_ok=True, parents=True)
    files = data_folder(args.owner.resolve(), plain, app)
    if args.data_only:
        return
    package(work, arm, app, args.owner.resolve(), files)


if __name__ == "__main__":
    main()
