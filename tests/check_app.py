"""Cross-compile the Switch entry point and partial-link it to the tested GPU plugin."""
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
import subprocess
from tempfile import TemporaryDirectory

from switch_build import prepare_sdk, source


patched = ["include/rex/rex_app.h", "include/rex/logging/api.h", "include/rex/ui/imgui_dialog.h",
           "src/ui/switch_apm.cpp",
           "src/input/input_system.cpp", "src/input/switch/switch_input_driver.cpp",
           "src/ui/rex_app.cpp", "src/ui/switch_perf.cpp", "src/ui/imgui_drawer.cpp",
           "src/core/guest_memory_switch.cpp", "src/core/logging.cpp", "src/system/xthread.cpp",
           "src/core/threading_posix.cpp"]
created = ["include/rex/ui/switch_keyboard.h", "src/ui/switch_keyboard.cpp"]
units = ["src/system/xmemory.cpp", "src/system/thread_state.cpp", "src/system/thread.cpp",
         "src/system/kernel_state.cpp", "src/system/mmio_handler.cpp", "src/system/xobject.cpp",
         "src/system/xevent.cpp", "src/system/xmutant.cpp", "src/system/xsemaphore.cpp", "src/system/xtimer.cpp",
         "src/system/util/object_table.cpp", "src/system/util/native_list.cpp", "src/system/ppc_types.cpp",
         "src/system/entry_table.cpp", "src/ui/switch_crash_hooks.c",
         "src/system/function_dispatcher.cpp", "src/system/export_resolver.cpp",
         "src/input/device_assignment.cpp", "src/input/state_merge.cpp", "src/input/mnk/mnk_input_driver.cpp",
         "src/input/nop/nop_input_driver.cpp", "src/audio/audio_driver.cpp", "src/audio/audio_system.cpp",
         "src/audio/downmix.cpp", "src/ui/immediate_drawer.cpp", "src/ui/presenter.cpp", "src/ui/graphics_util.cpp",
         "src/ui/graphics_upload_buffer_pool.cpp", "src/ui/menu_item.cpp",
         "src/ui/windowed_app_main_switch.cpp", "src/ui/windowed_app_context_switch.cpp",
         "src/ui/windowed_app_context.cpp", "src/ui/windowed_app.cpp", "src/ui/window_switch.cpp",
         "src/ui/window.cpp", "src/ui/switch_sysclk.cpp",
         "src/ui/switch_saltynx.cpp", "src/system/gpu_plugin_loader.cpp", "src/system/runtime.cpp",
         "src/filesystem/first_launch.cpp", "src/filesystem/disc_image_extract.cpp",
         "src/filesystem/device.cpp", "src/filesystem/entry.cpp", "src/filesystem/virtual_file_system.cpp",
         "src/filesystem/devices/host_path_device.cpp", "src/filesystem/devices/host_path_entry.cpp",
         "src/filesystem/devices/host_path_file.cpp", "src/ui/runtime_switch.cpp", "src/ui/keybinds.cpp",
         "src/ui/overlay/debug_overlay.cpp", "src/ui/imgui_dialog.cpp", "src/audio/switch/switch_audio_system.cpp",
         "src/system/embedded_metadata.cpp", "src/system/guest_path.cpp", "src/filesystem/devices/null_device.cpp",
         "src/filesystem/devices/null_entry.cpp", "src/filesystem/devices/null_file.cpp"]
units += ["src/core/" + path for path in (
    "arena.cpp", "bit_map.cpp", "bit_stream.cpp", "byte_stream.cpp", "clock.cpp", "cvar.cpp",
    "exception_handler.cpp", "filesystem.cpp", "filesystem_wildcard.cpp", "memory.cpp", "mutex.cpp",
    "string_buffer.cpp", "threading.cpp", "timer_queue.cpp", "utf8.cpp", "vec128.cpp",
    "atomic_posix.cpp", "clock_posix.cpp", "dbg_posix.cpp", "filesystem_posix.cpp", "platform/console_posix.cpp",
    "platform/env_posix.cpp", "system_posix.cpp", "threading_switch.cpp",
    "dynlib_switch.cpp", "exception_handler_switch.cpp", "fiber_switch.cpp", "mapped_memory_switch.cpp",
    "memory_switch.cpp", "seh_switch.cpp", "switch_libc_supplement.c")]

# Keep the atomic replacement on the same volume even when TEMP is on C:.
Path("out").mkdir(exist_ok=True)
with TemporaryDirectory(dir=Path("out").resolve()) as tmp:
    work = Path(tmp)
    options = prepare_sdk(work, patched, created)
    sources = [Path("ra3_nvk/src/ra3_app.cpp"), Path("ra3_nvk/src/speicherpruefung.c")]
    sources += [work / p for p in patched + created if p.endswith(".cpp")]
    sources += [source(p) for p in units]

    def compile_unit(src):
        flags = options
        compiler = "aarch64-none-elf-g++"
        if src not in sources[:2]:
            # SDK sources aren't built with the application's warnings-as-errors.
            flags = [arg for arg in options if arg != "-Werror"]
        if src.name == "threading_posix.cpp":
            # newlib only declares pthread_{get,set}name_np under __GNU_VISIBLE.
            flags = flags + ["-D_GNU_SOURCE"]
        if src.suffix == ".c":
            compiler = "aarch64-none-elf-gcc"
            flags = [arg for arg in flags if arg not in ("-std=gnu++23", "-fno-char8_t")]
        obj = work / (src.stem + ".o")
        result = subprocess.run([compiler, *flags, "-c", src, "-o", obj], capture_output=True, text=True,
                                encoding="utf-8", errors="replace")
        if result.stderr:
            (Path("out") / (src.stem + "-compile.log")).write_text(result.stderr, encoding="utf-8")
        if result.returncode:
            print(src.name, result.stderr[:3400], flush=True)
            return None
        return obj

    Path("out").mkdir(exist_ok=True)
    with ThreadPoolExecutor(max_workers=4) as pool:
        objects = list(pool.map(compile_unit, sources))
    if None in objects:
        raise SystemExit(f"Compilation failed for {objects.count(None)} of {len(objects)} units")
    # The Switch newlib stub returns ENOSYS, which aborted the first worker
    # in 0.11.0. Check the compiled, preprocessed Switch code with asserts on.
    thread_refs = subprocess.check_output(
        ["aarch64-none-elf-nm", "-u", work / "threading_posix.o"], text=True)
    if ("pthread_setcanceltype" in thread_refs or
            any(" U " + fn not in thread_refs for fn in
                ("RexSwitchRegisterCurrentThread", "RexSwitchUnregisterCurrentThread", "__assert_func"))):
        raise SystemExit("Invalid Switch worker startup, cleanup or assertions")
    print("PASS: native Switch thread registration and cleanup, no pthread_setcanceltype, assertions enabled.")
    draw = Path("out/draw-backend.o")
    if not draw.exists():
        raise SystemExit("Run python tests/check_bridge.py first")
    combined = work / "startup.o"
    subprocess.run(["aarch64-none-elf-ld", "-r", *objects, draw, "-o", combined], check=True)
    symbols = subprocess.check_output(["aarch64-none-elf-nm", "-C", combined], text=True)
    for name in ("main", "rex::ui::GetWindowedAppCreator()", "Ra3SpeicherPruefen",
                 "rex::ReXApp::OnInitialize(", "rex::system::LoadGpuPlugin(", "rex_gpu_create",
                 "rex_gpu_extra_backend", "rex::ui::SelectSwitchProfile", "RexSwitchPerfReport",
                 "rex::Runtime::SetupVfs()", "rex::filesystem::HostPathDevice::Initialize()",
                 "rex::filesystem::GetExecutableFolder", "rex::InitLogging(", "rex::cvar::LoadConfig(",
                 "RexSwitchLogDir", "rex::runtime::FunctionDispatcher::InitializeFunctionTable(",
                 "rex::audio::AudioSystem::Initialize(", "rex::memory::Memory::InitializeFunctionTable(",
                 "rex::memory::Memory::SetFunction(", "rex::runtime::ThreadState::Bind(",
                 "rex::system::KernelState::PrepareModuleLaunch(", "rex::system::XThread::Create("):
        if " T " + name not in symbols:
            raise SystemExit("Missing entry point " + name)
    unresolved = [line for line in symbols.splitlines() if " U " in line]
    Path("out/startup-imports.txt").write_text("\n".join(unresolved) + "\n", encoding="utf-8")
    if not any(" U Ra3Image()" in line for line in unresolved):
        raise SystemExit("App did not request the generated PowerPC image descriptor")
    for name in ("ra3::overlay::", "ra3::gpu::", "FLAGS_ra3_", "rex_menu_input_hook", "rex_pad_remap_hook",
                 "rex::filesystem::first_launch::", "rex::ReXApp::", "rex::system::LoadGpuPlugin(",
                 "rex::filesystem::HostPath", "rex::filesystem::VirtualFileSystem::", "rex::cvar::",
                 "rex::runtime::FunctionDispatcher::", "rex::ui::Presenter::", "RexSwitchLogDir",
                 "rex::memory::Memory::", "rex::runtime::ThreadState::", "rex::system::XThread::"):
        if any(" U " + name in line for line in unresolved):
            raise SystemExit("Unresolved launcher dependency " + name)
    combined.replace("out/startup.o")
    print(f"PASS: {len(objects)} ARM64 startup units linked to the graphics backend (relocatable).")
    print(f"The generated game and other runtime libraries are still required ({len(unresolved)} imports).")
