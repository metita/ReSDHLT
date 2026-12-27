#!/usr/bin/env python3
"""Interleave two builds on fresh CSG/BSP/VIS/RAD inputs for every GUI preset.

The Vulkan reference must support -gpuduty. Use the pacing-only revision in
the benchmark report to repeat the comparison on the original shaders.
"""
import argparse
import ctypes
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import statistics
import struct
import subprocess
import tempfile
import time

from geometry_pipeline import make_grid
from nvidia_guard import monitor_nvidia
from pcf_gpu import box, make_scene
from rad_cpu_shadows import add_lights
from rad_presets import PRESETS
from smoke_package import find_tool
from studio_fixture import add_posts


def make_atrium(folder, size, lamps=False):
    """A luminous ceiling, columns, short partitions and two raised ledges."""
    folder.mkdir(parents=True)
    make_scene(folder)
    wad = folder / "room.wad"
    wad.write_bytes(wad.read_bytes().replace(b"SKY\0", b"LIT\0"))
    limit = 256 * size
    lines = ['{', '"classname" "worldspawn"', '"mapversion" "220"', '"wad" "room.wad"']
    lines.extend(box([-32, -32, -32], [limit + 32, limit + 32, 0]))
    lines.extend(box([-32, -32, 256], [limit + 32, limit + 32, 288], "LIT"))
    for lo, hi in ((-32, 0), (limit, limit + 32)):
        lines.extend(box([lo, 0, 0], [hi, limit, 256]))
        lines.extend(box([-32, lo, 0], [limit + 32, hi, 256]))
    for a in range(size):
        for b in range(size):
            x, y = 128 + a * 256, 128 + b * 256
            lines.extend(box([x - 18, y - 18, 0], [x + 18, y + 18, 256]))
            if (a + b) % 2:
                lines.extend(box([x + 18, y - 8, 0], [x + 114, y + 8, 96]))
            else:
                lines.extend(box([x - 8, y + 18, 0], [x + 8, y + 114, 112]))
    lines.extend(box([0, 48, 132], [88, limit - 48, 148]))
    lines.extend(box([limit - 72, 48, 164], [limit, limit - 48, 180]))
    lines.extend(['}', '{', '"classname" "info_player_start"', '"origin" "48 48 48"', '}'])
    if lamps:
        # One lamp per bay isolates model shadows and AO from the cost of
        # hundreds of emissive ceiling patches, using the same geometry.
        for a in range(size):
            for b in range(size):
                lines.extend(['{', '"classname" "light"', f'"origin" "{80+256*a} {90+256*b} 208"',
                              '"_light" "186 201 232 360"', '}'])
    else:
        lines.extend(['{', '"classname" "info_texlights"', '"LIT" "186 201 232 90"', '}'])
    lines.extend(['{', '"classname" "light"', '"origin" "78 44 100"', '"_light" "214 104 48 225"', '}'])
    (folder / "room.map").write_text("\n".join(lines) + "\n", encoding="ascii")


def digest(data):
    return hashlib.sha256(data).hexdigest()


def make_gallery(folder, size):
    """Closely spaced opaque brush props and lights inside a sealed room."""
    folder.mkdir(parents=True)
    make_scene(folder)
    span = 72 * size
    lines = ['{', '"classname" "worldspawn"', '"mapversion" "220"', '"wad" "room.wad"']
    lines.extend(box([-32, -32, -32], [span + 32, span + 32, 0]))
    lines.extend(box([-32, -32, 192], [span + 32, span + 32, 224]))
    for lo, hi in ((-32, 0), (span, span + 32)):
        lines.extend(box([lo, 0, 0], [hi, span, 192]))
        lines.extend(box([0, lo, 0], [span, hi, 192]))
    lines.extend(['}', '{', '"classname" "info_player_start"', '"origin" "20 20 96"', '}'])
    for i in range(size):
        for j in range(size):
            x, y = 36 + i * 72, 36 + j * 72
            h = 48 + 20 * ((i + 2 * j) % 4)
            lines.extend(['{', '"classname" "func_wall"', '"zhlt_lightflags" "2"'])
            lines.extend(box([x - 10, y - 14, 0], [x + 10, y + 14, h]))
            lines.append('}')
            if i % 2 == 0 and j % 2 == 0:
                lines.extend(['{', '"classname" "light"', f'"origin" "{x} {y} 156"',
                              '"_light" "234 192 144 220"', '}'])
    (folder / "room.map").write_text("\n".join(lines) + "\n", encoding="ascii")


def inspect_bsp(path):
    data = path.read_bytes()
    if struct.unpack_from("<I", data)[0] != 30:
        raise ValueError("expected GoldSrc BSP version 30")
    # Lump offsets and padding can move when the compiler version changes.
    # Keep *every* other entity field and every non-lighting lump in the test.
    hashes = {}
    for i in range(15):
        offset, length = struct.unpack_from("<II", data, 4 + i * 8)
        if offset + length > len(data):
            raise ValueError(f"truncated lump {i}")
        lump = data[offset:offset + length]
        if i == 0:
            lump = re.sub(rb'"compiler" "ReSDHLT [^"]*"', b'"compiler" "ReSDHLT"', lump, count=1)
        if i == 8:
            lighting = lump
        else:
            hashes[i] = digest(lump)
    if not lighting or not any(lighting):
        raise ValueError("lighting lump missing or entirely black")
    return digest(data), hashes, lighting


def execute(tool, flags, directory, stem, timeout, serial=False, monitor=None):
    env = {k: v for k, v in os.environ.items() if not k.upper().startswith("SDHLT_")}
    env["SDHLT_INCREMENTAL_GEOMETRY"] = "1"
    if serial:
        env.update(SDHLT_GPU_PARALLEL_AO="0", SDHLT_GPU_PARALLEL_LIGHTS="0")
    before = os.times()
    start = time.perf_counter()
    with subprocess.Popen([str(tool), *flags, stem], cwd=directory, env=env,
                          stdout=subprocess.PIPE, stderr=subprocess.STDOUT) as child:
        if monitor:
            monitor.attach(child)
        try:
            data, _ = monitor.communicate(child, timeout) if monitor else child.communicate(timeout=timeout)
        except subprocess.TimeoutExpired:
            child.kill()
            child.communicate()
            raise
        wall = time.perf_counter() - start
        if monitor:
            monitor.check()
        if os.name == "nt":
            ticks = [ctypes.c_uint64() for _ in range(4)]
            if not ctypes.windll.kernel32.GetProcessTimes(ctypes.c_void_p(int(child._handle)),
                                                        *map(ctypes.byref, ticks)):
                raise ctypes.WinError()
            cpu = (ticks[2].value + ticks[3].value) / 1e7
        else:
            after = os.times()
            cpu = after.children_user + after.children_system - before.children_user - before.children_system
    log = data.decode(errors="replace")
    if child.returncode:
        raise RuntimeError(f"{tool.name} exited with {child.returncode}\n{log[-2500:]}")
    return round(wall, 6), round(cpu, 6), log


def details(text):
    info = {}
    patterns = {
        "ao": (r"AO samples: GPU BSP (\d+), GPU models (\d+), CPU (\d+)", int),
        "vulkan": (r"submit-to-fence ([\d.]+)s, pacing sleep ([\d.]+)s", float),
        "vulkan_timing": (r"Vulkan charged ([\d.]+)s, device AO ([\d.]+)s across (\d+) timed submissions", float),
        "rad_phases": (r"RAD DirectWall=([\d.]+)s TransferWall=([\d.]+)s BounceWall=([\d.]+)s", float),
        "lights": (r"(\d+) direct lights and (\d+) fast direct lights", int),
        "models": (r"(\d+) opaque studio models", int),
        "direct_dispatch": (r"(\d+) samples, (\d+) dispatches,", int),
    }
    for key, (pattern, convert) in patterns.items():
        result = re.search(pattern, text)
        if result:
            info[key] = [convert(x) for x in result.groups()]
    queue = re.search(r"(\d+) submissions, longest ([\d.]+)ms", text)
    probe = re.search(r"Vulkan initialization attempted: (yes|no)", text)
    if probe:
        info["vulkan_probed"] = probe[1] == "yes"
    if queue:
        info.update(submissions=int(queue[1]), longest_ms=float(queue[2]))
    info["gpu_transfers"] = "MakeScales (GPU:" in text
    info["gpu_visibility"] = "[PROF] Vulkan patch visibility" in text
    info["direct"] = ("hybrid" if "tiled CPU direct lighting + Vulkan AO" in text else
                      "parallel" if "Vulkan parallel lights:" in text else
                      "Vulkan" if "direct_dispatch" in info else "CPU")
    if "Vulkan AO:" in text:
        info["ao_kernel"] = "group" if "one group per sample" in text else "lane"
    info["fallback"] = bool(re.search(r"Warning: .*?(using the CPU path|falling back|GPU AO|using CPU AO)", text, re.I))
    return info


def compile_map(args, tools, source, directory, preset, device, serial):
    name = source.stem
    shutil.copyfile(source, directory / source.name)
    for wad in source.parent.glob("*.wad"):
        shutil.copyfile(wad, directory / wad.name)
    draft = preset == "draft"
    common = ["-threads", str(args.threads), "-low"] + ([] if draft else ["-chart"])
    rad = [*PRESETS[preset], "-softsky", "1", "-vismatrix", "auto", "-pre25",
           "-incremental", "-facecache", "-profile"]
    if args.moddir:
        rad += ["-moddir", str(args.moddir.resolve())]
    elif (source.parent / "models").is_dir():
        rad += ["-moddir", str(source.parent)]
    if device != "cpu":
        rad += ["-gpuauto" if device == "auto" else "-gpu", "-gpuduty", str(args.duty)]
    stages = {
        "CSG": ["-nowadtextures"],
        "BSP": ([] if draft else ["-lmoptimize"]) + (["-gridsubdivide"] if preset in ("release", "cinematic") else []),
        "VIS": ["-fast" if draft else "-full"],
        "RAD": rad,
    }
    wall, cpu, telemetry = {}, {}, {}
    for stage, flags in stages.items():
        tool = find_tool(tools, "sdHL" + stage)
        with monitor_nvidia(args.nvidia_limit if stage == "RAD" else None) as monitor:
            if monitor:
                telemetry = dict(idle_wait_seconds=monitor.wait_idle(), interval_ms=monitor.interval_ms,
                                 samples_percent=monitor.samples)
            wall[stage], cpu[stage], log = execute(tool, common + flags, directory, name, args.timeout, serial, monitor)
    record = {"device": device, "wall": wall, "cpu": cpu, "seconds": round(sum(wall.values()), 6),
              "cpu_seconds": round(sum(cpu.values()), 6), **details(log)}
    if telemetry:
        record["nvidia"] = telemetry
    if device != "cpu" and "vulkan" not in record:
        raise AssertionError("missing Vulkan duty report")
    if record["fallback"]:
        raise AssertionError("unexpected GPU fallback\n" + log[-2000:])
    if not args.map and args.scene in ("studio", "arcade", "exhibit") and preset in ("release", "cinematic"):
        if record.get("models") != [(16 if args.scene == "exhibit" else 4) * args.size**2]:
            raise AssertionError("studio shadows missing from benchmark\n" + log[:3000])
    bsp, lumps, light = inspect_bsp(directory / (name + ".bsp"))
    record.update(bsp=bsp, other_lumps=digest("".join(lumps.values()).encode("ascii")),
                  lighting=digest(light), lighting_bytes=len(light))
    return record, lumps, light


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument("--tools-dir", required=True, type=Path)
    p.add_argument("--reference-dir", required=True, type=Path)
    p.add_argument("--scene", choices=["atrium", "gallery", "grid", "sun", "studio", "arcade", "exhibit"], default="atrium")
    p.add_argument("--size", type=int, default=3)
    p.add_argument("--map", type=Path, help="optional prepared .map with its WADs beside it")
    p.add_argument("--moddir", type=Path, help="optional folder containing models/")
    p.add_argument("--device", choices=["auto", "gpu", "cpu"], default="auto")
    p.add_argument("--reference-device", choices=["auto", "gpu", "cpu"],
                   help="override the device for arm A, e.g. CPU vs auto on one build")
    p.add_argument("--serial-reference", action="store_true",
                   help="disable cooperative AO and light shaders on arm A, using the same routing policy")
    p.add_argument("--threads", type=int, default=min(5, max(1, (os.cpu_count() or 1) // 2)))
    p.add_argument("--duty", type=int, default=20)
    p.add_argument("--nvidia-limit", type=int, choices=range(1, 101), metavar="PERCENT",
                   help="monitor a single NVIDIA card and stop RAD at this device-wide reading")
    p.add_argument("--repeats", type=int, default=2, help="paired runs, alternating AB and BA")
    p.add_argument("--cooldown", type=int, default=0, help="untimed seconds between full builds")
    p.add_argument("--presets", choices=list(PRESETS), nargs="+", default=list(PRESETS))
    p.add_argument("--timeout", type=int, default=1800, help="seconds per tool")
    p.add_argument("--max-delta", type=int, default=0, help="allowed absolute channel difference")
    p.add_argument("--json", type=Path)
    args = p.parse_args()
    if min(args.threads, args.repeats, args.size, args.timeout) < 1 or not 1 <= args.duty < 100:
        p.error("positive counts and a paced duty of 1..99 required")
    if not 0 <= args.max_delta <= 255:
        p.error("--max-delta must be in 0..255")
    if args.cooldown < 0:
        p.error("--cooldown cannot be negative")
    builds = {"A": args.reference_dir.resolve(), "B": args.tools_dir.resolve()}
    devices = {"A": args.reference_device or args.device, "B": args.device}
    if args.serial_reference and "cpu" in devices.values():
        p.error("--serial-reference requires two Vulkan builds")
    report = dict(scene=args.map.stem if args.map else args.scene, size=args.size, device=args.device,
                  serial_reference=args.serial_reference, repeats=args.repeats, max_delta=args.max_delta,
                  devices=devices, threads=args.threads, duty=args.duty if set(devices.values()) != {"cpu"} else None,
                  cooldown=args.cooldown, nvidia_limit=args.nvidia_limit, binaries={}, runs=[], medians={})
    for arm, directory in builds.items():
        rad = find_tool(directory, "sdHLRAD").read_bytes()
        report["binaries"][arm] = {"RAD": digest(rad), **{
            stage: digest(find_tool(directory, "sdHL" + stage).read_bytes()) for stage in ("CSG", "BSP", "VIS")}}
        if devices[arm] != "cpu" and b"-gpuduty" not in rad:
            p.error(f"RAD build {arm} must support -gpuduty for a paced Vulkan comparison")
    with tempfile.TemporaryDirectory(prefix="resdhlt-bench-") as temp:
        folder = Path(temp) / "source"
        if args.map:
            source = args.map.resolve()
        else:
            source = folder / "room.map"
            if args.scene == "grid":
                make_grid(folder, args.size)
                add_lights(folder, args.size)
            elif args.scene == "sun":
                folder.mkdir()
                make_scene(folder)
            elif args.scene == "gallery":
                make_gallery(folder, args.size)
            else:
                make_atrium(folder, args.size, lamps=args.scene in ("arcade", "exhibit"))
                if args.scene in ("studio", "arcade", "exhibit"):
                    add_posts(folder, args.size, spacing=64 if args.scene == "exhibit" else 128)
        report["input"] = digest(source.read_bytes())
        if not args.map:
            report["resources"] = {p.relative_to(folder).as_posix(): digest(p.read_bytes())
                                   for p in sorted(folder.rglob("*")) if p.is_file() and p != source}
        for preset in args.presets:
            times = {"A": [], "B": []}
            hashes = {}
            first = None
            for repeat in range(args.repeats):
                for arm in ("AB" if repeat % 2 == 0 else "BA"):
                    if args.cooldown and report["runs"]:
                        time.sleep(args.cooldown)
                    # A new directory prevents reuse of both geometry and RAD caches.
                    with tempfile.TemporaryDirectory(dir=temp) as directory:
                        row, lumps, light = compile_map(args, builds[arm], source, Path(directory), preset, devices[arm],
                                                        args.serial_reference and arm == "A")
                    if first is None:
                        first = (lumps, light)
                    if first[0] != lumps or len(first[1]) != len(light):
                        raise AssertionError(f"{preset} geometry, entities or lightmap layout changed")
                    changes = [abs(x-y) for x, y in zip(first[1], light) if x != y]
                    row.update(preset=preset, arm=arm, pair=repeat + 1, changed=len(changes), max_delta=max(changes, default=0))
                    report["runs"].append(row)
                    times[arm].append(row["seconds"])
                    print(preset, arm, row["seconds"], row["direct"], row["lighting"][:12],
                          "changed", row["changed"], "max", row["max_delta"], flush=True)
                    if row["max_delta"] > args.max_delta:
                        raise AssertionError("lighting delta exceeded tolerance")
                    if hashes.setdefault(arm, row["lighting"]) != row["lighting"]:
                        raise AssertionError(f"{preset} arm {arm} lighting changed between runs")
            a, b = (statistics.median(times[arm]) for arm in "AB")
            result = {"A": a, "B": b, "speedup": a / b}
            for arm in "AB":
                rows = [x for x in report["runs"] if x["preset"] == preset and x["arm"] == arm]
                result["cpu_" + arm] = statistics.median(x["cpu_seconds"] for x in rows)
            report["medians"][preset] = result
            print(f"{preset} A={a:.3f}s B={b:.3f}s speedup={a / b:.3f}x", flush=True)
            if args.json:
                args.json.write_text(json.dumps(report, indent=2) + "\n", encoding="utf-8")


if __name__ == "__main__":
    main()
