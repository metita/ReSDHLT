#!/usr/bin/env python3
"""Check Vulkan face cache reuse and recovery against fresh RAD solves."""
import argparse
import os
from pathlib import Path
import re
import struct
import subprocess
import tempfile

from pcf_gpu import make_scene
from smoke_package import find_tool


def lighting(bsp):
    # GoldSrc lump 8. An entity edit also changes the BSP outside the lightmaps.
    start, size = struct.unpack_from("<II", bsp, 4 + 8 * 8)
    assert size and start + size <= len(bsp)
    return bsp[start:start + size]


def check(directory, tools):
    def run(tool, *flags):
        result = subprocess.run([str(find_tool(tools, tool)), "-threads", "3", *flags, "room"],
                                cwd=directory, text=True, errors="replace", stdout=subprocess.PIPE,
                                stderr=subprocess.STDOUT, timeout=120)
        if result.returncode:
            raise RuntimeError(result.stdout)
        return result.stdout

    make_scene(directory)
    bsp = directory / "room.bsp"
    cache = directory / "room.bsp.facecache"
    run("sdHLCSG", "-wadinclude", "room.wad")
    run("sdHLBSP")
    run("sdHLVIS", "-full")
    original = bsp.read_bytes()

    def compare(label, data, expected, *options):
        flags = ["-gpu", "-extra", "-pcf", "2", "-aoall", "-aolevel", "2", "-bounce", "2"]
        bsp.write_bytes(data)
        log = run("sdHLRAD", *flags, "-incremental", "-facecache", *options)
        match = re.search(r"Face cache: (\d+)/(\d+) faces reused", log)
        reused, total = map(int, match.groups()) if match else (0, 0)
        assert {"all": reused == total > 0, "partial": 0 < reused < total,
                "none": reused == 0}[expected], log
        cached = bsp.read_bytes()
        bsp.write_bytes(data)
        run("sdHLRAD", *flags, *options)
        assert cached == bsp.read_bytes(), f"{label}: cached BSP differs from fresh solve"
        print(f"PASS {label}: {reused}/{total} faces reused" if match else f"PASS {label}: miss")
        return lighting(cached)

    first = compare("cold", original, "none")
    # One point light and one sky. Only the lamp may consume a dependency
    # slot, so every nonempty mask in this model-free room must be bit zero.
    face_bytes = struct.unpack_from("<II", original, 4 + 7 * 8)[1]
    assert face_bytes and face_bytes % 20 == 0
    masks = struct.unpack_from(f"<{face_bytes // 20}Q", cache.read_bytes(), 16 + 8)
    assert set(masks) == {0, 1}, set(masks)
    # A full hit must not repack or replace the validated payload. Pin the
    # timestamp to avoid depending on filesystem clock resolution.
    os.utime(cache, (1_600_000_000, 1_600_000_000))
    stamp = cache.stat().st_mtime_ns
    assert compare("unchanged", original, "all") == first
    assert compare("gamma", original, "all", "-gamma", "0.8") != first
    compare("rebounds", original, "all", "-bounce", "5")
    compare("exposure", original, "all", "-scale", "1.2")
    assert cache.stat().st_mtime_ns == stamp, "full cache hit rewrote the face cache"
    lamp = original.replace(b"255 80 140 300", b"255 80 140 150")
    assert lamp != original
    changed = compare("lamp intensity", lamp, "partial")
    assert changed != first
    damaged = bytearray(cache.read_bytes())
    damaged[len(damaged) // 2] ^= 1
    cache.write_bytes(damaged)
    assert compare("corruption", lamp, "none") == changed
    assert compare("repaired", lamp, "all") == changed
    cache.write_bytes(damaged[:20])
    assert compare("truncation", lamp, "none") == changed
    blurred = compare("blur change", lamp, "none", "-blur", "2.0")
    assert blurred != changed
    assert compare("same blur", lamp, "all", "-blur", "2.0") == blurred

    # The first and 65th lamps share a bit. Keep both endpoints in the
    # same leaf and change one of them. A collision may cost extra work
    # but must never allow stale lighting through.
    source = directory / "room.map"
    room = source.read_text(encoding="ascii")
    extra = ['{', '"classname" "light"', '"origin" "90 30 82"', '"_light" "5 6 7 12"', '}']
    source.write_text(room + "\n".join(extra * 64) + "\n", encoding="ascii")
    run("sdHLCSG", "-wadinclude", "room.wad")
    run("sdHLBSP")
    run("sdHLVIS", "-full")
    many = bsp.read_bytes()
    assert many.count(b"5 6 7 12") == 64
    before = compare("65 lamps", many, "none")
    edited = many.replace(b"255 80 140 300", b"255 80 140 150")
    assert compare("shared bit", edited, "partial") != before

    # No independently editable lights means the cache header contains
    # zero per-lamp hashes. Exercise that layout with sky alone.
    source.write_text(re.sub(r'\{\n"classname" "light"[^}]+\}\n', '', room), encoding="ascii")
    run("sdHLCSG", "-wadinclude", "room.wad")
    run("sdHLBSP")
    run("sdHLVIS", "-full")
    sky = bsp.read_bytes()
    assert b"255 80 140 300" not in sky
    assert compare("sky only", sky, "none") == compare("sky repeat", sky, "all")


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("--tools-dir", type=Path, required=True)
    args = parser.parse_args()
    with tempfile.TemporaryDirectory() as path:
        check(Path(path), args.tools_dir.resolve())
