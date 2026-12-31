#!/usr/bin/env python3
"""Generates the toy gate of the dream world into ../models/world: PRP_Gate_Frame_01 (two round towers
and an arch) and PRP_Gate_Door_L_01 / _R_01 (one leaf each, its origin on the hinge). The path goes
through it along +X. It uses the textures of the other world models. Standard library only.

    python3 game/tools/make_gate.py
"""
import json
import math
import struct
from pathlib import Path

OUT = Path(__file__).resolve().parent.parent / "models" / "world"
HALF, SPRING = 1.28, 1.7          # half width of the opening, height where its arch starts
WOOD, MINT, BLUE, PINK, GOLD = "wood", "mint", "blue", "pink", "gold"
MATERIALS = {  # base color (linear), roughness, normal map
    WOOD: (None, 0.72, "wood_n"),
    MINT: ((0.2215, 0.6294, 0.5841), 0.62, "paint_n"),
    BLUE: ((0.1877, 0.3349, 0.7610), 0.62, "paint_n"),
    PINK: ((0.8146, 0.2215, 0.3247), 0.62, "paint_n"),
    GOLD: ((0.90, 0.56, 0.12), 0.40, "paint_n"),
}


class Mesh:
    def __init__(self):
        self.parts = {}

    def triangle(self, material, points, normals, uvs):
        a, b, c = points
        u, v = [b[i] - a[i] for i in range(3)], [c[i] - a[i] for i in range(3)]
        face = (u[1] * v[2] - u[2] * v[1], u[2] * v[0] - u[0] * v[2], u[0] * v[1] - u[1] * v[0])
        if sum(x * x for x in face) < 1e-14:
            return
        order = (0, 1, 2) if sum(face[i] * sum(n[i] for n in normals) for i in range(3)) > 0 else (0, 2, 1)
        self.parts.setdefault(material, []).extend((points[i], normals[i], uvs[i]) for i in order)

    def quad(self, material, p, n, uv):
        self.triangle(material, (p[0], p[1], p[2]), (n[0], n[1], n[2]), (uv[0], uv[1], uv[2]))
        self.triangle(material, (p[0], p[2], p[3]), (n[0], n[2], n[3]), (uv[0], uv[2], uv[3]))

    def revolve(self, material, cx, cy, cz, profile, sides=32):
        """profile: (radius, y) from bottom to top; corners sharper than 40 degrees stay hard."""
        flat = []
        for (r0, y0), (r1, y1) in zip(profile, profile[1:]):
            d = math.hypot(r1 - r0, y1 - y0)
            flat.append(((y1 - y0) / d, (r0 - r1) / d))

        def normal(i, k):  # of segment i at its end k (0 or 1)
            j = i - 1 if k == 0 else i + 1
            n = flat[i]
            if 0 <= j < len(flat) and n[0] * flat[j][0] + n[1] * flat[j][1] > 0.76:
                m = (n[0] + flat[j][0], n[1] + flat[j][1])
                d = math.hypot(*m)
                return m[0] / d, m[1] / d
            return n

        for i, ((r0, y0), (r1, y1)) in enumerate(zip(profile, profile[1:])):
            for s in range(sides):
                p, n, uv = [], [], []
                for t, r, y, k in ((s, r0, y0, 0), (s + 1, r0, y0, 0), (s + 1, r1, y1, 1), (s, r1, y1, 1)):
                    a = 2 * math.pi * t / sides
                    nr, ny = normal(i, k)
                    p.append((cx + r * math.cos(a), cy + y, cz + r * math.sin(a)))
                    n.append((nr * math.cos(a), ny, nr * math.sin(a)))
                    uv.append((t / sides * 2, (cy + y) * 0.6))
                self.quad(material, p, n, uv)

    def sphere(self, material, x, y, z, r):
        self.revolve(material, x, y, z, [(r * math.cos(a), r * math.sin(a)) for a in
                                         (math.radians(d) for d in range(-90, 91, 15))], 20)

    def slab(self, material, outline, x, half, bevel):
        """A convex outline (z, y) as a plate of thickness 2 * half around x, with bevelled edges."""
        cz, cy = (sum(p[i] for p in outline) / len(outline) for i in (0, 1))
        n = len(outline)
        edges = []
        for i in range(n):
            (z0, y0), (z1, y1) = outline[i], outline[(i + 1) % n]
            d = math.hypot(z1 - z0, y1 - y0)
            e = ((y1 - y0) / d, (z0 - z1) / d)
            if e[0] * ((z0 + z1) / 2 - cz) + e[1] * ((y0 + y1) / 2 - cy) < 0:
                e = (-e[0], -e[1])
            edges.append(e)
        inner = []
        for i in range(n):  # moved inwards by the bevel
            a, b = edges[i - 1], edges[i]
            k = bevel / max(0.3, 1 + a[0] * b[0] + a[1] * b[1])
            inner.append((outline[i][0] - (a[0] + b[0]) * k, outline[i][1] - (a[1] + b[1]) * k))
        uv = lambda q: (q[0] * 0.6, q[1] * 0.6)
        for side in (-1, 1):
            face = (side, 0, 0)
            for i in range(1, n - 1):
                q = (inner[0], inner[i], inner[i + 1])
                self.triangle(material, [(x + side * half, y, z) for z, y in q], [face] * 3, [uv(p) for p in q])
            for i in range(n):
                j = (i + 1) % n
                e = (0, edges[i][1], edges[i][0])
                self.quad(material, [(x + side * half, inner[i][1], inner[i][0]), (x + side * half, inner[j][1], inner[j][0]),
                                     (x + side * (half - bevel), outline[j][1], outline[j][0]),
                                     (x + side * (half - bevel), outline[i][1], outline[i][0])],
                          [face, face, e, e], [uv(inner[i]), uv(inner[j]), uv(outline[j]), uv(outline[i])])
        for i in range(n):
            j = (i + 1) % n
            e = (0, edges[i][1], edges[i][0])
            w = half - bevel
            a, b = outline[i], outline[j]
            self.quad(material, [(x - w, a[1], a[0]), (x + w, a[1], a[0]), (x + w, b[1], b[0]), (x - w, b[1], b[0])],
                      [e] * 4, [(0, a[1]), (w, a[1]), (w, b[1] + 0.1), (0, b[1] + 0.1)])

    def write(self, name):
        data, views, accessors, primitives, materials, images = bytearray(), [], [], [], [], []

        def texture(file):
            if file not in images:
                images.append(file)
            return {"index": images.index(file)}

        for key, vertices in self.parts.items():
            attributes = {}
            for i, (semantic, size) in enumerate((("POSITION", 3), ("NORMAL", 3), ("TEXCOORD_0", 2))):
                views.append({"buffer": 0, "byteOffset": len(data), "byteLength": len(vertices) * size * 4, "target": 34962})
                accessor = {"bufferView": len(views) - 1, "componentType": 5126, "count": len(vertices), "type": f"VEC{size}"}
                if i == 0:
                    accessor["min"] = [min(v[0][k] for v in vertices) for k in range(3)]
                    accessor["max"] = [max(v[0][k] for v in vertices) for k in range(3)]
                accessors.append(accessor)
                attributes[semantic] = len(accessors) - 1
                for v in vertices:
                    data += struct.pack(f"<{size}f", *v[i])
            color, roughness, bumps = MATERIALS[key]
            pbr = {"metallicFactor": 0, "roughnessFactor": roughness}
            if color:
                pbr["baseColorFactor"] = [*color, 1]
            else:
                pbr["baseColorTexture"] = texture(key)
            materials.append({"name": f"MAT_Gate_{key}", "doubleSided": True, "normalTexture": texture(bumps),
                              "pbrMetallicRoughness": pbr})
            primitives.append({"attributes": attributes, "material": len(materials) - 1})
        (OUT / f"{name}.bin").write_bytes(data)
        (OUT / f"{name}.gltf").write_text(json.dumps({
            "asset": {"version": "2.0", "generator": "make_gate.py"}, "scene": 0, "scenes": [{"nodes": [0]}],
            "nodes": [{"mesh": 0, "name": name}], "meshes": [{"name": name, "primitives": primitives}],
            "materials": materials, "textures": [{"sampler": 0, "source": i} for i in range(len(images))],
            "images": [{"uri": f"textures/{f}.png", "mimeType": "image/png", "name": f"{f}.png"} for f in images],
            "samplers": [{"magFilter": 9729, "minFilter": 9987}], "accessors": accessors, "bufferViews": views,
            "buffers": [{"uri": f"{name}.bin", "byteLength": len(data)}]}, indent=1))
        print(name, sum(len(v) for v in self.parts.values()) // 3, "triangles")


def frame():
    m = Mesh()
    for z in (-1.62, 1.62):
        m.revolve(WOOD, 0, 0, z, [(0.38, -0.3), (0.38, 0.16), (0.34, 0.2), (0.34, 2.35)])
        m.revolve(MINT, 0, 2.3, z, [(0.34, 0), (0.42, 0.04), (0.44, 0.12), (0.42, 0.2), (0.3, 0.24)])
        m.revolve(BLUE, 0, 2.54, z, [(0, 0), (0.46, 0), (0.48, 0.05), (0.44, 0.12), (0.2, 0.56), (0.04, 0.9), (0, 0.92)])
        m.sphere(GOLD, 0, 3.5, z, 0.09)
    # The arch: toy blocks, alternately wood and pink.
    blocks, inner, outer = 9, HALF, HALF + 0.36
    for b in range(blocks):
        a0, a1 = (math.pi * (b + k) / blocks for k in (0.02, 0.98))
        ring = [(r * math.cos(a), SPRING + r * math.sin(a)) for r, a in
                ((inner, a0), (outer, a0), (outer, (a0 + a1) / 2), (outer, a1), (inner, a1))]
        m.slab(PINK if b % 2 == 0 else WOOD, ring, 0, 0.24, 0.035)
    m.write("PRP_Gate_Frame_01")


def door(name, sign):
    m = Mesh()
    planks, width = 4, HALF - 0.01
    top = lambda z: SPRING + math.sqrt(max(0.0, (HALF - 0.02) ** 2 - min(HALF - 0.02, abs(HALF - z)) ** 2))
    for i in range(planks):
        z0, z1 = width * i / planks + 0.005, width * (i + 1) / planks - 0.005
        arc = [z1 + (z0 - z1) * k / 6 for k in range(7)]
        m.slab(PINK, [(sign * z, y) for z, y in [(z0, 0.04), (z1, 0.04)] + [(z, top(z)) for z in arc]], 0, 0.05, 0.02)
    for y in (0.45, 1.45):
        m.slab(WOOD, [(sign * z, h) for z, h in ((0.05, y), (width - 0.05, y), (width - 0.05, y + 0.16), (0.05, y + 0.16))],
               0, 0.085, 0.025)
    for x in (-0.12, 0.12):
        m.sphere(GOLD, x, 1.02, sign * (width - 0.16), 0.075)
    m.write(name)


if __name__ == "__main__":
    frame()
    door("PRP_Gate_Door_L_01", 1)
    door("PRP_Gate_Door_R_01", -1)
