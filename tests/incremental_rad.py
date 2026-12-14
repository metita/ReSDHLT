#!/usr/bin/env python3
"""Build a sealed room twice and verify RAD reuses only valid transfer data."""

import argparse
from pathlib import Path
import struct
import subprocess
import tempfile

from smoke_package import find_tool


def make_room(directory, energy):
    # One gray 16x16 WAD3 texture. Nonzero albedo exercises bounced light.
    name = b"TESTGRAY"
    texture = (struct.pack("<16s6I", name, 16, 16, 40, 296, 360, 376)
               + bytes(340) + struct.pack("<H", 256) + bytes([145]) * 768 + bytes(2))
    wad = (struct.pack("<4sII", b"WAD3", 1, 12 + len(texture)) + texture
           + struct.pack("<IIIB3x16s", 12, len(texture), len(texture), 0x43, name))
    (directory / "room.wad").write_bytes(wad)
    lines = ['{', '"classname" "worldspawn"', '"mapversion" "220"', '"wad" "room.wad"']
    for axis in range(3):
        for side in (-1, 1):
            low, high = [-128] * 3, [128] * 3
            if side == -1:
                high[axis] = -112
            else:
                low[axis] = 112
            lines.append("{")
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
                    lines.append(f"{plane} TESTGRAY {uv} 0 1 1")
            lines.append("}")
    lines.extend(['}', '{', '"classname" "info_player_start"', '"origin" "0 0 0"', '}',
                  '{', '"classname" "light"', '"origin" "32 32 16"', f'"_light" "{energy}"', '}'])
    (directory / "room.map").write_text("\n".join(lines) + "\n", encoding="ascii")


def test_scene(directory, tools, method):
    def run(name, *options):
        result = subprocess.run([str(find_tool(tools, name)), "-threads", "1", *options, "room"],
                                cwd=directory, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                                text=True, errors="replace", timeout=60)
        if result.returncode:
            raise RuntimeError(result.stdout)
        return result.stdout

    def build(energy):
        make_room(directory, energy)
        run("sdHLCSG", "-wadinclude", "room.wad")
        run("sdHLBSP")
        run("sdHLVIS", "-full")
        return bsp.read_bytes()

    def rad(expected, *options):
        output = run("sdHLRAD", "-vismatrix", method, "-bounce", "3", *options)
        if expected not in output:
            raise AssertionError(f"Expected {expected}:\n{output}")
        data = bsp.read_bytes()
        start, size = struct.unpack_from("<II", data, 4 + 8 * 8)
        if not size or not any(data[start:start + size]):
            raise AssertionError("Missing lighting")
        return data[start:start + size]

    bsp, cache = directory / "room.bsp", directory / "room.inc"
    build("255 90 20 150")
    original = rad("Wrote incremental cache", "-incremental")
    unlit = build("25 180 245 250")
    warm = rad("Loaded incremental cache", "-incremental")
    if warm == original:
        raise AssertionError("Changing light energy did not change the lighting")
    data = bytearray(cache.read_bytes())
    data[-1] ^= 1
    cache.write_bytes(data)
    bsp.write_bytes(unlit)
    if rad("Ignoring corrupt incremental cache", "-incremental") != warm:
        raise AssertionError("Cold lighting after corrupt cache differs")
    # Same geometry and patch count, different transfer setting.
    bsp.write_bytes(unlit)
    rad("Incremental cache is stale", "-incremental", "-depth", "8")
    bsp.write_bytes(unlit)
    rad("Wrote incremental cache", "-incremental", "-chop", "32")
    bsp.write_bytes(unlit)
    if rad("BEGIN") != warm:
        raise AssertionError("Uncached lighting differs")
    print(f"PASS {method}: color edit, corrupt cache, stale options, patch change and clean reference")


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("--tools-dir", type=Path, required=True)
    args = parser.parse_args()
    for mode in ("normal", "sparse", "off"):
        with tempfile.TemporaryDirectory() as path:
            test_scene(Path(path), args.tools_dir.resolve(), mode)
