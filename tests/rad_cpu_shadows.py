#!/usr/bin/env python3
"""Byte-exact parity of CPU ambient-occlusion and PCF scheduling."""
import argparse
import hashlib
import math
import os
import re
import shutil
import struct
import subprocess
import tempfile
from pathlib import Path

from geometry_pipeline import make_grid
from pcf_gpu import make_scene
from smoke_package import find_tool


def run(tools, cwd, name, flags, *, threads=2, legacy=False):
    env = {k: v for k, v in os.environ.items() if not k.upper().startswith("SDHLT_")}
    env["SDHLT_CPU_VERIFY_PACKETS"] = "1"
    if legacy:
        env.update(SDHLT_CPU_AO_BATCH="0", SDHLT_CPU_PCF_SPARSE_BEAM="0")
    proc = subprocess.run(
        [str(find_tool(tools, name)), "-threads", str(threads), *flags, "room"],
        cwd=cwd, env=env, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
        text=True, errors="replace", timeout=120)
    if proc.returncode:
        raise RuntimeError(proc.stdout)
    return proc.stdout


def add_lights(directory, grid):
    with (directory / "room.map").open("a", encoding="ascii") as source:
        if grid:
            points = [(x * 256 + 85, y * 256 + 105, 145) for x in range(grid) for y in range(grid)]
        else:
            points = [(-95, 35, 104), (20, -65, 125), (86, 68, 152), (-71, -35, 82)]
        for i, (x, y, z) in enumerate(points):
            r, g, b = ((120, 130, 150), (255, 80, 120), (100, 165, 84))[i % 3]
            source.write(f'{{\n"classname" "light"\n"origin" "{x} {y} {z}"\n"_light" "{r} {g} {b} 160"\n}}\n')


def tilt_scene(path):
    # Tilt every wall out of its original axial basis. Keep both the map
    # and its lights sealed, and still use the same tool inputs in each arm.
    def rotate(x, y, z):
        cx, sx = math.cos(0.21), math.sin(0.21)
        cz, sz = math.cos(0.37), math.sin(0.37)
        y, z = cx * y - sx * z, sx * y + cx * z
        return " ".join(f"{v:.5f}" for v in (cz * x - sz * y, sz * x + cz * y, z))

    data = path.read_text(encoding="ascii")
    number = r"(-?\d+)"
    xyz = " ".join([number] * 3)
    data = re.sub(r"\( " + xyz + r" \)",
                  lambda m: "( " + rotate(*map(int, m.groups())) + " )", data)
    data = re.sub(r'"origin" "' + xyz + '"',
                  lambda m: '"origin" "' + rotate(*map(int, m.groups())) + '"', data)
    path.write_text(data, encoding="ascii")


def check(tools, source, grid, tilted=False):
    add_lights(source, grid)
    if tilted:
        tilt_scene(source / "room.map")
    run(tools, source, "sdHLCSG", ["-wadinclude", "room.wad"])
    run(tools, source, "sdHLBSP", ["-lmoptimize"])
    run(tools, source, "sdHLVIS", ["-full"])
    bsp = source / "room.bsp"
    unlit = bsp.read_bytes()
    fixed = ["-extra", "-bounce", "2", "-softsky", "1", "-skylevel", "4", "-pre25"]

    def render(label, flags, **kwargs):
        case = source / label
        case.mkdir()
        (case / "room.bsp").write_bytes(unlit)
        shutil.copyfile(source / "room.wad", case / "room.wad")
        run(tools, case, "sdHLRAD", [*fixed, *flags], **kwargs)
        return (case / "room.bsp").read_bytes()

    unshadowed = render("without-ao", ["-pcf", "4"])
    for level, pcf, minweight, scale in [(3, 2, "0.03", "64"), (5, 4, "0.08", "128")]:
        flags = ["-aoall", "-aolevel", str(level), "-pcf", str(pcf),
                 "-aominweight", minweight, "-aoscale", scale]
        expected = render(f"legacy-{level}", flags, legacy=True)
        observed = render(f"batch-{level}", flags)
        if expected != observed:
            raise AssertionError(f"AO {level}/PCF {pcf} changed BSP bytes")
        if grid and level == 5 and expected != render("batch-one-thread", flags, threads=1):
            raise AssertionError("Thread count changed AO/PCF result")
        if pcf == 4:
            off, size = struct.unpack_from("<II", observed, 4 + 8 * 8)
            old_off, old_size = struct.unpack_from("<II", unshadowed, 4 + 8 * 8)
            if not size or observed[off:off+size] == unshadowed[old_off:old_off+old_size]:
                raise AssertionError("Fixture did not exercise AO")
        print(f"PASS {source.name} AO {level}/PCF {pcf}: identical BSP "
              f"{hashlib.sha256(observed).hexdigest()[:12]}", flush=True)


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("--tools-dir", type=Path, required=True)
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix="rad-cpu-shadows-") as temporary:
        root = Path(temporary)
        room = root / "room"
        room.mkdir()
        make_scene(room)
        check(args.tools_dir.resolve(), room, 0)
        tilted = root / "tilted"
        tilted.mkdir()
        make_scene(tilted)
        check(args.tools_dir.resolve(), tilted, 0, tilted=True)
        grid = root / "grid"
        make_grid(grid, 4)
        check(args.tools_dir.resolve(), grid, 4)
