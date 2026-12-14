#!/usr/bin/env python3
"""Compare CPU, resident Vulkan bounces, convergence and fallback in a sealed room."""
import argparse
from pathlib import Path
import struct
import subprocess
import tempfile

from incremental_rad import make_room
from smoke_package import find_tool


def check(directory, tools):
    def run(name, *flags):
        result = subprocess.run([str(find_tool(tools, name)), "-threads", "2", *flags, "room"],
                                cwd=directory, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                                text=True, errors="replace", timeout=90)
        if result.returncode:
            raise RuntimeError(result.stdout)
        return result.stdout

    make_room(directory, "255 90 20 150")
    run("sdHLCSG", "-wadinclude", "room.wad")
    run("sdHLBSP")
    run("sdHLVIS", "-full")
    bsp = directory / "room.bsp"
    initial = bsp.read_bytes()

    def render(n, *options):
        bsp.write_bytes(initial)
        log = run("sdHLRAD", "-vismatrix", "normal", "-bounce", str(n), *options)
        data = bsp.read_bytes()
        start, size = struct.unpack_from("<II", data, 4 + 8 * 8)
        light = data[start:start + size]
        if not size or len(light) != size or not any(light):
            raise AssertionError("Missing lighting")
        return light, log

    gpu = ("-gpu-transfers", "-gpubounces")
    first, log = render(1, *gpu)
    assert "GPU bounces: completed 1/1" in log, log
    for count in (2, 3, 12, 64):
        expected, log = render(count, "-gpu-transfers")
        assert "CPU fallback for multi-bounce determinism" in log, log
        actual, log = render(count, *gpu)
        assert f"GPU bounces: completed {count}/{count}" in log, log
        delta = max(abs(a - b) for a, b in zip(expected, actual))
        assert len(expected) == len(actual) and delta <= 1, (len(expected), len(actual), delta)
        print(f"PASS {count} bounces: {len(expected)} lighting bytes, maximum CPU/GPU delta {delta}")

    assert actual != first, "Multiple iterations had no visible effect"
    stable, log = render(64, *gpu, "-converge", "0")
    assert "(converged)" in log and stable == actual, log
    stable_cpu, log = render(64, "-converge", "0")
    assert "CPU bounces: converged" in log and stable_cpu == expected, log
    approx, log = render(64, *gpu, "-converge", "0.01")
    assert "(converged)" in log and len(approx) == len(actual), log
    rgb, _ = render(3, "-rgbtransfers")
    fallback, log = render(3, *gpu, "-rgbtransfers")
    assert "GPU bounces: CPU fallback" in log and rgb == fallback, log
    print("PASS exact fixed point on GPU and CPU, approximate stop, RGB fallback")


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("--tools-dir", type=Path, required=True)
    args = parser.parse_args()
    with tempfile.TemporaryDirectory() as path:
        check(Path(path), args.tools_dir.resolve())
