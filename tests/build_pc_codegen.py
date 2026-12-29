"""Build the offline PE translator from the Switch fork's source with native UCRT64 GCC."""
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
import argparse
import hashlib
import os
import subprocess

from switch_build import root, sdk, overlay, source, simde, version_header


def write_changed(path, data):
    if not path.is_file() or path.read_bytes() != data.encode():
        path.write_bytes(data.encode())


def templates(tree, build):
    base = tree / "resources/templates"
    body = ['#pragma once\n#include <string_view>\n#include <unordered_map>\n#include <string>',
            'namespace rex::codegen { inline const auto& embeddedTemplates() {',
            'static const std::unordered_map<std::string, std::string_view> result{']
    for file in sorted(base.rglob("*.inja")):
        key = file.relative_to(base).with_suffix("").as_posix()
        text = file.read_text(encoding="utf-8")
        if ')__TMPL__"' in text:
            raise ValueError(file)
        body.append('{"' + key + '", R"__TMPL__(' + text + ')__TMPL__"},')
    body.append('}; return result; } }')
    write_changed(build / "embedded_templates.h", "\n".join(body))


def build_cli(work, jobs):
    tree = Path(os.environ.get("RA3_CODEGEN_SOURCE", work / "source")).resolve()
    build = work / "host"
    (build / "include/rex").mkdir(parents=True, exist_ok=True)
    if not (build / "include/rex/version.h").exists():
        version_header(build)
    templates(tree, build)
    code = tree / "src/codegen"
    disasm = tree / "thirdparty/disasm"
    other = overlay / "thirdparty"
    dirs = [build, build / "include", tree / "include", code, code / "builders", disasm,
            tree / "thirdparty/inja/single_include", tree / "thirdparty/inja/third_party/include",
            sdk / "include", overlay / "include", simde, other / "fmt/include", other / "spdlog/include",
            other / "tomlplusplus/include", other / "utfcpp/source", other / "cli11/include", other / "xxHash",
            other, overlay / "src/core", sdk / "src/core"]
    flags = [item for p in dirs for item in ("-I", str(p))]
    flags += ["-O1", "-ffunction-sections", "-fdata-sections", "-DNDEBUG", "-DSPDLOG_COMPILED_LIB",
              "-DSPDLOG_FMT_EXTERNAL", '-DREXGLUE_BUILD_CONFIG="Release"', "-Wa,-mbig-obj"]
    units = sorted(p for p in code.rglob("*.cpp") if p.stem not in
                   ("project_recompiler", "codegen", "test_support", "output_stamp"))
    units += [source("src/" + s + ".cpp") for s in
              ("system/module", "system/export_resolver", "system/guest_path", "core/cvar", "core/logging",
               "core/utf8", "core/hash")]
    units += [tree / "src/core/platform/env_win.cpp", build / "open_file.cpp"]
    win = (tree / "src/core/filesystem_win.cpp").read_text(encoding="utf-8")
    write_changed(build / "open_file.cpp", '#include <rex/filesystem.h>\n#include <rex/string.h>\n'
                  'namespace rex::filesystem {\n' + win[win.index("FILE* OpenFile("):win.index("bool Seek(")] + '}\n')
    units += sorted(p for p in (other / "spdlog/src").glob("*.cpp") if not p.name.startswith("bundled"))
    # fmt.cc is the optional C++ module interface. Link the regular library.
    units += [other / "fmt/src/format.cc", other / "fmt/src/os.cc", other / "xxHash/xxhash.c",
              *sorted(disasm.glob("*.c")), root / "tests/pc_codegen.cpp"]
    # Only use the API accepting an in-memory BinaryView. No console executable loader at build time.
    ctx = (code / "codegen_context.cpp").read_text(encoding="utf-8")
    begin = ctx.index("Result<CodegenContext> CodegenContext::Create(")
    end = ctx.index("CodegenContext CodegenContext::Create(BinaryView")
    ctx = ctx[:begin] + ctx[end:]
    ctx = "\n".join(line for line in ctx.splitlines() if not line.startswith(("#include <rex/system/", "#include <rex/runtime.h>")))
    write_changed(build / "codegen_context.cpp", ctx + "\n")
    writer = (code / "codegen_writer.cpp").read_text(encoding="utf-8")
    original = "if (runtime_)\n    emitCtx.resolver = runtime_->export_resolver();"
    if original not in writer:
        raise ValueError("Unexpected SDK code generator revision")
    writer = writer.replace(original, "emitCtx.resolver = ctx_.resolver();").replace("#include <rex/runtime.h>", "")
    write_changed(build / "codegen_writer.cpp", writer)
    os.environ["PATH"] = str(Path(os.getenv("UCRT64", "C:/msys64/ucrt64")) / "bin") + os.pathsep + os.environ["PATH"]

    def compile_file(src):
        if src.name in ("codegen_context.cpp", "codegen_writer.cpp"):
            src = build / src.name
        obj = build / (src.parent.name + "_" + src.name + ".o")
        stamp = obj.with_suffix(".key")
        cmd = ["gcc"] if src.suffix == ".c" else ["g++", "-std=gnu++23", "-fno-char8_t"]
        cmd += [*flags, "-c", str(src), "-o", str(obj)]
        digest = hashlib.sha256(str(cmd).encode() + src.read_bytes())
        if src.name == "template_registry.cpp":
            digest.update((build / "embedded_templates.h").read_bytes())
        if stamp.exists() and stamp.read_text() == digest.hexdigest() and obj.exists():
            return obj
        stamp.unlink(missing_ok=True)
        result = subprocess.run(cmd, capture_output=True)
        obj.with_suffix(".log").write_bytes(result.stderr)
        if result.returncode:
            reason = next((l for l in result.stderr.decode(errors="replace").splitlines() if "error:" in l), "")
            print(src.name, reason[-230:], flush=True)
            return None
        stamp.write_text(digest.hexdigest())
        return obj

    print(f"Compiling {len(units)} source files from the local Switch SDK and compiler sources.", flush=True)
    with ThreadPoolExecutor(max_workers=jobs) as pool:
        objects = list(pool.map(compile_file, units))
    if None in objects:
        raise SystemExit(f"{objects.count(None)} files failed. Check {build}")
    exe = build / "ra3-pe-codegen.exe"
    result = subprocess.run(["g++", "-Wl,--gc-sections", *objects, "-o", exe], capture_output=True)
    (build / "link.log").write_bytes(result.stderr)
    if result.returncode:
        print(result.stderr.decode(errors="replace")[:1300])
        raise SystemExit("Host link failed")
    print("Built", exe)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("work", type=Path)
    parser.add_argument("--jobs", type=int, default=6)
    args = parser.parse_args()
    build_cli(args.work.resolve(), args.jobs)
