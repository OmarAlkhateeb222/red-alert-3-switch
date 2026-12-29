"""Package a verified local diagnostic in the Homebrew Menu directory layout."""
import argparse
import hashlib
from pathlib import Path
import re
import struct
from tempfile import TemporaryDirectory
from zipfile import ZIP_DEFLATED, ZipFile

root = Path(__file__).resolve().parents[1]
out = root / "out"
parser=argparse.ArgumentParser(description=__doc__)
mode=parser.add_mutually_exclusive_group()
mode.add_argument("--suite",action="store_true")
mode.add_argument("--renderer",action="store_true")
mode.add_argument("--effects",type=Path,help="Package the private depth diagnostic beside its verified NRO")
args=parser.parse_args()
suite=args.suite
name = "ra3-renderer-test" if args.renderer else "ra3-test-suite" if suite else "ra3-pipeline-test"
title = "RA3 Renderer Test" if args.renderer else "RA3 Test Suite" if suite else "RA3 Pipeline Test"
if args.effects:
    out = args.effects
    name, title = "ra3-depth-test", "RA3 Depth Test"
data = (out / f"{name}.nro").read_bytes()
end = struct.unpack_from("<I", data, 0x18)[0]
if data[16:20] != b"NRO0" or data[end:end+4] != b"ASET":
    raise ValueError("Expected an NRO with embedded metadata")
meta, size = struct.unpack_from("<QQ", data, end + 24)
nacp = data[end+meta:end+meta+size]
version = nacp[0x3060:0x3070].split(b"\0")[0].decode("ascii")
if (len(nacp) != 0x4000 or not nacp.startswith(title.encode()+b"\0")
        or not re.fullmatch(r"[0-9]+\.[0-9]+\.[0-9]+", version)):
    raise ValueError("Unexpected diagnostic title or version")
digest = hashlib.sha256(data).hexdigest().upper()
instructions = f"""RA3 Pipeline Test {version}

Extract the switch folder to the root of the SD card.
Open RA3 Pipeline Test in the Homebrew Menu.
Look for PIPELINE TEST / PASS. Press B to see the four panels and upper-left ring.
Press ZL + ZR to exit. If a check fails, record the stage and message.

Standalone synthetic graphics diagnostic. No game data required.
NRO SHA-256 {digest}
"""
if suite:
    instructions=f"""RA3 Test Suite {version}

Extract the switch folder to the SD card root once. Launch RA3 Test Suite.
Wait for the automatic checks and photograph the totals and status list.
The normal result is 41 passed, 0 failed, 0 skipped.
Press B for the four panels and the white ring at the top left.
The summary returns automatically. Press ZL and ZR together to exit.

If several checks fail, use L and R to review the messages.
If the app closes before the summary, hold X while launching it again to
view the last checkpoint. No new USB transfer is needed.
Reports are saved alongside the app in run-*.txt when the SD card is writable.

This tests synthetic graphics, the display and simulated input. It uses no
game data. The 540p and 1080p checks render offscreen.
NRO SHA-256 {digest}
"""
if args.renderer:
    instructions=f"""RA3 Renderer Test {version}

Open RA3 Renderer Test once in the Homebrew Menu. The checks are automatic.
Look for 45 passed, 0 failed, 0 skipped. Press B for a three-second preview.
Look for four colored panels, a white ring at the upper left and a moving
white marker along the bottom. Press ZL and ZR together to exit.

If a check fails, photograph the summary. L and R cycle error details.
If the app closes early, hold X while launching it to see the last step.
Reports stay in /switch/ra3-renderer-test/run-*.txt when writable.

Standalone deko3D renderer test with synthetic data. No game files required.
The 540p input and 1080p target are presented on a 720p display.
NRO SHA-256 {digest}
"""
if args.effects:
    instructions=f"""RA3 Depth Test {version}

Private diagnostic containing shaders from your disc. Keep this package local.
It includes the renderer, boot and 2D checks. No other game files are needed on
the Switch for this test.

Extract the switch folder to the root of the SD card. Launch RA3 Depth Test once
from the Homebrew Menu. Expect 88 passed, 0 failed, 0 skipped.
Press Y to see the 3D cargo yard and yellow crane for eight seconds.
Press A for the overlapping 2D panels. The results return after three seconds.
Press B for four colors, a white ring at the upper left and a moving marker.
Press ZL and ZR together to exit.

If any checks fail, photograph the summary. L and R cycle through issues.
If the app closes early, hold X while launching it to view the last checkpoint.
Reports stay in /switch/ra3-depth-test/run-*.txt when writable.
NRO SHA-256 {digest}
"""
files = {f"switch/{name}/{name}.nro": data,
         f"switch/{name}/README.txt": instructions.encode(),
         f"switch/{name}/rexglue-sdk-nx.txt": (root / "licenses/rexglue-sdk-nx.txt").read_bytes()}
target = out / f"{name}-{version}.zip"
with TemporaryDirectory(dir=out) as temp:
    archive = Path(temp) / target.name
    with ZipFile(archive, "w", compression=ZIP_DEFLATED) as bundle:
        for path, payload in files.items():
            bundle.writestr(path, payload)
    with ZipFile(archive) as bundle:
        if bundle.namelist() != list(files) or any(bundle.read(k) != v for k, v in files.items()):
            raise ValueError("Archive readback failed")
    archive.replace(target)
print(f"Verified {target.name}, NRO SHA-256 {digest}")
if suite or args.renderer or args.effects:
    (out / f"{name}.sha256").write_text(digest+"\n",encoding="ascii")
if suite:
    (out / "Run RA3 Suite over Wi-Fi.cmd").write_text(
        '@echo off\npython "%~dp0..\\tests\\send_suite.py"\npause\n',encoding="ascii")
