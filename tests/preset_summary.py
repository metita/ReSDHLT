#!/usr/bin/env python3
"""Verify and summarize paired CPU or monitored Vulkan compilations."""
import argparse
import json
import math
from pathlib import Path
import statistics

from rad_presets import PRESETS


def require(condition, message):
    if not condition:
        raise ValueError(message)


def verify_pairs(report, preset, label):
    rows = [row for row in report["runs"] if row["preset"] == preset]
    order = [(i + 1, arm) for i in range(report["repeats"]) for arm in ("AB" if i % 2 == 0 else "BA")]
    require(order and [(row["pair"], row["arm"]) for row in rows] == order, f"pair order in {label}")
    require(len({(r["other_lumps"], r["lighting_bytes"]) for r in rows}) == 1, f"BSP layout in {label}")
    stages = {"CSG", "BSP", "VIS", "RAD"}
    for row in rows:
        require(row["device"] == report["devices"][row["arm"]] and not row["fallback"],
                f"device or fallback in {label}")
        require(0 <= row["changed"] <= row["lighting_bytes"] and row["lighting_bytes"] > 0 and
                0 <= row["max_delta"] <= report["max_delta"] and
                bool(row["max_delta"]) == bool(row["changed"]) == (row["lighting"] != rows[0]["lighting"]),
                f"lighting mismatch in {label}")
        for source, total in (("wall", "seconds"), ("cpu", "cpu_seconds")):
            times = row[source]
            require(set(times) == stages and all(math.isfinite(t) and t >= 0 for t in times.values())
                    and round(sum(times.values()), 6) == row[total], f"invalid {source} time in {label}")
        require(row["seconds"] > 0, f"zero wall time in {label}")
    medians = {}
    for arm in "AB":
        side = [r for r in rows if r["arm"] == arm]
        require(len({(r["lighting"], r["changed"], r["max_delta"]) for r in side}) == 1,
                f"non-reproducible lighting for {arm} in {label}")
        medians[arm] = statistics.median(r["seconds"] for r in side)
        medians["cpu_" + arm] = statistics.median(r["cpu_seconds"] for r in side)
    medians["speedup"] = medians["A"] / medians["B"]
    require(all(math.isclose(value, report["medians"][preset][key]) for key, value in medians.items()),
            f"incorrect median or ratio in {label}")
    return rows, medians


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
        for preset in PRESETS:
            label = f"{scene} {preset}"
            rows, medians = verify_pairs(report, preset, label)
            require(all(r["direct"] == "CPU" and not r["changed"] for r in rows), f"CPU mismatch in {label}")
            totals[preset].append((medians["A"], medians["B"]))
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


def summarize_vulkan(folder):
    """Read the monitored comparisons, including the CPU or serial control."""
    paths = sorted(p for p in folder.glob("*.json") if p.name != "runner.json")
    require(paths, "no monitored comparisons")
    print("| Test | Preset | A (s) | B (s) | A/B | B path | GPU mean / max on B | Changed bytes | Max delta |")
    print("|---|---|---:|---:|---:|---|---:|---:|---:|")
    for path in paths:
        report = json.loads(path.read_text(encoding="utf-8"))
        limit = report["nvidia_limit"]
        require(0 < limit <= 100 and 0 < report["duty"] < 100 and report["max_delta"] <= 1,
                f"missing hardware limits or loose lighting tolerance in {path}")
        same = report["binaries"]["A"] == report["binaries"]["B"]
        control = "auto" if report["serial_reference"] else "cpu"
        require(report["devices"] == {"A": control, "B": "auto"}, f"device mismatch in {path}")
        require(same or control == "cpu", f"different binaries for serial control in {path}")
        require(any(row["arm"] == "B" and row["direct"] == "hybrid" for row in report["runs"]),
                f"no hybrid GPU work in {path}")
        presets = report["medians"]
        require(presets and set(presets) <= PRESETS.keys() and
                len(report["runs"]) == 2 * report["repeats"] * len(presets), f"incomplete {path}")
        for preset in presets:
            label = f"{path.stem} {preset}"
            rows, m = verify_pairs(report, preset, label)
            samples = []
            for row in rows:
                stats = row["nvidia"]
                readings = stats["samples_percent"]
                require(stats["interval_ms"] == 125 and all(0 <= x < limit for x in readings),
                        f"unexpected GPU readings in {label}")
                if row["arm"] == "B":
                    samples.extend(readings)
                if row["device"] == "cpu":
                    require(row["direct"] == "CPU" and not row.get("submissions"), f"CPU control in {label}")
                elif row["direct"] == "CPU":
                    require(not row["submissions"] and not row["vulkan_probed"] and not row["changed"],
                            f"CPU-only automatic path in {label}")
                elif row["direct"] == "hybrid":
                    require(row["submissions"] > 0 and row["vulkan"][0] > 0 and sum(row["ao"][:2]) > 0
                            and readings, f"missing device work or telemetry in {label}")
                    if report["serial_reference"]:
                        want = "lane" if row["arm"] == "A" else "group"
                        require(row["ao_kernel"] == want and row["changed"] == 0, f"kernel mismatch in {label}")
                else:
                    raise ValueError(f"expected a hybrid or CPU path in {label}")
            paths_b = {r["direct"] for r in rows if r["arm"] == "B"}
            require(len(paths_b) == 1, f"inconsistent automatic path in {label}")
            gpu = f"{statistics.mean(samples):.1f}% / {max(samples)}%" if samples else "no samples"
            b = rows[1]
            print(f"| {path.stem} | {preset} | {m['A']:.3f} | {m['B']:.3f} | {m['speedup']:.2f}x | "
                  f"{b['direct']} | {gpu} | {b['changed']}/{b['lighting_bytes']} | {b['max_delta']} |")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("folder", type=Path)
    parser.add_argument("--vulkan", action="store_true", help="check paired, monitored GPU runs")
    args = parser.parse_args()
    (summarize_vulkan if args.vulkan else summarize)(args.folder)
