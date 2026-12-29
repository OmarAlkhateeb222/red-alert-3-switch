"""Link every generated object to the Switch runtime and audit every game dispatch target."""
import argparse
import json
from pathlib import Path
import re
import subprocess
from tempfile import TemporaryDirectory

from check_runtime import game_hooks, game_strings, out, unsupported_services


def audit(work):
    folder = work / "arm64"
    layout = json.loads((work / "ra3/layout.json").read_text())
    text = (work / "ra3/generated/default/ra3_init.cpp").read_text()
    entries = [(int(k, 16), v) for k, v in re.findall(r"\{\s*(0x[0-9A-Fa-f]+),\s*(\w+)\s*\}", text)]
    targets = dict(entries)
    if len(entries) != len(targets) or targets.get(layout["entry"]) != "xstart" or 0x8288E180 not in targets:
        raise ValueError("Invalid dispatch table")
    imports = {row["address"]: "__imp__" + row["name"] for row in layout["imports"]}
    if imports != {k: v for k, v in entries if v.startswith("__imp__")}:
        raise ValueError("Imported functions and dispatch table disagree")
    runtime = out / "runtime.o"
    archive = folder / "ra3-game.a"
    with TemporaryDirectory(dir=folder) as tmp:
        combined = Path(tmp) / "ra3-runtime.o"
        subprocess.run(["aarch64-none-elf-ld", "-r", runtime, "--whole-archive", archive, "--no-whole-archive",
                        "-o", combined], check=True)
        syms = subprocess.check_output(["aarch64-none-elf-nm", "-g", combined], text=True, errors="replace")
        defined = {name: kind for kind, name in re.findall(r"^\w+ ([A-Z]) (\w+)$", syms, re.M)}
        missing = set(re.findall(r"^\s+U (\w+)$", syms, re.M))
        required = {v for k,v in entries if k not in imports} | {"PPCImageConfig", "PPCFuncMappings"}
        required.update("__imp__" + name for name in game_hooks | game_strings)
        absent = sorted(required - defined.keys())
        if absent:
            raise ValueError(f"Missing {len(absent)} game definitions, first ten {absent[:10]}")
        for name in game_hooks:
            if defined[name] != "T" or defined["__imp__" + name] != "T":
                raise ValueError(f"Expected distinct strong hook and guest implementation for {name}")
        unresolved = [v[7:] for v in imports.values() if v not in defined]
        if any("__imp__" + name not in missing for name in unresolved):
            raise ValueError("Missing external reference for an import")
        report = {
            "entry": hex(layout["entry"]), "dispatch_targets": len(entries),
            "native_game_targets": len(entries) - len(imports),
            "hooks": sorted(game_hooks), "original_functions": sorted(game_hooks | game_strings),
            "sdk_imports": len(imports), "sdk_missing": sorted(unresolved),
            "unsupported_services": sorted(unsupported_services),
            "relocatable_only": True,
        }
        combined.replace(folder / "ra3-runtime.o")
        (folder / "dispatch.json").write_text(json.dumps(report, indent=2) + "\n")
    print(f"PASS: {len(entries)-len(imports)} game targets, six strong hooks, image and function table linked.")
    print(f"SDK coverage: {len(imports)-len(unresolved)}/{len(imports)} imports resolved. Unresolved: {unresolved}")
    print("These imports return NOT_SUPPORTED:", ", ".join(sorted(unsupported_services)))
    print("This is a relocatable object. The final platform link is a separate check.")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("work", type=Path)
    audit(parser.parse_args().work.resolve())
