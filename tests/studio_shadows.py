#!/usr/bin/env python3
"""Compare tiled studio shadows against independent mesh walks on the CPU."""
import argparse
import os
from pathlib import Path
import subprocess
import tempfile

from preset_benchmark import details, inspect_bsp, make_atrium
from smoke_package import find_tool
from studio_fixture import add_posts, bollard


def check(root, tools, reference):
    env = {k: v for k, v in os.environ.items() if not k.upper().startswith("SDHLT_")}
    env["SDHLT_CPU_VERIFY_PACKETS"] = "1"
    source = root / "room.map"
    bsp = root / "room.bsp"
    mesh = root / "models/bollard.mdl"

    def invoke(stage, flags, threads=2, scalar=False, executable=None):
        tool = executable or find_tool(tools, "sdHL" + stage)
        result = subprocess.run([str(tool), "-low", "-threads", str(threads), *flags, "room"],
                                cwd=root, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                                env={**env, "SDHLT_CPU_STUDIO_BEAM": "0" if scalar else "1"},
                                text=True, errors="replace", timeout=180)
        if result.returncode:
            raise RuntimeError(result.stdout[-3000:])
        return result.stdout

    make_atrium(root, 2)
    add_posts(root, 2, spacing=64)
    text = source.read_text(encoding="ascii")
    results = {}
    for mode, masked, pcf in [(1, False, 4), (1, True, 4), (0, False, 1), (2, False, 2)]:
        mesh.write_bytes(bollard(masked))
        source.write_text(text.replace('"classname" "env_static"',
                                      f'"classname" "env_static"\n"zhlt_shadowmode" "{mode}"'), encoding="ascii")
        invoke("CSG", ["-wadinclude", "room.wad"])
        invoke("BSP", ["-lmoptimize", "-gridsubdivide"])
        invoke("VIS", ["-full"])
        original = bsp.read_bytes()

        def render(**options):
            bsp.write_bytes(original)
            log = invoke("RAD", ["-moddir", str(root), "-studioshadowall", "-bounce", "0", "-pre25",
                                 "-pcf", str(pcf), "-aoall", "-aolevel", "3"], **options)
            if details(log).get("models") != [64]:
                raise AssertionError("missing studio meshes\n" + log[-2000:])
            return inspect_bsp(bsp)[1:]

        expected = render(threads=1, scalar=True)
        if render() != expected or (reference and render(executable=reference) != expected):
            raise AssertionError(f"changed model lighting for mode {mode}, masked={masked}")
        results[mode, masked] = expected[1]
        print(f"PASS studio mode {mode}, masked={masked}, PCF {pcf}, {len(expected[1])} identical bytes",
              flush=True)
    if results[1, False] == results[1, True]:
        raise AssertionError("masked texture did not change the shadows")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--tools-dir", required=True, type=Path)
    parser.add_argument("--reference-rad", type=Path)
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix="resdhlt-studio-") as directory:
        check(Path(directory) / "scene", args.tools_dir.resolve(),
              args.reference_rad.resolve() if args.reference_rad else None)
