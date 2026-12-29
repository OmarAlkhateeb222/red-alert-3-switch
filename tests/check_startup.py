"""Exercise the same directory selection used by Ra3App, with optional verified EN/ES files."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import struct
import subprocess
import sys
from tempfile import TemporaryDirectory

root = Path(__file__).resolve().parents[1]
os.chdir(root)
sys.path.insert(0, str(root / "tools"))
from shader.disc_inputs import expected_image
from stage_game import filenames, verify

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument("--local", type=Path, help="Staging directory containing verified.json and switch/")
args = parser.parse_args()
if os.name == "nt":
    os.environ["PATH"] = str(Path(os.getenv("UCRT64", "C:/msys64/ucrt64")) / "bin") + os.pathsep + os.environ["PATH"]
binary = root / ("out/startup_test.exe" if os.name == "nt" else "out/startup_test")
binary.parent.mkdir(exist_ok=True)
subprocess.run([os.getenv("CXX", "g++"), "-std=c++23", "-O2", "-Wall", "-Wextra", "-Werror",
                "-Ira3_nvk/switch/host/include/rex", "tests/startup_test.cpp", "-o", binary], check=True)

checks = 0
with TemporaryDirectory() as tmp:
    base = Path(tmp)
    # This header only exists in the host test directory. The ARM64 build
    # separately compiles the guard against the installed libnx headers.
    (base / "switch.h").write_text("""
typedef enum { AppletType_Application, AppletType_SystemApplication, AppletType_LibraryApplet } AppletType;
typedef unsigned ErrorApplicationConfig;
#define R_SUCCEEDED(x) ((x) == 0)
AppletType appletGetAppletType(void);
int errorApplicationCreate(ErrorApplicationConfig*, const char*, const char*);
void errorApplicationShow(ErrorApplicationConfig*);
""")
    guard = base / ("applet_test.exe" if os.name == "nt" else "applet_test")
    subprocess.run([os.getenv("CC", "gcc"), "-std=c11", "-Wall", "-Wextra", "-Werror", "-I", base,
                    "tests/applet_mode_test.c", "ra3_nvk/src/speicherpruefung.c", "-o", guard], check=True)
    if subprocess.check_output([guard], text=True, timeout=10).strip() != "returned to caller":
        raise AssertionError("Applet guard exited instead of returning control to the SDK")
    print("PASS: both application modes, Album rejection and unavailable warning dialog.", flush=True)

    def reject(function, *arguments):
        try:
            function(*arguments)
        except ValueError:
            return
        raise AssertionError(f"{function.__name__} accepted invalid staging data")

    class DiscIndex:
        base = 0
        root_extent = (1, 512)

        def directory(self, sector, size, *, original_names):
            assert original_names
            return self.entries

    disc = DiscIndex()
    disc.entries = {"default.xex": (10, 2049, False), "$SystemUpdate": (4, 512, True)}
    assert filenames(disc) == [(10 * 2048, 2049, "default.xex")]
    disc.entries["english.cfg"] = (11, 8, False)
    reject(filenames, disc)
    disc.entries = {"../english.cfg": (9, 8, False)}
    reject(filenames, disc)
    staging = base / "sample"
    sample = staging / "switch/games/en-es/english.cfg"
    sample.parent.mkdir(parents=True)
    sample.write_bytes(b"abc")
    inventory = {"files": {"english.cfg": {"bytes": 3, "sha256": hashlib.sha256(b"abc").hexdigest()}}}
    (staging / "verified.json").write_text(json.dumps(inventory))
    assert verify(staging) == inventory
    sample.write_bytes(b"abd")
    reject(verify, staging)
    sample.unlink()
    reject(verify, staging)
    print("PASS: staging filters, extent overlap, file inventory and same-size corruption.", flush=True)

    config = base / "ra3.toml"
    program = base / "switch/ra3-nx"
    program.mkdir(parents=True)

    def check(expected=None, lang="english", *, explicit=None, issue="cannot find", app=program):
        global checks
        command = [binary, app, config]
        if explicit:
            command.append(explicit)
        result = subprocess.run(command, capture_output=True, encoding="utf-8", timeout=20)
        if expected:
            profile = {"english": "english 1 english", "spanish": "spanish 5 english"}[lang]
            if result.returncode or result.stdout.splitlines() != [profile, str(expected)]:
                raise AssertionError((command, result.returncode, expected, result.stdout, result.stderr))
        elif result.returncode != 1 or issue not in result.stderr:
            raise AssertionError((command, result.returncode, issue, result.stdout, result.stderr))
        checks += 1

    # Metadata-only fixtures. These never go to the runtime or staged files.
    header = bytearray(513)
    struct.pack_into(">4s4I", header, 0, b"XEX2", 1, 512, 0, 64)
    header[64 + 0x114:64 + 0x128] = expected_image()
    archive = b"BIG4" + struct.pack("<I", 32) + struct.pack(">II", 1, 28) + bytes(16)
    names = ["English", "EnglishAudio", "system", "game", "mapsMiscOfficial", "apt"]
    english = "".join("add-big Data\\" + name + ".big\r\n" for name in names)
    spanish = english.replace("English.big", "Spanish.big")

    def fixture(folder):
        (folder / "Data/movies").mkdir(parents=True)
        (folder / "default.xex").write_bytes(header)
        (folder / "english.cfg").write_bytes(english.encode())
        for name in names:
            (folder / "Data" / (name + ".big")).write_bytes(archive)
        (folder / "Data/movies/intro.vp6").write_bytes(b"test")

    check()
    (program / "default.xex").write_bytes(header)
    check()
    game = program / "game"
    fixture(game)
    check(game)
    check(game, explicit=game)
    check(explicit=program, issue="--game_data_root")
    (game / ".extracting").touch()
    check(issue="copy")
    (game / ".extracting").unlink()
    (game / "default.xex").write_bytes(header[:-1])
    check(issue="default.xex")
    wrong = header.copy()
    wrong[64 + 0x114] ^= 1
    (game / "default.xex").write_bytes(wrong)
    check(issue="default.xex")
    (game / "default.xex").write_bytes(header)
    for invalid in ("", "add-big Data\\game.big", english + "add-big ../bad.big",
                    english + "add-big C:\\bad.big", english + "add-big Data\\..\\game.big"):
        (game / "english.cfg").write_bytes(invalid.encode())
        check(issue="english.cfg")
    (game / "english.cfg").write_bytes(english.replace("add-big ", " ADD-BIG\t").encode())
    check(game)
    big = game / "Data/game.big"
    for invalid in (b"", archive[:-1], b"NOPE" + archive[4:], archive[:8] + bytes(24)):
        big.write_bytes(invalid)
        check(issue="Data/game.big")
    big.unlink()
    big.mkdir()
    check(issue="Data/game.big")
    big.rmdir()
    check(issue="Data/game.big")
    big.write_bytes(archive)
    movie = game / "Data/movies/intro.vp6"
    movie.write_bytes(b"")
    check(issue="Data/movies")
    movie.unlink()
    (movie.parent / "intro.snd").write_bytes(b"test")
    check(issue="Data/movies")
    movie.write_bytes(b"test")
    other = program.parent / "games/second/disc"
    fixture(other)
    (other / "spanish.cfg").write_bytes(spanish.encode())
    (other / "Data/Spanish.big").write_bytes(archive)
    check(game)
    config.write_text('  ra3_sprache="spanish" # "ignored"\n')
    check(other, "spanish")
    check(game, explicit=game)
    (other / "Data/Spanish.big").unlink()
    check(game)
    (game / ".extracting").touch()
    check(other)
    config.write_text("ra3_menuesprache = 'es'\n")
    check(explicit=game, issue="no encuentra")
    direct = base / "direct/install"
    fixture(direct)
    check(direct, app=direct)
    print(f"PASS: {checks} startup checks on PC.", flush=True)

    if args.local:
        report = verify(args.local)
        print(f"Verified {len(report['files'])} local files.", flush=True)
        app = args.local / "switch/ra3-nx"
        data = args.local / "switch/games/en-es"
        config.unlink()
        check(data, app=app)
        config.write_text('ra3_sprache = "spanish"\n')
        check(data, "spanish", app=app)
        check(data, "spanish", explicit=data, app=app)
        config.write_text('ra3_sprache = "german"\n')
        check(data, app=app)
        print(f"PASS: {checks} checks including EN/ES discovery, Xbox profile and audio selection on the staged game.")
