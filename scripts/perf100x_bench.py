#!/usr/bin/env python3
"""
perf100x_bench.py - Benchmark & accuracy harness for ReSDHLT 100x optimization.

Measures CSG, BSP, VIS, RAD, and total wall time across real maps, checks
geometry/visibility lump integrity, and compares lightmap RGB fidelity
(mean/RMS/p99/max channel diff) against a baseline BSP.
"""

import argparse
import hashlib
import json
import math
import os
import re
import shutil
import struct
import subprocess
import sys
import tempfile
import time

LUMPS = [
    ("entities",     0, None),
    ("planes",       1, 20),
    ("textures",     2, None),
    ("vertexes",     3, 12),
    ("visibility",   4, None),
    ("nodes",        5, 24),
    ("texinfo",      6, 40),
    ("faces",        7, 20),
    ("lighting",     8, None),
    ("clipnodes",    9, 8),
    ("leaves",      10, 28),
    ("marksurfaces",11, 2),
    ("edges",       12, 4),
    ("surfedges",   13, 4),
    ("models",      14, 64),
]

STAGES = ["sdHLCSG", "sdHLBSP", "sdHLVIS", "sdHLRAD"]


def tool_path(tools_dir, name):
    for cand in (name + ".exe", name):
        p = os.path.join(tools_dir, cand)
        if os.path.isfile(p):
            return p
    raise SystemExit(f"Tool not found in {tools_dir}: {name}")


def resolve_wad_line(line, map_dir, tools_dir):
    m = re.match(r'^(\s*"wad"\s+")([^"]*)("\s*)$', line)
    if not m:
        return line
    prefix, wads_str, suffix = m.group(1), m.group(2), m.group(3)
    resolved = []
    for raw in wads_str.split(";"):
        raw = raw.strip()
        if not raw:
            continue
        if os.path.isfile(raw):
            resolved.append(raw)
            continue
        # Handle "/Users/..." or "/BACKUP FORMATEO/..." missing drive letter
        if raw.startswith("/"):
            for drv in ("C:", "D:", "E:"):
                if os.path.isfile(drv + raw):
                    resolved.append(drv + raw)
                    break
            else:
                base = os.path.basename(raw.replace("\\", "/"))
                found = None
                for d in (map_dir, tools_dir):
                    cand = os.path.join(d, base)
                    if os.path.isfile(cand):
                        found = cand
                        break
                resolved.append(found if found else raw)
            continue
        base = os.path.basename(raw.replace("\\", "/"))
        # Search map_dir, tools_dir
        found = None
        for d in (map_dir, tools_dir):
            cand = os.path.join(d, base)
            if os.path.isfile(cand):
                found = cand
                break
        if found:
            resolved.append(found)
        else:
            resolved.append(raw)
    return prefix + ";".join(resolved) + suffix


def prepare_map(src_map, dst_map, tools_dir):
    map_dir = os.path.dirname(os.path.abspath(src_map))
    with open(src_map, "r", encoding="latin-1") as fin, \
         open(dst_map, "w", encoding="latin-1") as fout:
        fixed_wad = False
        for line in fin:
            if not fixed_wad and '"wad"' in line:
                line = resolve_wad_line(line, map_dir, tools_dir)
                fixed_wad = True
            fout.write(line)


def read_bsp_lumps(path):
    with open(path, "rb") as fh:
        data = fh.read()
    version = struct.unpack_from("<i", data, 0)[0]
    out = {"__version": version, "__filesize": len(data)}
    blobs = {}
    for name, idx, entsize in LUMPS:
        off, length = struct.unpack_from("<ii", data, 4 + idx * 8)
        blob = data[off:off + length]
        blobs[name] = blob
        entry = {
            "bytes": length,
            "sha1": hashlib.sha1(blob).hexdigest()[:16],
        }
        if entsize:
            entry["count"] = length // entsize
        out[name] = entry
    return out, blobs


def compare_lighting(blob_a, blob_b):
    if len(blob_a) != len(blob_b):
        return {"same_size": False, "len_a": len(blob_a), "len_b": len(blob_b)}
    n = len(blob_a)
    if n == 0:
        return {"same_size": True, "bytes": 0, "max_diff": 0, "mean_diff": 0.0, "rms_diff": 0.0, "changed_pct": 0.0}
    max_d = 0
    sum_d = 0
    sum_sq = 0
    changed = 0
    for a, b in zip(blob_a, blob_b):
        d = abs(a - b)
        if d:
            changed += 1
            if d > max_d:
                max_d = d
            sum_d += d
            sum_sq += d * d
    return {
        "same_size": True,
        "bytes": n,
        "max_diff": max_d,
        "mean_diff": round(sum_d / n, 4),
        "rms_diff": round(math.sqrt(sum_sq / n), 4),
        "changed_pct": round(100.0 * changed / n, 3),
    }


def run_stage(exe, args):
    t0 = time.perf_counter()
    proc = subprocess.run([exe] + args, capture_output=True, text=True, errors="replace")
    dt = time.perf_counter() - t0
    out = (proc.stdout or "") + (proc.stderr or "")
    errors = [l.strip() for l in out.splitlines() if re.match(r"\s*Error", l) or "Fatal" in l]
    return dt, proc.returncode, errors, out


def compile_once(tools_dir, map_path, stage_args, keep_bsp=None, verbose=False):
    workdir = tempfile.mkdtemp(prefix="perf100x_")
    base = os.path.splitext(os.path.basename(map_path))[0]
    local_map = os.path.join(workdir, base + ".map")
    prepare_map(map_path, local_map, tools_dir)

    res = {"map": base, "stages": {}, "ok": True, "errors": []}
    for stage in STAGES:
        exe = tool_path(tools_dir, stage)
        extra = list(stage_args.get(stage, []))
        target = local_map if stage == "sdHLCSG" else os.path.join(workdir, base)
        dt, rc, errs, out = run_stage(exe, extra + [target])
        res["stages"][stage] = round(dt, 4)
        if verbose:
            print(f"--- {stage} ({dt:.4f}s, rc={rc}) ---")
            for l in out.splitlines()[-25:]:
                print("  " + l)
        if rc != 0 or errs:
            res["ok"] = False
            res["errors"].append(f"{stage} (rc={rc}): " + "; ".join(errs[:3]))
            if not verbose:
                res["_tail"] = "\n".join(out.splitlines()[-20:])
            break

    res["total"] = round(sum(res["stages"].values()), 4)
    bsp_path = os.path.join(workdir, base + ".bsp")
    if res["ok"] and os.path.isfile(bsp_path):
        stats, _ = read_bsp_lumps(bsp_path)
        res["bsp"] = stats
        if keep_bsp:
            os.makedirs(os.path.dirname(os.path.abspath(keep_bsp)), exist_ok=True)
            shutil.copyfile(bsp_path, keep_bsp)
    else:
        res["ok"] = False

    shutil.rmtree(workdir, ignore_errors=True)
    return res


def preset_args(preset):
    if preset == "default":
        return {"sdHLCSG": [], "sdHLBSP": [], "sdHLVIS": [], "sdHLRAD": []}
    elif preset == "gui-cpu":
        return {
            "sdHLCSG": [],
            "sdHLBSP": [],
            "sdHLVIS": ["-full"],
            "sdHLRAD": ["-extra", "-bounce", "12", "-skylevel", "6", "-softsky", "1", "-vismatrix", "auto"],
        }
    elif preset == "gui-gpu":
        return {
            "sdHLCSG": [],
            "sdHLBSP": [],
            "sdHLVIS": ["-full"],
            "sdHLRAD": ["-extra", "-bounce", "12", "-skylevel", "6", "-softsky", "1", "-vismatrix", "auto", "-gpuauto"],
        }
    elif preset == "rad-profile":
        return {
            "sdHLCSG": [],
            "sdHLBSP": [],
            "sdHLVIS": ["-full"],
            "sdHLRAD": ["-extra", "-bounce", "12", "-skylevel", "6", "-softsky", "1", "-vismatrix", "auto", "-profile"],
        }
    raise SystemExit(f"Unknown preset: {preset}")


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--tools", required=True)
    ap.add_argument("--map", required=True)
    ap.add_argument("--preset", default="default", choices=["default", "gui-cpu", "gui-gpu", "rad-profile"])
    ap.add_argument("--runs", type=int, default=1)
    ap.add_argument("--save-bsp", help="Save output BSP here")
    ap.add_argument("--ref-bsp", help="Compare output BSP against this reference BSP")
    ap.add_argument("--json", help="Write JSON result")
    ap.add_argument("-v", "--verbose", action="store_true")
    args = ap.parse_args()

    sargs = preset_args(args.preset)
    runs = []
    for i in range(args.runs):
        keep = args.save_bsp if i == args.runs - 1 else None
        r = compile_once(args.tools, args.map, sargs, keep_bsp=keep, verbose=args.verbose)
        if not r["ok"]:
            print(f"FAILED ({r['map']}):", r["errors"])
            if "_tail" in r:
                print(r["_tail"])
            return 1
        runs.append(r)
        st = " ".join(f"{k[4:]}={v:.3f}s" for k, v in r["stages"].items())
        print(f"run {i+1}/{args.runs} [{args.preset}] {r['map']}: {st}  TOTAL={r['total']:.3f}s")

    best = min(runs, key=lambda x: x["total"])
    b = best["bsp"]
    print(f"  faces={b['faces']['count']} nodes={b['nodes']['count']} leaves={b['leaves']['count']} "
          f"planes={b['planes']['count']} vis={b['visibility']['bytes']//1024}KB light={b['lighting']['bytes']//1024}KB")

    if args.ref_bsp and args.save_bsp and os.path.isfile(args.ref_bsp) and os.path.isfile(args.save_bsp):
        ra, ba = read_bsp_lumps(args.ref_bsp)
        rb, bb = read_bsp_lumps(args.save_bsp)
        geom_diff = [name for name, _, _ in LUMPS if name != "lighting" and ra[name]["sha1"] != rb[name]["sha1"]]
        light_cmp = compare_lighting(ba["lighting"], bb["lighting"])
        best["geom_diff"] = geom_diff
        best["light_cmp"] = light_cmp
        print(f"  vs ref: geom_diff={geom_diff or 'IDENTICAL'}  light={light_cmp}")

    if args.json:
        with open(args.json, "w") as fh:
            json.dump(best, fh, indent=2)
    return 0


if __name__ == "__main__":
    sys.exit(main())
