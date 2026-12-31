"""Build the EN/ES Switch port locally. See BUILD.md for the required inputs."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
from tempfile import TemporaryDirectory
from urllib.request import urlopen

ROOT = Path(__file__).resolve().parent
SDK = "678f3ff20ef4229b2653410da7e8328973b2f081"
TRANSLATOR = "1f08fa20099f9bbe287e184ab2821af5afa43ee8"
MODULES = "FFmpeg cli11 fmt imgui inja o1heap simde spdlog tomlplusplus utfcpp xxHash".split()
INVENTORY = "837e771ae05f3d1a8f698ff21ae4fe33d23be1fa2ed21608c2ad9fe681c81e5a"
PAIRS = (
    "BFB98BC31BD02A6B:5782B410D6BC7335", "945BB9A92589527F:5782B410D6BC7335",
    "945BB9A92589527F:4D6188049A87787E", "945BB9A92589527F:CD39BB0A46381CE9",
    "05C32E6F83FB6F93:1E377F6A4E930920", "05C32E6F83FB6F93:5782B410D6BC7335",
)


def run(*args):
    print("+", *args, flush=True)
    subprocess.run(args, check=True)


def script(name, *args):
    run(sys.executable, "-u", name + ".py", *args)


def setup(work):
    """Fetch source dependencies only. Never change an existing checkout's revision."""
    sdk = work / "sdk"
    if not sdk.exists():
        with TemporaryDirectory(dir=work) as tmp:
            repo = Path(tmp) / "sdk"
            run("git", "init", "-q", repo)
            run("git", "-C", repo, "config", "core.autocrlf", "false")
            run("git", "-C", repo, "remote", "add", "origin", "https://github.com/nx-mod/rexglue-sdk-nx.git")
            run("git", "-C", repo, "fetch", "--depth=1", "origin", SDK)
            run("git", "-C", repo, "checkout", "--detach", SDK)
            repo.rename(sdk)
    if subprocess.check_output(["git", "-C", sdk, "rev-parse", "HEAD"], text=True).strip() != SDK:
        raise ValueError("Unexpected SDK revision. Use a fresh --work folder.")
    run("git", "-C", sdk, "-c", "core.autocrlf=false", "submodule", "update",
        "--init", "--depth=1", "--jobs=3", "--", *("thirdparty/" + mod for mod in MODULES))
    from build_shaders import DIGESTS
    dest = work / "translator"
    dest.mkdir(exist_ok=True)
    for module, digest in DIGESTS.items():
        target = dest / (module + ".py")
        if target.exists():
            data = target.read_bytes()
        else:
            url = f"https://raw.githubusercontent.com/surblazer/legobatman-recomp/{TRANSLATOR}/tools/scripts/{target.name}"
            with urlopen(url, timeout=60) as response:
                data = response.read(2_000_000)
        data = data.replace(b"\r\n", b"\n")
        if hashlib.sha256(data).hexdigest() != digest:
            raise ValueError(f"Incorrect translator revision at {target}")
        if not target.exists():
            target.write_bytes(data)


def configure(work):
    sdk = work / "sdk"
    third = sdk / "thirdparty"
    dkp = Path(os.environ.get("DEVKITPRO", "C:/devkitPro")).resolve()
    ucrt = Path(os.environ.get("UCRT64", "C:/msys64/ucrt64")).resolve()
    paths = dict(DEVKITPRO=dkp, UCRT64=ucrt, RA3_SDK=sdk, RA3_SDK_OVERLAY=sdk,
                 RA3_CODEGEN_SOURCE=sdk, RA3_FMT=third / "fmt", RA3_SIMDE=third / "simde",
                 RA3_SPDLOG=third / "spdlog", RA3_TRANSLATOR=work / "translator")
    os.environ.update({k: str(v) for k, v in paths.items()})
    os.environ["PATH"] = os.pathsep.join([str(ucrt / "bin"), str(dkp / "tools/bin"),
                                         str(dkp / "devkitA64/bin"), os.environ["PATH"]])
    os.environ["PYTHONUTF8"] = "1"
    required = [dkp / "libnx/switch.specs", dkp / "libnx/lib/libdeko3d.a",
                ucrt / "include/openssl/sha.h", sdk / "resources/templates",
                sdk / "src/codegen/codegen_writer.cpp", third / "FFmpeg/libavcodec/codec_id.h",
                third / "inja/single_include/inja/inja.hpp", third / "simde/simde/x86/avx.h",
                work / "translator/xenos2glsl.py", work / "translator/vs_generic_key.py"]
    required.extend(dkp / f"portlibs/switch/lib/lib{name}.a" for name in ("freetype","harfbuzz","png","bz2","z"))
    missing = [str(p) for p in required if not p.exists()]
    missing.extend(cmd for cmd in ("git", "gcc", "g++", "aarch64-none-elf-g++", "uam", "elf2nro", "nacptool")
                   if not shutil.which(cmd))
    if missing:
        raise ValueError("Missing dependencies. Run setup and check BUILD.md.\n" + "\n".join(missing))


def inventory(files):
    # Aggregate hash pins file names, lengths and contents without publishing a disc index.
    data = json.dumps(files, sort_keys=True, separators=(",", ":")).encode()
    if hashlib.sha256(data).hexdigest() != INVENTORY:
        raise ValueError("Expected the complete, unmodified English/Spanish Xbox 360 release. Check file names and contents.")


def extracted(folder, startup):
    # Accept an original extracted tree, ignoring system update files outside Data.
    from package_game import info
    names = ["default.xex", "filesystem.cfg", "english.cfg", "spanish.cfg"]
    names.extend(p.relative_to(folder).as_posix() for p in (folder / "Data").rglob("*") if p.is_file())
    if len(names) != 1106 or any(not (folder / n).resolve().is_relative_to(folder) for n in names):
        raise ValueError("Expected the Xbox disc root with 1,106 original files including Data and default.xex")
    files = {n: info(folder / n) for n in names}
    inventory(files)
    with TemporaryDirectory(dir=startup.parent) as tmp:
        stage = Path(tmp) / "startup"
        for name in files:
            dest = stage / "switch/games/en-es" / name
            dest.parent.mkdir(parents=True, exist_ok=True)
            shutil.copyfile(folder / name, dest)
        (stage / "verified.json").write_text(json.dumps(dict(files=files)))
        stage.rename(startup)


def build(args, work):
    configure(work)
    from package_game import PLAIN, info
    from translate_game import layout
    plain = args.plain.resolve()
    program = plain / "default_decrypted.xex"
    if info(program)["sha256"] != PLAIN:
        raise ValueError("Expected the matching plain EN/ES program. See BUILD.md.")
    layout((plain / "default_decrypted.exe").read_bytes(), program.read_bytes())
    owner = work / "owner"
    startup = owner / "startup"
    if args.game:
        game = args.game.resolve(strict=True)
        if game.is_relative_to(ROOT) or work.is_relative_to(game) or game.is_relative_to(work):
            raise ValueError("Keep original inputs separate from the source and private work folders.")
        if startup.exists():
            raise ValueError("This workspace is already staged. Omit --game to reuse it or choose a new --work.")
        owner.mkdir(exist_ok=True)
        if game.is_dir():
            extracted(game, startup)
        else:
            script("tools/stage_game", startup, "--disc", game)
    if not (startup / "verified.json").is_file():
        raise ValueError("Pass --game with the original ISO or extracted disc directory on first use.")
    inventory(json.loads((startup / "verified.json").read_text())["files"])
    script("tests/check_startup", "--local", startup)
    if args.command == "check":
        print("Inputs and startup checks passed. Ready to build.")
        return
    programs = owner / "programs"
    shaders = owner / "runtime-depth"
    if not programs.exists():
        script("tools/shader/build_analyzer")
        script("tools/shader/game_shaders", startup / "switch/games/en-es/Data/system.big", programs)
    if not shaders.exists():
        script("tools/shader/build_shaders", programs, shaders, "--tools", work / "translator",
               *(v for pair in PAIRS for v in ("--generic-pair", pair)))
    for name in ("check_bridge", "check_app", "build_switch_audio", "check_game_hooks", "check_runtime"):
        script("tests/" + name)
    script("tests/build_pc_codegen", work, "--jobs", str(args.jobs))
    script("tests/translate_game", work, plain)
    script("tests/build_game_archive", work, "--jobs", str(args.jobs), "--movie-neon", "--mixer-locals",
           "--block-locals", "--gameplay-cpu")
    script("tests/check_generated", work)
    arm = work / "arm64"
    script("tests/check_link", "--game-archive", arm / "ra3-game.a", "--elf", arm / "ra3-first-boot.elf")
    script("tests/package_game", work, plain, "--owner", owner)
    print("Copy this directory to the SD card's switch folder:", work / "sd/switch/ra3-first-boot")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("command", choices=["setup", "check", "build", "test"])
    parser.add_argument("--work", type=Path, required=True, help="Dedicated private directory outside this checkout")
    parser.add_argument("--game", type=Path, help="Original EN/ES disc image or extracted root (first run only)")
    parser.add_argument("--plain", type=Path, help="Folder containing both matching plain program files")
    parser.add_argument("--jobs", type=int, choices=range(1, 17), default=4)
    args = parser.parse_args()
    work = args.work.resolve()
    if sys.version_info < (3, 11) or os.name != "nt":
        parser.error("Use Windows and Python 3.11 or newer.")
    if work.is_relative_to(ROOT) or ROOT.is_relative_to(work):
        parser.error("--work must be separate from the source checkout")
    os.chdir(ROOT)
    sys.path[:0] = [str(ROOT / p) for p in ("tests", "tools/shader")]
    work.mkdir(parents=True, exist_ok=True)
    if args.command == "setup":
        setup(work)
    elif args.command == "test":
        configure(work)
        owner = work / "owner"
        if not (owner / "runtime-depth/romfs/shaders/indexed.bin").is_file():
            parser.error("Build the private shader catalog first.")
        script("tests/check_host")
        script("tests/check_suite", "--effects", owner, "--runtime", owner / "runtime-depth")
    else:
        if not args.plain:
            parser.error("--plain is required for check and build")
        build(args, work)


if __name__ == "__main__":
    try:
        main()
    except (OSError, ValueError, subprocess.CalledProcessError) as exc:
        sys.exit(str(exc))
