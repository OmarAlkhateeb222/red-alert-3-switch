"""Inspect BIG4/RefPack effects, producing local shader inputs for the existing builder."""
import argparse
from collections import Counter
import json
import os
from pathlib import Path
import re
import struct
import subprocess
from tempfile import TemporaryDirectory

from build_analyzer import ANALYZER, UCRT


def big_entries(archive):
    """Yield validated index records without copying payloads from a memory-mapped BIG4."""
    if (len(archive) < 16 or archive[:4] != b"BIG4" or
            int.from_bytes(archive[4:8], "little") != len(archive)):
        raise ValueError("Invalid BIG4 file size")
    count, end = struct.unpack_from(">II", archive, 8)
    if not 16 <= end <= len(archive) or count > (end-16)//10:
        raise ValueError("Invalid BIG4 index")
    pos = 16
    found = set()
    for _ in range(count):
        if pos+9 > end:
            raise ValueError("Truncated file entry")
        offset, size = struct.unpack_from(">II", archive, pos)
        nul = archive.find(b"\0", pos+8, end)
        if nul < 0:
            raise ValueError("Unterminated BIG4 entry")
        name = archive[pos+8:nul].decode("ascii").replace("\\", "/").lower()
        pos = nul+1
        if not name or name in found or offset < end or size > len(archive)-offset:
            raise ValueError(f"Invalid or duplicate BIG4 entry {name}")
        found.add(name)
        yield name, offset, size


def effects(archive):
    for name, offset, size in big_entries(archive):
        if re.fullmatch(r"data/shaders/[\w.-]+\.fxo", name):
            yield name.split("/")[-1], archive[offset:offset+size]


def unpack(blob):
    """RefPack 0x10FB with a 24-bit output length. Backreferences may overlap."""
    if len(blob) < 6 or blob[:2] != b"\x10\xfb":
        raise ValueError("Expected a compressed FXO")
    total = int.from_bytes(blob[2:5], "big")
    out = bytearray()
    pos = 5

    def get():
        nonlocal pos
        if pos == len(blob):
            raise ValueError("Short RefPack command")
        pos += 1
        return blob[pos-1]

    while True:
        a = get()
        length = distance = 0
        if a < 0x80:
            literal, length = a & 3, 3+((a >> 2) & 7)
            distance = 1+((a & 0x60) << 3)+get()
        elif a < 0xc0:
            b = get()
            literal, length = b >> 6, 4+(a & 63)
            distance = 1+((b & 63) << 8)+get()
        elif a < 0xe0:
            b, c, d = get(), get(), get()
            literal, length = a & 3, 5+((a & 12) << 6)+d
            distance = 1+((a & 16) << 12)+(b << 8)+c
        elif a < 0xfc:
            literal = ((a & 31)+1)*4
        else:
            literal = a & 3
        if pos+literal > len(blob) or len(out)+literal+length > total:
            raise ValueError("RefPack size overflow")
        out.extend(blob[pos:pos+literal])
        pos += literal
        if distance > len(out):
            raise ValueError("Invalid RefPack distance")
        for _ in range(length):
            out.append(out[-distance])
        if a >= 0xfc:
            if len(out) != total or pos != len(blob):
                raise ValueError("RefPack output size or terminator mismatch")
            return bytes(out)


def programs(data):
    # Same program records as shader_aus_fxo.py, bounded within each FXO.
    for match in re.finditer(rb"\x10\x2a\x11[\x00\x01]", data):
        pos = match.start()
        if len(data)-pos < 28:
            continue
        kind, header, payload, _, _, _, ref = struct.unpack_from(">7I", data, pos)
        if not ref or not ref+8 <= header < 0x8000 or pos+header+payload > len(data):
            continue
        offset, length = struct.unpack_from(">II", data, pos+ref)
        if not length or length % 12 or offset+length > payload:
            continue
        start = pos+header+offset
        yield "vert" if kind & 1 else "frag", data[start:start+length]


def program_id(code):
    key = 1469598103934665603
    for byte in code:
        key = ((key ^ byte)*1099511628211) & 0xffffffffffffffff
    return f"{key:016X}"


def inventory(archive):
    result = {}
    unique = {}
    for name, packed in effects(archive):
        code = unpack(packed)
        entries = {"vert": [], "frag": []}
        for stage, body in programs(code):
            key = program_id(body)
            if unique.setdefault((stage, key), body) != body:
                raise ValueError("Program ID collision")
            if key not in entries[stage]:
                entries[stage].append(key)
        result[name] = entries
    if not result or not unique:
        raise ValueError("No effect programs")
    return result, unique


def analyze(archive, output, analyzer=ANALYZER):
    if output.exists():
        raise FileExistsError(output)
    catalog, unique = inventory(archive.read_bytes())
    counts = Counter()
    errors = []
    env = dict(os.environ)
    if os.name == "nt":
        env["PATH"] = str(UCRT) + os.pathsep + env["PATH"]
    output.parent.mkdir(parents=True, exist_ok=True)
    with TemporaryDirectory(dir=output.parent) as tmp:
        build = Path(tmp) / "dumps"
        for folder in ("vs_g", "ps_n"):
            (build / folder).mkdir(parents=True)
        for (stage, key), code in sorted(unique.items()):
            target = build / ("vs_g" if stage == "vert" else "ps_n")
            try:
                proc = subprocess.run([analyzer, stage], input=code, capture_output=True, env=env, timeout=5)
            except subprocess.TimeoutExpired:
                errors.append([stage, key, "timeout"])
                continue
            if proc.returncode or not proc.stdout.strip():
                errors.append([stage, key, proc.returncode, proc.stderr[:512].decode(errors="replace")])
                continue
            stem = "shader_" + key + ".ucode."
            (target / (stem + stage)).write_bytes(proc.stdout)
            words = struct.unpack(f">{len(code)//4}I", code)
            (target / (stem + "bin." + stage)).write_bytes(struct.pack(f"<{len(words)}I", *words))
            counts[stage] += 1
        summary = dict(effects=len(catalog), distinct=len(unique), analyzed=dict(counts), failures=errors,
                       empty=[k for k,v in catalog.items() if not any(v.values())])
        if not counts:
            raise RuntimeError(f"No programs analyzed, first failure {errors[:1]}")
        for name, data in (("effects", catalog), ("summary", summary)):
            (build / (name+".json")).write_text(json.dumps(data, indent=2)+"\n", encoding="utf-8")
        build.rename(output)
    return summary


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("archive", type=Path)
    parser.add_argument("output", type=Path)
    args = parser.parse_args()
    summary = analyze(args.archive, args.output)
    print({**summary, "failures": len(summary["failures"])})
    if summary["failures"]:
        raise SystemExit(1)
