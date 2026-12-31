#!/usr/bin/env python3
"""Generates the girl's bedroom, the scene behind the menu: the models ../models/world/ROOM_*, the textures they
need beyond the dream world's, and ../scenes/menu.json. The toys are the dream world's own models, small. The quilt
comes from make_room_cloth.py. Standard library only; deterministic.

    python3 game/tools/make_room.py

Metres: the window wall is x = 0 and the wall behind the bed z = 0; the room lies toward -X and +Z, floor at y = 0.
"""
import json
import math
import random
import struct
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
import make_gate
from make_props import write_png

GAME = Path(__file__).resolve().parent.parent
WORLD, SCENE = GAME / "models" / "world", GAME / "scenes" / "menu.json"

# The bed: its mattress' top, foot and head ends, sides. make_room_cloth.py reads these too.
TOP, FOOT, HEAD, FAR, NEAR = 0.46, -1.90, -0.26, 0.52, 1.40
GIRL, GIRL_SCALE = (-1.06, TOP, 0.90), 1.3


def linear(hexa):
    c = [int(hexa[i:i + 2], 16) / 255 for i in (0, 2, 4)]
    return [round(v / 12.92 if v < 0.04045 else ((v + 0.055) / 1.055) ** 2.4, 4) for v in c]


def paint(hexa, rough=0.62, normal="paint_n", **more):
    return {"color": linear(hexa), "rough": rough, "normal": normal, **more}


def cloth(name, tint="ffffff", rough=0.92, normal=None, **more):
    return {"texture": name, "color": linear(tint), "rough": rough, "normal": normal or name + "_n", **more}


MATERIALS = {
    "wood": cloth("wood", "f3d9b8", 0.6), "wood_dark": cloth("wood", "c79a6b", 0.55), "floor": cloth("wood", "e0ad7c", 0.42),
    "wall": cloth("room_stripes", normal="cloth_plain_cream_n"), "white": paint("fbf4ec", 0.5), "frame": paint("fbf4ec", 0.6, None),    # smooth: the moonlight grazes it
    "outside": {"texture": "room_garden", "color": [0, 0, 0], "rough": 1, "glow": 6},
    "curtain": cloth("cloth_plain_cream", "f7cfc8"), "sheet": cloth("cloth_plain_cream", "fffaf2"),
    "gingham_blue": cloth("cloth_gingham_blue", normal="cloth_gingham_pink_n"), "gingham_pink": cloth("cloth_gingham_pink"),
    "gingham_yellow": cloth("cloth_gingham_yellow"), "patches": cloth("patches"), "stripes_blue": cloth("cloth_stripes_blue"),
    "flowers_blue": cloth("cloth_flowers_blue"), "flowers_pink": cloth("cloth_flowers_pink"), "flowers_sage": cloth("cloth_flowers_sage"),
    "rug": cloth("cotton", "f3b9c0", 1), "felt_blue": cloth("cloth_plain_cream", "7ea6da"), "felt_cream": cloth("cotton"),
    "pink": paint("e88ea2"), "blue": paint("7ea6da"), "mint": paint("86cdc8"), "yellow": paint("f0cf80"), "lilac": paint("b9a2dc"),
    "gold": paint("f2c14e", 0.45), "sage": paint("9cc48a"), "book_red": paint("d9808f", 0.8), "page": paint("f6ecd8", 0.9),
    "metal": {"color": linear("9a7a4c"), "rough": 0.35, "normal": "paint_n", "metal": 0.8},
    "flame": {"color": [1, 0.6, 0.2], "rough": 1, "glow": 9, "emissive": [1, 0.62, 0.22]},
    "rope": paint("d9b98f", 0.95),
}


# --- Mesh: make_gate's, with a place, materials with tints and glow, and shared vertices -----------------------------

class Mesh(make_gate.Mesh):
    def __init__(self, uv=1.0):
        super().__init__()
        self.uv, self.move = uv, None

    def triangle(self, material, points, normals, uvs):
        if self.move:
            points, normals = [self.move(p, 1) for p in points], [self.move(n, 0) for n in normals]
        super().triangle(material, points, normals, [(u * self.uv, v * self.uv) for u, v in uvs])

    def at(self, position=(0, 0, 0), yaw=0, pitch=0, roll=0):
        """What follows is built turned (roll about Z, then pitch about X, then yaw about Y) and moved."""
        (cy, sy), (cp, sp), (cr, sr) = [(math.cos(math.radians(a)), math.sin(math.radians(a))) for a in (yaw, pitch, roll)]

        def move(p, w):
            x, y, z = p
            x, y = x * cr - y * sr, x * sr + y * cr
            y, z = y * cp - z * sp, y * sp + z * cp
            x, z = x * cy + z * sy, -x * sy + z * cy
            return x + position[0] * w, y + position[1] * w, z + position[2] * w

        self.move = move
        return self

    def box(self, material, low, high, bevel=0.01, grain="y"):
        """A box from corner to corner; the wood's grain runs along `grain`."""
        outer = self.move
        order = {"y": (0, 1, 2), "x": (1, 0, 2), "z": (0, 2, 1)}[grain]   # local axis i lies along world axis order[i]

        def swap(p, w):
            q = [0, 0, 0]
            for i, axis in enumerate(order):
                q[axis] = p[i]
            return outer(tuple(q), w) if outer else tuple(q)

        self.move = swap
        a, b = [low[i] for i in order], [high[i] for i in order]
        bevel = min(bevel, *((q - p) * 0.45 for p, q in zip(a, b)))
        self.slab(material, [(a[2], a[1]), (b[2], a[1]), (b[2], b[1]), (a[2], b[1])], (a[0] + b[0]) / 2, (b[0] - a[0]) / 2, bevel)
        self.move = outer

    def surface(self, material, f, nu, nv, repeat=(1, 1), flip=False):
        """A smooth patch f(u, v), u and v from 0 to 1."""
        P = [[f(i / nu, j / nv) for i in range(nu + 1)] for j in range(nv + 1)]
        e = 1e-3

        def normal(i, j):
            u, v = min(max(i / nu, e), 1 - e), min(max(j / nv, e), 1 - e)
            a, b, c, d = f(u - e, v), f(u + e, v), f(u, v - e), f(u, v + e)
            p, q = [b[k] - a[k] for k in range(3)], [d[k] - c[k] for k in range(3)]
            n = [p[1] * q[2] - p[2] * q[1], p[2] * q[0] - p[0] * q[2], p[0] * q[1] - p[1] * q[0]]
            k = (math.sqrt(sum(x * x for x in n)) or 1) * (-1 if flip else 1)
            return tuple(x / k for x in n)

        N = [[normal(i, j) for i in range(nu + 1)] for j in range(nv + 1)]
        for j in range(nv):
            for i in range(nu):
                c = ((i, j), (i + 1, j), (i + 1, j + 1), (i, j + 1))
                self.quad(material, [P[b][a] for a, b in c], [N[b][a] for a, b in c],
                          [(a / nu * repeat[0], b / nv * repeat[1]) for a, b in c])

    def soft_box(self, material, low, high, radius, n=5):
        """A box with round edges and its cloth straight on every side."""
        def steps(a, b):
            curve = [radius * (1 - math.cos(math.pi / 2 * i / n)) for i in range(n + 1)]
            return [a + c for c in curve] + [b - c for c in reversed(curve)]

        def point(p):
            core = [min(max(p[i], low[i] + radius), high[i] - radius) for i in range(3)]
            d = [p[i] - core[i] for i in range(3)]
            k = math.sqrt(sum(c * c for c in d)) or 1
            normal = tuple(c / k for c in d)
            return tuple(core[i] + normal[i] * radius for i in range(3)), normal

        for axis in range(3):
            u, v = [(2, 1), (0, 2), (0, 1)][axis]
            for end in (low, high):
                U, V = steps(low[u], high[u]), steps(low[v], high[v])
                for a0, a1 in zip(U, U[1:]):
                    for b0, b1 in zip(V, V[1:]):
                        q = []
                        for a, b in ((a0, b0), (a1, b0), (a1, b1), (a0, b1)):
                            p = [0, 0, 0]
                            p[axis], p[u], p[v] = end[axis], a, b
                            q.append(point(p) + ((a, b),))
                        self.quad(material, *([c[i] for c in q] for i in range(3)))

    def pillow(self, material, w, h, d, repeat, n=22):
        """Lies in the XY plane, w x h, d thick in the middle; pinched corners."""
        for side in (1, -1):
            def f(u, v):
                x, y = 2 * u - 1, 2 * v - 1
                pull = 1 - 0.07 * (1 - x * x) * abs(y) ** 3, 1 - 0.07 * (1 - y * y) * abs(x) ** 3
                puff = max(0, (1 - x ** 4) * (1 - y ** 4)) ** 0.55
                return x * w / 2 * pull[1], y * h / 2 * pull[0], side * d / 2 * puff
            self.surface(material, f, n, n, repeat, side < 0)

    def pouf(self, materials, r, h, wedges=8, dent=0.25):
        """A round seat of wedges of cloth, gathered at a button."""
        for k in range(wedges):
            def f(u, v):
                a = 2 * math.pi * (k + u) / wedges
                t = math.pi * v - math.pi / 2
                bulge = 1 + 0.035 * math.sin(math.pi * u) ** 0.7
                q = abs(math.cos(t)) ** 0.62 * bulge
                y = math.copysign(abs(math.sin(t)) ** 0.75, math.sin(t))
                if y > 0:
                    y *= 1 - dent * math.exp(-(q / 0.28) ** 2) + 0.06 * math.sin(math.pi * u) * q
                return q * r * math.cos(-a), h / 2 + y * h / 2, q * r * math.sin(-a)
            self.surface(materials[k % len(materials)], f, 8, 26, (r * 2.4, (r + h) * 2.4))

    def tube(self, material, path, r, sides=8, closed=False):
        n = len(path)
        rings = []
        up = (0.03, 1, 0.02)
        for i, p in enumerate(path):
            a, b = path[(i - 1) % n if closed else max(0, i - 1)], path[(i + 1) % n if closed else min(n - 1, i + 1)]
            t = [b[k] - a[k] for k in range(3)]
            d = math.sqrt(sum(c * c for c in t)) or 1
            t = [c / d for c in t]
            s = (t[1] * up[2] - t[2] * up[1], t[2] * up[0] - t[0] * up[2], t[0] * up[1] - t[1] * up[0])
            d = math.sqrt(sum(c * c for c in s)) or 1
            s = [c / d for c in s]
            o = (s[1] * t[2] - s[2] * t[1], s[2] * t[0] - s[0] * t[2], s[0] * t[1] - s[1] * t[0])
            ring = []
            for j in range(sides + 1):
                c, q = math.cos(2 * math.pi * j / sides), math.sin(2 * math.pi * j / sides)
                m = tuple(s[k] * c + o[k] * q for k in range(3))
                ring.append((tuple(p[k] + m[k] * r for k in range(3)), m))
            rings.append(ring)
        for i in range(n if closed else n - 1):
            a, b = rings[i], rings[(i + 1) % n]
            for j in range(sides):
                c = (a[j], a[j + 1], b[j + 1], b[j])
                self.quad(material, [q[0] for q in c], [q[1] for q in c], [(j / sides, i * 0.1), ((j + 1) / sides, i * 0.1),
                                                                          ((j + 1) / sides, i * 0.1 + 0.1), (j / sides, i * 0.1 + 0.1)])

    def write(self, name):
        data, views, accessors, primitives, materials, images = bytearray(), [], [], [], [], []

        def texture(file):
            if file not in images:
                images.append(file)
            return {"index": images.index(file)}

        def store(values, form, kind, component, target, bounds=False):
            views.append({"buffer": 0, "byteOffset": len(data), "byteLength": len(values) * struct.calcsize(form), "target": target})
            a = {"bufferView": len(views) - 1, "componentType": component, "count": len(values), "type": kind}
            if bounds:
                a["min"], a["max"] = ([f(v[k] for v in values) for k in range(3)] for f in (min, max))
            for v in values:
                data.extend(struct.pack(form, *v))
            accessors.append(a)
            return len(accessors) - 1

        for key, corners in self.parts.items():
            seen, vertices, index = {}, [], []
            for c in corners:
                c = tuple(tuple(round(x, 5) for x in part) for part in c)
                if c not in seen:
                    seen[c] = len(vertices)
                    vertices.append(c)
                index.append((seen[c],))
            primitive = {"attributes": {}, "material": len(materials)}
            for i, (semantic, size) in enumerate((("POSITION", 3), ("NORMAL", 3), ("TEXCOORD_0", 2))):
                primitive["attributes"][semantic] = store([v[i] for v in vertices], f"<{size}f", f"VEC{size}", 5126, 34962, i == 0)
            primitive["indices"] = store(index, "<I", "SCALAR", 5125, 34963)
            m = MATERIALS[key]
            pbr = {"metallicFactor": m.get("metal", 0), "roughnessFactor": m["rough"], "baseColorFactor": [*m["color"], 1]}
            out = {"name": f"MAT_Room_{key}", "doubleSided": True, "pbrMetallicRoughness": pbr}
            if m.get("normal"):
                out["normalTexture"] = texture(m["normal"])
            if "glow" in m:
                out["emissiveFactor"] = m.get("emissive", [1, 1, 1])
                out["extensions"] = {"KHR_materials_emissive_strength": {"emissiveStrength": m["glow"]}}
            if "texture" in m:
                out["emissiveTexture" if "glow" in m else "x"] = texture(m["texture"])
                if "x" in out:
                    pbr["baseColorTexture"] = out.pop("x")
            materials.append(out)
            primitives.append(primitive)
        (WORLD / f"{name}.bin").write_bytes(data)
        (WORLD / f"{name}.gltf").write_text(json.dumps({
            "asset": {"version": "2.0", "generator": "make_room.py"}, "extensionsUsed": ["KHR_materials_emissive_strength"],
            "scene": 0, "scenes": [{"nodes": [0]}],
            "nodes": [{"mesh": 0, "name": name}], "meshes": [{"name": name, "primitives": primitives}],
            "materials": materials, "textures": [{"sampler": 0, "source": i} for i in range(len(images))],
            "images": [{"uri": f"textures/{f}.png", "mimeType": "image/png", "name": f"{f}.png"} for f in images],
            "samplers": [{"magFilter": 9729, "minFilter": 9987}], "accessors": accessors, "bufferViews": views,
            "buffers": [{"uri": f"{name}.bin", "byteLength": len(data)}]}, indent=1))
        print(name, sum(len(v) for v in self.parts.values()) // 3, "triangles")


# --- textures --------------------------------------------------------------------------------------------------------

def smooth(t):
    t = min(1, max(0, t))
    return t * t * (3 - 2 * t)


def textures():
    rnd = random.Random(4)

    def save(name, size, f, grain=4):
        px = bytearray()
        for y in range(size):
            for x in range(size):
                g = rnd.uniform(-grain, grain)
                px += bytes(min(255, max(0, round(c + g))) for c in f(x / size, y / size))
        write_png(str(WORLD / "textures" / f"{name}.png"), size, size, px)

    # Two wide and one narrow stripe of pink wallpaper.
    def stripes(u, v):
        a, b, c = (243, 176, 188), (253, 220, 220), (248, 198, 205)
        edge = lambda x: smooth((u - x) * 512 / 3 + 0.5)
        k = (edge(0.25) - edge(0.5), edge(0.5) - edge(0.75))
        w = 1 - k[0] - k[1] - (edge(0.75) - edge(1.0))
        return [a[i] * w + b[i] * k[0] + a[i] * 0.97 * k[1] + c[i] * (1 - w - k[0] - k[1]) for i in range(3)]

    def gingham(u, v):
        n = (int(u * 8) % 2) + (int(v * 8) % 2)
        return ((250, 247, 238), (176, 201, 234), (112, 156, 214))[n]

    stars = [(rnd.random(), rnd.uniform(0, 0.62), rnd.uniform(0.0025, 0.006), rnd.uniform(0.5, 1)) for _ in range(110)]
    puffs = [(i / 11 + rnd.uniform(-0.03, 0.03), rnd.uniform(0.76, 0.84), rnd.uniform(0.07, 0.12)) for i in range(12)]

    def garden(u, v):
        """Night: a deep blue sky with stars and the moon over dark trees."""
        k = smooth(v / 0.8)
        c = [(26, 36, 92)[i] * (1 - k) + (84, 104, 178)[i] * k for i in range(3)]
        for x, y, r, bright in stars:
            if math.hypot((x - MOON[0]) * 2.5, (y - MOON[1]) * 2.55) < 0.2:
                continue
            w = bright * smooth((r - math.hypot(u - x, v - y)) / (r * 0.8))
            if w > 0:
                c = [p * (1 - w) + q * w for p, q in zip(c, (255, 248, 220))]
        d = math.hypot((u - MOON[0]) * 4.4 / 1.45, (v - MOON[1]) * 2.55)    # the plane is 4.4 x 2.55 m, seen from the side
        halo, disc = 0.55 * math.exp(-max(0, d - 0.065) / 0.09), smooth((0.075 - d) / 0.01)
        c = [p + (q - p) * max(halo, disc) for p, q in zip(c, (255, 246, 214))]
        tree = max(smooth((r - math.hypot(u - x, (v - y) * 0.7)) / 0.012) for x, y, r in puffs)
        tree = max(tree, smooth((v - 0.84) / 0.02))
        return [p * (1 - tree) + q * tree for p, q in zip(c, (30, 48, 78))]

    # What lights the room from all round: the blue of the night, brighter from the window's side.
    with open(WORLD / "room_light.hdr", "wb") as f:
        f.write(b"#?RADIANCE\nFORMAT=32-bit_rle_rgbe\n\n-Y 32 +X 64\n")
        for y in range(32):
            for x in range(64):
                a, up = (x + 0.5) / 64 * 2 * math.pi, 1 - (y + 0.5) / 16
                k = 0.75 + 0.35 * up + 0.35 * max(0, math.cos(a - math.pi * 1.5))
                c = (k * 0.62, k * 0.70, k * 1.0)
                fraction, e = math.frexp(max(c))
                f.write(bytes([int(v * fraction * 256 / max(c)) for v in c] + [e + 128]))
    save("room_stripes", 512, stripes, 2)
    save("cloth_gingham_blue", 512, gingham)
    save("room_garden", 768, garden, 0)


# --- models ----------------------------------------------------------------------------------------------------------

LEFT, FRONT, HIGH = -5.6, 5.2, 6.0
WIN = (0.50, 1.42, 1.14, 2.25)     # the window: z from, to, y from, to
MOON = (0.112, 0.43)                # on the picture of the garden


def room():
    m = Mesh()
    plank = 0.17
    for i in range(int(FRONT / plank) + 1):         # floor boards along X
        z, x = i * plank, LEFT + (i * 0.77) % 1.6 - 1.6
        while x < 0:
            m.uv = 1.3 + 0.13 * ((i * 7 + int(x * 5)) % 5)
            m.box("floor", (x + 0.002, -0.04, z + 0.002), (min(0, x + 1.6) - 0.002, 0, z + plank - 0.002), 0.004, "x")
            x += 1.6
    m.uv = 1

    def wall(place, a, b, low, high):               # stripes 0.13 m wide
        p = [place(a, low), place(b, low), place(b, high), place(a, high)]
        n = [place(0, 0, 1)] * 4
        m.quad("wall", p, n, [(s / 0.52, y) for s, y in ((a, low), (b, low), (b, high), (a, high))])

    back = lambda s, y, normal=0: (0, 0, 1) if normal else (s, y, 0)
    side = lambda s, y, normal=0: (-1, 0, 0) if normal else (0, y, s)
    wall(back, LEFT, 0, 0, HIGH)
    z0, z1, y0, y1 = WIN
    wall(side, 0, z0, 0, HIGH), wall(side, z1, FRONT, 0, HIGH), wall(side, z0, z1, 0, y0), wall(side, z0, z1, y1, HIGH)
    m.box("white", (LEFT, 0, 0), (0, 0.13, 0.025), 0.008, "x")
    m.box("white", (-0.025, 0, 0), (0, 0.13, FRONT), 0.008, "z")
    # The window: reveal, frame, cross and sill, and the garden behind it.
    deep = 0.16
    m.box("frame", (0, y0 - 0.05, z0 - 0.05), (deep, y0, z1 + 0.05), 0.002, "z")
    m.box("frame", (0, y1, z0 - 0.05), (deep, y1 + 0.05, z1 + 0.05), 0.002, "z")
    m.box("frame", (0, y0, z0 - 0.05), (deep, y1, z0), 0.002)
    m.box("frame", (0, y0, z1), (deep, y1, z1 + 0.05), 0.002)
    for a, b in ((z0 - 0.055, z0 + 0.03), (z1 - 0.03, z1 + 0.055)):
        m.box("frame", (-0.03, y0 - 0.055, a), (0.03, y1 + 0.055, b), 0.0002)
    for a, b in ((y0 - 0.055, y0 + 0.03), (y1 - 0.03, y1 + 0.055)):
        m.box("frame", (-0.03, a, z0 - 0.055), (0.03, b, z1 + 0.055), 0.01, "z")
    zm, ym = (z0 + z1) / 2, y0 + (y1 - y0) * 0.6
    m.box("frame", (0.0, y0, zm - 0.02), (0.04, y1, zm + 0.02), 0.0002)    # a bevel at the back would catch the moonlight
    m.box("frame", (0.0, ym - 0.018, z0), (0.04, ym + 0.018, z1), 0.0002, "z")
    m.box("frame", (-0.07, y0 - 0.085, z0 - 0.1), (0.02, y0 - 0.05, z1 + 0.1), 0.012, "z")
    m.write("ROOM_Shell_01")

    m = Mesh()
    m.quad("outside", [(1.1, 0.2, -1.2), (1.1, 0.2, 3.2), (1.1, 2.75, 3.2), (1.1, 2.75, -1.2)], [(-1, 0, 0)] * 4, [(0, 1), (1, 1), (1, 0), (0, 0)])
    m.write("ROOM_Garden_01")

    # Curtains: folds gathered by a band.
    m = Mesh()
    for sign, centre in ((-1, z0 - 0.02), (1, z1 + 0.02)):
        top, tie, low = y1 + 0.32, 1.22, 0.42

        def f(u, v):
            y = low + (top - low) * v
            pinch = math.exp(-((y - tie) / 0.2) ** 2)
            fan = smooth((tie - y) / 0.75)
            half = 0.23 * (1 - 0.6 * pinch) - 0.03 * fan
            lean = sign * (0.09 * smooth(abs(y - tie) / 0.7) - 0.09)    # hangs toward the middle above the band
            s = 2 * u - 1
            fold = math.sin(s * 15 + 0.7 * math.sin(y * 2.2)) * (0.030 - 0.012 * pinch) + 0.012 * math.sin(s * 31 + y)
            return -0.085 + fold, y, centre - lean + s * half

        m.surface("curtain", f, 110, 40, (1.6, 3), True)
        ring = [(-0.085 + 0.052 * math.cos(a), tie + 0.012 * math.sin(a * 2), centre + sign * 0.09 + 0.108 * math.sin(a)) for a in (2 * math.pi * i / 28 for i in range(28))]
        for k in (-0.018, 0, 0.018):
            m.tube("curtain", [(x, y + k, z) for x, y, z in ring], 0.014, 8, True)
    m.tube("wood", [(-0.09, y1 + 0.33, z0 - 0.42 + i * 0.2) for i in range(10)], 0.016)
    m.sphere("wood", -0.09, y1 + 0.33, z0 - 0.44, 0.032)
    m.write("ROOM_Curtains_01")

    m = Mesh()       # a pale rug with a border of patches
    x0, x1, r0, r1 = -2.75, -0.55, 0.75, 2.35
    m.box("rug", (x0, 0, r0), (x1, 0.018, r1), 0.008)
    m.uv = 1.6
    q = [(x0 + 0.17, 0.0195, r0 + 0.17), (x1 - 0.17, 0.0195, r0 + 0.17), (x1 - 0.17, 0.0195, r1 - 0.17), (x0 + 0.17, 0.0195, r1 - 0.17)]
    m.quad("patches_pale", q, [(0, 1, 0)] * 4, [(x, z) for x, _, z in q])
    m.write("ROOM_Rug_01")


def bed():
    m = Mesh(1.5)
    z0, z1 = FAR - 0.03, NEAR + 0.03
    x0, x1 = FOOT - 0.03, HEAD + 0.01
    for z in (z0 - 0.02, z1 + 0.02):                # side rails
        m.box("wood", (x0, 0.21, z - 0.02), (x1, 0.33, z + 0.02), 0.012, "x")
    m.box("wood", (x0 - 0.02, 0.21, z0 - 0.04), (x0 + 0.02, 0.36, z1 + 0.04), 0.012, "z")
    for z in (z0, z1):
        m.revolve("wood", x0 + 0.02, 0, z, [(0.03, 0), (0.038, 0.03), (0.042, 0.4), (0.03, 0.42), (0, 0.42)], 20)
        x = x1 + 0.055                               # head posts
        m.box("wood", (x - 0.045, 0, z - 0.045), (x + 0.045, 0.92, z + 0.045), 0.014)
        m.revolve("wood", x, 0.92, z, [(0.05, 0), (0.054, 0.015), (0.03, 0.03), (0.03, 0.045)], 24)
        m.sphere("wood", x, 1.02, z, 0.07)
    # Headboard: an arch, a frame round a panel.
    zm, half = (z0 + z1) / 2, (z1 - z0) / 2 - 0.045
    arch = lambda k, grow: [(zm + s * (half * k), 0.80 + grow + 0.23 * math.cos(s * math.pi / 2) ** 0.8) for s in [i / 12 - 1 for i in range(25)]]
    x = x1 + 0.055
    m.slab("wood", [(zm + half, 0.25)] + arch(1, 0)[::-1] + [(zm - half, 0.25)], x, 0.018, 0.004)
    m.slab("wood", [(zm + half, 0.25)] + [(zm + half, 0.36), (zm - half, 0.36), (zm - half, 0.25)], x, 0.03, 0.01)
    path = [(x, y, z) for z, y in arch(1, 0.0)]
    for dx in (-0.016, 0.016):
        m.tube("wood", [(px + dx, y, z) for px, y, z in path], 0.027, 10)
    m.uv = 1
    m.box("sheet", (FOOT, 0.27, FAR), (HEAD + 0.02, TOP, NEAR), 0.05)
    m.write("ROOM_Bed_01")

    m = Mesh()
    m.pillow("gingham_blue", 0.66, 0.44, 0.17, (2.2, 1.5))
    m.write("ROOM_Pillow_Blue_01")


def toys():
    # A string of flags, hung on the wall from x = 0 to 1, one unit long: scaled in the scene.
    for number, (length, sag, count) in enumerate(((1.75, 0.20, 7), (1.9, 0.22, 9)), 1):
        m = Mesh(3)
        rope = lambda t: (length * t, -4 * sag * t * (1 - t), 0.02)
        m.tube("rope", [rope(i / 30) for i in range(31)], 0.005)
        for k in range(count):
            fabric = ("stripes_blue", "gingham_yellow", "flowers_pink", "felt_blue", "yellow_cloth", "gingham_pink")[(k + number) % 6]
            t = (k + 0.5) / count
            (xa, ya, _), (xb, yb, _) = rope(t - 0.4 / count), rope(t + 0.4 / count)
            tip = ((xa + xb) / 2 + (yb - ya) * 0.5, (ya + yb) / 2 - 0.205)

            def f(u, v):
                x, y = xa + (xb - xa) * u, ya + (yb - ya) * u
                return x + (tip[0] - x) * v * 0.995, y + (tip[1] - y) * v * 0.995, 0.022 + 0.014 * math.sin(v * 3 + k) * v

            m.surface(fabric, f, 6, 8, (0.16, 0.18), True)
        m.write(f"ROOM_Bunting_0{number}")

    # The castle of wooden blocks: the dream's castle.
    m = Mesh(2.4)

    def block(material, x, y, w, h, d=0.13, bevel=0.007):
        m.box(material, (x - w / 2, y, -d / 2), (x + w / 2, y + h, d / 2), bevel)

    def arch(material, x, y, w, h, d=0.13):
        r = w * 0.29
        side = (w - 2 * r) / 2
        for s in (-1, 1):
            block(material, x + s * (w - side) / 2, y, side - 0.0005, h, d)
        spring = y + h - r - side
        m.at(m.home, m.home_yaw + 90)
        ring = [(math.cos(a), math.sin(a)) for a in (math.pi * i / 14 for i in range(15))]
        for (c0, s0), (c1, s1) in zip(ring, ring[1:]):
            m.slab(material, [(x + r * c0, spring + r * s0), (x + r * c0, y + h - 0.004), (x + r * c1, y + h - 0.004), (x + r * c1, spring + r * s1)], 0, d / 2 - 0.004, 0.0005)
        m.at(m.home, m.home_yaw)

    def cone(material, x, y, r, h):
        m.revolve(material, x, y, 0, [(0, 0), (r, 0), (r + 0.004, 0.008), (r * 0.5, h * 0.55), (0.008, h), (0, h + 0.003)], 28)

    def battlements(material, x, y, r):
        m.revolve(material, x, y, 0, [(0, 0), (r, 0), (r, 0.045), (0, 0.045)], 28)
        for i in range(7):
            a = 2 * math.pi * i / 7
            m.box(material, (x + r * 0.8 * math.cos(a) - 0.014, y + 0.04, r * 0.8 * math.sin(a) - 0.014),
                  (x + r * 0.8 * math.cos(a) + 0.014, y + 0.068, r * 0.8 * math.sin(a) + 0.014), 0.003)

    def flag(material, x, y):
        m.tube("rope", [(x, y - 0.01, 0), (x + 0.0005, y + 0.03, 0), (x, y + 0.065, 0)], 0.003, 6)
        m.triangle(material, [(x, y + 0.063, 0), (x + 0.05, y + 0.045, 0.004), (x, y + 0.026, 0)], [(0, 0, 1)] * 3, [(0, 0)] * 3)

    m.home, m.home_yaw = (0, 0, 0), 0
    for x, y, w, h, tint in ((-0.29, 0, 0.15, 0.14, "wood"), (-0.29, 0.14, 0.14, 0.14, "mint")):
        arch(tint, x, y, w, h)
    m.box("pink", (-0.37, 0.28, -0.07), (-0.21, 0.32, 0.07), 0.006)
    for i in range(3):
        m.box("pink", (-0.37 + i * 0.0625, 0.318, -0.07), (-0.335 + i * 0.0625, 0.355, 0.07), 0.005)
    cone("yellow", -0.29, 0.32, 0.045, 0.09)
    arch("pink", -0.16, 0, 0.11, 0.14)
    block("wood", -0.16, 0.14, 0.115, 0.07)
    for i in (-1, 1):
        block("wood", -0.16 + i * 0.04, 0.21, 0.03, 0.03)
    arch("wood", 0.0, 0, 0.21, 0.27)
    m.revolve("wood", 0.0, 0.27, 0, [(0, 0), (0.062, 0), (0.062, 0.12), (0, 0.12)], 28)
    m.revolve("wood_dark", 0.0, 0.31, 0.045, [(0, 0), (0.02, 0), (0.02, 0.045), (0.001, 0.06)], 16)
    cone("blue", 0.0, 0.39, 0.078, 0.15), flag("gold", 0.0, 0.54)
    block("wood", 0.185, 0, 0.155, 0.16), arch("wood", 0.185, 0.16, 0.15, 0.16)
    m.box("mint", (0.10, 0.32, -0.075), (0.27, 0.355, 0.075), 0.008)
    m.revolve("wood", 0.185, 0.355, 0, [(0, 0), (0.066, 0), (0.066, 0.13), (0, 0.13)], 28)
    m.revolve("wood_dark", 0.185, 0.39, 0.05, [(0, 0), (0.02, 0), (0.02, 0.05), (0.001, 0.065)], 16)
    battlements("blue", 0.185, 0.485, 0.085)
    cone("pink", 0.185, 0.53, 0.066, 0.17), flag("pink", 0.185, 0.7)
    m.write("ROOM_Castle_Blocks_01")

    # Upholstered chest.
    m = Mesh(1.9)
    m.soft_box("gingham_pink", (-0.5, 0.0, -0.27), (0.5, 0.42, 0.27), 0.05)
    m.soft_box("gingham_pink", (-0.52, 0.39, -0.29), (0.52, 0.52, 0.29), 0.05)
    corner = [(math.cos(math.radians(a)), math.sin(math.radians(a))) for a in range(0, 91, 15)]
    ring = [(x, z) for x, z in corner] + [(-z, x) for x, z in corner] + [(-x, -z) for x, z in corner] + [(z, -x) for x, z in corner]
    m.tube("pink", [(math.copysign(0.452, x + 1e-9 * (1 if i < 7 or i > 20 else -1)) + 0.05 * x, 0.395, math.copysign(0.222, z + 1e-9 * (1 if i < 14 else -1)) + 0.05 * z)
                    for i, (x, z) in enumerate(ring)], 0.008, 8, True)
    m.write("ROOM_Chest_01")

    for name, cloths, r, h, wedges in (("Big", ("patches",), 0.46, 0.30, 10),
                                       ("Small", ("gingham_yellow", "flowers_sage", "gingham_pink", "felt_blue", "patches", "gingham_yellow", "flowers_pink", "stripes_blue"), 0.26, 0.17, 8)):
        m = Mesh()
        m.pouf(cloths, r, h, wedges, 0.08 if name == "Big" else 0.4)
        if name == "Small":
            m.revolve("pink", 0, h * 0.55, 0, [(0, 0), (0.028, 0), (0.03, 0.012), (0.02, 0.02), (0, 0.021)], 18)
        m.write(f"ROOM_Pouf_{name}_01")

    m = Mesh(1.5)
    m.soft_box("flowers_blue", (-0.2, 0, -0.2), (0.2, 0.4, 0.2), 0.035)
    m.write("ROOM_Cube_Flowers_01")

    # A felt mountain with snow, and round cushions that stand against the wall.
    m = Mesh()
    line = lambda a: 0.60 + 0.045 * math.sin(a * 5) + 0.03 * math.sin(a * 3 + 1)
    hill = lambda a, t: (0.5 * math.cos(t) ** 0.8 * math.cos(a), 0.62 * math.sin(t), 0.24 * math.cos(t) ** 0.8 * math.sin(a))
    m.surface("felt_blue", lambda u, v: hill(-2 * math.pi * u, v * line(2 * math.pi * u)), 60, 14, (4, 2))
    m.surface("felt_cream", lambda u, v: tuple(c * 1.012 for c in hill(-2 * math.pi * u, line(2 * math.pi * u) - 0.02 + (math.pi / 2 - line(2 * math.pi * u) + 0.02) * v * 0.999)), 60, 14, (3, 1))
    m.write("ROOM_Mountain_01")
    for name, fabric in (("Blue", "stripes_blue"), ("Yellow", "gingham_yellow")):
        m = Mesh()
        for side in (1, -1):
            f = lambda u, v: ((v ** 0.7) * math.cos(2 * math.pi * u) * 0.5, (v ** 0.7) * math.sin(2 * math.pi * u) * 0.5, side * 0.15 * max(0, 1 - v ** 1.9) ** 0.6)
            m.surface(fabric, f, 44, 14, (1, 1), side < 0)
        flat = {k: [(p, n, (p[0] * 2.2, p[1] * 2.2)) for p, n, _ in v] for k, v in m.parts.items()}
        m.parts = flat
        m.tube("white" if name != "Yellow" else "yellow", [(0.5 * math.cos(a), 0.5 * math.sin(a), 0) for a in (2 * math.pi * i / 60 for i in range(60))], 0.011, 8, True)
        m.write(f"ROOM_Cushion_{name}_01")


def nightstand():
    m = Mesh(1.7)
    w, d, h = 0.22, 0.24, 0.62       # half width along z, half depth along x, height; open toward -X
    m.box("wood", (-d - 0.02, h - 0.045, -w - 0.02), (d, h, w + 0.02), 0.012, "z")
    for y in (0.05, 0.33):
        m.box("wood", (-d, y, -w + 0.01), (d, y + 0.03, w - 0.01), 0.006, "z")
    for z in (-w, w):
        m.box("wood", (-d, 0, z - 0.018), (d, h - 0.045, z + 0.018), 0.008)
    m.box("wood", (d - 0.02, 0.05, -w), (d, h - 0.04, w), 0.004)
    x = -0.06
    for i, (tint, t, tall) in enumerate((("sage", 0.035, 0.2), ("book_red", 0.03, 0.21), ("yellow", 0.028, 0.18), ("blue", 0.03, 0.2))):
        z = -w + 0.03 + sum((0.035, 0.03, 0.028, 0.03)[:i]) + i * 0.003
        m.box(tint, (-0.17, 0.08, z), (0.0, 0.08 + tall, z + t), 0.004)
        m.box("page", (-0.165, 0.086, z + 0.004), (0.004, 0.074 + tall, z + t - 0.004), 0.001)
    for i, (tint, r) in enumerate((("blue", 0.068), ("lilac", 0.06), ("pink", 0.05), ("yellow", 0.04))):
        y = 0.08 + 0.021 + i * 0.04
        m.tube(tint, [(-0.13 + (r - 0.02) * math.cos(a), y, 0.11 + (r - 0.02) * math.sin(a)) for a in (2 * math.pi * k / 28 for k in range(28))], 0.021, 12, True)
    m.sphere("gold", -0.13, 0.26, 0.11, 0.022)
    for tint, a, b in (("mint", (-0.2, 0.36, -0.17), (-0.12, 0.44, -0.09)), ("yellow", (-0.2, 0.36, -0.07), (-0.12, 0.44, 0.01)),
                       ("gold", (-0.19, 0.44, -0.14), (-0.12, 0.50, -0.02)), ("pink", (-0.19, 0.36, 0.03), (-0.1, 0.44, 0.12))):
        m.box(tint, a, b, 0.008)
    m.revolve("pink", -0.145, 0.44, 0.075, [(0, 0), (0.04, 0), (0.02, 0.05), (0.002, 0.09)], 20)
    m.write("ROOM_Nightstand_01")

    m = Mesh()                       # the oil lamp
    m.revolve("metal", 0, 0, 0, [(0, 0), (0.075, 0), (0.08, 0.012), (0.07, 0.03), (0.045, 0.045), (0.05, 0.055), (0.05, 0.066), (0, 0.066)], 32)
    m.revolve("metal", 0, 0.195, 0, [(0.05, 0), (0.053, 0.01), (0.035, 0.03), (0.022, 0.045), (0.024, 0.058), (0, 0.062)], 32)
    for i in range(4):
        a = math.pi * (0.25 + i / 2)
        m.tube("metal", [(0.05 * k * math.cos(a), y, 0.05 * k * math.sin(a)) for k, y in ((0.98, 0.06), (1.25, 0.1), (1.3, 0.13), (1.2, 0.17), (1.0, 0.2))], 0.0035, 6)
    m.tube("metal", [(0.0, 0.215 + 0.085 * math.sin(a), 0.062 * math.cos(a)) for a in (math.pi * i / 16 for i in range(17))], 0.004, 6)
    m.write("ROOM_Lamp_01")
    m = Mesh()
    m.revolve("flame", 0, 0.068, 0, [(0, 0), (0.011, 0.006), (0.015, 0.02), (0.011, 0.038), (0.004, 0.056), (0, 0.062)], 14)
    m.write("ROOM_Flame_01")


MATERIALS["patches_pale"] = cloth("patches", "fff3f0", 1)
MATERIALS["yellow_cloth"] = cloth("cloth_plain_cream", "f3d27c")


# --- the scene -------------------------------------------------------------------------------------------------------

def scene():
    entities = []

    def put(name, model, position=(0, 0, 0), rotation=(0, 0, 0), scale=1, **more):
        scale = [scale] * 3 if isinstance(scale, (int, float)) else list(scale)
        entities.append({"id": name, "transform": {"position": list(position), "rotation": list(rotation), "scale": scale},
                         "mesh_renderer": {"model": f"models/{model}", "casts_shadows": more.pop("shadows", True)}, **more})

    def toy(name, model, *where, **more):
        put(name, f"world/{model}.gltf", *where, **more)

    # The exposure follows the sun and the sky. This sun gives no light: it keeps the engine from making one out of the
    # sky's brightest spot. So the lights below are small numbers.
    entities.append({"id": "sun", "transform": {"rotation": [-60, 20, 0]}, "light": {
        "type": "directional", "color": [1, 1, 1], "intensity": 0, "casts_shadows": False}})
    entities.append({"id": "sky", "environment": {"hdri": "models/world/room_light.hdr", "exposure": -2.9, "fog": {
        "density": 0.068, "anisotropy": 0.2, "height": 10, "ambient": 0, "range": 7}}})
    # Moonlight through the window: a lamp outside, so that its beam widens over the bed and the toys.
    # Its soft edge passes beside the right curtain: haze lit behind the cloth flickered on it.
    entities.append({"id": "moonlight", "transform": {"position": [3.27, 3.06, 0.46], "rotation": [-24, 96, 0]}, "light": {
        "type": "spot", "color": [0.62, 0.78, 1], "intensity": 9000, "range": 14, "inner_cone": 1, "outer_cone": 7.2, "casts_shadows": True}})
    entities.append({"id": "camera", "transform": {"position": [-2.35, 1.42, 4.15], "rotation": [-12.6, -13, 0]},
                     "camera": {"fov": 37, "near": 0.05, "far": 50}, "script": {"path": "scripts/menu.lua", "properties": {
                         "scene": "scenes/dream_world.json"}}})
    for part in ("Shell", "Garden", "Curtains", "Rug", "Bed"):
        toy(f"room_{part.lower()}", f"ROOM_{part}_01", shadows=part != "Garden")
    toy("quilt", "ROOM_Quilt_01")
    put("girl", "girl.glb", GIRL, scale=GIRL_SCALE, animator={"clip": "sleep"})
    put("teddy", "bear.glb", (-0.68, TOP + 0.015, 1.28), (0, -24, 0), 0.13, animator={"clip": "sit"})
    toy("pillow_blue", "ROOM_Pillow_Blue_01", (-0.36, TOP + 0.21, 0.96), (-22, -90, 0))
    toy("pillow_cloud", "ATM_Cloud_Cotton_01", (-0.60, TOP - 0.01, 1.0), (0, 70, 0), (0.19, 0.12, 0.2))

    toy("chest", "ROOM_Chest_01", (-3.35, 0, 0.42))
    toy("mountain", "ROOM_Mountain_01", (-3.72, 0.52, 0.30), (0, 0, 0), 0.8)
    toy("windmill", "MEC_Windmill_Body_01", (-3.12, 0.52, 0.46), (0, 12, 0), 0.115)
    x, z, s = 0.684, 1.537, 0.115 / 1.7                     # as in the dream world, where the sails stand before the body
    toy("windmill_sails", "MEC_Windmill_Sails_01", (-3.12 + 0.35 * 0.115, 0.52 + 6.885 * s, 0.46 + 1.63 * 0.115), (0, 12, 12), 0.115,
        script={"path": "scripts/spin.lua", "properties": {"speed": 9}})
    toy("chest_castle", "ROOM_Chest_01", (-1.62, 0, 0.30), (0, 0, 0), (0.95, 1.2, 0.8))
    toy("castle", "ROOM_Castle_Blocks_01", (-1.72, 0.624, 0.30))
    toy("cushion_yellow", "ROOM_Cushion_Yellow_01", (-2.2, 0.36, 0.2), (-10, 0, 0), 0.75)
    toy("cushion_stripes", "ROOM_Cushion_Blue_01", (-2.12, 0.28, 0.5), (-20, 0, 8), 0.72)
    toy("cushion_yellow_2", "ROOM_Cushion_Yellow_01", (-1.8, 0.27, 0.66), (-20, 0, 20), 0.6)

    toy("pouf_big", "ROOM_Pouf_Big_01", (-3.12, 0, 1.3))
    for n, (model, dx, y, dz, yaw) in enumerate((("PRP_Block_Letter_B", -0.13, 0.29, 0.02, 14), ("PRP_Block_Number_8", 0.13, 0.29, 0.03, -12),
                                                 ("PRP_Block_Letter_A", 0.0, 0.49, 0.02, 6)), 1):
        toy(f"block_{n}", model, (-3.02 + dx, y, 1.34 + dz), (0, yaw, 0), 0.33)
    toy("pouf_small", "ROOM_Pouf_Small_01", (-2.52, 0.02, 1.70))
    toy("cube_flowers", "ROOM_Cube_Flowers_01", (-3.0, 0, 1.98), (0, 14, 0), 0.72)
    toy("block_4", "PRP_Block_Letter_A", (-2.72, 0, 2.02), (0, -14, 0), 0.3)
    toy("block_5", "PRP_Block_Letter_B", (-2.5, 0, 2.06), (0, 12, 0), 0.3)
    for n, (model, x, z, yaw) in enumerate((("PRP_Cube_Pink", -3.72, 0.62, 10), ("PRP_Cube_Wood", -3.58, 0.58, -8), ("PRP_Cube_Yellow", -3.52, 0.66, 20),
                                            ("PRP_Cube_Pink", -3.34, 0.62, 5)), 1):
        toy(f"cube_{n}", model, (x, 0.52, z), (0, yaw, 0), 0.23)

    toy("nightstand", "ROOM_Nightstand_01", (-0.26, 0, 1.78))
    toy("lamp", "ROOM_Lamp_01", (-0.2, 0.62, 1.82))
    toy("flame", "ROOM_Flame_01", (-0.2, 0.62, 1.82), shadows=False)
    toy("block_lamp", "PRP_Block_Letter_A", (-0.4, 0.62, 1.66), (0, -60, 0), 0.15)
    toy("bunting_1", "ROOM_Bunting_01", (-3.98, 1.72, 0), (0, 0, 14))
    toy("bunting_2", "ROOM_Bunting_02", (-2.05, 2.1, 0), (0, 0, -8))
    toy("cloud_1", "ATM_Cloud_Cotton_01", (-2.75, 1.55, 0.14), (0, 0, 0), (0.155, 0.17, 0.11))
    toy("cloud_2", "ATM_Cloud_Cotton_01", (-1.98, 1.42, 0.14), (0, 180, 0), (0.185, 0.2, 0.12))
    for k, y in ((-0.17, 0.955), (0, 0.98), (0.17, 0.955)):
        toy(f"star_bed_{round(k * 100) + 20}", "PRP_Star_Golden_01", (HEAD + 0.035, y - 0.06, 0.96 + k), (0, -90, 0), 0.22 if k == 0 else 0.15)

    for name, (p, n) in json.loads((GAME / "tools" / "quilt_places.json").read_text()).items():   # sewn on the quilt
        yaw, up = math.degrees(math.atan2(n[0], n[2])), math.degrees(math.asin(n[1]))
        if name.startswith("star"):
            toy(f"quilt_{name}", "PRP_Star_Golden_01", [p[i] + n[i] * 0.005 for i in range(3)], (round(-up, 2), round(yaw, 2), 15), 0.17)
        else:
            toy(f"quilt_{name}", f"PRP_{name.title()}", p, (round(90 - up, 2), round(yaw, 2), 0), 0.2)

    def light(name, position, colour, intensity, reach):
        entities.append({"id": name, "transform": {"position": list(position)}, "light": {
            "type": "point", "color": colour, "intensity": intensity, "range": reach, "casts_shadows": False}})

    light("light_lamp", (-0.24, 0.72, 1.82), [1, 0.62, 0.3], 3.6, 2.2)
    light("light_cloud_1", (-2.75, 1.32, 0.4), [1, 0.82, 0.6], 1.3, 1.5)
    light("light_cloud_2", (-1.98, 1.20, 0.4), [1, 0.82, 0.6], 1.3, 1.5)
    light("light_fill", (-2.2, 2.2, 3.0), [0.7, 0.72, 1], 1.5, 7)
    SCENE.write_text(json.dumps({"format_version": 1, "name": "Menu", "entities": entities}, indent=1) + "\n")


if __name__ == "__main__":
    textures()
    room()
    bed()
    toys()
    nightstand()
    scene()
