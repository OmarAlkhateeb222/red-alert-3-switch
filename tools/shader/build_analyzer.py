"""Build the pinned SDK's shader disassembler without the SDK runtime or its filesystem."""
import hashlib
import os
from pathlib import Path
import subprocess
from tempfile import TemporaryDirectory

ROOT = Path(__file__).resolve().parents[2]
SDK = Path(os.getenv("RA3_SDK", ROOT.parent / "deps/rexglue-sdk-nx")).resolve()
FMT = Path(os.getenv("RA3_FMT", ROOT.parent / "deps/fmt")).resolve()
ANALYZER = ROOT / "out" / ("analyze-one.exe" if os.name == "nt" else "analyze-one")
UCRT = Path(os.getenv("UCRT64", "C:/msys64/ucrt64")) / "bin"


def build():
    graphics = SDK / "src/graphics"
    shader = graphics / "pipeline/shader"
    source = (shader / "translator.cpp").read_bytes().replace(b"\r\n", b"\n")
    if hashlib.sha256(source).hexdigest() != "448576e802b52019481f58168bc82f6192b426493870491a4db7e394410aac10":
        raise ValueError("Expected the unmodified ReXGlue SDK from 678f3ff")
    # The offline process returns the disassembly on stdout. Remove the SDK's
    # optional second dump and report parser errors without the logging service.
    text = source.decode()
    start = text.index("  if (!REXCVAR_GET(dump_shaders)")
    text = text[:start] + text[text.index("\n}", start):]
    text = text.replace("#include <rex/logging.h>", "#include <cstdlib>\n#define REXGPU_ERROR(...) std::exit(6)")
    text = text.replace("#include <rex/graphics/flags.h>", "")
    # Disc effects leave strides for the runtime vertex declaration to fill in.
    # Disassembly is already complete here. Don't create a bogus SDK binding
    # for an unbound attribute. Keep all other SDK validation enabled.
    marker = "  // Try to allocate an attribute on an existing binding."
    if text.count(marker) != 1:
        raise ValueError("Missing vertex binding block")
    text = text.replace(marker, "  if (!fetch_instr.attributes.stride) return;\n" + marker)
    ANALYZER.parent.mkdir(exist_ok=True)
    if os.name == "nt":
        os.environ["PATH"] = str(UCRT) + os.pathsep + os.environ["PATH"]
    with TemporaryDirectory(dir=ANALYZER.parent) as tmp:
        unit = Path(tmp) / "translator.cpp"
        unit.write_text(text, encoding="utf-8")
        binary = Path(tmp) / ANALYZER.name
        subprocess.run([os.getenv("CXX", "g++"), "-std=c++23", "-O2", "-flto", "-ffunction-sections",
                        "-fdata-sections", "-Wl,--gc-sections", "-DFMT_HEADER_ONLY",
                        "-isystem", SDK / "include", "-isystem", FMT / "include",
                        Path(__file__).with_name("analyze_one.cpp"), shader / "shader.cpp", unit,
                        shader / "translator_disasm.cpp", graphics / "format/ucode.cpp",
                        SDK / "src/core/string_buffer.cpp",
                        SDK / "src/core" / ("math_msvc.cpp" if os.name=="nt" else "math_gcc.cpp"),
                        "-o", binary], check=True)
        if subprocess.run([binary, "vert"], input=b"bad").returncode != 3:
            raise RuntimeError("Analyzer input check failed")
        binary.replace(ANALYZER)
    print("Built", ANALYZER)


if __name__ == "__main__":
    build()
