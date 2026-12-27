"""Build an original, static GoldSrc mesh for the RAD shadow tests."""
import struct


def bollard(masked=False):
    """An eight-sided post with a wide base, narrow stem and overhanging cap."""
    ring = [(1, 0), (.75, .75), (0, 1), (-.75, .75),
            (-1, 0), (-.75, -.75), (0, -1), (.75, -.75)]
    profile = [(20, 0), (20, 10), (10, 18), (10, 68), (18, 70), (18, 78), (10, 84)]
    verts = [(x * r, y * r, z) for r, z in profile for x, y in ring]
    faces = []
    last = len(verts) - 8
    for i in range(1, 7):
        faces.extend([(0, i+1, i), (last, last+i, last+i+1)])
    for offset in range(0, last, 8):
        for i in range(8):
            a, b = offset + i, offset + (i+1) % 8
            faces.extend([(a, b, b+8), (a, b+8, a+8)])

    # Layout follows common/studio.h, one bone in its default pose. RAD
    # computes face normals from the triangles and uses texture zero.
    data = bytearray(244)

    def reserve(n):
        data.extend(bytes(-len(data) % 4))
        offset = len(data)
        data.extend(bytes(n))
        return offset

    def write(offset, fmt, *args):
        struct.pack_into("<" + fmt, data, offset, *args)

    bone = reserve(112)
    seq = reserve(176)
    group = reserve(104)
    anim = reserve(12)
    body = reserve(76)
    model = reserve(112)
    mesh = reserve(20)
    bones = reserve(len(verts))
    vertices = reserve(len(verts) * 12)
    norm_bone = reserve(1)
    norm = reserve(12)
    for i, v in enumerate(verts):
        write(vertices + i * 12, "3f", *v)
    write(norm, "3f", 0, 0, 1)
    commands = reserve(26 * len(faces) + 2)
    for i, face in enumerate(faces):
        offset = commands + i * 26
        write(offset, "h", 3)
        for j, index in enumerate(face):
            u, v = [(0, 0), (15, 0), (0, 15)][j] if masked else (0, 0)
            write(offset + 2 + j * 8, "4h", index, 0, u, v)
    texture = reserve(80)
    skin = reserve(2)
    pixels = reserve(16 * 16 + 768)
    write(pixels + 256, "3B", 224, 192, 123)
    write(0, "4si64si", b"IDST", 10, b"bollard.mdl", len(data))
    bounds = (-20, -20, 0, 20, 20, 84)
    write(88, "12f", *bounds, *bounds)
    write(140, "2i", 1, bone)
    write(164, "4i", 1, seq, 1, group)
    write(180, "8i", 1, texture, pixels, 1, 1, skin, 1, body)
    write(bone, "32s8i", b"root", -1, 0, *([-1] * 6))
    write(seq, "32sf", b"idle", 1)
    write(seq + 56, "i", 1)
    write(seq + 96, "6f2i", *bounds, 1, anim)
    write(body, "64s3i", b"post", 1, 1, model)
    write(model, "64sif8i", b"post", 0, 90, 1, mesh, len(verts), bones, vertices, 1, norm_bone, norm)
    write(mesh, "5i", len(faces), commands, 0, 1, 0)
    write(texture, "64s4i", b"brass", 0x40 if masked else 0, 16, 16, pixels)
    if masked:
        # Every triangle has opaque squares and holes at palette index 255.
        for i in range(256):
            if (i // 64 + (i % 16) // 4) % 2:
                data[pixels+i] = 255
    return bytes(data)


def add_posts(folder, size, spacing=128):
    models = folder / "models"
    models.mkdir()
    (models / "bollard.mdl").write_bytes(bollard())
    with (folder / "room.map").open("a", encoding="ascii") as f:
        for i in range(256 * size // spacing):
            for j in range(256 * size // spacing):
                x, y = i * spacing + spacing // 2, j * spacing + spacing // 2
                yaw = (11 * i + 17 * j) % 45
                f.write('{\n"classname" "env_static"\n"model" "models/bollard.mdl"\n'
                        f'"origin" "{x} {y} 1"\n"angles" "0 {yaw} 0"\n}}\n')
