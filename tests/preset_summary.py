#!/usr/bin/env python3
"""Recompute the CPU comparison from the paired, full-build observations."""
import argparse
import json
import math
from pathlib import Path
import statistics

from rad_presets import PRESETS


def require(condition, message):
    if not condition:
        raise ValueError(message)


def summarize(folder):
    runner = json.loads((folder / "runner.json").read_text(encoding="utf-8-sig"))
    inputs = {}
    totals = {preset: [] for preset in PRESETS}
    observations = 0
    for path in sorted(folder.glob("*.json")):
        if path.name == "runner.json":
            continue
        report = json.loads(path.read_text(encoding="utf-8"))
        scene = report["scene"]
        require(scene == path.stem and scene not in inputs, f"ambiguous scene in {path}")
        require(report["threads"] == runner["threads"] and report["devices"] == {"A": "cpu", "B": "cpu"},
                f"unmatched settings in {path}")
        if inputs:
            require(report["binaries"] == next(iter(inputs.values())), f"tool hashes changed in {path}")
        inputs[scene] = report["binaries"]
        repeats = report["repeats"]
        require(repeats > 0 and len(report["runs"]) == 2 * repeats * len(PRESETS), f"incomplete {path}")
        order = [(i + 1, arm) for i in range(repeats) for arm in ("AB" if i % 2 == 0 else "BA")]
        for preset in PRESETS:
            label = f"{scene} {preset}"
            rows = [row for row in report["runs"] if row["preset"] == preset]
            require([(row["pair"], row["arm"]) for row in rows] == order, f"pair order in {label}")
            require(len({(r["other_lumps"], r["lighting"], r["lighting_bytes"]) for r in rows}) == 1,
                    f"BSP mismatch in {label}")
            for row in rows:
                require(row["device"] == "cpu" and row["direct"] == "CPU" and not row["fallback"]
                        and not row["changed"] and not row["max_delta"] and row["lighting_bytes"] > 0,
                        f"path or lighting mismatch in {label}")
                require(set(row["wall"]) == {"CSG", "BSP", "VIS", "RAD"} and
                        round(sum(row["wall"].values()), 6) == row["seconds"] > 0, f"invalid timer in {label}")
            times = [statistics.median(row["seconds"] for row in rows if row["arm"] == arm) for arm in "AB"]
            require(all(math.isclose(value, report["medians"][preset][arm]) for arm, value in zip("AB", times)),
                    f"incorrect median in {label}")
            totals[preset].append(times)
            observations += len(rows)
    require(inputs, "no scene measurements")
    print(f"{observations} CPU builds, {len(inputs)} scenes, {runner['threads']} workers per build")
    print("| Preset | A (s) | B (s) | A/B | Geometric mean of ratios | Faster scenes |")
    print("|---|---:|---:|---:|---:|---:|")
    for preset, pairs in totals.items():
        a, b = map(sum, zip(*pairs))
        mean = statistics.geometric_mean(x / y for x, y in pairs)
        wins = sum(x > y for x, y in pairs)
        print(f"| {preset} | {a:.3f} | {b:.3f} | {a/b:.2f}x | {mean:.2f}x | {wins}/{len(pairs)} |")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("folder", type=Path)
    summarize(parser.parse_args().folder)
