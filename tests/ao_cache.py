#!/usr/bin/env python3
"""Check Vulkan AO cache reuse, damage recovery and invalidation on a real BSP."""
import argparse
from pathlib import Path
import re
import subprocess
import tempfile

from pcf_gpu import make_scene
from smoke_package import find_tool


def check(directory, tools):
    def run(tool, *flags):
        result = subprocess.run([str(find_tool(tools, tool)), "-threads", "2", *flags, "room"],
                                cwd=directory, text=True, errors="replace", stdout=subprocess.PIPE,
                                stderr=subprocess.STDOUT, timeout=120)
        if result.returncode:
            raise RuntimeError(result.stdout)
        return result.stdout

    make_scene(directory)
    bsp = directory / "room.bsp"
    cache = directory / "room.bsp.aocache"
    run("sdHLCSG", "-wadinclude", "room.wad")
    run("sdHLBSP")
    run("sdHLVIS", "-full")
    original = bsp.read_bytes()

    def bake(data, hit, level="3"):
        bsp.write_bytes(data)
        flags = ["-gpu", "-extra", "-pcf", "2", "-aoall", "-aolevel", level, "-bounce", "1"]
        if hit is not None:
            flags.append("-incremental")
        log = run("sdHLRAD", *flags)
        if "BuildFacelights (GPU:" not in log or "dispatches," not in log:
            raise RuntimeError(log)
        if hit is not None:
            m = re.search(r"AO cache: (\d+)/(\d+) items reused", log)
            if not m or int(m[2]) == 0 or int(m[1]) != (int(m[2]) if hit else 0):
                raise AssertionError(log)
        return bsp.read_bytes()

    cold = bake(original, False)
    assert bake(original, True) == cold
    changed = original.replace(b"255 80 140 300", b"120 64 110 100")
    assert changed != original
    warm = bake(changed, True)
    assert warm != cold and warm == bake(changed, None)
    damaged = bytearray(cache.read_bytes())
    damaged[30] ^= 8
    cache.write_bytes(damaged)
    assert bake(changed, False) == warm
    cache.write_bytes(cache.read_bytes()[:29])
    assert bake(changed, False) == warm
    assert bake(changed, False, "2") == bake(changed, None, "2")
    print("PASS Vulkan AO cache: repeat, lighting edit, checksum, truncation, AO level, clean BSP")


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("--tools-dir", type=Path, required=True)
    args = parser.parse_args()
    with tempfile.TemporaryDirectory() as path:
        check(Path(path), args.tools_dir.resolve())
