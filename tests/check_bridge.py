"""ARM64 integration check for the menu, SDK command processor and deko3D plugin."""
from pathlib import Path
import subprocess
from tempfile import TemporaryDirectory

from switch_build import dkp, options, patch, sdk, sdk_options

# The SDK checkout for this check is intentionally unmodified.
paths = ["include/rex/rex_app.h", "src/input/input_system.cpp", "src/ui/rex_app.cpp", "src/graphics/CMakeLists.txt"]
subprocess.run(["git", "-C", sdk, "-c", "core.autocrlf=false", "apply", "--check",
                *["--include=" + path for path in paths], "-"], input=patch, check=True)
Path("out").mkdir(exist_ok=True)
for source, name in [("ra3_nvk/src/ra3_overlay_sdk.cpp", "bridge"), ("ra3_nvk/switch/host/ra3_menue.cpp", "menu")]:
    subprocess.run(["aarch64-none-elf-g++", *options, "-c", source, "-o", f"out/{name}-switch.o"], check=True)
combined = "out/menu-adapter.o"
subprocess.run(["aarch64-none-elf-ld", "-r", "out/bridge-switch.o", "out/menu-switch.o", "-o", combined], check=True)
symbols = subprocess.check_output(["aarch64-none-elf-nm", "-C", "-u", combined], text=True)
if "ra3::overlay::" in symbols or any(name not in symbols for name in ("rex_menu_input_hook", "rex_pad_remap_hook")):
    raise SystemExit("Unexpected unresolved interface in the SDK adapter")
print("PASS: four SDK patch sections and ARM64 partial link of the input/settings adapter.")

draw = "out/draw-backend.o"
objects = []
options = sdk_options
for name in ("xenos_processor", "deko3d_backend", "deko_output", "deko_graphics"):
    obj = f"out/{name}-switch.o"
    subprocess.run(["aarch64-none-elf-g++", *options,
                    "-c", f"ra3_nvk/src/gpu/{name}.cpp", "-o", obj], check=True)
    objects.append(obj)
with TemporaryDirectory() as tmp:
    # Leave the SDK pristine for the separate, digest-pinned packet replay test.
    patches = ["src/graphics/plugin_main.cpp", "src/graphics/command_processor.cpp"]
    for path in patches:
        src = Path(tmp) / path
        src.parent.mkdir(parents=True, exist_ok=True)
        src.write_bytes((sdk / path).read_bytes().replace(b"\r\n", b"\n"))
    subprocess.run(["git", "apply", *["--include=" + path for path in patches], "-"],
                   cwd=tmp, input=patch, check=True)
    for path in [*patches, "src/graphics/graphics_system.cpp", "src/graphics/register_file.cpp",
                 "src/graphics/pipeline/shader/shader.cpp", "src/graphics/pipeline/texture/util.cpp",
                 "src/graphics/pipeline/texture/info_formats.cpp", "src/core/ring_buffer.cpp", "src/core/math_gcc.cpp"]:
        src = (Path(tmp) if path in patches else sdk) / path
        obj = Path(tmp) / (src.stem + ".o")
        subprocess.run(["aarch64-none-elf-g++", *options, "-c", src, "-o", obj], check=True)
        objects.append(obj)
    imports = subprocess.check_output(["aarch64-none-elf-nm", "-u", Path(tmp) / "plugin_main.o"], text=True)
    if " U rex_gpu_extra_backend" not in imports:
        raise SystemExit("Patched SDK plugin never calls the deko3D factory")
    subprocess.run(["aarch64-none-elf-ld", "-r", *objects, combined,
                    dkp / "libnx/lib/libdeko3d.a", "-o", draw], check=True)
symbols = subprocess.check_output(["aarch64-none-elf-nm", "-C", draw], text=True)
if not any(" T ra3::gpu::IndexedDrawProcessor::IssueDraw(" in line and
           "CommandProcessor::IndexBufferInfo*" in line for line in symbols.splitlines()):
    raise SystemExit("Missing ARM64 IssueDraw implementation")
for name in ("IndexedDrawProcessor::LoadShader", "DekoIndexedProcessor::CaptureScreen", "DekoIndexedProcessor::SubmitIndexed",
             "DekoIndexedProcessor::SetupContext", "DekoIndexedProcessor::IssueSwap",
             "IndexedOutput::Open", "IndexedOutput::Draw", "IndexedOutput::Readback", "IndexedOutput::Present",
             "DekoIndexedProcessor::IssueCopy"):
    if " T ra3::gpu::" + name + "(" not in symbols:
        raise SystemExit("Missing ARM64 implementation of " + name)
for name in ("rex_gpu_create", "rex_gpu_extra_backend", "rex_gpu_abi_version"):
    if " T " + name + "\n" not in symbols:
        raise SystemExit("Missing plugin entry point " + name)
if any(tag in symbols for tag in (" U ra3::gpu::", " U ra3_menu_picture", " U ra3_setting_", " U dk",
                                  " U rex::graphics::GraphicsSystem::", " U rex::graphics::CommandProcessor::",
                                  " U rex::graphics::texture_util::", " U rex::graphics::Shader::Shader(")):
    raise SystemExit("Unresolved renderer adapter method")
print("PASS: ARM64 partial link of patched SDK plugin, command processor, graphics system, deko3D and menu.")
