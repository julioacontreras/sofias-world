#!/usr/bin/env python3
"""Generates the game's props into ../models (deterministic, standard library only):
quilted platforms, pillows, stars, a moon, toy blocks, the bedroom wall and a warm sky (.hdr).

    python3 game/tools/make_props.py

The sizes of the quilts and pillows used as platforms match the box colliders in scenes/main.json.
"""
import json
import math
import os
import random
import struct
import zlib

OUT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "models")

PINK, SAGE, BLUE, CREAM = (217, 160, 168), (160, 182, 150), (163, 193, 220), (242, 230, 205)
ROSE, LILAC, BUTTER = (196, 128, 142), (190, 172, 206), (240, 208, 140)


# --- textures ---------------------------------------------------------------------------------

def write_png(path, w, h, px):
    def chunk(tag, data):
        return struct.pack(">I", len(data)) + tag + data + struct.pack(">I", zlib.crc32(tag + data) & 0xFFFFFFFF)
    raw = bytearray()
    for y in range(h):
        raw.append(0)
        raw += px[y * w * 3:(y + 1) * w * 3]
    with open(path, "wb") as f:
        f.write(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 2, 0, 0, 0))
                + chunk(b"IDAT", zlib.compress(bytes(raw), 9)) + chunk(b"IEND", b""))


def paint(name, w, h, fn):
    px = bytearray(w * h * 3)
    rng = random.Random(name)
    grain = [rng.uniform(-5.0, 5.0) for _ in range(4096)]
    for y in range(h):
        for x in range(w):
            c = fn(x, y)
            g = grain[(x * 31 + y * 17) % 4096] + (3.0 if (x // 2 + y // 2) % 2 else -3.0)
            i = (y * w + x) * 3
            for k in range(3):
                px[i + k] = max(0, min(255, int(c[k] + g)))
    write_png(os.path.join(OUT, "textures", name + ".png"), w, h, px)


def shade(c, f):
    return tuple(v * f for v in c)


def pattern(kind, base, x, y, s):
    """A fabric print inside an s x s patch."""
    light = tuple(v + (255 - v) * 0.55 for v in base)
    if kind == "dots":
        cx, cy = (x % (s // 4)) - s / 8, (y % (s // 4)) - s / 8
        return light if cx * cx + cy * cy < (s / 28) ** 2 else base
    if kind == "stripes":
        return light if ((x + y) // (s // 10)) % 2 else base
    if kind == "gingham":
        n = (x // (s // 8)) % 2 + (y // (s // 8)) % 2
        return (base, tuple((a + b) / 2 for a, b in zip(base, light)), light)[n]
    if kind == "flowers":
        step = s // 3
        dx, dy = (x % step) - step / 2, (y % step) - step / 2
        r, a = math.hypot(dx, dy), math.atan2(dy, dx)
        if r < step * 0.08:
            return BUTTER
        return light if r < step * 0.27 * (0.7 + 0.3 * abs(math.cos(a * 2.5))) else base
    return base


def patchwork(name, seed, cells=4, s=128):
    rng = random.Random(seed)
    palette = [PINK, SAGE, BLUE, CREAM]
    patches = {}
    for j in range(cells):
        for i in range(cells):
            used = {patches.get(((i - 1) % cells, j), (None,))[0], patches.get((i, (j - 1) % cells), (None,))[0]}
            col = rng.choice([c for c in palette if c not in used])
            patches[(i, j)] = (col, rng.choice(["plain", "dots", "stripes", "gingham", "flowers", "plain"]))

    def fn(x, y):
        col, kind = patches[(x // s, y // s)]
        u, v = x % s, y % s
        edge = min(u, v, s - 1 - u, s - 1 - v)
        c = pattern(kind, col, u, v, s)
        along = u if min(v, s - 1 - v) <= min(u, s - 1 - u) else v
        if 8 <= edge <= 10 and (along // 7) % 2 == 0:
            return (252, 246, 232) if col != CREAM else ROSE  # running stitch
        return shade(c, 0.70 + 0.30 * min(1.0, edge / 7.0))   # sunken seam

    paint(name, cells * s, cells * s, fn)


def fabric(name, base, kind):
    paint(name, 256, 256, lambda x, y: pattern(kind, base, x, y, 128))


def plain(name, base):
    paint(name, 64, 64, lambda x, y: base)


def wallpaper(name):
    def fn(x, y):
        c = (206, 180, 190) if (x // 64) % 2 else (214, 190, 197)
        for cx, cy, r in ((32, 40, 9), (160, 130, 7), (96, 214, 6), (224, 230, 8)):
            dx, dy = x - cx, y - cy
            d, a = math.hypot(dx, dy), math.atan2(dy, dx)
            if d < r * (0.62 + 0.38 * math.cos(a * 5) ** 2):
                return (238, 222, 200)
        return c
    paint(name, 256, 256, fn)


def write_hdr(path, w=128, h=64):
    def rgbe(c):
        m = max(c)
        if m < 1e-9:
            return bytes(4)
        frac, e = math.frexp(m)
        k = frac * 256.0 / m
        return bytes((int(c[0] * k), int(c[1] * k), int(c[2] * k), e + 128))

    def mix(a, b, t):
        return tuple(p + (q - p) * t for p, q in zip(a, b))

    with open(path, "wb") as f:
        f.write(b"#?RADIANCE\nFORMAT=32-bit_rle_rgbe\n\n-Y %d +X %d\n" % (h, w))
        for y in range(h):
            v = y / (h - 1)  # 0 = straight up
            for x in range(w):
                if v < 0.5:
                    c = mix((0.55, 0.55, 0.85), (1.0, 0.72, 0.55), v * 2)
                else:
                    c = mix((1.0, 0.72, 0.55), (0.45, 0.28, 0.27), (v - 0.5) * 2)
                lamp = max(0.0, 1.0 - math.hypot((x / w - 0.62) * 4, (v - 0.3) * 3))
                c = tuple(a + b * lamp * lamp for a, b in zip(c, (2.0, 1.4, 0.8)))
                f.write(rgbe(c))


# --- geometry ----------------------------------------------------------------------------------

class Mesh:
    def __init__(self):
        self.p, self.n, self.t, self.i = [], [], [], []

    def grid(self, rows, flip=False):
        """rows[j][i] = (position, normal, uv); winding follows the first normal unless given."""
        base, nj, ni = len(self.p), len(rows), len(rows[0])
        for row in rows:
            for p, n, t in row:
                self.p.append(p)
                self.n.append(n)
                self.t.append(t)
        for j in range(nj - 1):
            for i in range(ni - 1):
                a = base + j * ni + i
                self.tri(a, a + 1, a + ni + 1)
                self.tri(a, a + ni + 1, a + ni)

    def tri(self, a, b, c):
        pa, pb, pc = self.p[a], self.p[b], self.p[c]
        u = [pb[k] - pa[k] for k in range(3)]
        v = [pc[k] - pa[k] for k in range(3)]
        g = (u[1] * v[2] - u[2] * v[1], u[2] * v[0] - u[0] * v[2], u[0] * v[1] - u[1] * v[0])
        if sum(x * x for x in g) < 1e-16:
            return
        n = [self.n[a][k] + self.n[b][k] + self.n[c][k] for k in range(3)]
        self.i += (a, b, c) if sum(g[k] * n[k] for k in range(3)) >= 0 else (a, c, b)


def norm(v):
    l = math.sqrt(sum(x * x for x in v)) or 1.0
    return tuple(x / l for x in v)


def samples(half, r, step):
    edge = [-half + r * f for f in (0.0, 0.12, 0.3, 0.55, 0.8, 1.0)]
    n = max(1, int(math.ceil(2 * (half - r) / step)))
    mid = [-(half - r) + 2 * (half - r) * k / n for k in range(1, n)]
    return edge + mid + [-x for x in reversed(edge)]


def rounded_box(w, h, d, r, tile=1.2, puff=0.0, patch=0.3):
    """Origin at the centre of the top face. `puff` quilts the top: each patch bulges up."""
    m = Mesh()
    half = (w / 2, h / 2, d / 2)
    r = min(r, min(half) * 0.95)
    axes = [samples(half[k], r, 0.06 if puff and k != 1 else 8.0) for k in range(3)]
    for axis in range(3):
        a, b = [k for k in range(3) if k != axis]
        for side in (-1, 1):
            rows = []
            for vb in axes[b]:
                row = []
                for va in axes[a]:
                    q = [0.0, 0.0, 0.0]
                    q[axis], q[a], q[b] = side * half[axis], va, vb
                    inner = [max(-(half[k] - r), min(half[k] - r, q[k])) for k in range(3)]
                    n = norm([q[k] - inner[k] for k in range(3)])
                    p = [inner[k] + n[k] * r for k in range(3)]
                    uv = (p[0] / tile, p[2] / tile) if axis == 1 else \
                         ((p[0] / tile, -p[1] / tile) if axis == 2 else (p[2] / tile, -p[1] / tile))
                    if puff and n[1] > 0.0:
                        fx, fz = p[0] / patch * math.pi, p[2] / patch * math.pi
                        sx, sz = abs(math.sin(fx)), abs(math.sin(fz))
                        k = puff * n[1]
                        lift = k * (math.sqrt(sx * sz) - 0.6)
                        e = 0.01

                        def bump(x, z):
                            return k * math.sqrt(abs(math.sin(x / patch * math.pi) * math.sin(z / patch * math.pi)))
                        gx = (bump(p[0] + e, p[2]) - bump(p[0] - e, p[2])) / (2 * e)
                        gz = (bump(p[0], p[2] + e) - bump(p[0], p[2] - e)) / (2 * e)
                        n = norm((n[0] - gx, n[1], n[2] - gz))
                        p[1] += lift
                    row.append(((p[0], p[1] - h / 2, p[2]), n, uv))
                rows.append(row)
            m.grid(rows)
    return m


def pillow(w, t, d, n=18):
    """A puffy cushion with pinched corners, origin at its centre."""
    m = Mesh()

    def point(u, v, side):
        u, v = math.sin(u * math.pi / 2), math.sin(v * math.pi / 2)  # denser near the hem
        x = u * w / 2 * (1 - 0.09 * (1 - v * v))
        z = v * d / 2 * (1 - 0.09 * (1 - u * u))
        y = side * t / 2 * (max(0.0, 1 - u ** 4) * max(0.0, 1 - v ** 4)) ** 0.45
        return (x, y, z)

    for side in (-1, 1):
        rows = []
        for j in range(n + 1):
            v = -1 + 2 * j / n
            row = []
            for i in range(n + 1):
                u = -1 + 2 * i / n
                e = 0.004
                p = point(u, v, side)
                du = [a - b for a, b in zip(point(min(1, u + e), v, side), point(max(-1, u - e), v, side))]
                dv = [a - b for a, b in zip(point(u, min(1, v + e), side), point(u, max(-1, v - e), side))]
                g = norm((dv[1] * du[2] - dv[2] * du[1], dv[2] * du[0] - dv[0] * du[2], dv[0] * du[1] - dv[1] * du[0]))
                if g[1] * side < 0:
                    g = tuple(-c for c in g)
                if abs(u) == 1 or abs(v) == 1:
                    g = norm((p[0] / w, side * 0.15, p[2] / d))
                row.append((p, g, (p[0] / 0.8, p[2] / 0.8)))
            rows.append(row)
        m.grid(rows)
    return m


def extrude_outline(outline, depth, bulge):
    """A flat shape in XY with a raised middle on both faces (stars, the moon)."""
    m = Mesh()
    count = len(outline)
    cx = sum(p[0] for p in outline) / count
    cy = sum(p[1] for p in outline) / count
    for side in (-1, 1):
        for k in range(count):
            a, b = outline[k], outline[(k + 1) % count]
            pts = [(a[0], a[1], side * depth / 2), (b[0], b[1], side * depth / 2),
                   (cx, cy, side * (depth / 2 + bulge))]
            u = [pts[1][i] - pts[0][i] for i in range(3)]
            v = [pts[2][i] - pts[0][i] for i in range(3)]
            g = norm((u[1] * v[2] - u[2] * v[1], u[2] * v[0] - u[0] * v[2], u[0] * v[1] - u[1] * v[0]))
            if g[2] * side < 0:
                g = tuple(-c for c in g)
            base = len(m.p)
            for p in pts:
                m.p.append(p)
                m.n.append(g)
                m.t.append((p[0], p[1]))
            m.tri(base, base + 1, base + 2)
    for k in range(count):
        a, b = outline[k], outline[(k + 1) % count]
        g = norm((b[1] - a[1], a[0] - b[0], 0))
        mid = ((a[0] + b[0]) / 2 - cx, (a[1] + b[1]) / 2 - cy)
        if g[0] * mid[0] + g[1] * mid[1] < 0:
            g = tuple(-c for c in g)
        m.grid([[((a[0], a[1], z), g, (0, z)), ((b[0], b[1], z), g, (1, z))] for z in (-depth / 2, depth / 2)])
    return m


def star_outline(r):
    return [((r if k % 2 == 0 else r * 0.5) * math.sin(k * math.pi / 5),
             (r if k % 2 == 0 else r * 0.5) * math.cos(k * math.pi / 5)) for k in range(10)]


def moon(r=0.9, n=20):
    m = Mesh()
    rows = []
    for j in range(n * 2 + 1):  # a crescent: a tube along an arc, thickest in the middle
        s = -1 + j / n
        a = math.radians(180 + s * 125)
        thick = 0.26 * r * (1 - s * s) + 0.005
        c = (r * math.cos(a), r * math.sin(a), 0)
        out = (math.cos(a), math.sin(a), 0)
        row = []
        for i in range(17):
            b = i / 16 * 2 * math.pi
            nrm = (out[0] * math.cos(b), out[1] * math.cos(b), math.sin(b))
            row.append((tuple(c[k] + nrm[k] * thick for k in range(3)), nrm, (s, i / 16)))
        rows.append(row)
    m.grid(rows)
    return m


def plane_xy(w, h, tile):
    m = Mesh()
    m.grid([[((x, y, 0), (0, 0, 1), (x / tile, -y / tile)) for x in (-w / 2, w / 2)] for y in (-h / 2, h / 2)])
    return m


# --- glTF --------------------------------------------------------------------------------------

def write_gltf(name, mesh, texture=None, rough=0.92, emissive=None, strength=1.0, color=(1, 1, 1)):
    blob = bytearray()
    views, accessors = [], []

    def add(data, target, ctype, count, atype, extra=None):
        while len(blob) % 4:
            blob.append(0)
        views.append({"buffer": 0, "byteOffset": len(blob), "byteLength": len(data), "target": target})
        blob.extend(data)
        acc = {"bufferView": len(views) - 1, "componentType": ctype, "count": count, "type": atype}
        acc.update(extra or {})
        accessors.append(acc)
        return len(accessors) - 1

    flat = lambda vs: struct.pack("<%df" % (len(vs) * len(vs[0])), *[c for v in vs for c in v])
    f32 = lambda v: struct.unpack("<f", struct.pack("<f", v))[0]
    bounds = {"min": [f32(min(p[k] for p in mesh.p)) for k in range(3)],
              "max": [f32(max(p[k] for p in mesh.p)) for k in range(3)]}
    attrs = {"POSITION": add(flat(mesh.p), 34962, 5126, len(mesh.p), "VEC3", bounds),
             "NORMAL": add(flat(mesh.n), 34962, 5126, len(mesh.n), "VEC3"),
             "TEXCOORD_0": add(flat(mesh.t), 34962, 5126, len(mesh.t), "VEC2")}
    indices = add(struct.pack("<%dI" % len(mesh.i), *mesh.i), 34963, 5125, len(mesh.i), "SCALAR")
    material = {"name": name, "pbrMetallicRoughness": {"baseColorFactor": [*color, 1], "metallicFactor": 0,
                                                       "roughnessFactor": rough}}
    doc = {"asset": {"version": "2.0", "generator": "game/tools/make_props.py"},
           "scene": 0, "scenes": [{"nodes": [0]}], "nodes": [{"mesh": 0, "name": name}],
           "meshes": [{"primitives": [{"attributes": attrs, "indices": indices, "material": 0}]}],
           "materials": [material], "accessors": accessors, "bufferViews": views,
           "buffers": [{"uri": name + ".bin", "byteLength": len(blob)}]}
    if texture:
        material["pbrMetallicRoughness"]["baseColorTexture"] = {"index": 0}
        doc["textures"] = [{"source": 0, "sampler": 0}]
        doc["samplers"] = [{"wrapS": 10497, "wrapT": 10497}]
        doc["images"] = [{"uri": "textures/%s.png" % texture}]
    if emissive:
        material["emissiveFactor"] = list(emissive)
        material["extensions"] = {"KHR_materials_emissive_strength": {"emissiveStrength": strength}}
        doc["extensionsUsed"] = ["KHR_materials_emissive_strength"]
    with open(os.path.join(OUT, name + ".bin"), "wb") as f:
        f.write(blob)
    with open(os.path.join(OUT, name + ".gltf"), "w") as f:
        json.dump(doc, f, separators=(",", ":"))
        f.write("\n")


# --- the props ---------------------------------------------------------------------------------

def main():
    os.makedirs(os.path.join(OUT, "textures"), exist_ok=True)
    patchwork("quilt_a", 7)
    patchwork("quilt_b", 19)
    fabric("pink", PINK, "dots")
    fabric("sage", SAGE, "stripes")
    fabric("blue", BLUE, "flowers")
    fabric("cream", CREAM, "gingham")
    fabric("butter", BUTTER, "dots")
    plain("wood", (222, 190, 158))
    wallpaper("wallpaper")
    write_hdr(os.path.join(OUT, "dream_sky.hdr"))

    # Platforms: width x height x depth, origin at the centre of the top (see the scene colliders).
    for name, w, tex in (("quilt_start", 12.4, "quilt_a"), ("quilt_middle", 4.5, "quilt_b"),
                         ("quilt_low", 2.0, "quilt_a"), ("quilt_end", 6.4, "quilt_b")):
        write_gltf(name, rounded_box(w, 0.5, 1.5, 0.12, puff=0.022), tex)
    for name, w, h, tex in (("cushion_sage", 1.1, 0.21, "sage"), ("cushion_pink", 1.1, 0.21, "pink"),
                            ("cushion_blue", 1.1, 0.21, "blue"), ("cushion_cream", 1.1, 0.21, "cream")):
        write_gltf(name, rounded_box(w, h, 1.2, 0.1, tile=0.8), tex)
    for k, tex in enumerate(("blue", "cream", "pink")):
        write_gltf("tower_%s" % tex, rounded_box(2.8, 0.45, 1.4, 0.2, tile=0.8), tex)

    # The bouncy pillow (origin at its centre) and decoration cushions (scaled in the scene).
    write_gltf("bouncer", pillow(0.95, 0.3, 1.0), "butter")
    for tex in ("pink", "sage", "blue", "cream"):
        write_gltf("pillow_" + tex, pillow(1.6, 0.6, 1.1), tex)
    for tex in ("sage", "pink", "blue"):
        write_gltf("block_" + tex, rounded_box(0.5, 0.5, 0.5, 0.07, tile=0.6), tex)
    write_gltf("post", rounded_box(0.16, 1.4, 0.16, 0.07), "wood", rough=0.6)

    write_gltf("star", extrude_outline(star_outline(0.14), 0.035, 0.035), None, rough=0.4,
               emissive=(1.0, 0.72, 0.25), strength=0.9, color=(1.0, 0.75, 0.3))
    write_gltf("star_big", extrude_outline(star_outline(0.42), 0.09, 0.09), None, rough=0.4,
               emissive=(1.0, 0.75, 0.3), strength=0.8, color=(1.0, 0.78, 0.35))
    write_gltf("moon", moon(), None, rough=0.6, emissive=(1.0, 0.86, 0.55), strength=0.6,
               color=(1.0, 0.9, 0.65))
    write_gltf("wall", plane_xy(48.0, 14.0, 1.6), "wallpaper", rough=1.0)
    write_gltf("floor", rounded_box(48.0, 0.3, 12.0, 0.1, tile=3.2), "quilt_b")


if __name__ == "__main__":
    main()
