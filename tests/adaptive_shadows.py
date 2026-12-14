#!/usr/bin/env python3
"""Adaptive shadow regression on a room with narrow shadows and a sky opening."""
import argparse
import os
from pathlib import Path
import struct
import subprocess
import tempfile

from pcf_gpu import make_scene
from smoke_package import find_tool


def check(directory, tools):
    def run(name, *flags):
        result = subprocess.run([str(find_tool(tools, name)), "-threads", "2", *flags, "room"],
                                cwd=directory, text=True, errors="replace", stdout=subprocess.PIPE,
                                stderr=subprocess.STDOUT, timeout=120,
                                env=dict(os.environ, SDHLT_GPU_PCF="1"))
        if result.returncode:
            raise RuntimeError(result.stdout)
        return result.stdout

    make_scene(directory)
    room = directory / "room.map"
    room.write_text(room.read_text().replace("130 140 191 52", "220 240 255 420"))
    # Include a cluster of dim point lights to exercise the per-receiver budget.
    with (directory / "room.map").open("a", encoding="ascii") as file:
        for x in range(-125, 0, 12):
            file.write('{\n"classname" "light"\n"origin" "%d -120 90"\n'
                       '"_light" "64 64 128 30"\n}\n' % x)
    run("sdHLCSG", "-wadinclude", "room.wad")
    run("sdHLBSP")
    run("sdHLVIS", "-full")
    bsp = directory / "room.bsp"
    unlit = bsp.read_bytes()

    def render(n, adaptive, gpu):
        bsp.write_bytes(unlit)
        flags = ["-extra", "-bounce", "3", "-softsky", "1", "-skylevel", "6", "-pcf", str(n)]
        if adaptive:
            flags.append("-adaptshadows")
        if gpu:
            flags.append("-gpu")
        log = run("sdHLRAD", *flags)
        if ("BuildFacelights (GPU:" in log and "dispatches," in log) != gpu:
            raise AssertionError(log)
        data = bsp.read_bytes()
        offset, size = struct.unpack_from("<II", data, 4 + 8 * 8)
        light = data[offset:offset + size]
        if not size or not any(light) or len(light) != size:
            raise AssertionError("Missing lightmap")
        return light

    for gpu in (False, True):
        if render(1, True, gpu) != render(1, False, gpu):
            raise AssertionError("PCF 1 should ignore -adaptshadows")
        normal = render(4, False, gpu)
        adaptive = render(4, True, gpu)
        if len(adaptive) != len(normal) or render(4, True, gpu) != adaptive:
            raise AssertionError("Unstable adaptive output")
        delta = [abs(a - b) for a, b in zip(normal, adaptive)]
        print(f"{'Vulkan' if gpu else 'CPU'}: {len(delta)} bytes, "
              f"changed {sum(d > 0 for d in delta)}, max {max(delta)}, "
              f"MAE {sum(delta)/len(delta):.5f}", flush=True)
        if max(delta) > 3 or sum(delta)/len(delta) > 0.25:
            raise AssertionError("Adaptive fixture exceeded lighting tolerance")


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("--tools-dir", type=Path, required=True)
    args = parser.parse_args()
    with tempfile.TemporaryDirectory() as path:
        check(Path(path), args.tools_dir.resolve())
