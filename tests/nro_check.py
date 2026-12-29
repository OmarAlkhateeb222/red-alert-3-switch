"""Read back metadata and embedded shader files for Switch builds."""
import struct


def validate(nro, shaders, title, version, names, *, game=False):
    """Check the actual NRO/ASET offsets and every file in the embedded RomFS."""
    data = nro.read_bytes()
    end = struct.unpack_from("<I", data, 0x18)[0]
    if data[16:20] != b"NRO0" or data[end:end+4] != b"ASET":
        raise ValueError("Invalid NRO or missing asset header")
    meta, meta_len, offset, size = struct.unpack_from("<4Q", data, end + 24)
    nacp = data[end+meta:end+meta+meta_len]
    if meta_len != 0x4000 or not nacp.startswith(title.encode()+b"\0") or not nacp[0x3060:].startswith(version.encode()+b"\0"):
        raise ValueError("Missing application metadata")
    rom = data[end+offset:end+offset+size]
    if len(rom) != size:
        raise ValueError("Truncated RomFS")
    hdr, _, _, dirs, _, _, _, files, table_bytes, payload = struct.unpack_from("<10Q", rom)
    if hdr != 80 or files + table_bytes > len(rom):
        raise ValueError("Invalid RomFS header")
    cursor = files
    expected = {p.name: p.read_bytes() for p in shaders.glob("*.dksh")}
    if set(expected) != {name + ".dksh" for name in names}:
        raise ValueError("Unexpected shader inventory")
    if game:
        expected.update({p.name: p.read_bytes() for p in shaders.glob("*.gmap")})
        expected["indexed.bin"] = (shaders / "indexed.bin").read_bytes()
    elif title in ("RA3 Renderer Test","RA3 Depth Test"):
        import texture_fixture
        expected["indexed.bin"] = (shaders / "indexed.bin").read_bytes()
        texture_fixture.validate_catalog(expected["indexed.bin"],title=="RA3 Depth Test")
    while cursor < files + table_bytes:
        parent, _, start, length, _, n = struct.unpack_from("<IIQQII", rom, cursor)
        name = rom[cursor+32:cursor+32+n].decode("ascii")
        directory = dirs + parent
        parent_id, _, _, _, _, dn = struct.unpack_from("<6I", rom, directory)
        if parent_id != 0 or rom[directory+24:directory+24+dn] != b"shaders":
            raise ValueError("Unexpected shader directory")
        shader = rom[payload+start:payload+start+length]
        if expected.pop(name, None) != shader:
            raise ValueError(f"Incorrect embedded program {name}")
        cursor += 32 + ((n + 3) & ~3)
        if name == "indexed.bin" or name.endswith(".gmap"):
            continue
        if shader[:4] != b"DKSH":
            raise ValueError(f"Invalid DKSH magic in {name}")
        control, code, table, count = struct.unpack_from("<4I", shader, 8)
        kind = struct.unpack_from("<I", shader, table)[0]
        stage = 0 if name.endswith((".vert.dksh", ".gvert.dksh")) else 2 if name.endswith(".ggeom.dksh") else 1
        if control + code != length or count != 1 or kind != stage:
            raise ValueError(f"Wrong stage or dimensions in {name}")
    if expected:
        raise ValueError(f"Missing shader files: {list(expected)}")
    return len(data)
