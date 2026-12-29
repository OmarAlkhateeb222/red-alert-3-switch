"""Read the original Xbox disc directory and stage only the matching system.big."""
import argparse
import hashlib
import json
from pathlib import Path
import re
import struct
from tempfile import TemporaryDirectory

ROOT = Path(__file__).resolve().parents[2]
LANG = ROOT / "ra3_nvk/switch/host/include/rex/ra3_sprache.h"
SECTOR = 2048


def expected_image():
    decl = LANG.read_text(encoding="utf-8").split("kImageHash[20] = {")[1].split("}")[0]
    digest = bytes(int(v, 16) for v in re.findall("0x[0-9a-fA-F]{2}", decl))
    if len(digest) != 20:
        raise ValueError("Missing expected project image identifier")
    return digest


def inspect_image(head):
    if head[:4] != b"XEX2" or len(head) < 24:
        raise ValueError("Missing executable header")
    security, count = struct.unpack_from(">II", head, 16)
    offset = security + 0x114
    if offset + 20 > len(head) or count > (len(head)-24)//8:
        raise ValueError("Truncated executable metadata")
    image = head[offset:offset+20]
    if image != expected_image():
        raise ValueError("This disc does not match the project's executable identifier")
    for i in range(count):
        kind, ptr = struct.unpack_from(">II", head, 24 + i*8)
        if kind == 0x3FF:
            if ptr+8 > len(head):
                raise ValueError("Missing file format metadata")
            size, enc, compression = struct.unpack_from(">IHH", head, ptr)
            if size < 8 or ptr+size > len(head):
                raise ValueError("Invalid file format metadata")
            return dict(image_identifier=image.hex(), encryption=enc, compression=compression)
    raise ValueError("Missing file format metadata")


class Disc:
    def __init__(self, f):
        self.f = f
        self.size = f.seek(0, 2)
        for self.base in (0, 0xFB20, 0x20600, 0x2080000, 0xFD90000):
            if self.base+33*SECTOR > self.size:
                continue
            header = self.read(32, SECTOR)
            if header.startswith(b"MICROSOFT*XBOX*MEDIA"):
                self.root_extent = struct.unpack_from("<II", header, 20)
                self.root = self.directory(*self.root_extent)
                return
        raise ValueError("No readable Xbox game directory")

    def read(self, sector, length):
        offset = self.base + sector*SECTOR
        if offset+length > self.size:
            raise ValueError("Disc entry outside image")
        self.f.seek(offset)
        blob = self.f.read(length)
        if len(blob) != length:
            raise ValueError("Truncated disc image")
        return blob

    def directory(self, sector, length, *, original_names=False):
        if not 14 <= length <= 32*1024*1024:
            raise ValueError("Invalid Xbox directory extent")
        blob = self.read(sector, length)
        pending, seen, folded, names = [0], set(), set(), {}
        while pending:
            pos = pending.pop()
            if pos in seen or pos+14 > len(blob):
                raise ValueError("Invalid directory link")
            seen.add(pos)
            left, right, start, size, attr, n = struct.unpack_from("<HHIIBB", blob, pos)
            if not n or pos+14+n > len(blob) or self.base+start*SECTOR+size > self.size:
                raise ValueError("Invalid directory entry")
            raw = blob[pos+14:pos+14+n].decode("ascii")
            name = raw.lower()
            if name in folded or name in (".", "..") or any(c in name for c in "/\\\0"):
                raise ValueError("Ambiguous file name")
            folded.add(name)
            names[raw if original_names else name] = (start, size, bool(attr & 16))
            pending.extend(i*4 for i in (left, right) if i)
        return names

    def inputs(self):
        sector, size, folder = self.root["default.xex"]
        if folder:
            raise ValueError("Expected executable file")
        result = inspect_image(self.read(sector, min(size, 65536)))
        movies = {}
        data = self.directory(*self.root["data"][:2])
        if "movies" in data and data["movies"][2]:
            movies = self.directory(*data["movies"][:2])
        result["movie_files"] = sum(not row[2] and row[1] > 0 for row in movies.values())
        result["languages"] = {}
        for lang in ("english", "spanish"):
            entry = self.root.get(lang+".cfg")
            if not entry:
                continue
            if entry[2] or entry[1] > 65536:
                raise ValueError("Unexpected language configuration")
            cfg = self.read(*entry[:2]).decode("ascii")
            required = [line[8:].strip().lower().replace("\\", "/") for line in cfg.splitlines()
                        if line.lower().startswith("add-big ")]
            if not required or any(not re.fullmatch(r"data/[^/]+\.big", p) for p in required):
                raise ValueError("Unsupported language configuration")
            missing = [p for p in required if p[5:] not in data or not data[p[5:]][1] or data[p[5:]][2]]
            result["languages"][lang] = dict(required=required, missing=missing)
        sector, size, folder = data["system.big"]
        if folder or not 16 <= size <= 64*1024*1024:
            raise ValueError("Unexpected system.big extent")
        archive = self.read(sector, size)
        if archive[:4] != b"BIG4" or int.from_bytes(archive[4:8], "little") != size:
            raise ValueError("Bad system.big header")
        result["system_big_bytes"] = size
        result["system_big_sha256"] = hashlib.sha256(archive).hexdigest()
        return result, archive


def stage(path, output):
    if output.exists():
        raise FileExistsError(output)
    with path.open("rb") as f:
        report, data = Disc(f).inputs()
    output.parent.mkdir(parents=True, exist_ok=True)
    with TemporaryDirectory(dir=output.parent) as tmp:
        build = Path(tmp) / "inputs"
        build.mkdir()
        (build / "system.big").write_bytes(data)
        (build / "disc.json").write_text(json.dumps(report, indent=2)+"\n", encoding="utf-8")
        build.rename(output)
    return report


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("disc", type=Path)
    parser.add_argument("output", type=Path)
    args = parser.parse_args()
    print(json.dumps(stage(args.disc, args.output), indent=2))
