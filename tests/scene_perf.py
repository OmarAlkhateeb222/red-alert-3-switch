"""Summarize complete 60-swap gameplay intervals from a First Boot stderr log."""
import argparse
import re
import statistics
from collections import defaultdict
from pathlib import Path

PACING = ("max_us", "ge50", "ge100", "light_n", "light_us", "other_n", "other_us")
COAST = ("water", "fallback", "tracks")
RENDER = ("grid_hits", "insets", "inset_miss", "gamma")
DETAIL = ("marks", "highlight_tests", "outlines", "sky", "mesh_hits")
EFFECTS = ("bolts", "lasers", "lines", "beam_fallback", "beam_miss", "clip_writes", "clip_tests", "pipelined")
SCENERY = ("props", "cliffs")
MESH = ("large_hits", "mesh_misses")
RESIDENT = ("resident_kib",)
MAPS = ("fog", "mirror", "wakes", "water_mirror", "water_wakes", "underwater")
BATCH = ("splits", "kept_images", "reused_states")
SUBMISSION = ("draw_limit", "byte_limit", "same_tex", "same_vb", "same_ib", "const_kib")
TRANSFERS = ("sampler_reuses", "image_reuses", "direct_kib")
GEOMETRY = ("index_hits", "index_misses", "index_bypass", "index_kib", "layout_hits", "system_hits",
            "shader_hits", "shader_misses")
MOTION = ("moving_casters", "moving_frames", "hull_draws")
GRID = ("grid_reuses", "grid_uploads", "grid_bypasses", "grid_kib")
COUNTER_GROUPS = (RENDER, DETAIL, EFFECTS, SCENERY, MESH, RESIDENT, MAPS, MOTION, BATCH, SUBMISSION,
                  TRANSFERS, GEOMETRY, GRID)


def resources(lines):
    """Summarize valid world samples. Older logs lack these measurements."""
    samples = load = peak = 0
    heaps, graphics, textures, remaining = [], [], [], []
    for line in lines:
        row = re.search(r"\[RA3 (gpu|memory)\] (.*)", line)
        if not row:
            continue
        v = {k: int(n) for k, n in re.findall(r"(\w+)=(\d+)\b", row[2])}
        if row[1] == "gpu":
            n, total, high = (v.get(k, -1) for k in ("samples", "sum_permille", "peak_permille"))
            if 0 < n <= 9 and 0 <= high <= 1000 and high <= total <= high*n:
                samples += n
                load += total
                peak = max(peak, high)
        else:
            used, arena, limit, gpu, tex = (v.get(k, -1) for k in
                ("heap_kib", "arena_kib", "limit_kib", "graphics_kib", "texture_kib"))
            if 0 <= tex <= gpu:
                graphics.append(gpu)
                textures.append(tex)
            if 0 < used <= arena:
                heaps.append(used)
                if arena <= limit:
                    remaining.append(limit-used)
    result = [f"GPU load mean {load/samples/10:.1f}%, peak {peak/10:.1f}% ({samples} samples)"
              if samples else "GPU load unavailable"]
    if graphics:
        result.append(f"Renderer blocks peak {max(graphics)/1024:.1f} MiB, "
                      f"active texture blocks peak {max(textures)/1024:.1f} MiB")
    if heaps:
        result.append(f"Heap used peak {max(heaps)/1024:.1f} MiB")
    if remaining:
        result.append(f"Estimated unused heap minimum {min(remaining)/1024:.1f} MiB")
    return result


def ui_windows(lines):
    """Report UI-only intervals without guessing which menu or loading page was visible."""
    previous = current = None
    for line in lines:
        match = re.search(r"\[RA3 (view|layers|scene|perf)\] (.*)", line)
        if not match:
            continue
        kind, data = match.groups()
        values = {k: int(v) for k, v in re.findall(r"(\w+)=(\d+)\b", data)}
        if kind == "view":
            previous = current = None
        elif kind == "layers":
            if current is not None:
                previous = None
            current = values
        elif kind == "scene" and current is not None:
            current["world"] = values.get("frames")
        elif kind == "perf" and current is not None:
            current["video"] = values.get("video")
            if any(current.get(k) is None for k in ("frames", "draws", "world", "video", "interval_ms")):
                current = previous = None
                continue
            if (previous and current["frames"]-previous["frames"] == 60 and current["interval_ms"] and
                    current["world"] == previous["world"] and current["video"] == previous["video"] and
                    current["draws"] >= previous["draws"]):
                yield current["frames"], current["interval_ms"], current["draws"]-previous["draws"]
            previous, current = current, None


def movies(lines):
    """Yield contiguous full movie windows. A change is not a media timestamp."""
    keys = ("video", "changes", "held_copies_saved")
    previous = None
    ms = elapsed = flips = changes = saved = 0
    for line in lines:
        if "[RA3 layers]" in line:
            match = re.search(r"\binterval_ms=(\d+)", line)
            ms = int(match[1]) if match else 0
        if "[RA3 perf]" not in line:
            continue
        fields = {k: int(v) for k, v in re.findall(r"(\w+)=(\d+)\b", line)}
        current = tuple(fields[k] for k in keys) if all(k in fields for k in keys) else None
        valid = False
        if previous and current and ms:
            n, changed, held = (a-b for a,b in zip(current,previous))
            valid = n == 60 and 0 <= changed <= n and 0 <= held <= n
            if valid:
                elapsed += ms
                flips += n
                changes += changed
                saved += held
        if not valid and flips:
            yield elapsed, flips, changes, saved
            elapsed = flips = changes = saved = 0
        previous, ms = current, 0
    if flips:
        yield elapsed, flips, changes, saved


def intervals(lines):
    """Exclude menus, movies, partial samples and scene-mode transitions."""
    mode = 0
    segment = 0
    separated = True
    setting = window = None
    previous = current = None
    for line in lines:
        match = re.search(r"\[RA3 (view|layers|scene|perf|options)\] (.*)", line)
        if not match:
            continue
        kind, data = match.groups()
        values = {k: int(v) for k, v in re.findall(r"(\w+)=(\d+)\b", data)}
        if kind == "options":
            # The snapshot taken after swap N applies to frame N+1. The
            # closing report for N is printed just after the snapshot.
            swap, value = values.get("swaps"), values.get("short_shaders")
            if swap is None or value not in (0, 1):
                setting = window = None
            elif swap == 0:
                setting = window = value
                previous = current = None
                separated = True
            else:
                if swap % 60 and setting != value:
                    window = "mixed"
                setting = value
        elif kind == "view":
            mode = values.get("scene", 0)
            previous = current = None
        elif kind == "layers":
            current = {"ms": values.get("interval_ms", 0)}
            if window is not None:
                current["short_shaders"] = window
            window = setting
            current.update((k, values[k]) for k in RENDER+DETAIL if k in values)
            if "frames" in values:
                current["presented"] = values["frames"]
        elif current is not None and kind == "scene":
            current.update(values)
        elif current is not None and kind == "perf":
            # Audio output occasionally overwrites the following flip line.
            # Compare the UI and world presentation counters directly.
            current.update(values)
            fields = ("presented", "frames", "models", "batches", "shadow", "lights", "infantry")
            if not all(k in current for k in fields):
                previous = current = None
                continue
            if previous:
                delta = {k: current[k] - previous[k] for k in fields}
                # Only a full reporting period outside the world (or a new
                # launch) separates runs. Ignore brief HUD or loading gaps.
                if delta["frames"] <= 0:
                    separated = True
                if current["ms"] and delta["presented"] == delta["frames"] == 60 and min(delta.values()) >= 0:
                    if separated:
                        segment += 1
                        separated = False
                    delta["segment"] = segment
                    if "short_shaders" in current:
                        delta["short_shaders"] = current["short_shaders"]
                    # 0.20.1+ reports these per window, unlike the draw counters.
                    if all(k in values for k in PACING):
                        delta.update((k, values[k]) for k in PACING)
                    # These are cumulative submissions. Do not turn older or
                    # incomplete logs into evidence of missing water or tracks.
                    if all(k in previous and k in current and current[k]>=previous[k] for k in COAST):
                        coast = {k: current[k]-previous[k] for k in COAST}
                        if coast["fallback"] <= coast["water"]:
                            delta.update(coast)
                    for group in COUNTER_GROUPS:
                        if all(k in previous and k in current and current[k]>=previous[k] for k in group):
                            delta.update((k, current[k]-previous[k]) for k in group)
                    yield mode, current["ms"], delta
            previous, current = current, None


def summarize(path, segments=False):
    groups = defaultdict(list)
    with path.open(encoding="utf-8", errors="replace") as lines:
        for mode, ms, delta in intervals(lines):
            block = delta["segment"] if segments else 0
            groups[block, mode, "all"].append((ms, delta))
            if segments and "short_shaders" in delta:
                state = {0: "off", 1: "on", "mixed": "mixed"}[delta["short_shaders"]]
                groups[block, mode, "short shaders " + state].append((ms, delta))
            if delta["infantry"]:
                groups[block, mode, "infantry"].append((ms, delta))
            if delta.get("bolts"):
                groups[block, mode, "electrical bolts"].append((ms, delta))
    if not groups:
        raise ValueError(f"No complete gameplay intervals in {path}")
    print(path)
    for (block, mode, section), samples in sorted(groups.items()):
        fps = [60000 / ms for ms, _ in samples]
        frames = len(samples) * 60
        lights = sum(d["lights"] for _, d in samples)
        label = f"segment={block} " if segments else ""
        print(f"  {label}scene={mode} {section}  intervals={len(samples)}  "
              f"median={statistics.median(fps):.2f} FPS  overall={frames*1000/sum(ms for ms,_ in samples):.2f} FPS  "
              f"at least 29 FPS={sum(rate >= 29 for rate in fps)}/{len(samples)}  "
              f"light updates={lights}/{frames}  "
              f"casters/frame={sum(d['shadow'] for _,d in samples)/frames:.1f}")
        coast = [d for _, d in samples if "water" in d]
        if coast:
            print(f"    draws in {len(coast)} intervals  water={sum(d['water'] for d in coast)}  "
                  f"of which fallback={sum(d['fallback'] for d in coast)}  tracks={sum(d['tracks'] for d in coast)}")
        for group in COUNTER_GROUPS:
            subset = [d for _, d in samples if group[0] in d]
            if subset:
                print(f"    in {len(subset)} intervals  " +
                      "  ".join(f"{k}={sum(d[k] for d in subset)}" for k in group))
        timed = [d for _, d in samples if "max_us" in d]
        if timed:
            total = {k: sum(d[k] for d in timed) for k in PACING}
            def mean_gap(kind):
                count = total[kind + "_n"]
                return f"{total[kind + '_us']/count/1000:.2f} ms" if count else "n/a"
            print(f"    gaps={total['light_n']+total['other_n']}  "
                  f"longest={max(d['max_us'] for d in timed)/1000:.2f} ms  "
                  f">=50 ms={total['ge50']}  >=100 ms={total['ge100']}  "
                  f"refresh mean={mean_gap('light')}  other mean={mean_gap('other')}")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument("--resources", action="store_true", help="GPU load and memory samples from rex_stderr.log")
    mode.add_argument("--movies", action="store_true", help="Report full-screen movie cadence only (0.25.0+)")
    mode.add_argument("--ui", action="store_true", help="List complete UI-only intervals including loading pages")
    parser.add_argument("--segments", action="store_true",
                        help="Separate gameplay stretches divided by a full 60-swap break")
    parser.add_argument("logs", type=Path, nargs="+")
    args = parser.parse_args()
    for log in args.logs:
        if args.resources:
            with log.open(encoding="utf-8", errors="replace") as lines:
                print(log, *resources(lines), sep="\n  ")
        elif args.ui:
            print(log, "UI-only intervals")
            with log.open(encoding="utf-8", errors="replace") as lines:
                for frame, ms, draws in ui_windows(lines):
                    print(f"  end={frame}  draws/frame={draws/60:.1f}  {ms} ms  {60000/ms:.2f} FPS")
        elif args.movies:
            with log.open(encoding="utf-8", errors="replace") as lines:
                groups = list(movies(lines))
            print(log, f"complete movie segments={len(groups)}")
            for ms, flips, changed, saved in groups:
                print(f"  elapsed={ms/1000:.2f}s  flips={flips}  image changes={changed}  "
                      f"changes/s={1000*changed/ms:.2f}  redundant copies avoided={saved}")
        else:
            summarize(log, args.segments)
