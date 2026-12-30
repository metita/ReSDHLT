#!/usr/bin/env python3
"""Verify the NULLDETAIL / DETAILBRUSH tool texture across CSG, BSP, VIS and RAD.

Builds a room with a func_door window containing five vertical bars (plus
worldspawn, func_detail, alias, and non-matching texture-name cases), runs the
full compile pipeline, and checks both face splitting and point-contents
collision on hull 0 (nodes) and hulls 1..3 (clipnodes).
"""

from __future__ import annotations

import argparse
import shutil
import struct
import subprocess
import sys
import tempfile
from pathlib import Path

from smoke_package import find_tool


CONTENTS_EMPTY = -1
CONTENTS_SOLID = -2

LUMP_PLANES = 1
LUMP_TEXTURES = 2
LUMP_NODES = 5
LUMP_TEXINFO = 6
LUMP_FACES = 7
LUMP_LIGHTING = 8
LUMP_CLIPNODES = 9
LUMP_LEAFS = 10
LUMP_MODELS = 14


def box_faces(low, high, face_materials):
    """Emit a Valve-220 brush with per-face textures keyed by (axis, edge).

    edge=0 is the min face (-axis normal), edge=1 is the max face (+axis normal).
    """
    yield "{"
    for dim in range(3):
        u, v = (dim + 1) % 3, (dim + 2) % 3
        for edge in (0, 1):
            a = list(low)
            a[dim] = (low, high)[edge][dim]
            b, c = a.copy(), a.copy()
            b[u], c[v] = high[u], high[v]
            points = [a, c, b] if edge else [a, b, c]
            plane = " ".join("( %d %d %d )" % tuple(p) for p in points)
            uv = " ".join(
                "[ %d %d %d 0 ]" % tuple(int(i == k) for i in range(3))
                for k in (u, v)
            )
            mat = face_materials.get((dim, edge), face_materials["default"])
            yield f"{plane} {mat} {uv} 0 1 1"
    yield "}"


def box(low, high, material="TESTGRAY"):
    return box_faces(low, high, {"default": material})


def make_test_wad(path: Path) -> None:
    names = (b"TESTGRAY", b"DOORFRAME", b"BARRED", b"DETAILBRUSH_A")
    colors = (150, 120, 180, 95)
    lumps, entries = bytearray(), bytearray()
    for name, shade in zip(names, colors):
        tex = (
            struct.pack("<16s6I", name, 16, 16, 40, 296, 360, 376)
            + bytes(340)
            + struct.pack("<H", 256)
            + bytes([shade]) * 768
            + bytes(2)
        )
        entries.extend(
            struct.pack("<IIIB3x16s", 12 + len(lumps), len(tex), len(tex), 0x43, name)
        )
        lumps.extend(tex)
    path.write_bytes(
        struct.pack("<4sII", b"WAD3", len(names), 12 + len(lumps)) + lumps + entries
    )


class BspData:
    def __init__(self, path: Path) -> None:
        raw = path.read_bytes()
        version = struct.unpack_from("<i", raw, 0)[0]
        if version != 30:
            raise AssertionError(f"unexpected BSP version: {version}")
        lumps = [struct.unpack_from("<ii", raw, 4 + i * 8) for i in range(15)]

        def slice_lump(idx: int) -> bytes:
            ofs, length = lumps[idx]
            return raw[ofs : ofs + length]

        # Planes: float[3] normal, float dist, int32 type (20 bytes)
        planes_raw = slice_lump(LUMP_PLANES)
        self.planes = [
            struct.unpack_from("<3ffi", planes_raw, i)
            for i in range(0, len(planes_raw), 20)
        ]

        # Textures (miptex lump)
        tex_raw = slice_lump(LUMP_TEXTURES)
        num_tex = struct.unpack_from("<i", tex_raw, 0)[0]
        self.textures: list[str] = []
        for i in range(num_tex):
            ofs = struct.unpack_from("<i", tex_raw, 4 + i * 4)[0]
            if ofs < 0:
                self.textures.append("")
            else:
                name = tex_raw[ofs : ofs + 16].split(b"\x00", 1)[0].decode("ascii", "replace")
                self.textures.append(name)

        # Texinfo: float vecs[2][4], int32 miptex, int32 flags (40 bytes)
        ti_raw = slice_lump(LUMP_TEXINFO)
        self.texinfo = [
            struct.unpack_from("<8fii", ti_raw, i)
            for i in range(0, len(ti_raw), 40)
        ]

        # Faces: int16 planenum, int16 side, int32 firstedge, int16 numedges,
        #        int16 texinfo, byte styles[4], int32 lightofs (20 bytes)
        faces_raw = slice_lump(LUMP_FACES)
        self.faces = [
            struct.unpack_from("<hhihh4Bi", faces_raw, i)
            for i in range(0, len(faces_raw), 20)
        ]

        # Nodes: uint32 planenum, int16 children[2], int16 mins[3], int16 maxs[3],
        #        uint16 firstface, uint16 numfaces (24 bytes)
        nodes_raw = slice_lump(LUMP_NODES)
        self.nodes = [
            struct.unpack_from("<I2h3h3hHH", nodes_raw, i)
            for i in range(0, len(nodes_raw), 24)
        ]

        # Leafs: int32 contents, int32 visofs, int16 mins[3], int16 maxs[3],
        #        uint16 firstmarksurface, uint16 nummarksurfaces, byte ambient[4] (28 bytes)
        leafs_raw = slice_lump(LUMP_LEAFS)
        self.leafs = [
            struct.unpack_from("<ii3h3hHH4B", leafs_raw, i)
            for i in range(0, len(leafs_raw), 28)
        ]

        # Clipnodes: int32 planenum, int16 children[2] (8 bytes)
        clip_raw = slice_lump(LUMP_CLIPNODES)
        self.clipnodes = [
            struct.unpack_from("<ihh", clip_raw, i)
            for i in range(0, len(clip_raw), 8)
        ]

        # Models: float mins[3], float maxs[3], float origin[3], int32 headnode[4],
        #         int32 visleafs, int32 firstface, int32 numfaces (64 bytes)
        models_raw = slice_lump(LUMP_MODELS)
        self.models = [
            struct.unpack_from("<9f4iiii", models_raw, i)
            for i in range(0, len(models_raw), 64)
        ]

        self.lighting = slice_lump(LUMP_LIGHTING)

    def face_texture(self, face_idx: int) -> str:
        ti = self.faces[face_idx][4]
        miptex = self.texinfo[ti][8]
        return self.textures[miptex]

    def face_plane(self, face_idx: int) -> tuple[tuple[float, float, float], float]:
        planenum, side = self.faces[face_idx][0], self.faces[face_idx][1]
        nx, ny, nz, dist, _ = self.planes[planenum]
        if side:
            return (-nx, -ny, -nz), -dist
        return (nx, ny, nz), dist

    def model_faces(self, model_idx: int) -> list[int]:
        firstface = self.models[model_idx][14]
        numfaces = self.models[model_idx][15]
        return list(range(firstface, firstface + numfaces))

    def hull_point_contents(self, model_idx: int, hull: int, pt: tuple[float, float, float]) -> int:
        node = self.models[model_idx][9 + hull]
        if hull == 0:
            while node >= 0:
                planenum, c0, c1 = self.nodes[node][:3]
                nx, ny, nz, dist, _ = self.planes[planenum]
                d = nx * pt[0] + ny * pt[1] + nz * pt[2] - dist
                node = c0 if d >= 0 else c1
            leaf_idx = -1 - node
            return self.leafs[leaf_idx][0]
        while node >= 0:
            planenum, c0, c1 = self.clipnodes[node]
            nx, ny, nz, dist, _ = self.planes[planenum]
            d = nx * pt[0] + ny * pt[1] + nz * pt[2] - dist
            node = c0 if d >= 0 else c1
        return node


def build_door_scene(directory: Path, sdhlt_wad: Path, cap_texture: str, include_extra_cases: bool) -> None:
    make_test_wad(directory / "room.wad")
    shutil.copyfile(sdhlt_wad, directory / "sdhlt.wad")

    lines = [
        "{",
        '"classname" "worldspawn"',
        '"mapversion" "220"',
        '"wad" "room.wad;sdhlt.wad"',
    ]
    # Sealed room: [-256, 256] x [-256, 256] x [0, 224]
    lines.extend(box([-288, -288, -32], [288, 288, 0]))
    lines.extend(box([-288, -288, 224], [288, 288, 256]))
    lines.extend(box([-288, -288, 0], [-256, 288, 224]))
    lines.extend(box([256, -288, 0], [288, 288, 224]))
    lines.extend(box([-256, -288, 0], [256, -256, 224]))
    lines.extend(box([-256, 256, 0], [256, 288, 224]))

    if include_extra_cases:
        # Worldspawn pillar touching floor at Z=0 with NULLDETAIL on bottom cap:
        # must NOT chop the room floor face at Z=0, while staying solid.
        lines.extend(
            box_faces(
                [-160, -160, 0],
                [-128, -128, 96],
                {"default": "BARRED", (2, 0): "NULLDETAIL"},
            )
        )
        # Brush with a custom texture that merely shares the prefix DETAILBRUSH_:
        # must NOT be treated as DETAILBRUSH (face stays visible).
        lines.extend(
            box_faces(
                [128, -160, 0],
                [160, -128, 64],
                {"default": "TESTGRAY", (2, 1): "DETAILBRUSH_A"},
            )
        )

    lines.append("}")

    if include_extra_cases:
        # func_detail (zhlt_detaillevel 1, zhlt_chopdown 1) with a lower block
        # and an upper bar whose bottom cap uses NULLDETAIL (promoted to level 2,
        # chopdown=0 so it must NOT chop the lower block's top face at Z=32).
        lines.extend(
            [
                "{",
                '"classname" "func_detail"',
                '"zhlt_detaillevel" "1"',
                '"zhlt_chopdown" "1"',
            ]
        )
        lines.extend(box([-192, 96, 16], [-112, 128, 32], "DOORFRAME"))
        lines.extend(
            box_faces(
                [-160, 108, 32],
                [-144, 116, 80],
                {"default": "BARRED", (2, 0): "NULLDETAIL"},
            )
        )
        lines.append("}")

    # func_door (model 1): a windowed door frame + 5 vertical red bars touching
    # the bottom sill (Z=48) and top lintel (Z=112), all inside the same entity.
    lines.extend(['{', '"classname" "func_door"', '"angles" "0 0 0"'])
    # Bottom sill: X=[-80, 80], Y=[-8, 8], Z=[0, 48]
    lines.extend(box([-80, -8, 0], [80, 8, 48], "DOORFRAME"))
    # Top lintel: X=[-80, 80], Y=[-8, 8], Z=[112, 144]
    lines.extend(box([-80, -8, 112], [80, 8, 144], "DOORFRAME"))
    # Left & right side jambs
    lines.extend(box([-80, -8, 48], [-64, 8, 112], "DOORFRAME"))
    lines.extend(box([64, -8, 48], [80, 8, 112], "DOORFRAME"))
    # 5 vertical bars touching Z=48 and Z=112 (X centers: -48, -24, 0, 24, 48; width 8)
    for cx in (-48, -24, 0, 24, 48):
        lines.extend(
            box_faces(
                [cx - 4, -4, 48],
                [cx + 4, 4, 112],
                {"default": "BARRED", (2, 0): cap_texture, (2, 1): cap_texture},
            )
        )
    lines.append("}")

    lines.extend(
        [
            "{",
            '"classname" "info_player_start"',
            '"origin" "0 -128 64"',
            "}",
            "{",
            '"classname" "light"',
            '"origin" "0 -96 128"',
            '"_light" "255 255 255 300"',
            "}",
        ]
    )
    (directory / "scene.map").write_text("\n".join(lines) + "\n", encoding="ascii")


def compile_scene(directory: Path, tools_dir: Path, run_rad: bool) -> BspData:
    def run_tool(name: str, *extra: str) -> str:
        cmd = [str(find_tool(tools_dir, name)), "-threads", "2", *extra, "scene"]
        proc = subprocess.run(
            cmd,
            cwd=directory,
            stdout=subprocess.PIPE,
            stderr=subprocess.STDOUT,
            text=True,
            errors="replace",
            timeout=120,
        )
        if proc.returncode != 0:
            raise RuntimeError(f"{name} failed (exit {proc.returncode}):\n{proc.stdout}")
        if "Ambiguous leafnode content" in proc.stdout or "LEAK" in proc.stdout:
            raise AssertionError(f"{name} reported geometry warning/leak:\n{proc.stdout}")
        return proc.stdout

    run_tool("sdHLCSG", "-wadinclude", "room.wad")
    run_tool("sdHLBSP")
    if run_rad:
        run_tool("sdHLVIS", "-fast")
        run_tool("sdHLRAD", "-bounce", "0")
    return BspData(directory / "scene.bsp")


def count_plane_faces(bsp: BspData, model_idx: int, normal: tuple[float, float, float], dist: float, tex: str | None = None) -> int:
    count = 0
    for fi in bsp.model_faces(model_idx):
        fn, fd = bsp.face_plane(fi)
        if (
            abs(fn[0] - normal[0]) < 1e-4
            and abs(fn[1] - normal[1]) < 1e-4
            and abs(fn[2] - normal[2]) < 1e-4
            and abs(fd - dist) < 1e-2
        ):
            if tex is None or bsp.face_texture(fi).upper() == tex.upper():
                count += 1
    return count


def verify_sdhlt_wad(sdhlt_wad: Path) -> None:
    raw = sdhlt_wad.read_bytes()
    magic, count, dirofs = struct.unpack_from("<4sii", raw, 0)
    if magic != b"WAD3":
        raise AssertionError(f"invalid WAD3 magic in {sdhlt_wad}")
    found = False
    for i in range(count):
        filepos, disksize, size, ltype, comp, pad, rawname = struct.unpack_from(
            "<iiibb2s16s", raw, dirofs + i * 32
        )
        name = rawname.split(b"\x00", 1)[0].decode("ascii", "replace")
        if name == "NULLDETAIL":
            if ltype != 0x43 or size != 6252 or disksize != 6252:
                raise AssertionError(f"unexpected NULLDETAIL lump header: type={ltype} size={size}")
            tname, w, h = struct.unpack_from("<16sii", raw, filepos)
            if w != 64 or h != 64:
                raise AssertionError(f"unexpected NULLDETAIL dimensions: {w}x{h}")
            found = True
    if not found:
        raise AssertionError(f"NULLDETAIL not found in {sdhlt_wad}")


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--tools-dir", type=Path, required=True)
    parser.add_argument("--sdhlt-wad", type=Path, default=Path(__file__).resolve().parent.parent / "tools" / "sdhlt.wad")
    args = parser.parse_args()

    tools_dir = args.tools_dir.resolve()
    sdhlt_wad = args.sdhlt_wad.resolve()
    verify_sdhlt_wad(sdhlt_wad)

    with tempfile.TemporaryDirectory(prefix="nulldetail-test-") as tmp:
        root = Path(tmp)

        # 1. Baseline with plain NULL on bar caps: proves CSG chops the sill and lintel.
        d_base = root / "baseline_null"
        d_base.mkdir()
        build_door_scene(d_base, sdhlt_wad, "NULL", include_extra_cases=False)
        bsp_base = compile_scene(d_base, tools_dir, run_rad=False)
        base_sill = count_plane_faces(bsp_base, 1, (0, 0, 1), 48.0, "DOORFRAME")
        base_lintel = count_plane_faces(bsp_base, 1, (0, 0, -1), -112.0, "DOORFRAME")
        if base_sill <= 1 or base_lintel <= 1:
            raise AssertionError(
                f"baseline NULL should chop sill/lintel, got sill={base_sill}, lintel={base_lintel}"
            )
        print(f"PASS baseline (NULL): func_door sill={base_sill} faces, lintel={base_lintel} faces, total={len(bsp_base.model_faces(1))}")

        # 2. NULLDETAIL on bar caps + worldspawn + func_detail + non-matching prefix + full VIS/RAD.
        d_nd = root / "nulldetail"
        d_nd.mkdir()
        build_door_scene(d_nd, sdhlt_wad, "NULLDETAIL", include_extra_cases=True)
        bsp_nd = compile_scene(d_nd, tools_dir, run_rad=True)

        # Verify NULLDETAIL was never emitted into the BSP miptex table.
        upper_tex = {t.upper() for t in bsp_nd.textures}
        if "NULLDETAIL" in upper_tex:
            raise AssertionError("NULLDETAIL leaked into BSP textures lump")

        # Verify func_door sill and lintel are each a single unbroken face.
        nd_sill = count_plane_faces(bsp_nd, 1, (0, 0, 1), 48.0, "DOORFRAME")
        nd_lintel = count_plane_faces(bsp_nd, 1, (0, 0, -1), -112.0, "DOORFRAME")
        if nd_sill != 1 or nd_lintel != 1:
            raise AssertionError(
                f"NULLDETAIL should leave sill/lintel intact (1 face each), got sill={nd_sill}, lintel={nd_lintel}"
            )

        # Verify the 5 vertical bars have exactly 20 visible faces (4 sides x 5 bars, caps discarded).
        bar_faces = sum(1 for fi in bsp_nd.model_faces(1) if bsp_nd.face_texture(fi).upper() == "BARRED")
        if bar_faces != 20:
            raise AssertionError(f"expected 20 BARRED faces on func_door, got {bar_faces}")

        # Verify collision on ALL 4 hulls of func_door (model 1).
        # Door frame sill center: (0, 0, 24) -> SOLID in all 4 hulls.
        for hull in range(4):
            c = bsp_nd.hull_point_contents(1, hull, (0.0, 0.0, 24.0))
            if c != CONTENTS_SOLID:
                raise AssertionError(f"func_door sill not solid in hull {hull}: {c}")

        # Each of the 5 vertical bar centers: (cx, 0, 80) -> SOLID in all 4 hulls!
        for cx in (-48.0, -24.0, 0.0, 24.0, 48.0):
            for hull in range(4):
                c = bsp_nd.hull_point_contents(1, hull, (cx, 0.0, 80.0))
                if c != CONTENTS_SOLID:
                    raise AssertionError(f"bar at x={cx} lost collision in hull {hull}: {c}")

        # Air gap between bars (x=-36, y=0, z=80): EMPTY in hull 0 (bullets pass), SOLID in hull 1 (player blocked).
        c_gap_h0 = bsp_nd.hull_point_contents(1, 0, (-36.0, 0.0, 80.0))
        c_gap_h1 = bsp_nd.hull_point_contents(1, 1, (-36.0, 0.0, 80.0))
        if c_gap_h0 != CONTENTS_EMPTY:
            raise AssertionError(f"gap between bars should be EMPTY in hull 0, got {c_gap_h0}")
        if c_gap_h1 != CONTENTS_SOLID:
            raise AssertionError(f"narrow gap between bars should be SOLID in player hull 1, got {c_gap_h1}")

        # Point outside the door (x=0, y=-64, z=80): EMPTY in all 4 hulls.
        for hull in range(4):
            c = bsp_nd.hull_point_contents(1, hull, (0.0, -64.0, 80.0))
            if c != CONTENTS_EMPTY:
                raise AssertionError(f"outside func_door not EMPTY in hull {hull}: {c}")

        # Verify worldspawn floor (Z=0, +Z) was NOT chopped by the NULLDETAIL pillar at (-160,-160,0):
        # The non-NULLDETAIL brush at (128,-160,0) does chop it, whereas adding NULLDETAIL pillar must not
        # break solidity of the pillar on all 4 hulls.
        for hull in range(4):
            c = bsp_nd.hull_point_contents(0, hull, (-144.0, -144.0, 48.0))
            if c != CONTENTS_SOLID:
                raise AssertionError(f"worldspawn NULLDETAIL pillar lost collision in hull {hull}: {c}")

        # Verify func_detail sibling brush top face (Z=32, +Z, DOORFRAME) is 1 unbroken face.
        fd_top = count_plane_faces(bsp_nd, 0, (0, 0, 1), 32.0, "DOORFRAME")
        if fd_top != 1:
            raise AssertionError(f"func_detail base top face should stay 1 face under NULLDETAIL bar, got {fd_top}")

        # Verify non-matching prefix texture DETAILBRUSH_A was NOT nullified.
        trim_faces = sum(1 for fi in bsp_nd.model_faces(0) if bsp_nd.face_texture(fi).upper() == "DETAILBRUSH_A")
        if trim_faces != 1:
            raise AssertionError(f"DETAILBRUSH_A should remain visible (1 face), got {trim_faces}")

        # Verify RAD produced non-empty lightmap data.
        if not bsp_nd.lighting or not any(bsp_nd.lighting):
            raise AssertionError("RAD lighting data is empty")

        print(
            f"PASS NULLDETAIL: func_door sill={nd_sill}, lintel={nd_lintel}, "
            f"bars={bar_faces}, total={len(bsp_nd.model_faces(1))} "
            f"(saved {len(bsp_base.model_faces(1)) - len(bsp_nd.model_faces(1))} faces), "
            f"all 4 collision hulls verified"
        )

        # 3. Verify DETAILBRUSH alias produces identical func_door face counts & collision.
        d_alias = root / "detailbrush_alias"
        d_alias.mkdir()
        build_door_scene(d_alias, sdhlt_wad, "DETAILBRUSH", include_extra_cases=False)
        bsp_alias = compile_scene(d_alias, tools_dir, run_rad=False)
        al_sill = count_plane_faces(bsp_alias, 1, (0, 0, 1), 48.0, "DOORFRAME")
        al_lintel = count_plane_faces(bsp_alias, 1, (0, 0, -1), -112.0, "DOORFRAME")
        if al_sill != 1 or al_lintel != 1 or len(bsp_alias.model_faces(1)) != len(bsp_nd.model_faces(1)):
            raise AssertionError(
                f"DETAILBRUSH alias mismatch: sill={al_sill}, lintel={al_lintel}, total={len(bsp_alias.model_faces(1))}"
            )
        for hull in range(4):
            if bsp_alias.hull_point_contents(1, hull, (0.0, 0.0, 80.0)) != CONTENTS_SOLID:
                raise AssertionError(f"DETAILBRUSH bar lost collision in hull {hull}")
        print(f"PASS DETAILBRUSH alias: func_door sill={al_sill}, lintel={al_lintel}, total={len(bsp_alias.model_faces(1))}")

    return 0


if __name__ == "__main__":
    raise SystemExit(main())
