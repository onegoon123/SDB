"""Recompute timings from a native report and optionally compare like-for-like runs."""
import argparse
import csv
import json
import math
from pathlib import Path
from statistics import fmean

SCENES = ("rain", "dispatch", "combat", "total")


def check(path):
    if path.is_dir():
        path, = (path / "Saved" / "Benchmarks").glob("*.json")
    data = json.loads(path.read_text(encoding="utf-8-sig"))
    assert data["version"] == 1
    with path.with_suffix(".csv").open(encoding="utf-8-sig") as source:
        frames = list(csv.DictReader(source))
    assert {f["scene"] for f in frames} == set(SCENES[:-1])
    for name in SCENES:
        row = data[name]
        group = [f for f in frames if name == "total" or f["scene"] == name]
        times = sorted((float(f["frame_ms"]) for f in group), reverse=True)
        assert len(group) == row["frames"] and min(times) > 0
        if name != "total":
            minimum = 300000 if data.get("soak", False) and name in ("rain", "combat") else 15000
            assert sum(times) >= minimum - .001
        if name in ("dispatch", "combat"):
            assert row["patrols"] == 3 and row["officers"] == 6
        if name == "combat":
            assert row["foot"] > 0
        assert row["over_20ms"] == sum(t > 20 for t in times)
        expected = {"fps": 1000 / fmean(times),
                    "low1": 1000 / fmean(times[:math.ceil(len(times) / 100)]),
                    "worst_ms": times[0]}
        for key in ("game_ms", "render_ms", "gpu_ms"):
            values = [float(f[key]) for f in group if float(f[key]) > 0]
            if values:
                expected[key] = fmean(values)
            else:
                assert key not in row
        for key, value in expected.items():
            assert math.isclose(row[key], value, abs_tol=1e-6), (name, key, row[key], value)
    return data


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("run", type=Path)
    parser.add_argument("--baseline", type=Path)
    args = parser.parse_args()
    run = check(args.run)
    base = check(args.baseline) if args.baseline else None
    if base:
        if run.get("soak", False) != base.get("soak", False):
            parser.error("Compare runs with the same scene durations.")
        for key in ("version", "engine", "editor", "build", "batch", "offscreen", "audio",
                    "cpu", "gpu", "width", "height", "settings"):
            if run[key] != base[key]:
                parser.error(f"Different {key}. Compare runs with matching configurations.")
    print(run["cpu"], run["gpu"], run["width"], "x", run["height"])
    for scene in SCENES:
        print(f"{scene:10}", end="")
        for metric in ("fps", "low1", "game_ms", "render_ms", "gpu_ms", "worst_ms"):
            value = run[scene].get(metric)
            text = "n/a" if value is None else f"{value:.2f}"
            if base and value is not None and metric in base[scene]:
                text += f" ({value-base[scene][metric]:+.2f})"
            print(f"  {metric} {text}", end="")
        print()
