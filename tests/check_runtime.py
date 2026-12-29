"""Link the Switch launcher against the Xbox services, menus and SDK raw XMA codec."""
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
import hashlib
import json
import os
import re
import subprocess
from tempfile import TemporaryDirectory

from switch_build import dkp, overlay, prepare_sdk, sdk, source


patches = ["include/rex/rex_app.h", "include/rex/logging/api.h", "include/rex/ui/imgui_dialog.h",
           "include/rex/kernel/xam/private.h", "src/kernel/CMakeLists.txt", "src/kernel/xam/xam_ui.cpp",
           "src/system/xam/user_profile.cpp", "src/kernel/xboxkrnl/xboxkrnl_threading.cpp"]
new_files = ["include/rex/ui/switch_keyboard.h"]
out = Path("out").resolve()
cache = out / "runtime-obj"
cache.mkdir(exist_ok=True, parents=True)
game_units = ["ra3_nvk/src/" + name for name in ("main.cpp", "ra3_aufloesung.cpp", "ra3_spielstand.cpp")]
game_units.extend(["tests/switch_hash.cpp", "tests/switch_program.cpp"])
unsupported_services = {"XeKeysConsolePrivateKeySign", "XeKeysConsoleSignatureVerification"}
game_hooks = {"sub_822937F8", "sub_822938B0", "sub_827FB2A8", "sub_829A9928", "sub_822221F8", "sub_822201E0"}
game_strings = {"sub_827D0E58", "sub_827CFE98", "sub_827CFB70"}


def sources(work):
    yield from game_units
    # Match the SDK's patched kernel list, including the USB camera registration.
    cmake = (work / "src/kernel/CMakeLists.txt").read_text()
    block = cmake.split("set(REXKERNEL_SOURCES", 1)[1].split("\n)", 1)[0]
    for name in re.findall(r"^\s*([\w/]+\.cpp)\s*$", block, re.M):
        if name != "xboxkrnl/xboxkrnl_crypt.cpp":
            yield "src/kernel/" + name
    for folder, names in {
        "src/system": "achievement_manager achievements kernel_module xfile xiocompletion xnotifylistener "
                      "xenumerator xsocket xsymboliclink xmodule util/xdbf_utils util/gameinfo_utils module "
                      "xam/app_manager xam/content_manager xam/user_profile user_module elf_module",
        "src/filesystem/devices": "stfs_container_device stfs_container_entry stfs_container_file",
        "src/audio": "xma_context xma_decoder xma_register_file nop/nop_audio_system",
        "src/core": "socket_posix hash",
        "src/ui": "image_decode switch_dk_libc overlay/achievement_icon_cache overlay/achievement_toast "
                  "overlay/achievements_overlay overlay/console_commands overlay/console_overlay overlay/settings_overlay",
        "thirdparty/imgui": "imgui imgui_draw imgui_tables imgui_widgets imgui_demo",
        "thirdparty/spdlog/src": "async cfg color_sinks file_sinks spdlog stdout_sinks",
    }.items():
        for name in names.split():
            yield f"{folder}/{name}.cpp"
    yield "thirdparty/fmt/src/format.cc"
    yield "thirdparty/fmt/src/os.cc"
    yield "thirdparty/o1heap/o1heap/o1heap.c"
    yield "thirdparty/xxHash/xxhash.c"


def runtime_flags(work):
    options = prepare_sdk(work, patches, new_files)
    # private.h uses a quoted relative include from its original directory.
    inc = "include/rex/kernel/xam/module_export_groups.inc"
    (work / inc).write_bytes(source(inc).read_bytes())
    paths = []
    for base in (sdk, overlay):
        paths.extend(base / p for p in ("switch_compat", "thirdparty/o1heap/o1heap", "thirdparty/xxHash",
                                        "thirdparty/FFmpeg", "thirdparty/stb", "thirdparty/fmt/include",
                                        "thirdparty/spdlog/include", "thirdparty"))
    return ([arg for p in paths for arg in ("-isystem", str(p))] +
            [str(arg) for arg in options if arg != "-Werror"] +
            ["-ffunction-sections", "-fdata-sections", "-DIMGUI_DISABLE_DEFAULT_SHELL_FUNCTIONS"])


def compile_unit(work, name, options, build_id):
    if name in game_units:
        src = Path(name).resolve()
    else:
        src = work / name if name in patches else source(name)
    obj = cache / (name.replace("/", "_") + ".o")
    dep = obj.with_suffix(".d")
    log = obj.with_suffix(".log")
    compiler = "aarch64-none-elf-g++"
    flags = list(options)
    if name in game_units:
        flags.append("-Werror")
    if src.suffix == ".c":
        compiler = "aarch64-none-elf-gcc"
        flags.remove("-std=gnu++23")
        flags.remove("-fno-char8_t")
    if name.endswith("/o1heap.c"):
        flags.append('-DO1HEAP_CONFIG_HEADER="rex/o1heap_config.h"')
    if name.startswith("thirdparty/spdlog/"):
        # devkitA64's newlib does not expose tm_gmtoff.
        flags.append("-DSPDLOG_NO_TZ_OFFSET")
    # The patch tree moves on every invocation. Hash its contents once, then
    # check GCC's dependency list for changes outside the temporary tree.
    key = [s.replace(str(work), "<build>") for s in [compiler, str(src), *flags]]
    signature = hashlib.sha256(json.dumps([build_id, key]).encode()).hexdigest()
    stamp = obj.with_suffix(".key")
    if obj.is_file() and dep.is_file() and stamp.is_file():
        digest, _, previous = stamp.read_text().partition("\n")
        if digest == signature and previous:
            raw = dep.read_text().replace("\\\n", " ").partition(": ")[2]
            deps = [Path(p.replace("\\ ", " ")) for p in re.findall(r"(?:\\ |[^\s])+", raw)]
            changed = obj.stat().st_mtime_ns
            if deps and all(p.is_relative_to(previous) or (p.is_file() and p.stat().st_mtime_ns <= changed)
                            for p in deps):
                return obj
    stamp.unlink(missing_ok=True)
    result = subprocess.run([compiler, *flags, "-MD", "-MT", "unit", "-MF", dep, "-c", src, "-o", obj],
                            capture_output=True, text=True, encoding="utf-8", errors="replace")
    log.write_text(result.stderr, encoding="utf-8")
    if result.returncode:
        errors = [line for line in result.stderr.splitlines() if "error:" in line]
        print(name, (errors or [result.stderr])[0][:490], flush=True)
        return None
    stamp.write_text(signature + "\n" + str(work))
    return obj


def link(work, objects):
    product = work / "runtime.o"
    archives = ["rex-av.a", "libfreetype.a", "libharfbuzz.a", "libpng.a", "libbz2.a", "libz.a"]
    libs = dkp / "portlibs/switch/lib"
    command = ["aarch64-none-elf-ld", "-r", out / "startup.o", *objects, "--start-group",
               *(out / a if a == "rex-av.a" else libs / a for a in archives),
               "--end-group", "-o", product]
    subprocess.run(command, check=True)
    defs = subprocess.check_output(["aarch64-none-elf-nm", "--defined-only", "-C", product], text=True)
    imports = subprocess.check_output(["aarch64-none-elf-nm", "-u", "-C", product], text=True)
    (out / "runtime-imports.txt").write_text(imports, encoding="utf-8")
    # Verify the entry points visible to generated game calls, in addition to the SDK methods.
    exports = set(re.findall(r" T __imp__(\w+)$", defs, re.M))
    required = {"ExCreateThread", "NtCreateFile", "NtReadFile", "VdInitializeEngines", "VdQueryVideoMode",
                "VdSwap", "XamInputGetState", "XamShowKeyboardUI", "XamUserGetSigninState", "XamContentCreate",
                "XAudioRegisterRenderDriverClient", "XMAInitializeContext", "XeCryptSha"}
    required.update(unsupported_services)
    if required - exports:
        raise SystemExit("Missing guest entry points " + str(sorted(required - exports)))
    for entry in ("Ra3Image()", "rex::kernel::xam::xeXamHasKeyboard(", "rex::kernel::xam::xeXamShowKeyboard(",
                  "rex::kernel::InitializeKernel(", "rex::kernel::crt::InitHeap(",
                  "rex::kernel::xboxkrnl::VdQueryVideoMode(", "rex::system::xam::UserProfile::UserProfile(",
                  "rex::system::xam::ContentManager::ContentManager(", "rex::ui::SettingsDialog::SettingsDialog(",
                  "rex::system::AchievementManager::LoadUnlockState(", "rex::audio::XmaDecoder::Setup(",
                  "rex::audio::XmaContext::Setup(", "ff_xmaframes_decoder", "avcodec_find_decoder", "avcodec_send_packet",
                  "rex::system::UserModule::LoadFromFile(", "rex::filesystem::StfsContainerDevice::Initialize(",
                  "avcodec_receive_frame", "rex::system::KernelState::PrepareModuleLaunch(", "rex_gpu_create"):
        if not any(" " + kind + " " + entry in defs for kind in ("T", "D", "R")):
            raise SystemExit("Missing implementation " + entry)
    hooks = set(re.findall(r" T (sub_[0-9A-F]{8})$", defs, re.M))
    originals = set(re.findall(r" U __imp__(sub_[0-9A-F]{8})$", imports, re.M))
    if hooks != game_hooks or originals != game_hooks | game_strings:
        raise SystemExit(f"Unexpected hook definitions {sorted(hooks)} or game imports {sorted(originals)}")
    if not re.search(r" U PPCImageConfig$", imports, re.M) or " U Ra3Image()" in imports:
        raise SystemExit("The launcher must bind Ra3Image and reference the generated PPCImageConfig")
    for prefix in ("rex::kernel::InitializeKernel", "rex::kernel::crt::InitHeap", "rex::audio::Xma",
                   "rex::system::AchievementManager::", "rex::ui::SettingsDialog::", "avcodec_", "av_frame_",
                   "av_packet_", "ff_xma", "o1heap", "FT_", "hb_", "ImGui::", "rex::system::UserModule::",
                   "rex::filesystem::StfsContainer", "rex::runtime::XexModule::", "FLAGS_ra3_"):
        if " U " + prefix in imports:
            raise SystemExit("Unresolved runtime dependency " + prefix)
    os.replace(product, out / product.name)
    (out / "runtime-exports.txt").write_text("\n".join(sorted(exports)) + "\n", encoding="utf-8")
    print(f"PASS: {len(required)} required guest entry points present in {len(exports)} SDK exports.")
    print(f"PASS: {len(objects)} runtime and library sources linked to the ARM64 startup object.")
    print("PASS: kernel initialization, heap, video mode, profile, achievements, dialogs and XMAFRAMES.")
    print(f"PASS: Ra3Image, {len(hooks)} strong hooks, Switch keyboard and {len(originals)} guest function references.")
    print(f"Relocatable file only. {len(imports.splitlines())} imports remain, including PPCImageConfig.")


def main():
    for file, script in (("startup.o", "check_app.py"), ("rex-av.a", "build_switch_audio.py")):
        if not (out / file).is_file():
            raise SystemExit(f"Run python tests/{script} first")
    with TemporaryDirectory(dir=out) as tmp:
        work = Path(tmp)
        flags = runtime_flags(work)
        inputs = list(sources(work))
        build_id = hashlib.sha256(subprocess.check_output(["aarch64-none-elf-g++", "--version"]))
        for path in sorted(work.rglob("*")):
            if path.is_file():
                content = re.sub(rb'^#define REXGLUE_BUILD_TIMESTAMP .*$', b'', path.read_bytes(), flags=re.M)
                build_id.update(path.relative_to(work).as_posix().encode() + b"\0" + content)
        print(f"Checking {len(inputs)} game binding, kernel, audio, UI and library sources", flush=True)
        with ThreadPoolExecutor(max_workers=4) as pool:
            objects = list(pool.map(lambda item: compile_unit(work, item, flags, build_id.hexdigest()), inputs))
        if None in objects:
            raise SystemExit(f"Compilation failed for {objects.count(None)} sources. See out/runtime-obj/*.log")
        link(work, objects)


if __name__ == "__main__":
    main()
