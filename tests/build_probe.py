"""Build and verify a standalone Switch graphics diagnostic."""
import argparse
import os
import shutil
from nro_check import validate
import subprocess
import sys
from pathlib import Path
from tempfile import TemporaryDirectory

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tools/shader"))
import presentation


os.chdir(ROOT)
parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("--verify-only", action="store_true", help="Build in temporary storage and keep installed build artifacts intact")
mode = parser.add_mutually_exclusive_group()
mode.add_argument("--texture", action="store_true")
mode.add_argument("--xenos", action="store_true")
mode.add_argument("--pipeline", action="store_true")
mode.add_argument("--suite", action="store_true", help="Run all hardware checks in one app")
mode.add_argument("--renderer", action="store_true", help="Exercise the integrated deko3D renderer")
mode.add_argument("--effects", type=Path, help="Private disc shader folder for combined renderer, boot, 2D and depth checks")
args = parser.parse_args()
args.renderer = args.renderer or bool(args.effects)
args.suite = args.suite or args.renderer
pipeline = args.pipeline or args.suite
texture = args.texture or args.xenos or pipeline
if args.effects:
    title, version, name = "RA3 Depth Test", "0.10.0", "ra3-depth-test"
elif args.renderer:
    title, version, name = "RA3 Renderer Test", "0.6.0", "ra3-renderer-test"
elif args.suite:
    title, version, name = "RA3 Test Suite", "0.5.0", "ra3-test-suite"
elif args.pipeline:
    title, version, name = "RA3 Pipeline Test", "0.4.1", "ra3-pipeline-test"
elif args.xenos:
    title, version, name = "RA3 Draw Test", "0.3.0", "ra3-draw-test"
elif texture:
    title, version, name = "RA3 Texture Test", "0.2.1", "ra3-texture-test"
else:
    title, version, name = "RA3 Display Test", "0.1.0", "ra3-display-test"
shaders = ["present.vert", "present.frag", "present_fxaa.frag", "menu.frag", "resolve.frag"]
dkp = Path(os.environ.get("DEVKITPRO", "../deps/dkp/opt/devkitpro"))
if not (dkp / "libnx/switch.specs").is_file():
    raise SystemExit("Set DEVKITPRO to the directory containing libnx and devkitA64.")
os.environ["DEVKITPRO"] = dkp.as_posix()
os.environ["PATH"] = os.pathsep.join([str((dkp / d).resolve()) for d in ("tools/bin", "devkitA64/bin")] + [os.environ["PATH"]])
out = Path("out")
out.mkdir(exist_ok=True)
ports = dkp / "portlibs/switch"
nx = dkp / "libnx"
options = ["-std=gnu++23", "-O2", "-Wall", "-Wextra", "-Werror", "-fPIE", "-ffunction-sections",
           "-fdata-sections", "-march=armv8-a+crc+crypto", "-mtune=cortex-a57", "-mtp=soft", "-D__SWITCH__",
           "-DRA3_DISPLAY_TEST",
           "-isystem", nx / "include", "-isystem", ports / "include/freetype2", "-isystem", ports / "include",
           "-Ira3_nvk/switch/host/include/rex", "-Ira3_nvk/src/gpu"]
if args.suite:
    options.extend(["-DRA3_SUITE", "-Itests"])
if args.renderer:
    options.extend(["-DRA3_RENDERER_TEST", "-mearly-ra=none", "ra3_nvk/src/gpu/deko_output.cpp"])
if args.effects:
    options.append("-DRA3_EFFECT_TEST")
if args.xenos or pipeline:
    import xenos_build
    options.extend(xenos_build.options(switch=True))
with TemporaryDirectory(dir=out) as tmp:
    work = Path(tmp).relative_to(ROOT) if Path(tmp).is_absolute() else Path(tmp)
    romfs = work / "romfs"
    if pipeline:
        options.extend(xenos_build.replay_options(work))
    if texture:
        import texture_fixture
        options.append("-DRA3_TEXTURE_TEST")
        options.append(f'-DRA3_TEST_VERSION="{version}"')
        quad = work / "translated"
        texture_fixture.translate(quad, "uam", xenos=args.xenos or pipeline, catalog=args.renderer)
        src = quad / "romfs/shaders"
        (romfs / "shaders").mkdir(parents=True)
        if args.renderer:
            shaders.extend(texture_fixture.PREFIX + "." + stage for stage in ("vert","frag","fast.frag"))
            if args.effects:
                shaders.extend(texture_fixture.stage_effects(args.effects,quad))
            shutil.copyfile(src/"indexed.bin",romfs/"shaders/indexed.bin")
        else:
            (src / (texture_fixture.PREFIX + ".fast.frag.dksh")).rename(src / "quad.fast.frag.dksh")
            shaders.extend(["quad.vert","quad.frag","quad.fast.frag"])
        for shader in shaders:
            shutil.copyfile(src / (shader+".dksh"), romfs / "shaders" / (shader+".dksh"))
    else:
        presentation.build("uam", romfs / "shaders")
    elf = work / "display.elf"
    main = "tests/suite_main.cpp" if args.suite else "tests/switch_probe.cpp"
    subprocess.run(["aarch64-none-elf-g++", *options, main, "ra3_nvk/switch/host/ra3_menue.cpp",
                    "-specs=" + (nx / "switch.specs").as_posix(), "-L" + (nx / "lib").as_posix(),
                    "-L" + (ports / "lib").as_posix(), "-Wl,--start-group", "-lfreetype", "-lharfbuzz",
                    "-lpng", "-lbz2", "-lz", "-Wl,--end-group", "-ldeko3d",
                    "-lnx", "-o", elf], check=True)
    subprocess.run(["aarch64-none-elf-size", elf], check=True)
    nacp = work / "display.nacp"
    subprocess.run(["nacptool", "--create", title, "Local development", version, nacp], check=True)
    nro = work / (name+".nro")
    subprocess.run(["elf2nro", elf, nro, "--nacp=" + str(nacp), "--romfsdir=" + str(romfs)], check=True)
    size = validate(nro, romfs / "shaders", title, version, shaders)
    # Keep the owner's shaders separate from the synthetic diagnostic packages.
    target = (args.effects if args.effects else out) / nro.name
    build_id = nro.read_bytes()[64:84].hex()
    if not args.verify_only:
        elf.replace(target.parent / (name + "-" + build_id + ".elf"))
        nro.replace(target)
    print("Temporary build" if args.verify_only else target, size, "bytes. Verified NRO, NACP and",
          len(shaders), "RomFS shaders. Build", build_id)
