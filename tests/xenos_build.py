"""Compile the SDK register file into the standalone draw test."""
import os
import hashlib
import re
import subprocess
from pathlib import Path


def options(*, switch=False):
    sdk = Path(os.getenv("RA3_SDK", "../deps/rexglue-sdk-nx"))
    fmt = Path(os.getenv("RA3_FMT", "../deps/fmt"))
    source = sdk / "src/graphics/register_file.cpp"
    if not source.is_file():
        raise SystemExit("Set RA3_SDK to the ReXGlue Switch SDK with graphics sources.")
    texture = sdk / "src/graphics/pipeline/texture"
    math = "math_msvc.cpp" if os.name=="nt" and not switch else "math_gcc.cpp"
    return ["-DRA3_XENOS_TEST", "-isystem", sdk / "include", "-isystem", fmt / "include", source,
            texture / "info_formats.cpp", texture / "util.cpp", sdk / "src/core" / math]


def replay_options(work, *, switch_constants=False):
    """Build a test-only subset of the SDK without linking the console OS and worker threads."""
    sdk = Path(os.getenv("RA3_SDK", "../deps/rexglue-sdk-nx"))
    source = (sdk / "src/graphics/command_processor.cpp").read_bytes().replace(b"\r\n", b"\n")
    if hashlib.sha256(source).hexdigest() != "27bedab46e0c585ce48c9c56057b555ea32e9e22d335c659db8257e4239bef84":
        raise ValueError("Packet tests require the unmodified 678f3ff ReXGlue Switch SDK")
    text = source.decode()
    patched = {}
    if switch_constants:
        # Keep the baseline replay intact. The second build exercises just
        # the Switch constant writes, without switching the host SDK ABI.
        path = "src/graphics/command_processor.cpp"
        copy = work / path
        copy.parent.mkdir(parents=True, exist_ok=True)
        copy.write_bytes(source)
        patch = Path("sdk-nvk.patch").read_bytes().replace(b"\r\n", b"\n")
        subprocess.run(["git", "apply", "--include=" + path, "-"], input=patch, cwd=work,
                       env=dict(os.environ, GIT_CEILING_DIRECTORIES=str(work.resolve().parent)), check=True)
        candidate = copy.read_text(encoding="utf-8")
        for name in ("WriteRegistersFromMem", "ExecutePacketType0"):
            patched[name] = candidate
    body = [text[:text.index("#include")]]
    methods = ["WriteRegistersFromMem", "WriteRegisterRangeFromRing",
               *[f"Write{bank}RangeFromRing" for bank in ("ALU", "Fetch", "Bool", "Loop", "REGISTERS")],
               "ExecutePacketType3_SET_CONSTANT", "ExecutePacketType3_IM_LOAD_IMMEDIATE",
               "ExecutePacketType3Draw", "ExecutePacketType3_DRAW_INDX"]
    if switch_constants:
        methods.append("ExecutePacketType0")
    for method in methods:
        match = re.search(r"^(?:void|bool) CommandProcessor::" + method + r"\(.*?^\}", patched.get(method, text), re.M | re.S)
        if not match:
            raise ValueError(f"Missing SDK method {method}")
        code = match.group()
        if method in patched:
            if "#if REX_PLATFORM_SWITCH" not in code:
                raise ValueError("Missing Switch constant path in " + method)
            code = code.replace("#if REX_PLATFORM_SWITCH", "#if RA3_CONSTANT_TEST")
        body.append(code)
    # Preserve the SDK source verbatim. The offline harness supplies the surrounding
    # class, register sink, shader load, error reporting and draw callbacks.
    (work / "packet_handlers.inc").write_text("\n\n".join(body), encoding="utf-8")
    return ["-DRA3_PIPELINE_TEST", *(["-DRA3_CONSTANT_TEST"] if switch_constants else []),
            "-I", work, "-flto", "-ffunction-sections", "-fdata-sections",
            sdk / "src/core/ring_buffer.cpp", sdk / "src/graphics/pipeline/shader/shader.cpp"]
