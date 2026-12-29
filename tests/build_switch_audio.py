"""Build the pinned SDK's FFmpeg fork with its Switch overlay and raw XMA decoder."""
from concurrent.futures import ThreadPoolExecutor
import os
from pathlib import Path
import re
import shutil
import subprocess
from tempfile import TemporaryDirectory

from switch_build import dkp, overlay, sdk, source


def ffmpeg_sources(cmake):
    # Only the portable and ARM64 source blocks of this pinned SDK apply to Horizon.
    paths = []
    for lib in ("libavutil", "libavcodec"):
        common = re.search(r"add_library\(" + lib + r" STATIC(.*?)\n\)", cmake, re.S)
        arm = re.search(r"if\(IS_ARM64\)\s+target_sources\(" + lib + r" PRIVATE(.*?)\)", cmake, re.S)
        if not common or not arm:
            raise ValueError("Unrecognized SDK source definitions for " + lib)
        for block in (common[1], arm[1]):
            paths.extend(re.findall(r"^\s*\$\{FFMPEG_DIR\}/([\w./-]+\.[cS])\s*(?:#.*)?$", block, re.M))
    if len(set(paths)) != len(paths) or "libavcodec/wmaprodec.c" not in paths:
        raise ValueError("Unexpected FFmpeg source list")
    return paths


def build():
    workdir = Path("out").resolve()
    workdir.mkdir(exist_ok=True)
    paths = ffmpeg_sources(source("thirdparty/CMakeLists.txt").read_text())
    with TemporaryDirectory(dir=workdir) as name:
        tmp = Path(name)
        tree = tmp / "FFmpeg"
        original = source("thirdparty/FFmpeg/libavcodec/codec_id.h").parents[1]
        if "AV_CODEC_ID_XMAFRAMES" not in (original / "libavcodec/codec_id.h").read_text():
            raise ValueError("Expected the SDK's FFmpeg submodule with XMAFRAMES")
        # The FFT templates use quoted includes, so they must be next to the sources.
        shutil.copytree(original, tree, ignore=shutil.ignore_patterns(".git"))
        shutil.copytree(source("switch/overlay/FFmpeg/config.h").parent, tree, dirs_exist_ok=True)
        for item in ("codec_list.c", "parser_list.c", "bsf_list.c"):
            shutil.copyfile(source("thirdparty/ffmpeg-overlay/" + item), tree / "libavcodec" / item)
        flags = ["-O2", "-fPIE", "-ffunction-sections", "-fdata-sections", "-fvisibility=hidden",
                 "-march=armv8-a+crc+crypto", "-mtune=cortex-a57", "-mtp=soft", "-D__SWITCH__",
                 "-DHAVE_AV_CONFIG_H", "-D_USE_MATH_DEFINES", "-DHAVE_NEON=1", "-DHAVE_ARMV8=1",
                 "-DHAVE_INLINE_ASM=1", "-I.", "-Icompat/atomics/gcc", "-isystem", dkp / "libnx/include",
                 "-I", sdk / "switch_compat", "-I", overlay / "switch_compat", "-w"]

        def compile_source(path):
            obj = tmp / (path.replace("/", "_") + ".o")
            result = subprocess.run(["aarch64-none-elf-gcc", *flags, "-c", path, "-o", obj],
                                    cwd=tree, capture_output=True, text=True, errors="replace")
            if result.returncode:
                print(path, result.stderr[:1200], flush=True)
                return None
            return obj

        print(f"Compiling {len(paths)} FFmpeg sources for ARM64", flush=True)
        with ThreadPoolExecutor(max_workers=4) as pool:
            objects = list(pool.map(compile_source, paths))
        if None in objects:
            raise SystemExit(f"FFmpeg compilation failed for {objects.count(None)} sources")
        registered = subprocess.check_output(["aarch64-none-elf-nm", "-u", tmp / "libavcodec_allcodecs.c.o"],
                                             text=True)
        if " U ff_xmaframes_decoder" not in registered:
            raise SystemExit("Raw XMA decoder was omitted from the FFmpeg registry")
        archive = tmp / "rex-av.a"
        # Relative names keep the command within Windows' argument limit.
        subprocess.run(["aarch64-none-elf-ar", "rcs", archive, *(o.name for o in objects)], cwd=tmp, check=True)
        defs = subprocess.check_output(["aarch64-none-elf-nm", "--defined-only", archive], text=True)
        for entry in ("ff_xmaframes_decoder", "avcodec_find_decoder", "avcodec_send_packet", "avcodec_receive_frame"):
            if not re.search(r" [TDR] " + entry + r"$", defs, re.M):
                raise SystemExit("Missing codec implementation " + entry)
        os.replace(archive, workdir / archive.name)
        print("PASS: ARM64 XMAFRAMES decoder present and registered in out/rex-av.a.")


if __name__ == "__main__":
    build()
