#!/usr/bin/env python3
"""Standalone Vulkan PCF regression test. Requires a Vulkan device and GPU build.

Run python tests/pcf_gpu.py --tools-dir DIR [--reference-dir OLD_DIR].
Both CPU paths and the Vulkan gather use identical post-VIS geometry.
"""
import argparse
import os
from pathlib import Path
import struct
import subprocess
import tempfile

from smoke_package import find_tool


def box(low, high, material="TESTGRAY"):
    yield "{"
    for dim in range(3):
        u, v = (dim + 1) % 3, (dim + 2) % 3
        for edge in (0, 1):
            a = low.copy()
            a[dim] = (low, high)[edge][dim]
            b, c = a.copy(), a.copy()
            b[u], c[v] = high[u], high[v]
            points = [a, c, b] if edge else [a, b, c]
            plane = " ".join("( %d %d %d )" % tuple(p) for p in points)
            uv = " ".join("[ %d %d %d 0 ]" % tuple(int(i == k) for i in range(3))
                          for k in (u, v))
            yield f"{plane} {material} {uv} 0 1 1"
    yield "}"


def make_scene(directory):
    # Self-contained WAD3 with a diffuse wall and sky. Avoid external game assets.
    lumps, entries = bytearray(), bytearray()
    for name in (b"TESTGRAY", b"SKY"):
        tex = (struct.pack("<16s6I", name, 16, 16, 40, 296, 360, 376)
               + bytes(340) + struct.pack("<H", 256) + bytes([145]) * 768 + bytes(2))
        entries.extend(struct.pack("<IIIB3x16s", 12 + len(lumps), len(tex), len(tex), 0x43, name))
        lumps.extend(tex)
    (directory / "room.wad").write_bytes(struct.pack("<4sII", b"WAD3", 2, 12 + len(lumps))
                                         + lumps + entries)
    lines = ['{', '"classname" "worldspawn"', '"mapversion" "220"', '"wad" "room.wad"']
    lines.extend(box([-192, -192, -32], [192, 192, 0]))
    lines.extend(box([-192, -192, 192], [192, 192, 224], "SKY"))
    for lo, hi in ((-192, -160), (160, 192)):
        lines.extend(box([lo, -192, 0], [hi, 192, 192]))
        lines.extend(box([-160, lo, 0], [160, hi, 192]))
    # A pillar, a narrow brush and an overhang exercise corner and invalid taps.
    lines.extend(box([-40, -32, 0], [0, 56, 112]))
    lines.extend(box([-3, -100, 0], [3, -40, 88]))
    lines.extend(box([8, 12, 112], [80, 84, 128]))
    lines.extend(['}', '{', '"classname" "info_player_start"', '"origin" "-80 -80 64"', '}',
                  '{', '"classname" "light"', '"origin" "90 30 82"', '"_light" "255 80 140 300"', '}',
                  '{', '"classname" "light_environment"', '"origin" "52 -60 108"',
                  '"angles" "-60 120 0"', '"pitch" "-60"', '"_light" "130 145 255 90"',
                  '"_diffuse_light" "130 140 191 52"', '}'])
    (directory / "room.map").write_text("\n".join(lines) + "\n", encoding="ascii")


def check(directory, tools, reference):
    def run(tool_dir, tool, *options, pcf="1"):
        cmd = [str(find_tool(tool_dir, tool)), "-threads", "2", *options, "room"]
        result = subprocess.run(cmd, cwd=directory, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                                env=dict(os.environ, SDHLT_GPU_PCF=pcf),
                                text=True, errors="replace", timeout=120)
        if result.returncode:
            raise RuntimeError(result.stdout)
        return result.stdout

    make_scene(directory)
    run(tools, "sdHLCSG", "-wadinclude", "room.wad")
    run(tools, "sdHLBSP")
    run(tools, "sdHLVIS", "-full")
    bsp = directory / "room.bsp"
    unlit = bsp.read_bytes()

    def render(tool_dir, n, gpu=False, disable=False):
        bsp.write_bytes(unlit)
        options = ["-extra", "-bounce", "0", "-softsky", "1", "-skylevel", "4", "-pcf", str(n)]
        if gpu:
            options.append("-gpu")
        output = run(tool_dir, "sdHLRAD", *options, pcf="0" if disable else "1")
        used_gpu = "BuildFacelights (GPU:" in output and "samples," in output and "dispatches," in output
        if used_gpu != (gpu and not disable):
            raise AssertionError(f"Unexpected backend (PCF {n}):\n{output}")
        data = bsp.read_bytes()
        offset, size = struct.unpack_from("<II", data, 4 + 8 * 8)
        lightmap = data[offset:offset + size]
        if not size or not any(lightmap) or len(lightmap) != size:
            raise AssertionError("Missing lighting")
        return lightmap

    hard = render(tools, 1)
    for n in (2, 3, 4, 8):
        cpu = render(tools, n)
        if cpu == hard:
            raise AssertionError(f"PCF {n} failed to change any shadows")
        if reference and cpu != render(reference, n):
            raise AssertionError(f"PCF {n} CPU caching changed reference bytes")
        if n == 2 and cpu != render(tools, n, gpu=True, disable=True):
            raise AssertionError("SDHLT_GPU_PCF=0 changed reference bytes")
        device = render(tools, n, gpu=True)
        if cpu != device:
            diffs = [abs(a - b) for a, b in zip(cpu, device)]
            raise AssertionError(f"PCF {n}: CPU/GPU lengths {len(cpu)}/{len(device)}, "
                                 f"changed {sum(d > 0 for d in diffs)}, max delta {max(diffs)}")
        print(f"PASS PCF {n}: {len(cpu)} identical lighting bytes", flush=True)

    # A broad sun with PCF should keep all directions but use tile proofs.
    path = directory / "room.map"
    text = path.read_text(encoding="ascii")
    path.write_text(text.replace('"pitch" "-60"', '"pitch" "-60"\n"_spread" "6"'), encoding="ascii")
    run(tools, "sdHLCSG", "-wadinclude", "room.wad")
    run(tools, "sdHLBSP")
    run(tools, "sdHLVIS", "-full")
    unlit = bsp.read_bytes()
    cpu = render(tools, 2)
    bsp.write_bytes(unlit)
    log = run(tools, "sdHLRAD", "-extra", "-bounce", "0", "-softsky", "1",
              "-skylevel", "4", "-pcf", "2", "-gpuauto")
    if "sun directions with PCF 2x2" not in log:
        raise AssertionError(log[-3500:])
    data = bsp.read_bytes()
    start, size = struct.unpack_from("<II", data, 4 + 8 * 8)
    if data[start:start + size] != cpu:
        raise AssertionError("Auto changed spread sunlight")
    if cpu != render(tools, 2, gpu=True):
        raise AssertionError("Forced Vulkan and tiled CPU disagree on spread sunlight")
    print("PASS spread sun: auto, CPU and forced Vulkan agree", flush=True)


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("--tools-dir", type=Path, required=True)
    parser.add_argument("--reference-dir", type=Path)
    args = parser.parse_args()
    with tempfile.TemporaryDirectory() as path:
        check(Path(path), args.tools_dir.resolve(),
              args.reference_dir.resolve() if args.reference_dir else None)
