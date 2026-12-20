#!/usr/bin/env python3
"""CPU RAD cache: exact hits, light edits, geometry inputs and corruption."""
import argparse
import os
import re
import shutil
import struct
import subprocess
import tempfile
import time
from pathlib import Path

from geometry_pipeline import make_grid
from pcf_gpu import make_scene
from smoke_package import find_tool


def rewrite_entities(bsp, old, new):
    start, length = struct.unpack_from("<II", bsp, 4)
    entities = bsp[start:start + length]
    assert old in entities
    entities = entities.replace(old, new, 1)
    result = bytearray(bsp)
    while len(result) % 4:
        result.append(0)
    struct.pack_into("<II", result, 4, len(result), len(entities))
    result.extend(entities)
    return bytes(result)


def check(root, tools):
    source = root / "source"
    make_grid(source, 6)
    with (source / "room.map").open("a", encoding="ascii") as f:
        for x in range(6):
            for y in range(6):
                f.write(f'{{\n"classname" "light"\n"origin" "{256*x+125} {256*y+125} 145"\n'
                        '"_light" "120 130 150 160"\n}\n')

    def run(name, flags, folder):
        start = time.monotonic()
        env = {k: v for k, v in os.environ.items() if not k.upper().startswith("SDHLT_")}
        p = subprocess.run([str(find_tool(tools, name)), "-threads", "2", *flags, "room"],
                           cwd=folder, env=env, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                           text=True, errors="replace", timeout=160)
        if p.returncode:
            raise RuntimeError(p.stdout)
        return p.stdout, time.monotonic() - start

    run("sdHLCSG", ["-wadinclude", "room.wad"], source)
    run("sdHLBSP", ["-lmoptimize", "-gridsubdivide"], source)
    run("sdHLVIS", ["-full"], source)
    original = (source / "room.bsp").read_bytes()
    bright = rewrite_entities(original, b'"120 130 150 160"', b'"245 130 150 480"')
    moved = rewrite_entities(bright, b'"125 125 145"', b'"118 125 132"')
    styled = rewrite_entities(original, b'"classname" "light"\n',
                              b'"classname" "light"\n"style" "32"\n')
    work = root / "cache-enabled"
    control = root / "cache-disabled"
    for path in (work, control):
        path.mkdir()
        shutil.copyfile(source / "room.wad", path / "room.wad")
    cache = work / "room.bsp.cpufacecache"
    common = ["-extra", "-aoall", "-aolevel", "3", "-pcf", "3", "-skylevel", "4",
              "-blurclamp", "1", "-softsky", "1", "-bounce", "3",
              "-vismatrix", "sparse", "-pre25", "-incremental"]

    def render(bsp, folder=work, extra=()):
        path = folder / "room.bsp"
        path.write_bytes(bsp)
        log, elapsed = run("sdHLRAD", [*common, *(["-facecache"] if folder == work else []),
                                       *extra], folder)
        hit = re.search(r"CPU face cache: (\d+)/(\d+) faces reused", log)
        return path.read_bytes(), tuple(map(int, hit.groups())) if hit else (0, 0), elapsed

    cold, first, cold_seconds = render(original)
    assert not first[0] and cache.is_file(), "cold run did not populate CPU cache"
    warm, (hits, total), warm_seconds = render(original)
    assert hits == total and hits > 0 and warm == cold, "full hit changed the output"

    grading = ["-contrast", "1.15", "-temperature", "0.25", "-vibrance", "0.3"]
    graded, (hits, total), _ = render(original, extra=grading)
    reference, _, _ = render(original, control, grading)
    assert hits == total and hits > 0 and graded == reference and graded != cold

    late = ["-gamma", "1.9", "-scale", "1.25", "-bounce", "4"]
    changed_output, (hits, total), _ = render(original, extra=late)
    reference, _, _ = render(original, control, late)
    assert hits == total and hits > 0 and changed_output == reference and changed_output != cold

    partial, (hits, total), partial_seconds = render(bright, extra=late)
    reference, _, reference_seconds = render(bright, control, late)
    assert 0 < hits < total and partial == reference and partial != changed_output, (hits, total)
    print(f"PASS light edit: reused {hits}/{total} faces; same BSP "
          f"(CPU {reference_seconds:.3f} -> {partial_seconds:.3f} s)", flush=True)

    raw = cache.read_bytes()
    cache.write_bytes(raw[:-1] + bytes([raw[-1] ^ 16]))
    rebuilt, bad, _ = render(bright, extra=late)
    assert not bad[0] and rebuilt == reference, "damaged cache changed the output"
    assert cache.read_bytes() == raw, "damaged cache was not replaced by a valid copy"

    moved_output, miss, _ = render(moved, extra=late)
    moved_reference, _, _ = render(moved, control, late)
    assert not miss[0] and moved_output == moved_reference and moved_output != partial

    old_cache = cache.read_bytes()
    styled_output, miss, _ = render(styled)
    styled_reference, _, _ = render(styled, control)
    assert not miss[0] and styled_output == styled_reference and cache.read_bytes() == old_cache
    print(f"PASS full repeat {cold_seconds:.3f} -> {warm_seconds:.3f} s; "
          "late settings, corrupt file, moved light, and alternate style matched clean RAD", flush=True)

    # A texlight edit changes an external file but not a single input BSP
    # byte. Prime with one energy, then demand that the second energy takes
    # a cache miss and matches an uncached solve with the new definition.
    tex = root / "texlight"
    tex.mkdir()
    make_scene(tex)
    run("sdHLCSG", ["-wadinclude", "room.wad"], tex)
    run("sdHLBSP", ["-lmoptimize"], tex)
    run("sdHLVIS", ["-full"], tex)
    tex_input = (tex / "room.bsp").read_bytes()
    (work / "room.wad").write_bytes((tex / "room.wad").read_bytes())
    (control / "room.wad").write_bytes((tex / "room.wad").read_bytes())
    for folder in (work, control):
        (folder / "room.rad").write_text("TESTGRAY 25 70 100 45\n", encoding="ascii")
    tex_a, _, _ = render(tex_input)
    tex_a_clean, _, _ = render(tex_input, control)
    assert tex_a == tex_a_clean
    warmed, (hits, total), _ = render(tex_input)
    assert warmed == tex_a and hits == total and hits > 0
    for folder in (work, control):
        (folder / "room.rad").write_text("TESTGRAY 240 90 30 170\n", encoding="ascii")
    tex_b, miss, _ = render(tex_input)
    tex_b_clean, _, _ = render(tex_input, control)

    def light_lump(bsp):
        offset, size = struct.unpack_from("<II", bsp, 4 + 8 * 8)
        return bsp[offset:offset + size]

    assert light_lump(tex_a_clean) != light_lump(tex_b_clean), "texlight edit did not affect lighting"
    assert not miss[0] and tex_b == tex_b_clean, "external .rad edit restored stale lighting"
    print("PASS external room.rad changed the lighting with byte-identical input BSP", flush=True)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--tools-dir", required=True, type=Path)
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix="rad-cpu-face-cache-") as tmp:
        check(Path(tmp), args.tools_dir.resolve())
