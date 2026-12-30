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
    previous = current = None
    for line in lines:
        match = re.search(r"\[RA3 (view|layers|scene|perf)\] (.*)", line)
        if not match:
            continue
        kind, data = match.groups()
        values = {k: int(v) for k, v in re.findall(r"(\w+)=(\d+)\b", data)}
        if kind == "view":
            mode = values.get("scene", 0)
            previous = current = None
        elif kind == "layers":
            current = {"ms": values.get("interval_ms", 0)}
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
                    # 0.20.1+ reports these per window, unlike the draw counters.
                    if all(k in values for k in PACING):
                        delta.update((k, values[k]) for k in PACING)
                    # These are cumulative submissions. Do not turn older or
                    # incomplete logs into evidence of missing water or tracks.
                    if all(k in previous and k in current and current[k]>=previous[k] for k in COAST):
                        coast = {k: current[k]-previous[k] for k in COAST}
                        if coast["fallback"] <= coast["water"]:
                            delta.update(coast)
                    if all(k in previous and k in current and current[k]>=previous[k] for k in RENDER):
                        delta.update((k, current[k]-previous[k]) for k in RENDER)
                    if all(k in previous and k in current and current[k]>=previous[k] for k in DETAIL):
                        delta.update((k, current[k]-previous[k]) for k in DETAIL)
                    yield mode, current["ms"], delta
            previous, current = current, None


def summarize(path, segments=False):
    groups = defaultdict(list)
    with path.open(encoding="utf-8", errors="replace") as lines:
        for mode, ms, delta in intervals(lines):
            block = delta["segment"] if segments else 0
            groups[block, mode, "all"].append((ms, delta))
            if delta["infantry"]:
                groups[block, mode, "infantry"].append((ms, delta))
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
        rendered = [d for _, d in samples if "grid_hits" in d]
        if rendered:
            print(f"    in {len(rendered)} intervals  " +
                  "  ".join(f"{k}={sum(d[k] for d in rendered)}" for k in RENDER))
        detail = [d for _, d in samples if "mesh_hits" in d]
        if detail:
            print(f"    in {len(detail)} intervals  " +
                  "  ".join(f"{k}={sum(d[k] for d in detail)}" for k in DETAIL))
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
    parser.add_argument("--movies", action="store_true", help="Report full-screen movie cadence only (0.25.0+)")
    parser.add_argument("--segments", action="store_true",
                        help="Separate gameplay stretches divided by a full 60-swap break")
    parser.add_argument("logs", type=Path, nargs="+")
    args = parser.parse_args()
    for log in args.logs:
        if args.movies:
            with log.open(encoding="utf-8", errors="replace") as lines:
                groups = list(movies(lines))
            print(log, f"complete movie segments={len(groups)}")
            for ms, flips, changed, saved in groups:
                print(f"  elapsed={ms/1000:.2f}s  flips={flips}  image changes={changed}  "
                      f"changes/s={1000*changed/ms:.2f}  redundant copies avoided={saved}")
        else:
            summarize(log, args.segments)
