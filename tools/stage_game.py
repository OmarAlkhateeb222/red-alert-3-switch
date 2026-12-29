"""Prepare a private, verified game directory from the original EN/ES disc."""
import argparse
import hashlib
import json
from pathlib import Path
import re
import shutil
import struct
from tempfile import TemporaryDirectory

from shader.disc_inputs import Disc, SECTOR

BLOCK = 1024 * 1024


def filenames(disc):
    """Only the game tree. Preserve disc spelling for case-sensitive hosts."""
    entries = []
    def visit(extent, prefix):
        for name, (sector, size, folder) in disc.directory(*extent, original_names=True).items():
            path = prefix + name
            key = path.lower()
            if key == "$systemupdate" and folder:
                continue
            if folder and key in ("data", "data/movies", "data/moviesxml"):
                visit((sector, size), path+"/")
                continue
            if (folder or not size or not re.fullmatch(
                    r"default\.xex|(?:filesystem|english|spanish)\.cfg|data/[a-z0-9_]+\.big|"
                    r"data/movies/[\w .-]+\.(?:vp6|snd)|data/moviesxml/[\w .-]+\.xml", key, re.ASCII)
                    or name.startswith(".") or name.split(".")[0].rstrip().upper() in
                    {"CON","AUX","NUL","PRN",*(f"{s}{i}" for s in ("LPT","COM") for i in range(1,10))}):
                raise ValueError("Unexpected EN/ES game entry "+path)
            if key.endswith(".big"):
                magic, total = struct.unpack("<4sI", disc.read(sector, 8))
                if magic!=b"BIG4" or size!=total:
                    raise ValueError("Bad BIG4 length "+path)
            entries.append((disc.base+sector*SECTOR, size, path))
    visit(disc.root_extent, "")
    entries.sort()
    end = 0
    for offset, size, name in entries:
        if offset<end:
            raise ValueError("Overlapping game files at "+name)
        end = offset+size
    return entries


def verify(destination):
    report = json.loads((destination/"verified.json").read_text(encoding="utf-8"))
    folder = destination/"switch/games/en-es"
    inventory = {p.relative_to(folder).as_posix():p for p in folder.rglob("*") if p.is_file()}
    if set(inventory)!=report["files"].keys():
        raise ValueError("Game file inventory changed")
    for name, info in report["files"].items():
        file = inventory[name]
        with file.open("rb") as stream:
            if file.stat().st_size!=info["bytes"] or hashlib.file_digest(stream,"sha256").hexdigest()!=info["sha256"]:
                raise ValueError("Game file changed "+name)
    return report


def stage(iso, destination, inputs):
    if destination.exists():
        raise FileExistsError(destination)
    with iso.open("rb") as stream:
        disc = Disc(stream)
        report, system = disc.inputs()
        if (set(report["languages"])!={"english","spanish"} or not report["movie_files"] or
                any(lang["missing"] for lang in report["languages"].values())):
            raise ValueError("Incomplete English/Spanish disc")
        if inputs and (system!=(inputs/"system.big").read_bytes() or
                       report!=json.loads((inputs/"disc.json").read_text(encoding="utf-8"))):
            raise ValueError("Disc differs from the local shader inputs")
        entries = filenames(disc)
        total = sum(size for _,size,_ in entries)
        destination.parent.mkdir(parents=True,exist_ok=True)
        if shutil.disk_usage(destination.parent).free < total:
            raise OSError("Insufficient free space for game folder")
        print(f"Staging {len(entries)} original files, {total:,} bytes", flush=True)
        with TemporaryDirectory(dir=destination.parent) as temp:
            build = Path(temp)/"stage"
            root = build/"switch/games/en-es"
            (build/"switch/ra3-nx").mkdir(parents=True)
            report["files"] = {}
            for offset,size,name in entries:
                file = root/name
                file.parent.mkdir(parents=True,exist_ok=True)
                stream.seek(offset)
                digest = hashlib.sha256()
                remaining = size
                with file.open("xb") as target:
                    while remaining:
                        data = stream.read(min(remaining,BLOCK))
                        if not data:
                            raise ValueError("Truncated disc at "+name)
                        target.write(data)
                        digest.update(data)
                        remaining -= len(data)
                report["files"][name] = {"bytes":size, "sha256":digest.hexdigest()}
            (build/"verified.json").write_text(json.dumps(report,indent=2)+"\n",encoding="utf-8")
            print("Verifying every file against the source bytes",flush=True)
            verify(build)
            if destination.exists():
                raise FileExistsError(destination)
            build.rename(destination)
        return report


if __name__=="__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("destination",type=Path)
    source = parser.add_mutually_exclusive_group(required=True)
    source.add_argument("--disc",type=Path,help="Read this disc image, leaving all file contents unchanged")
    source.add_argument("--verify",action="store_true",help="Recheck a prepared directory without the image")
    parser.add_argument("--inputs",type=Path,help="Require the disc to match this shader input directory")
    args = parser.parse_args()
    if args.verify and args.inputs:
        parser.error("--inputs requires --disc")
    info = verify(args.destination) if args.verify else stage(args.disc,args.destination,args.inputs)
    print(f"Verified {len(info['files'])} game files under {args.destination}/switch/games/en-es")
