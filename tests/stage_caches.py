#!/usr/bin/env python3
"""Exercise GUI-style BSP/VIS caching with the actual compiler executables."""
import argparse
import os
from pathlib import Path
import shutil
import subprocess
import tempfile

from geometry_pipeline import make_grid
from smoke_package import find_tool


def check(root, tools):
    src = root / "source"
    make_grid(src, 10)
    marks = ("BSP cache: reused", "VIS cache: reused")

    def run(work, incremental, vis_mode="-full", bsp_extra=()):
        work.mkdir(exist_ok=True)
        for name in ("room.map", "room.wad"):
            shutil.copyfile(src / name, work / name)
        env = dict(os.environ, SDHLT_INCREMENTAL_GEOMETRY="1" if incremental else "0")
        args = (("sdHLCSG", "-wadinclude", "room.wad"),
                ("sdHLBSP", "-lmoptimize", *bsp_extra), ("sdHLVIS", vis_mode))
        out = []
        for tool, *flags in args:
            command = [str(find_tool(tools, tool)), "-threads", "2", *flags, "room"]
            stage = subprocess.run(command, cwd=work, env=env, stdout=subprocess.PIPE,
                                   stderr=subprocess.STDOUT, text=True, errors="replace",
                                   timeout=120)
            assert stage.returncode == 0, stage.stdout
            out.append(stage.stdout)
        return ((work / "room.bsp").read_bytes(), (work / "room.prt").read_bytes(),
                (work / "room.ext").read_bytes()), tuple(mark in log for mark, log in zip(marks, out[1:]))

    work = root / "cache"
    control = root / "control"
    reference, _ = run(control, False)
    for hit_state in ((False, False), (True, True)):
        result, hits = run(work, True)
        assert result == reference and hits == hit_state, hits

    for path, state in ((work / "room.bspstagecache", (False, True)),
                        (work / "room.bsp.viscache", (True, False))):
        raw = bytearray(path.read_bytes())
        raw[-1] ^= 16
        path.write_bytes(raw)
        result, hits = run(work, True)
        assert hits == state and result == reference, hits

    result, hits = run(work, True, vis_mode="-fast")
    fast, _ = run(control, False, vis_mode="-fast")
    assert hits == (True, False) and result == fast and fast[0] != reference[0], hits
    result, hits = run(work, True, vis_mode="-fast")
    assert hits == (True, True) and result == fast, hits

    # A new optional rules file has to invalidate BSP even if its rule names a
    # class that never occurs. VIS can still hit when BSP bytes are unchanged.
    (work / "room.void").write_text("test_nonexistent_entity\n", encoding="ascii")
    result, hits = run(work, True, vis_mode="-fast")
    assert hits == (False, True) and result == fast, hits

    # Recompile a changed map and reject both previously valid intermediates.
    srcmap = src / "room.map"
    with srcmap.open("a", encoding="ascii") as f:
        f.write('{\n"classname" "light"\n"origin" "64 64 128"\n"_light" "255 200 120 128"\n}\n')
    edit_control, _ = run(control, False, vis_mode="-fast")
    edit, hits = run(work, True, vis_mode="-fast")
    assert hits == (False, False) and edit == edit_control and edit[0] != fast[0], hits
    result, hits = run(work, False, vis_mode="-fast")
    assert hits == (False, False) and result == edit_control, hits
    print("PASS BSP and VIS cold/warm, corrupted stores, preset switch, .void, map edit and opt-out")


if __name__ == "__main__":
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--tools-dir", type=Path, required=True)
    args = p.parse_args()
    with tempfile.TemporaryDirectory(prefix="resdhlt-stage-cache-") as temp:
        check(Path(temp), args.tools_dir.resolve())
