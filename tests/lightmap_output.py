#!/usr/bin/env python3
"""Verify RAD output compaction with animated styles and stripped faces.

Pass --reference-rad to compare complete BSPs against an earlier build.
"""
import argparse
from pathlib import Path
import struct
import subprocess
import tempfile

from pcf_gpu import box, make_scene
from smoke_package import find_tool


def lump(bsp, index):
    offset, size = struct.unpack_from("<II", bsp, 4 + 8 * index)
    assert offset + size <= len(bsp)
    return bsp[offset:offset + size]


def check(directory, tools, rad, reference, threads):
    def run(tool, *flags):
        result = subprocess.run([str(tool), "-threads", str(threads), *flags, "room"],
                                cwd=directory, text=True, errors="replace",
                                stdout=subprocess.PIPE, stderr=subprocess.STDOUT, timeout=120)
        if result.returncode:
            raise RuntimeError(result.stdout)

    bsp_path = directory / "room.bsp"
    for strip in (False, True):
        make_scene(directory)
        with (directory / "room.map").open("a", encoding="ascii") as scene:
            for i in range(5):
                scene.write(f'\n{{\n"classname" "light"\n"targetname" "style_{i}"\n'
                            f'"origin" "{-100+i*40} 60 52"\n'
                            f'"_light" "{2+50*i} 70 120 {240-i*40}"\n}}\n')
            scene.write('\n{\n"classname" "func_wall"\n'
                        f'"zhlt_striprad" "{int(strip)}"\n'
                        + "\n".join(box([-146, -130, 40], [-88, -83, 80])) + "\n}\n")
        run(find_tool(tools, "sdHLCSG"), "-wadinclude", "room.wad")
        run(find_tool(tools, "sdHLBSP"))
        if not strip:
            # A BSP written directly by BSP has no VIS. Adaptive sampling can
            # skip index zero; direct lights should still see all leaves.
            no_vis = bsp_path.read_bytes()
            assert not lump(no_vis, 4)
            first = None
            for _ in range(2):
                bsp_path.write_bytes(no_vis)
                run(rad, "-extra", "-extraadapt", "3", "-bounce", "0", "-pcf", "2")
                result = bsp_path.read_bytes()
                assert any(lump(result, 8))
                if first is not None:
                    assert result == first
                first = result
            bsp_path.write_bytes(no_vis)
            print("PASS adaptive lighting without VIS", flush=True)
        run(find_tool(tools, "sdHLVIS"), "-full")
        initial = bsp_path.read_bytes()
        for flags in (("-fast", "-bounce", "0"), ("-extra", "-bounce", "2", "-pcf", "4")):
            def render(executable):
                bsp_path.write_bytes(initial)
                run(executable, *flags)
                return bsp_path.read_bytes()

            result = render(rad)
            lightmap = lump(result, 8)
            assert lightmap and any(lightmap)
            faces = tuple(struct.iter_unpack("<Hhihh4Bi", lump(result, 7)))
            offsets = [face[-1] for face in faces if face[-1] != -1]
            assert offsets == sorted(offsets)
            assert offsets and 0 <= offsets[0] < len(lightmap) and offsets[-1] <= len(lightmap)
            assert any(32 <= style < 255 for face in faces for style in face[5:9])
            models = lump(result, 14)
            assert len(models) == 128
            first, count = struct.unpack_from("<ii", models, 64 + 56)
            assert count and first + count <= len(faces)
            brush_styles = [style for face in faces[first:first+count] for style in face[5:9]]
            assert all(style == 255 for style in brush_styles) == strip
            assert result == render(reference or rad)
            print(f"PASS strip={strip} flags={flags}: {len(lightmap)} lighting bytes",
                  flush=True)


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("--tools-dir", required=True, type=Path)
    parser.add_argument("--rad", type=Path)
    parser.add_argument("--reference-rad", type=Path)
    parser.add_argument("--threads", type=int, default=2)
    args = parser.parse_args()
    tools = args.tools_dir.resolve()
    with tempfile.TemporaryDirectory() as tmp:
        check(Path(tmp), tools, args.rad.resolve() if args.rad else find_tool(tools, "sdHLRAD"),
              args.reference_rad.resolve() if args.reference_rad else None, args.threads)
