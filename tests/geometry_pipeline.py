#!/usr/bin/env python3
"""Compare CSG hulls, BSP/PRT and fast/full VIS across builds and threads."""
import argparse
import hashlib
import os
import re
import shutil
import subprocess
import tempfile
import time
from pathlib import Path

from pcf_gpu import box, make_scene
from smoke_package import find_tool


def make_grid(directory, n):
    directory.mkdir(parents=True)
    make_scene(directory)
    limit = n * 256
    lines = ['{', '"classname" "worldspawn"', '"mapversion" "220"', '"wad" "room.wad"']
    for low, high in (
        ((-32, -32, -32), (limit + 32, limit + 32, 0)),
        ((-32, -32, 160), (limit + 32, limit + 32, 192)),
        ((-32, -32, 0), (0, limit + 32, 160)),
        ((limit, -32, 0), (limit + 32, limit + 32, 160)),
        ((0, -32, 0), (limit, 0, 160)),
        ((0, limit, 0), (limit, limit + 32, 160)),
    ):
        lines.extend(box(list(low), list(high)))
    for k in range(1, n):
        for i in range(n):
            for axis in (0, 1):
                p, q = k * 256, i * 256
                entry = 48 if (i + k + axis) % 2 else 128
                for start, end, z in ((q, q + entry, 0), (q + entry + 64, q + 256, 0),
                                      (q + entry, q + entry + 64, 100)):
                    low, high = [p - 8, start, z], [p + 8, end, 160]
                    if axis:
                        low[:2], high[:2] = low[:2][::-1], high[:2][::-1]
                    lines.extend(box(low, high))

    # Shear one solid for non-axial portals and use a separate brush model.
    for line in box([160, 160, 0], [168, 210, 98]):
        lines.append(re.sub(r"\( (-?\d+) (-?\d+) (-?\d+) \)",
                            lambda m: f"( {int(m[1]) + (int(m[2])-160)//2} {m[2]} {m[3]} )", line))
    lines.extend(['}', '{', '"classname" "func_wall"'])
    lines.extend(box([84, 84, 0], [120, 92, 68]))
    lines.extend(box([104, 88, 0], [120, 105, 68]))
    lines.extend(['}', '{', '"classname" "info_player_start"', '"origin" "36 36 64"', '}'])
    if n <= 12:
        # Overview plus reverse overview (skybox) use separate visibility rules.
        lines.extend(['{', '"classname" "info_overview_point"', '"origin" "48 52 64"', '}',
                      '{', '"classname" "info_overview_point"', '"origin" "300 40 64"',
                      '"reverse" "1"', '}',
                      '{', '"classname" "func_detail"'])
        lines.extend(box([98, 114, 0], [116, 132, 80]))
        lines.append('}')
    (directory / "room.map").write_text("\n".join(lines) + "\n", encoding="ascii")


def digest(directory, suffixes):
    return tuple(hashlib.sha256((directory / ("room." + s)).read_bytes()).hexdigest() for s in suffixes)


def compile_grid(source, work, tools, threads, legacy_merge=False):
    work.mkdir()
    for f in source.iterdir():
        shutil.copyfile(f, work / f.name)
    times = {}
    env = dict(os.environ)
    env.pop("SDHLT_BSP_LEGACY_MERGE", None)
    if legacy_merge:
        env["SDHLT_BSP_LEGACY_MERGE"] = "1"

    def run(tool, label, *flags):
        start = time.monotonic()
        child = subprocess.run([str(find_tool(tools, tool)), "-threads", str(threads), *flags, "room"],
                               cwd=work, env=env, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                               text=True, errors="replace", timeout=120)
        if child.returncode:
            raise RuntimeError(child.stdout)
        times[label] = time.monotonic() - start

    run("sdHLCSG", "CSG", "-wadinclude", "room.wad")
    hashes = {"CSG": digest(work, [f"{kind}{h}" for kind in ("p", "b") for h in range(4)] + ["bsp"])}
    run("sdHLBSP", "BSP")
    hashes["BSP"] = digest(work, ["bsp", "prt"])
    pvs_source = {s: (work / ("room." + s)).read_bytes() for s in ("bsp", "prt")}
    portals = int(pvs_source["prt"].splitlines()[1])
    if portals < 32:
        raise AssertionError(f"fixture is not exercising portal flows: {portals}")
    for mode in ("fast", "full"):
        for suffix, contents in pvs_source.items():
            (work / ("room." + suffix)).write_bytes(contents)
        run("sdHLVIS", mode, "-" + mode)
        hashes[mode] = digest(work, ["bsp", "prt"])
    return hashes, times, portals


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("--tools-dir", type=Path, required=True)
    parser.add_argument("--reference-dir", type=Path)
    parser.add_argument("--grid", type=int, default=6)
    parser.add_argument("--runs", type=int, default=1)
    parser.add_argument("--legacy-merge", action="store_true",
                        help="compare the indexed and original BSP paths in one build")
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix="geometry-pipeline-") as path:
        root = Path(path)
        source = root / "source"
        make_grid(source, args.grid)
        candidate = args.tools_dir.resolve()
        reference = args.reference_dir.resolve() if args.reference_dir else candidate
        expected = None
        cases = [("legacy", candidate, 2), ("candidate", candidate, 2)] if args.legacy_merge else [
            ("reference", reference, 2), ("candidate", candidate, 2),
            ("candidate", candidate, 2), ("reference", reference, 2)] * args.runs
        cases += [("candidate", candidate, 1)]
        for i, (arm, tools, threads) in enumerate(cases):
            hashes, times, portals = compile_grid(source, root / str(i), tools, threads, legacy_merge=arm == "legacy")
            if expected is None:
                expected = hashes
            for stage in hashes:
                if hashes[stage] != expected[stage]:
                    raise AssertionError(f"{arm}/{threads} threads: {stage} output changed")
            print(f"PASS {arm}/{threads}, {portals} portals: " +
                  ", ".join(f"{stage} {elapsed:.4f}s" for stage, elapsed in times.items()), flush=True)
