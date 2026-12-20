#!/usr/bin/env python3
"""Exercise RAD color grading on a generated room with warm and cool lighting.

Run python tests/color_grading.py --tools-dir DIR [--rad EXE] [--reference-rad EXE].
"""
import argparse
from pathlib import Path
import subprocess
import tempfile

from lightmap_output import lump
from pcf_gpu import make_scene
from smoke_package import find_tool


def write_cube(path, transform):
    with path.open("w", encoding="ascii") as cube:
        cube.write('# RGB, red changes fastest\nTITLE "test"\nLUT_3D_SIZE 2\n'
                   'DOMAIN_MIN 0 0 0\nDOMAIN_MAX 1 1 1\n')
        for b in range(2):
            for g in range(2):
                for r in range(2):
                    print(*transform(r, g, b), file=cube)


def check(directory, tools, rad, reference):
    def run(tool, *flags, invalid=False, threads=2):
        cmd = [str(tool), "-threads", str(threads), *flags, "room"]
        child = subprocess.run(cmd, cwd=directory, stdout=subprocess.PIPE,
                               stderr=subprocess.STDOUT, text=True, errors="replace", timeout=90)
        if invalid:
            assert 0 < child.returncode < 256, (cmd, child.returncode, child.stdout)
        elif child.returncode:
            raise RuntimeError(child.stdout)

    make_scene(directory)
    run(find_tool(tools, "sdHLCSG"), "-wadinclude", "room.wad")
    run(find_tool(tools, "sdHLBSP"))
    run(find_tool(tools, "sdHLVIS"), "-full")
    bsp = directory / "room.bsp"
    unlit = bsp.read_bytes()

    def render(*flags, exe=rad, **kwargs):
        bsp.with_suffix(".err").unlink(missing_ok=True)  # Do not inherit previous failures.
        bsp.write_bytes(unlit)
        run(exe, "-fast", "-bounce", "1", "-scale", "0.5", "-limiter", "-1", *flags, **kwargs)
        return bsp.read_bytes()

    initial = render()
    if reference:
        assert initial == render(exe=reference), "Default BSP changed"
    assert initial == render("-contrast", "1", "-saturation", "1", "-exposure", "0",
                             "-temperature", "0", "-vibrance", "0")
    base = lump(initial, 8)
    assert any(base) and len(base) % 3 == 0

    def light(*flags):
        result = lump(render(*flags), 8)
        assert len(result) == len(base), flags
        return result

    def chroma(data):
        return sum(max(rgb) - min(rgb) for rgb in zip(data[::3], data[1::3], data[2::3]))

    gray = light("-saturation", "0")
    assert any(gray) and chroma(gray) == 0
    assert chroma(light("-saturation", "1.5")) > chroma(base)
    assert chroma(light("-vibrance", "-0.8")) < chroma(base) < chroma(light("-vibrance", "0.8"))
    assert sum(light("-exposure", "-1")) < sum(base) < sum(light("-exposure", "1"))
    warm = light("-temperature", "0.7")
    cool = light("-temperature", "-0.7")
    assert sum(warm[::3]) > sum(cool[::3]) and sum(warm[2::3]) < sum(cool[2::3])
    assert lump(render("-contrast", "1.4"), 8) != base
    print("PASS default, neutral and independent color controls", flush=True)

    cube = directory / "test grade.cube"
    write_cube(cube, lambda r, g, b: (r, g, b))
    identity = light("-lut", cube.name)
    assert max(abs(a - b) for a, b in zip(base, identity)) <= 1
    cube.write_text(cube.read_text(encoding="ascii").replace("DOMAIN_MAX 1 1 1",
                    "DOMAIN_MAX 0.5 1 2"), encoding="ascii")
    mapped = light("-lut", cube.name)
    for i in range(0, len(base), 3):
        r, g, b = base[i:i + 3]
        if max(r, g, b) < 250:
            expected = (min(255, 2 * r), g, b / 2)
            assert all(abs(a - x) <= 2 for a, x in zip(mapped[i:i + 3], expected))

    # Products of two axes distinguish trilinear filtering from nearest or tetrahedral.
    write_cube(cube, lambda r, g, b: tuple(0.125 + 0.875 * x for x in (g * b, b * r, r * g)))
    result = light("-lut", cube.name)
    checked = 0
    for i in range(0, len(base), 3):
        r, g, b = base[i:i + 3]
        if 10 < min(r, g, b) and max(r, g, b) < 170:
            expected = tuple(0.125 * 255 + 0.875 * x / 255 for x in (g * b, b * r, r * g))
            assert all(abs(a - x) <= 2 for a, x in zip(result[i:i + 3], expected))
            checked += 1
    assert checked > 10
    combo = ("-exposure", "0.2", "-contrast", "1.2", "-saturation", "0.9",
             "-temperature", "0.4", "-vibrance", "-0.3", "-lut", cube.name)
    assert render(*combo, threads=1) == render(*combo, threads=4)
    print(f"PASS trilinear LUT ({checked} samples) and threaded parity", flush=True)

    for flag, value in (("-contrast", "-1"), ("-saturation", "4.1"), ("-exposure", "11"),
                        ("-temperature", "-1.1"), ("-vibrance", "1.1"), ("-contrast", "nan"),
                        ("-exposure", "1junk"), ("-lut", "missing.cube")):
        render(flag, value, invalid=True)
    for data in ("LUT_3D_SIZE 2\n0 0 0\n", "LUT_3D_SIZE 66\n",
                 "LUT_3D_SIZE 2\n" + "0 0 0\n" * 9,
                 "LUT_3D_SIZE 2\n" + "nan 0 0\n" * 8):
        cube.write_text(data, encoding="ascii")
        render("-lut", cube.name, invalid=True)
    print("PASS invalid settings and malformed cubes", flush=True)


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("--tools-dir", required=True, type=Path)
    parser.add_argument("--rad", type=Path)
    parser.add_argument("--reference-rad", type=Path)
    args = parser.parse_args()
    tools = args.tools_dir.resolve()
    with tempfile.TemporaryDirectory() as tmp:
        check(Path(tmp), tools, args.rad.resolve() if args.rad else find_tool(tools, "sdHLRAD"),
              args.reference_rad.resolve() if args.reference_rad else None)
