#!/usr/bin/env python3
"""Time clean RAD runs on a generated map and require exact output parity."""
import argparse
import hashlib
import os
from pathlib import Path
import shutil
import statistics
import subprocess
import tempfile
import time

from geometry_pipeline import make_grid
from pcf_gpu import make_scene
from smoke_package import find_tool


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--tools-dir", required=True, type=Path)
    p.add_argument("--reference-rad", required=True, type=Path)
    p.add_argument("--case", choices=("grid", "dense"), default="grid")
    p.add_argument("--preset", choices=("cinematic", "release"), default="cinematic")
    p.add_argument("--runs", type=int, default=2, help="number of four-run ABBA groups")
    args = p.parse_args()
    if args.runs < 1:
        p.error("--runs must be positive")
    tools = args.tools_dir.resolve()
    rad = {"A": args.reference_rad.resolve(), "B": find_tool(tools, "sdHLRAD")}
    env = {k: v for k, v in os.environ.items() if not k.upper().startswith("SDHLT_")}
    flags = ["-extra", "-skylevel", "6", "-blurclamp", "1", "-softsky", "1",
             "-vismatrix", "sparse", "-pre25", "-aoall", "-studioshadowall"]
    if os.name == "posix":
        flags.append("-noestimate")
    flags += (["-bounce", "16", "-aolevel", "5", "-pcf", "4"] if args.preset == "cinematic"
              else ["-bounce", "12", "-aolevel", "3", "-pcf", "2"])

    def run(tool, options, cwd):
        start = time.perf_counter()
        child = subprocess.run([str(tool), "-threads", "2", *options, "room"],
                               cwd=cwd, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                               text=True, errors="replace", env=env, timeout=180)
        if child.returncode:
            raise RuntimeError(child.stdout)
        return time.perf_counter() - start

    with tempfile.TemporaryDirectory(prefix="rad-cpu-timing-") as tmp:
        root = Path(tmp)
        src = root / "source"
        if args.case == "grid":
            make_grid(src, 10)
            origins = [(256*x+125, 256*y+125, 145) for x in range(10) for y in range(10)]
        else:
            src.mkdir()
            make_scene(src)
            origins = [(14*x-140, 14*y-140, 145) for x in range(21) for y in range(21)]
        with (src / "room.map").open("a", encoding="ascii") as f:
            for x, y, z in origins:
                f.write(f'{{\n"classname" "light"\n"origin" "{x} {y} {z}"\n'
                        '"_light" "120 130 150 160"\n}\n')
        run(find_tool(tools, "sdHLCSG"), ["-wadinclude", "room.wad"], src)
        run(find_tool(tools, "sdHLBSP"), ["-lmoptimize", "-gridsubdivide"], src)
        run(find_tool(tools, "sdHLVIS"), ["-full"], src)

        expected = None
        times = {"A": [], "B": []}
        for i, arm in enumerate("ABBA" * args.runs):
            trial = root / f"{i:02}-{arm}"
            trial.mkdir()
            for name in ("room.bsp", "room.wad"):
                shutil.copyfile(src / name, trial / name)
            elapsed = run(rad[arm], flags, trial)
            got = (trial / "room.bsp").read_bytes()
            if expected is None:
                expected = got
            if got != expected:
                raise AssertionError(f"{args.case} {args.preset} iteration {i} differs from reference")
            times[arm].append(elapsed)
            print(f"{arm} {elapsed:.4f} s  {hashlib.sha256(got).hexdigest()[:16]}", flush=True)
        for arm, samples in times.items():
            print(f"{arm}: {statistics.median(samples):.4f} s median ({len(samples)} runs)")


if __name__ == "__main__":
    main()
