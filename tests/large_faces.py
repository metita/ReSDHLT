#!/usr/bin/env python3
"""Exercise high-sided brush caps in both polygon formats and T-junction modes."""
import argparse
import math
import struct
import subprocess
import tempfile
from pathlib import Path

from pcf_gpu import box, make_scene
from smoke_package import find_tool


def area(points):
    return abs(sum(x * v - y * u for (x, y), (u, v) in zip(points, points[1:] + points[:1]))) / 2


def make_room(work, sides):
    make_scene(work)  # Use the self-contained test WAD.
    lines = ['{', '"classname" "worldspawn"', '"mapversion" "220"', '"wad" "room.wad"']
    lines.extend(box([-544, -544, -32], [544, 544, 0]))
    lines.extend(box([-544, -544, 224], [544, 544, 256]))
    for lo, hi in ((-544, -512), (512, 544)):
        lines.extend(box([lo, -544, 0], [hi, 544, 224]))
        lines.extend(box([-512, lo, 0], [512, hi, 224]))
    lines.extend(['}', '{', '"classname" "info_player_start"', '"origin" "0 0 160"', '}',
                  '{', '"classname" "func_wall"', '{'])

    # Keep the caps small in texture space so subdivision cannot hide oversized faces.
    def face(a, b, c, u="1 0 0", v="0 -1 0"):
        plane = " ".join("( %d %d %d )" % p for p in (a, b, c))
        lines.append(f"{plane} TESTGRAY [ {u} 0 ] [ {v} 0 ] 0 8 8")

    face((0, 0, 32), (64, 0, 32), (0, 64, 32))
    face((0, 0, 96), (0, 64, 96), (64, 0, 96))
    # Align the baseline edges. Rotated larger cylinders gain extra collision hull points.
    phase = 0.5 if sides in (28, 96, 97) else 0.0
    angles = [math.tau * (i + phase) / sides for i in range(sides)]
    points = [(round(384 * math.cos(a)), round(384 * math.sin(a))) for a in angles]
    for (x, y), (u, v) in zip(points, points[1:] + points[:1]):
        axis = "1 0 0" if abs(u - x) > abs(v - y) else "0 1 0"
        face((x, y, 96), (u, v, 96), (x, y, 32), axis, "0 0 -1")
    lines.extend(['}', '}'])
    (work / "room.map").write_text("\n".join(lines) + "\n", encoding="ascii")
    return area(points)


def read_polygons(path, text):
    data = path.read_bytes()
    if data[:4] != b"PBIN":
        raise AssertionError(f"Expected binary CSG output in {path}")
    pos, largest, lines = 4, 0, []
    while pos < len(data):
        header = struct.unpack_from("<5i", data, pos)
        pos += 20
        count = header[4]
        largest = max(largest, count)
        if text:
            lines.append(" ".join(map(str, header)))
            for i in range(count):
                lines.append("%.17g %.17g %.17g" % struct.unpack_from("<3d", data, pos + 24 * i))
        if header[1] != -1:
            pos += 24 * count
    if text:
        path.write_text("\n".join(lines) + "\n", encoding="ascii")
    return largest


def check_bsp(data, expected_area):
    def lump(index, fmt):
        start, size = struct.unpack_from("<II", data, 4 + index * 8)
        return list(struct.iter_unpack(fmt, data[start:start + size]))

    vertices = lump(3, "<3f")
    edges = lump(12, "<HH")
    surfedges = lump(13, "<i")
    faces = lump(7, "<4xih10x")
    caps = {32: 0, 96: 0}
    for first, count in faces:
        if not 3 <= count <= 28:
            raise AssertionError(f"Invalid BSP face with {count} edges")
        points = [vertices[edges[abs(e)][int(e < 0)]] for (e,) in surfedges[first:first + count]]
        z = points[0][2]
        if z in caps and all(p[2] == z for p in points):
            caps[z] += area([(x, y) for x, y, _ in points])
    for z, actual in caps.items():
        if not math.isclose(actual, expected_area, rel_tol=1e-5):
            raise AssertionError(f"Cap at z={z} has area {actual}, expected {expected_area}")


def check(tools, work, sides, text, notjunc):
    def run(tool, *options):
        child = subprocess.run([str(find_tool(tools, tool)), "-threads", "2", *options, "room"],
                               cwd=work, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                               text=True, errors="replace", timeout=120)
        if tool == "sdHLBSP" and sides == 97:
            if not child.returncode or "vertex count 97 (maximum 96)" not in child.stdout:
                raise AssertionError(child.stdout)
            return
        if child.returncode or "!!! LEAK" in child.stdout:
            raise RuntimeError(child.stdout)

    expected_area = make_room(work, sides)
    run("sdHLCSG", "-wadinclude", "room.wad")
    counts = [read_polygons(work / f"room.p{h}", text) for h in range(4)]
    if counts[0] != sides:
        raise AssertionError(f"Expected {sides} points in hull 0, got {counts}")
    run("sdHLBSP", *(["-notjunc"] if notjunc else []))
    if sides == 97:
        print(f"PASS rejected {sides} vertices text={text} notjunc={notjunc}", flush=True)
        return
    if not (work / "room.prt").is_file():
        raise AssertionError("Missing portal file")
    check_bsp((work / "room.bsp").read_bytes(), expected_area)
    print(f"PASS hulls={counts} text={text} notjunc={notjunc}", flush=True)


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("--tools-dir", type=Path, required=True)
    args = parser.parse_args()
    for sides in (28, 34, 64, 96, 97):
        for text in (False, True):
            for notjunc in (False, True):
                with tempfile.TemporaryDirectory(prefix="large-faces-") as path:
                    check(args.tools_dir.resolve(), Path(path), sides, text, notjunc)
