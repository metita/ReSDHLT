#!/usr/bin/env python3
"""Check real Vulkan AO, face-cache isolation and cooperative light gathering."""
import argparse
import os
from pathlib import Path
import re
import subprocess
import tempfile

from cpu_face_cache import rewrite_entities
from pcf_gpu import make_scene
from preset_benchmark import details, inspect_bsp, make_atrium, make_gallery
from smoke_package import find_tool
from studio_fixture import add_posts


def check(root, tools, duty):
    env = {k: v for k, v in os.environ.items() if not k.upper().startswith("SDHLT_")}

    def invoke(stage, flags, **settings):
        tool = find_tool(tools, "sdHL" + stage)
        cmd = [str(tool), "-threads", "2", "-low", *flags, "room"]
        proc = subprocess.run(cmd, cwd=root, env={**env, **settings}, stdout=subprocess.PIPE,
                              stderr=subprocess.STDOUT, text=True, errors="replace", timeout=180)
        if proc.returncode:
            raise RuntimeError(proc.stdout[-3000:])
        violation = re.search(r"^.*(?:Validation Error|VUID-).*$", proc.stdout, re.M)
        if violation:
            raise AssertionError(violation[0])
        return proc.stdout

    make_scene(root)
    path = root / "room.map"
    # One style, no sun. Cross a 64-lane workgroup boundary and keep the
    # last group partial. Include a separate light for the cache edit.
    text = path.read_text(encoding="ascii").split('{\n"classname" "light_environment"')[0]
    for i in range(70):
        x, y = -132 + 29 * (i % 10), -126 + 42 * (i // 10)
        text += ('{\n"classname" "light"\n' + f'"origin" "{x} {y} 154"\n'
                 '"_light" "153 189 197 15"\n}\n')
    path.write_text(text, encoding="ascii")
    invoke("CSG", ["-wadinclude", "room.wad"])
    invoke("BSP", ["-lmoptimize", "-gridsubdivide"])
    invoke("VIS", ["-full"])
    bsp = root / "room.bsp"
    original = bsp.read_bytes()
    bright = rewrite_entities(original, b'"255 80 140 300"', b'"147 234 156 450"')

    def render(flags, source=original, **settings):
        bsp.write_bytes(source)
        log = invoke("RAD", ["-bounce", "0", "-profile", "-pre25", *flags], **settings)
        info = details(log)
        if info["fallback"]:
            raise AssertionError(log[-3000:])
        _, layout, light = inspect_bsp(bsp)
        return (layout, light), log, info

    # This small map stays on the CPU through direct lighting, patch
    # visibility and Draft's single bounce. No incidental Vulkan work.
    for matrix in ("auto", "sparse"):
        common = ["-profile", "-bounce", "1", "-vismatrix", matrix]
        bsp.write_bytes(original)
        log = invoke("RAD", [*common, "-incremental", "-facecache", "-gpuauto", "-gpuduty", str(duty)])
        small = details(log)
        assert small["direct"] == "CPU" and small["submissions"] == 0, small
        assert not small["vulkan_probed"], small
        automatic = inspect_bsp(bsp)
        bsp.write_bytes(original)
        invoke("RAD", common)
        assert automatic == inspect_bsp(bsp)
    print("PASS small cached automatic jobs, no Vulkan initialization", flush=True)

    # In Draft all of these emitters light patches. Forcing the direct
    # gather should not build an empty per-luxel grid or open an adapter.
    fast = ["-fast", "-bounce", "1"]
    cpu, _, _ = render(fast)
    forced, log, stats = render([*fast, "-gpu-gather", "-gpuduty", str(duty)])
    assert cpu == forced and "no direct grid to dispatch" in log, log[-2000:]
    assert not stats["vulkan_probed"] and stats["submissions"] == 0, stats
    print("PASS patch lighting without empty Vulkan work", flush=True)

    for pcf, width in [(1, 16), (2, 32), (4, 64), (8, 32)]:
        flags = ["-gpu-gather", "-gpuduty", str(duty), "-pcf", str(pcf)]
        serial, _, old = render(flags, SDHLT_GPU_PARALLEL_LIGHTS="0")
        shared, _, new = render(flags, SDHLT_GPU_PARALLEL_LIGHTS="1", SDHLT_GPU_GATHER_WG=str(width))
        assert old["direct"] == "Vulkan" and new["direct"] == "parallel", (old, new)
        assert shared == serial, (pcf, width, old, new)
        print(f"PASS ordered Vulkan lights, PCF {pcf}, width {width}", flush=True)

    for level in (3, 5):
        common = ["-extra", "-pcf", "2" if level == 3 else "4", "-aoall", "-aolevel", str(level)]
        flags = [*common, "-gpuauto", "-nogpu-transfers", "-gpuduty", str(duty)]
        serial, _, first = render(flags, SDHLT_GPU_HYBRID="1", SDHLT_GPU_PARALLEL_AO="0")
        parallel, _, second = render(flags, SDHLT_GPU_HYBRID="1", SDHLT_GPU_PARALLEL_AO="1")
        for result in (first, second):
            assert result["direct"] == "hybrid" and result["ao"][0] and not result["ao"][2], result
            assert result["vulkan"][0] > 0 and result["submissions"] > 0, result
        assert serial == parallel, (first, second)
        cpu, _, _ = render(common)
        disabled, _, info = render([*flags, "-nogpu-gather"], SDHLT_GPU_HYBRID="1")
        assert cpu == disabled and info["direct"] == "CPU", info
        assert cpu[0] == parallel[0] and len(cpu[1]) == len(parallel[1])
        delta = max(abs(x - y) for x, y in zip(cpu[1], parallel[1]))
        assert delta <= 1, delta
        print(f"PASS hybrid AO level {level}, {second['ao'][0]} device samples, max CPU delta {delta}", flush=True)

    def cached(source, target):
        return render([*common, "-gpuauto", "-nogpu-transfers", "-gpuduty", str(target),
                       "-incremental", "-facecache"], source, SDHLT_GPU_HYBRID="1")

    cold, _, first = cached(original, duty)
    warm, log, second = cached(original, max(1, duty - 1))
    reused = re.search(r"CPU face cache: (\d+)/(\d+) faces reused", log)
    assert cold == warm == serial and reused and int(reused[1]) == int(reused[2]) > 0, log[-2500:]
    assert first["ao"][0] and second["ao"] == [0, 0, 0], (first, second)
    assert second["submissions"] == 0, second
    edited, _, _ = cached(bright, duty)
    clean, _, _ = render(flags, bright, SDHLT_GPU_HYBRID="1")
    assert edited == clean and edited != cold, "editing one light changed the cached calculation"
    print(f"PASS hybrid warm hit {reused[1]}/{reused[2]}, duty change and edited lighting", flush=True)

    # Exercise both branches in one map. The brush hull and its triangulated
    # representation disagree along edges, so the seam samples stay on CPU.
    root = root / "brushes"
    make_gallery(root, 6)
    invoke("CSG", ["-wadinclude", "room.wad"])
    invoke("BSP", ["-lmoptimize", "-gridsubdivide"])
    invoke("VIS", ["-full"])
    bsp = root / "room.bsp"
    original = bsp.read_bytes()
    for level in (3, 5):
        flags = ["-extra", "-aoall", "-aolevel", str(level), "-pcf", "2" if level == 3 else "4"]
        cpu, _, _ = render(flags, original)
        shared, _, info = render([*flags, "-gpuauto", "-gpuduty", str(duty)], original,
                                 SDHLT_GPU_HYBRID="1")
        assert info["ao"][0] and info["ao"][2] and shared == cpu, (level, info)
        print(f"PASS AO {level}, 36 opaque brushes, exact hybrid output", flush=True)

    # Model 33 crosses a word boundary in the candidate mask. All assets
    # are generated here, including the 108-triangle shadow mesh.
    root = root.parent / "studio"
    make_atrium(root, 3)
    add_posts(root, 3)
    invoke("CSG", ["-wadinclude", "room.wad"])
    invoke("BSP", ["-lmoptimize", "-gridsubdivide"])
    invoke("VIS", ["-full"])
    bsp = root / "room.bsp"
    original = bsp.read_bytes()
    flags = ["-moddir", str(root), "-studioshadowall", "-aoall", "-aolevel", "5", "-pcf", "4"]
    cpu, _, cpu_info = render(flags, original)
    assert cpu_info.get("models") == [36], cpu_info
    clear, _, _ = render([*flags, "-nostudioshadow"], original)
    assert clear != cpu, "scene is insensitive to model shadows"
    device = [*flags, "-gpuauto", "-gpuduty", str(duty)]
    serial, _, a = render(device, original, SDHLT_GPU_PARALLEL_AO="0")
    parallel, _, b = render(device, original)
    assert a["ao_kernel"] == "lane" and b["ao_kernel"] == "group", (a, b)
    assert a["ao"][1] and b["ao"][1] and serial == parallel, (a, b)
    assert cpu[0] == parallel[0] and len(cpu[1]) == len(parallel[1])
    delta = max(abs(x - y) for x, y in zip(cpu[1], parallel[1]))
    assert delta <= 1, delta
    print(f"PASS 36 studio models, {b['ao'][1]} Vulkan model samples, max CPU delta {delta}", flush=True)

    # More than 128 models exercises the second-level candidate mask.
    # A fixed CPU/device partition lets the same face survive cache hits,
    # scheduling changes and drivers with no timestamp support.
    root = root.parent / "exhibit"
    make_atrium(root, 3, lamps=True)
    add_posts(root, 3, spacing=64)
    invoke("CSG", ["-wadinclude", "room.wad"])
    invoke("BSP", ["-lmoptimize", "-gridsubdivide"])
    invoke("VIS", ["-full"])
    bsp = root / "room.bsp"
    original = bsp.read_bytes()
    flags = ["-moddir", str(root), "-studioshadowall", "-aoall", "-aolevel", "5", "-pcf", "4"]
    cpu, _, _ = render(flags, original)
    device = [*flags, "-gpuauto", "-nogpu-transfers", "-gpuduty", str(duty)]
    shared, _, a = render(device, original, SDHLT_GPU_TIMESTAMPS="0")
    assert a["models"] == [144] and a["ao_kernel"] == "group" and a["ao"][1], a
    assert a["vulkan_timing"][1:] == [0, 0] and a["vulkan_timing"][0] == a["vulkan"][0], a
    device.extend(["-incremental", "-facecache"])
    cold, _, b = render(device, original)
    warm, log, c = render(device, original)
    assert shared == cold == warm and b["ao"][1], (a, b, c)
    assert b["vulkan_timing"][0] <= b["vulkan"][0] and c["submissions"] == 0, (b, c)
    reused = re.search(r"CPU face cache: (\d+)/(\d+) faces reused", log)
    assert reused and int(reused[1]) == int(reused[2]) > 0, log[-2500:]
    assert cpu[0] == shared[0] and len(cpu[1]) == len(shared[1])
    delta = max(abs(x - y) for x, y in zip(cpu[1], shared[1]))
    assert delta <= 1, delta
    print(f"PASS 144 studio models, timestamps on/off, {reused[1]} cached faces, max CPU delta {delta}", flush=True)


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--tools-dir", required=True, type=Path)
    parser.add_argument("--duty", type=int, default=15, choices=range(1, 100), metavar="PERCENT")
    args = parser.parse_args()
    with tempfile.TemporaryDirectory(prefix="resdhlt-hybrid-") as work:
        check(Path(work), args.tools_dir.resolve(), args.duty)
