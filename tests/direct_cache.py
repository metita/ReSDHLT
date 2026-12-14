#!/usr/bin/env python3
"""Exercise point and spot dependencies, invalidation, and corrupted cache recovery."""
import argparse
from pathlib import Path
import re
import subprocess
import tempfile

from pcf_gpu import make_scene
from smoke_package import find_tool


def check(directory, tools):
    def run(tool, *flags):
        result = subprocess.run([str(find_tool(tools, tool)), "-threads", "3", *flags, "room"],
                                cwd=directory, text=True, errors="replace", stdout=subprocess.PIPE,
                                stderr=subprocess.STDOUT, timeout=120)
        if result.returncode:
            raise RuntimeError(result.stdout)
        return result.stdout

    make_scene(directory)
    with (directory / "room.map").open("a") as f:
        f.write('{\n"classname" "light_spot"\n"origin" "-92 20 165"\n"pitch" "-90"\n'
                '"_cone" "30"\n"_cone2" "45"\n"_light" "150 255 110 330"\n}\n')
    bsp = directory / "room.bsp"
    cache = directory / "room.bsp.lightcache"
    run("sdHLCSG", "-wadinclude", "room.wad")
    run("sdHLBSP")
    run("sdHLVIS", "-full")
    original = bsp.read_bytes()

    def bake(data, expected, *options):
        bsp.write_bytes(data)
        flags = ["-gpu", "-extra", "-pcf", "2", "-aoall", "-aolevel", "2", "-bounce", "2"]
        if expected:
            flags.extend(["-incremental", "-lightcache"])
        log = run("sdHLRAD", *flags, *options)
        if expected:
            m = re.search(r"Direct cache: (\d+)/(\d+) samples reused", log)
            assert m and int(m[2]), log
            reused, total = map(int, m.groups())
            assert {"all": reused == total, "partial": 0 < reused < total,
                    "none": reused == 0}[expected], log
            print(f"PASS {expected}: {reused}/{total} samples reused")
        return bsp.read_bytes()

    first = bake(original, "none")
    assert first == bake(original, "all") == bake(original, None)
    point = original.replace(b"255 80 140 300", b"125 64 105 150")
    second = bake(point, "partial")
    assert second != first and second == bake(point, None)
    spot = point.replace(b"150 255 110 330", b"100 200 160 420")
    third = bake(spot, "partial")
    assert third != second and third == bake(spot, None)
    assert bake(original, "partial") == first
    # A previously negligible lamp must still invalidate receivers on brightening.
    dim = original.replace(b"255 80 140 300", b"001 01 001 001")
    assert bake(dim, "partial") == bake(dim, None)
    assert bake(original, "partial") == first
    sky = original.replace(b"130 140 191 52", b"110 145 125 35")
    assert bake(sky, "none") == bake(sky, None)
    damaged = bytearray(cache.read_bytes())
    damaged[100] ^= 1
    cache.write_bytes(damaged)
    assert bake(sky, "none") == bake(sky, None)
    cache.write_bytes(damaged[:20])
    assert bake(sky, "none") == bake(sky, None)
    assert bake(sky, "none", "-adaptshadows") == bake(sky, None, "-adaptshadows")
    assert bake(point, "none", "-adaptshadows") == bake(point, None, "-adaptshadows")
    print("PASS all cached BSPs identical to uncached solves")


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("--tools-dir", type=Path, required=True)
    args = parser.parse_args()
    with tempfile.TemporaryDirectory() as path:
        check(Path(path), args.tools_dir.resolve())
