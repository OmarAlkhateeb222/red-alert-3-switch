"""Check the source-only index, or the history going to the public fork."""
import argparse
from pathlib import Path, PurePosixPath
import re
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[1]
LIMIT = 500_000_000
SOURCE = {".c", ".cpp", ".h", ".py", ".sh", ".toml", ".ini", ".json", ".md", ".txt",
          ".vert", ".frag", ".glsl", ".patch", ".yml", ".yaml"}
EXACT = {".gitignore", ".gitattributes", ".githooks/pre-push", "LICENSE"}
PRIVATE = {"generated", "out", "assets", "game", "game_root", "sd", "private", "logs", "deps", "work"}
SENSITIVE = re.compile(
    rb"(?i)(?:[A-Z]:[\\/]Users[\\/](?!Public[\\/])|[A-Z]:[\\/]UserFolders[\\/]|"
    rb"github_pat_[A-Za-z0-9_]{22,}|gh[pousr]_[A-Za-z0-9]{30,}|"
    rb"-----BEGIN (?:[A-Z]+ )?PRIVATE KEY-----|https?://[^\s/@]+:[^\s/@]+@)"
)


def git(*args, data=None):
    return subprocess.check_output(["git", *args], cwd=ROOT, input=data)


def inspect(tree, blobs):
    for entry in git("ls-tree", "-rlz", tree).split(b"\0"):
        if not entry:
            continue
        attrs, raw = entry.split(b"\t", 1)
        mode, kind, oid, length = attrs.split()
        name = raw.decode()
        path = PurePosixPath(name)
        if mode == b"120000" and name in {
            "ra3_host/src/ra3_app.h", "ra3_host/src/ra3_aufloesung.cpp",
            "ra3_host/src/ra3_optionen.h", "ra3_host/switch/host"
        }:
            target = "../../" + name.replace("ra3_host/", "ra3_nvk/", 1)
            if git("cat-file", "blob", oid.decode()) == target.encode():
                continue
        if (kind != b"blob" or mode not in (b"100644", b"100755") or
                (name not in EXACT and path.suffix.lower() not in SOURCE) or
                PRIVATE.intersection(part.lower() for part in path.parts) or
                re.fullmatch(r"ra3_recomp\.\d+\.cpp|shader_[0-9a-f]{16}.*|DISPLAY-TEST.md", path.name, re.I)):
            raise ValueError(f"Unexpected public path: {name}")
        if int(length) > 2_000_000:
            raise ValueError(f"Review oversized source: {name}")
        blobs.setdefault(oid, name)


def audit(tips):
    if not tips:
        return
    ids = (("\n".join(tips)) + "\n").encode()
    revisions = git("rev-list", "--stdin", data=ids).decode().splitlines()
    objects = git("rev-list", "--objects", "--no-object-names", "--stdin", data=ids)
    size = sum(map(int, git("cat-file", "--batch-check=%(objectsize)", data=objects).splitlines()))
    if size >= LIMIT:
        raise ValueError(f"Repository exceeds the publication budget: {size} bytes")
    check_content(revisions)
    print(f"PASS: {len(revisions)} revisions, {size:,} uncompressed Git object bytes.")


def check_content(trees):
    blobs = {}
    for tree in trees:
        inspect(tree, blobs)
    output = git("cat-file", "--batch", data=b"\n".join(blobs)+b"\n")
    offset = 0
    for oid, name in blobs.items():
        end = output.index(b"\n", offset)
        current, kind, length = output[offset:end].split()
        if current != oid or kind != b"blob":
            raise ValueError("Unexpected git object")
        offset = end + 1
        content = output[offset:offset+int(length)]
        offset += len(content)+1
        content.decode("utf-8")
        if b"\0" in content or SENSITIVE.search(content):
            raise ValueError(f"Review binary, credential or private path in {name}")
    print(f"PASS: {len(blobs)} distinct source blobs.")


if __name__ == "__main__":
    cli = argparse.ArgumentParser(description=__doc__)
    group = cli.add_mutually_exclusive_group()
    group.add_argument("--index", action="store_true")
    group.add_argument("--pre-push", action="store_true")
    flags = cli.parse_args()
    try:
        if flags.index:
            check_content([git("write-tree").decode().strip()])
        elif flags.pre_push:
            audit([sha for _, sha, _, _ in (line.split() for line in sys.stdin) if sha.strip("0")])
        else:
            audit(["HEAD"])
    except (ValueError, subprocess.CalledProcessError) as exc:
        sys.exit(str(exc))
