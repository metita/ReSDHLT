#!/usr/bin/env python3
"""Check entire BSP output across RAD quality presets with the CPU renderer.

Use --reference-rad for cross-version parity. Fixtures are generated; no
external assets or GPU are required. Wall samples are informational.
"""
import argparse
import hashlib
import os
from pathlib import Path
import shutil
import struct
import subprocess
import tempfile
import time

from pcf_gpu import make_scene
from smoke_package import find_tool


PRESETS = {
    "draft": ["-fast", "-bounce", "1", "-skylevel", "4"],
    "recommended": ["-extra", "-bounce", "12", "-skylevel", "6", "-blurclamp", "1"],
    "release": ["-extra", "-bounce", "12", "-skylevel", "6", "-blurclamp", "1",
                "-aoall", "-aolevel", "3", "-pcf", "2", "-studioshadowall"],
    "cinematic": ["-extra", "-bounce", "16", "-skylevel", "6", "-blurclamp", "1",
                  "-aoall", "-aolevel", "5", "-pcf", "4", "-studioshadowall"],
}


def check(output, tools, reference, dense):
    candidate = find_tool(tools, "sdHLRAD")
    fixture = output / "source"
    fixture.mkdir()
    make_scene(fixture)
    if dense:
        with (fixture / "room.map").open("a", encoding="ascii") as f:
            for y in range(21):
                for x in range(21):
                    f.write(f'{{\n"classname" "light"\n"origin" "{-140+14*x} {-140+14*y} 145"\n'
                            '"_light" "120 130 150 160"\n}\n')
    env = {k: v for k, v in os.environ.items() if not k.upper().startswith("SDHLT_")}
    if dense:
        env["SDHLT_CPU_VERIFY_PACKETS"] = "1"

    def run(tool, flags, directory):
        start = time.monotonic()
        child = subprocess.run([str(tool), "-threads", "2", *flags, "room"],
                               cwd=directory, env=env, stdout=subprocess.PIPE,
                               stderr=subprocess.STDOUT, text=True, errors="replace",
                               timeout=90)
        if child.returncode:
            raise RuntimeError(child.stdout)
        return time.monotonic() - start

    for preset, args in PRESETS.items():
        d = output / preset
        d.mkdir()
        for name in ("room.map", "room.wad"):
            shutil.copyfile(fixture / name, d / name)
        run(find_tool(tools, "sdHLCSG"), ["-wadinclude", "room.wad"], d)
        bsp_flags = [] if preset == "draft" else ["-lmoptimize"]
        if preset in ("release", "cinematic"):
            bsp_flags.append("-gridsubdivide")
        run(find_tool(tools, "sdHLBSP"), bsp_flags, d)
        run(find_tool(tools, "sdHLVIS"), ["-fast" if preset == "draft" else "-full"], d)
        same = None
        times = {"A": [], "B": []}
        flags = [*args, "-softsky", "1", "-vismatrix", "auto", "-pre25"]
        for i, arm in enumerate("ABBA" if reference else "BB"):
            dest = d / f"{i}-{arm}"
            dest.mkdir()
            for name in ("room.bsp", "room.wad"):
                shutil.copyfile(d / name, dest / name)
            times[arm].append(run(reference if arm == "A" else candidate,
                                  flags, dest))
            bsp = (dest / "room.bsp").read_bytes()
            start, size = struct.unpack_from("<II", bsp, 4 + 8 * 8)
            assert size and start + size <= len(bsp) and any(bsp[start:start+size]), preset
            if same is not None:
                assert bsp == same, f"{preset}: BSP output changed for arm {arm}"
            same = bsp
        cached = d / "cached"
        cached.mkdir()
        shutil.copyfile(d / "room.wad", cached / "room.wad")
        for label in ("cold", "warm"):
            shutil.copyfile(d / "room.bsp", cached / "room.bsp")
            run(candidate, [*flags, "-incremental", "-facecache"], cached)
            assert (cached / "room.bsp").read_bytes() == same, f"{preset}: {label} cache changed BSP"
        print(f"PASS {preset}: {size} lighting bytes, BSP {hashlib.sha256(same).hexdigest()[:12]}, "
              f"wall seconds {times}", flush=True)


if __name__ == "__main__":
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--tools-dir", type=Path, required=True)
    p.add_argument("--reference-rad", type=Path)
    p.add_argument("--dense", action="store_true")
    a = p.parse_args()
    with tempfile.TemporaryDirectory(prefix="rad-presets-") as folder:
        check(Path(folder), a.tools_dir.resolve(),
              a.reference_rad.resolve() if a.reference_rad else None, a.dense)
