"""Translate the already mapped EN/ES PowerPC PE and its matching plain import metadata."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import struct
import subprocess
import sys

from switch_build import source, root

PE_SHA256 = "570011ece79372fa12c52c7c32c75cc0b078d8485247bd1ea404f0e39853e743"


def layout(pe, container):
    def word(buf, off):
        return struct.unpack_from(">I", buf, off)[0]

    def le(off):
        return struct.unpack_from("<I", pe, off)[0]

    if hashlib.sha256(pe).hexdigest() != PE_SHA256:
        raise ValueError("The PE differs from the verified EN/ES input")
    if container[:4] != b"XEX2" or word(container, 8) != 0x3000 or container[0x3000:] != pe:
        raise ValueError("Expected matching plain metadata and mapped PE")
    header = container[:0x3000]
    count = word(header, 20)
    if count > (len(header) - 24) // 8:
        raise ValueError("Truncated metadata directory")
    keys = dict(struct.iter_unpack(">II", header[24:24 + count * 8]))
    if len(keys) != count or not {0x3ff, 0x10201, 0x10100, 0x103ff}.issubset(keys):
        raise ValueError("Incomplete metadata directory")
    if keys[0x3ff] > len(header)-8 or keys[0x103ff] > len(header)-12:
        raise ValueError("Invalid metadata offsets")
    if word(header, keys[0x3ff] + 4) != 0:
        raise ValueError("Only plain, uncompressed metadata is supported")

    coff = le(0x3c)
    op = coff + 24
    base, entry = le(op + 28), le(op + 16) + le(op + 28)
    if (base, entry) != (keys[0x10201], keys[0x10100]):
        raise ValueError("Entry point and base address disagree")
    sections = []
    table = op + struct.unpack_from("<H", pe, coff + 20)[0]
    for i in range(struct.unpack_from("<H", pe, coff + 6)[0]):
        off = table + i * 40
        name = pe[off:off+8].rstrip(b"\0").decode("ascii")
        size, rva, flags = le(off + 8), le(off + 12), le(off + 36)
        # The PE is already mapped at its virtual addresses. The discardable
        # relocation section extends beyond the supplied program and is unused.
        if name == ".reloc" and flags & 0x02000000:
            continue
        if size + rva > len(pe):
            raise ValueError(f"Truncated PE section {name}")
        sections.append(dict(name=name, size=size, rva=rva, executable=bool(flags & 0x20000000),
                             writable=bool(flags & 0x80000000)))
    start = keys[0x103ff]
    end = start + word(header, start)
    cursor = start + 12 + word(header, start + 4)
    libs = header[start+12:cursor].split(b"\0")[:2]
    if libs != [b"xam.xex", b"xboxkrnl.exe"] or not (cursor < end <= len(header)):
        raise ValueError("Unsupported import layout")
    imports = []
    slots = set()
    while cursor < end:
        if end - cursor < 40:
            raise ValueError("Truncated import library")
        length = word(header, cursor)
        idx, count = struct.unpack_from(">HH", header, cursor + 36)
        if length != 40 + 4 * count or cursor + length > end or idx >= len(libs):
            raise ValueError("Invalid import table")
        lib = libs[idx].decode("ascii").split(".")[0]
        table = source(f"src/kernel/{lib}/export_table.inc").read_text(encoding="utf-8")
        names = {int(num,16):name for num,name in re.findall(
            r"^XE_EXPORT\(\w+,\s*(0x\w+),\s*(\w+),\s*kFunction\)", table, re.M)}
        for addr in struct.unpack_from(f">{count}I", header, cursor + 40):
            if addr < base or addr + 4 > base + len(pe):
                raise ValueError("Invalid import address")
            kind, ordinal = struct.unpack_from(">BxH", pe, addr - base)
            if kind == 0:  # data slot
                continue
            if kind != 1 or ordinal not in names or addr in slots:
                raise ValueError(f"Unexpected import at {addr:#x}")
            slots.add(addr)
            imports.append(dict(lib=lib, address=addr, ordinal=ordinal, name=names[ordinal]))
        cursor += length
    first, length = le(op+152), le(op+156)
    if slots != set(range(base+first, base+first+length, 16)) or len(slots) != 291:
        raise ValueError("PE import thunks do not match the metadata")
    return dict(base=base, entry=entry, sections=sections, imports=imports, pdata=le(op+120), pdata_size=le(op+124))


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("work", type=Path)
    parser.add_argument("input", type=Path, help="Owner's folder with the two plain program files")
    parser.add_argument("--inspect", action="store_true")
    args = parser.parse_args()
    work = args.work.resolve()
    inputs = args.input.resolve()
    pe = inputs / "default_decrypted.exe"
    data = layout(pe.read_bytes(), (inputs / "default_decrypted.xex").read_bytes())
    print(f"Matched PE entry {data['entry']:#x}, {len(data['sections'])} sections and {len(data['imports'])} imports.")
    exports = set(Path("out/runtime-exports.txt").read_text().split())
    missing = sorted(row["name"] for row in data["imports"] if row["name"] not in exports)
    print("Imports absent from current partial SDK build:", ", ".join(missing), flush=True)
    if args.inspect:
        return
    path = work / "ra3"
    if path.resolve() == (root / "ra3").resolve() or path.resolve() == inputs:
        raise ValueError("Use a private build folder separate from source and inputs")
    path.mkdir(exist_ok=True, parents=True)
    for name in ("ra3_manifest.toml", "overrides.toml"):
        shutil.copyfile(root / "ra3" / name, path / name)
    (path / "layout.json").write_text(json.dumps(data, indent=2))
    os.environ["PATH"] = str(Path(os.getenv("UCRT64", "C:/msys64/ucrt64")) / "bin") + os.pathsep + os.environ["PATH"]
    subprocess.run([work / "host/ra3-pe-codegen.exe", path / "ra3_manifest.toml", path / "layout.json", pe],
                   cwd=path, check=True)
    gen = path / "generated/default"
    subprocess.run([sys.executable, "-I", root / "tools/llamadas_directas.py", "--gen", gen], check=True)


if __name__ == "__main__":
    main()
