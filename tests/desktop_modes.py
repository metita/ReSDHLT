#!/usr/bin/env python3
"""Compare desktop scheduling modes and exercise the RAD pause pipe on Vulkan."""
import argparse
import os
from pathlib import Path
import subprocess
import tempfile
import threading

from pcf_gpu import make_scene
from smoke_package import find_tool


def check(directory, tools):
    make_scene(directory)
    for tool, args in (("sdHLCSG", ["-wadinclude", "room.wad"]),
                       ("sdHLBSP", []), ("sdHLVIS", ["-full"])):
        subprocess.run([find_tool(tools, tool), "-belowNormal", *args, "room"],
                       cwd=directory, check=True, timeout=30, stdout=subprocess.DEVNULL)
    bsp = directory / "room.bsp"
    unlit = bsp.read_bytes()

    def render(flags, pause=False, disconnect=False):
        bsp.write_bytes(unlit)
        cmd = [find_tool(tools, "sdHLRAD"), *flags, "-profile", "-extra", "-gpu", "-pcf", "4",
               "-bounce", "0", "-aoall", "-aolevel", "3", "room"]
        with tempfile.TemporaryFile() as log, subprocess.Popen(
                cmd, cwd=directory, stdin=subprocess.PIPE, stdout=log,
                stderr=subprocess.PIPE, env=dict(os.environ, RESDHLT_GUI_PAUSE="1")) as child:
            # Queue the pause before even a tiny map reaches the first batch.
            watchdog = threading.Timer(90, child.kill)
            watchdog.start()
            events = []
            try:
                if pause:
                    child.stdin.write(b"P")
                    child.stdin.flush()
                for line in child.stderr:
                    if not line.startswith(b"[ReSDHLT] "):
                        continue
                    event = line.split()[1].decode()
                    events.append(event)
                    if event == "paused":
                        try:
                            child.wait(timeout=0.2)
                        except subprocess.TimeoutExpired:
                            pass
                        else:
                            raise AssertionError("RAD exited while paused")
                        if disconnect:
                            child.stdin.close()
                        else:
                            child.stdin.write(b"R")
                            child.stdin.flush()
                child.wait()
            finally:
                watchdog.cancel()
                if child.poll() is None:
                    child.kill()
            log.seek(0)
            text = log.read().decode(errors="replace")
            expected = ["ready", "paused", "resumed", "done"] if pause else ["ready", "done"]
            if child.returncode or events != expected or "Direct dispatch latency:" not in text:
                raise AssertionError(f"events={events}, exit={child.returncode}\n{text}")
            return bsp.read_bytes()

    reference = render([])
    for flags, disconnect in [(["-belowNormal", "-responsive"], False),
                              (["-low", "-backgroundgpu"], True)]:
        if render(flags, True, disconnect) != reference:
            raise AssertionError(f"{flags} changed BSP output")
        print(f"PASS {flags}: pause, {'disconnect' if disconnect else 'resume'}, identical BSP")


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("--tools-dir", type=Path, required=True)
    args = parser.parse_args()
    with tempfile.TemporaryDirectory() as path:
        check(Path(path), args.tools_dir.resolve())
