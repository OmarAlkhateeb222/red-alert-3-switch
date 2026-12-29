"""Compile the SDK register file into the standalone draw test."""
import os
import hashlib
import re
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


def replay_options(work):
    """Build a test-only subset of the SDK without linking the console OS and worker threads."""
    sdk = Path(os.getenv("RA3_SDK", "../deps/rexglue-sdk-nx"))
    source = (sdk / "src/graphics/command_processor.cpp").read_bytes().replace(b"\r\n", b"\n")
    if hashlib.sha256(source).hexdigest() != "27bedab46e0c585ce48c9c56057b555ea32e9e22d335c659db8257e4239bef84":
        raise ValueError("Packet tests require the unmodified 678f3ff ReXGlue Switch SDK")
    text = source.decode()
    body = [text[:text.index("#include")]]
    methods = ["WriteRegistersFromMem", "WriteRegisterRangeFromRing",
               *[f"Write{bank}RangeFromRing" for bank in ("ALU", "Fetch", "Bool", "Loop", "REGISTERS")],
               "ExecutePacketType3_SET_CONSTANT", "ExecutePacketType3_IM_LOAD_IMMEDIATE",
               "ExecutePacketType3Draw", "ExecutePacketType3_DRAW_INDX"]
    for method in methods:
        match = re.search(r"^(?:void|bool) CommandProcessor::" + method + r"\(.*?^\}", text, re.M | re.S)
        if not match:
            raise ValueError(f"Missing SDK method {method}")
        body.append(match.group())
    # Preserve the SDK source verbatim. The offline harness supplies the surrounding
    # class, register sink, shader load, error reporting and draw callbacks.
    (work / "packet_handlers.inc").write_text("\n\n".join(body), encoding="utf-8")
    return ["-DRA3_PIPELINE_TEST", "-I", work, "-flto", "-ffunction-sections", "-fdata-sections",
            sdk / "src/core/ring_buffer.cpp", sdk / "src/graphics/pipeline/shader/shader.cpp"]
