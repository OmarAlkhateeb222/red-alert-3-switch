"""Shared compiler and SDK paths for the ARM64 integration checks."""
import os
from datetime import datetime, timezone
import re
import subprocess
from pathlib import Path

root = Path(__file__).resolve().parents[1]
os.chdir(root)
sdk = Path(os.getenv("RA3_SDK", "../deps/rexglue-sdk-nx")).resolve()
overlay = Path(os.getenv("RA3_SDK_OVERLAY", "out/boot-sdk")).resolve()


def source(path):
    return sdk / path if (sdk / path).is_file() else overlay / path


fmt = Path(os.getenv("RA3_FMT", "../deps/fmt")).resolve()
simde = Path(os.getenv("RA3_SIMDE", "../deps/simde")).resolve()
spdlog = Path(os.getenv("RA3_SPDLOG", "../deps/spdlog")).resolve()
if not (spdlog / "include/spdlog/spdlog.h").is_file() and "RA3_SPDLOG" not in os.environ:
    spdlog = sdk / "thirdparty/spdlog"
if not (simde / "simde/x86/avx.h").is_file() and "RA3_SIMDE" not in os.environ:
    simde = sdk / "thirdparty/simde"
dkp = Path(os.getenv("DEVKITPRO", "../deps/dkp/opt/devkitpro")).resolve()
os.environ["PATH"] = str(dkp / "devkitA64/bin") + os.pathsep + os.environ["PATH"]
patch = (root / "sdk-nvk.patch").read_bytes().replace(b"\r\n", b"\n")
# Match the SDK's UTF-8 string ABI and avoid fusing separate PPC arithmetic operations.
options = ["-std=gnu++23", "-fno-char8_t", "-fno-strict-aliasing", "-ffp-contract=off",
           "-O2", "-Wall", "-Werror", "-fPIE", "-mearly-ra=none", "-march=armv8-a+crc+crypto",
           "-mtune=cortex-a57", "-mtp=soft", "-D__SWITCH__", "-isystem", dkp / "libnx/include",
           "-isystem", dkp / "portlibs/switch/include/freetype2", "-isystem", sdk / "include",
           "-isystem", fmt / "include"]
sdk_options = options + ["-isystem", simde, "-isystem", dkp / "portlibs/switch/include",
            "-isystem", spdlog / "include", "-DSPDLOG_FMT_EXTERNAL", "-DSPDLOG_COMPILED_LIB"]


def version_header(build):
    # No SDK installation is needed for this compile check. Use the source template.
    template = source("include/rex/version.h.in").read_text()
    version = re.search(r"\bVERSION\s+(\d+\.\d+\.\d+)", source("CMakeLists.txt").read_text())[1]
    values = dict(zip(("REXGLUE_DERIVED_MAJOR", "REXGLUE_DERIVED_MINOR", "REXGLUE_DERIVED_PATCH"),
                      version.split(".")))
    values.update(REXGLUE_DERIVED_TWEAK="0", REXGLUE_FULL_VERSION=version + "-compile-check",
                  REXGLUE_NUMERIC_VERSION=version, REXGLUE_FLOOR_VERSION=version,
                  REXGLUE_VERSION_CHANNEL="dev", REX_PLATFORM="switch-arm64",
                  REXGLUE_BUILD_TIMESTAMP=datetime.now(timezone.utc).strftime("%Y%m%d_%H%M"))
    (build / "include/rex/version.h").write_text(re.sub(r"@(\w+)@", lambda m: values[m[1]], template))


def prepare_sdk(work, patched, created):
    """Apply selected SDK changes to temporary source copies for one integration check."""
    originals = {}
    for path in patched:
        target = work / path
        target.parent.mkdir(parents=True, exist_ok=True)
        originals[path] = source(path).read_bytes().replace(b"\r\n", b"\n")
        target.write_bytes(originals[path])
    # Inside out/ Git treats patches as relative to the enclosing checkout and
    # silently skips every path outside the temporary directory.
    env = dict(os.environ, GIT_CEILING_DIRECTORIES=str(work.resolve().parent))
    subprocess.run(["git", "-c", "core.autocrlf=false", "apply", *["--include=" + p for p in patched + created], "-"],
                   cwd=work, env=env, input=patch, check=True)
    for path in patched + created:
        target = work / path
        if not target.is_file() or target.read_bytes() == originals.get(path, b""):
            raise RuntimeError(f"SDK patch did not take effect for {path}")
    version_header(work)
    includes = [work / "include", overlay / "include", sdk / "src/core", overlay / "src/core"]
    for base in (sdk, overlay):
        includes.extend(base / "thirdparty" / p for p in
                        ("imgui", "cli11/include", "tomlplusplus/include", "utfcpp/source", "disruptorplus/include"))
    return [arg for folder in includes for arg in ("-isystem", folder)] + sdk_options + [
        '-DREXGLUE_BUILD_CONFIG="Release"', "-DREXGLUE_SWITCH_DEKO3D=0"]
