"""Build only the original display passes, independent of any Xbox shader dumps."""
from pathlib import Path
import subprocess
import tempfile

from takt import patch

SOURCE = Path(__file__).resolve().parents[2] / "ra3_nvk/src/gpu/shaders"


def compile_dksh(uam, source, stage, output):
    with tempfile.TemporaryDirectory() as tmp:
        dksh = Path(tmp) / "program.dksh"
        subprocess.run([uam, "-s", stage, "-o", dksh, source], check=True)
        data = dksh.read_bytes()
        if data[:4] != b"DKSH" or len(data) < 256:
            raise ValueError(f"Invalid compiler output for {source}")
        patched, count, _, _ = patch(data)
        if not count:
            raise ValueError(f"Empty shader for {source}")
        output.write_bytes(patched)


def build(uam, dest):
    dest.mkdir(parents=True, exist_ok=True)
    for name in ("present.vert", "present.frag", "menu.frag", "resolve.frag"):
        compile_dksh(uam, SOURCE / name, name.split(".")[-1], dest / (name + ".dksh"))
    with tempfile.TemporaryDirectory() as tmp:
        fxaa = Path(tmp) / "present_fxaa.frag"
        version, body = (SOURCE / "present.frag").read_text(encoding="utf-8").split("\n", 1)
        fxaa.write_text(version + "\n#define FXAA\n" + body, encoding="utf-8")
        compile_dksh(uam, fxaa, "frag", dest / "present_fxaa.frag.dksh")
