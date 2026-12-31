#!/usr/bin/env python3
"""Generates the word puzzle before the gate into ../models/world and puts it in the dream world's scene:
TER_Puzzle_Land_01 (the gate's island made longer, over the end of the bridge, with four holes in its path;
also its collider), PRP_Puzzle_Plate_01 (the floor of a hole), PRP_Puzzle_Lever_Base_01 / _Handle_01,
PRP_Puzzle_Box_M / _A (the letter on every side) and the sculpture behind it (make_mother.py). Standard library only; run it again after a change here.

    python3 game/tools/make_puzzle.py

The land's own space: +X along the lane, +Z toward the camera, the origin on the path at S0, at height TOP.
"""
import json
import math
import random
import struct
from pathlib import Path

import make_gate
import make_mother
from make_gate import BLUE, GOLD, MINT, OUT, PINK, WOOD, Mesh

GRASS, EARTH = "grass", "earth"
make_gate.MATERIALS.update({GRASS: (None, 0.95, "grass_n"), EARTH: (None, 0.95, "earth_n"),
                            "cloth_stripes_blue": (None, 0.93, "cloth_stripes_blue_n"),
                            "cloth_gingham_pink": (None, 0.93, "cloth_gingham_pink_n"),
                            "cloth_flowers_sage": (None, 0.93, "cloth_flowers_sage_n")})
SCENE = OUT.parent.parent / "scenes" / "dream_world.json"

S0, TOP = 66.0, 3.06              # where on the lane (path.lua), and the height of the land
ORIGIN, YAW = (6.744, -17.993), 53.13
START, END = -10.6, 10.0           # the land's ends along X
SLOTS = [-1.02, -0.34, 0.34, 1.02]
HOLE, DEPTH = 0.30, 0.72          # half width of a hole
RIM = 0.09                        # how far down its painted rim goes
PATH = 0.95                       # half width of the path
LEVER = -2.3
BRIDGE = 1.375                    # half width of the bridge the land covers
BOX = 0.9                         # scale of the boxes
BOXES = [("M", -4.5), ("M", -3.4), ("A", 2.7), ("A", 4.0)]


def smooth(a, b, x):
    t = min(1.0, max(0.0, (x - a) / (b - a)))
    return t * t * (3 - 2 * t)


def width(x, side):
    """Distance from the lane to the edge of the grass; side 1 = the camera's."""
    w = 1.45 + (3.0 if side > 0 else 3.4) * smooth(START + 1.2, -3.8, x)
    return w + (0.22 * math.sin(x * 1.1 + side) + 0.12 * math.sin(x * 2.3 + 2 * side)) * smooth(START, -6, x)


def height(x, z):
    h = -1.72 * (1 - smooth(START, -5.2, x))                   # up from the bridge
    off = smooth(PATH, PATH + 0.8, abs(z))
    return h - smooth(1.5, 2.4, abs(z)) * 0.17 * smooth(6.3, END - 0.5, x) + off * 0.05 * math.sin(x * 0.9) * math.sin(z * 1.3) * smooth(1.6, 3, abs(z))


def normal(x, z):
    e = 0.02
    n = ((height(x - e, z) - height(x + e, z)) / (2 * e), 1.0, (height(x, z - e) - height(x, z + e)) / (2 * e))
    d = math.sqrt(sum(c * c for c in n))
    return tuple(c / d for c in n)


def box(m, material, lo, hi, scale=0.6):
    for axis in range(3):
        u, v = (axis + 1) % 3, (axis + 2) % 3
        for side, at in ((-1, lo[axis]), (1, hi[axis])):
            p = []
            for a, b in ((lo[u], lo[v]), (hi[u], lo[v]), (hi[u], hi[v]), (lo[u], hi[v])):
                q = [0.0] * 3
                q[axis], q[u], q[v] = at, a, b
                p.append(tuple(q))
            n = [0.0] * 3
            n[axis] = side
            m.quad(material, p, [tuple(n)] * 4, [(q[u] * scale, q[v] * scale) for q in p])


def land():
    m = Mesh()
    rnd = random.Random(7)
    holes = [(c - HOLE, c + HOLE) for c in SLOTS]
    xs = {round(START + (END - START) * i / 60, 4) for i in range(61)}
    xs = {x for x in xs if not holes[0][0] - 0.1 < x < holes[-1][1] + 0.1} | {round(e, 4) for h in holes for e in h}
    xs = sorted(xs)
    inner = [-PATH, -HOLE, HOLE, PATH]

    def row(x):  # z of the grid's lines at x
        a, b = width(x, -1), width(x, 1)
        return [-PATH - (a - PATH) * k / 8 for k in range(8, 0, -1)] + inner + [PATH + (b - PATH) * k / 8 for k in range(1, 9)]

    for x0, x1 in zip(xs, xs[1:]):
        hole = any(a - 0.001 < (x0 + x1) / 2 < b for a, b in holes)
        r0, r1 = row(x0), row(x1)
        for k in range(len(r0) - 1):
            mid = (r0[k] + r0[k + 1]) / 2
            if hole and abs(mid) < HOLE:
                continue
            q = [(x0, r0[k]), (x1, r1[k]), (x1, r1[k + 1]), (x0, r0[k + 1])]
            m.quad(EARTH if abs(mid) < PATH else GRASS, [(x, height(x, z), z) for x, z in q],
                   [normal(x, z) for x, z in q], [(x / 3, z / 3) for x, z in q])

    # The holes: a painted rim and, from under it, wooden walls (in one plane they would flicker).
    for a, b in holes:
        for p, n in (([(a, -HOLE), (b, -HOLE)], (0, 0, 1)), ([(a, HOLE), (b, HOLE)], (0, 0, -1)),
                     ([(a, -HOLE), (a, HOLE)], (1, 0, 0)), ([(b, -HOLE), (b, HOLE)], (-1, 0, 0))):
            (xa, za), (xb, zb) = p
            m.quad(WOOD, [(xa, -RIM, za), (xb, -RIM, zb), (xb, -DEPTH, zb), (xa, -DEPTH, za)], [n] * 4,
                   [(0, 0), (0.4, 0), (0.4, 0.45), (0, 0.45)])
        m.quad(WOOD, [(a, -DEPTH, -HOLE), (b, -DEPTH, -HOLE), (b, -DEPTH, HOLE), (a, -DEPTH, HOLE)], [(0, 1, 0)] * 4,
               [(0, 0), (0.4, 0), (0.4, 0.4), (0, 0.4)])
    first, last, rim, up = holes[0][0], holes[-1][1], 0.08, 0.014
    for side in (-1, 1):
        z0, z1 = sorted((side * HOLE, side * (HOLE + rim)))
        box(m, MINT, (first - rim, -RIM, z0), (last + rim, up, z1))
    for x0, x1 in [(first - rim, first), (last, last + rim)] + [(a[1], b[0]) for a, b in zip(holes, holes[1:])]:
        box(m, MINT, (x0, -RIM, -HOLE), (x1, up, HOLE))

    # The edge: grass that hangs over, then a wall of planks. The outline runs around the land.
    front = [(x, width(x, 1)) for x in xs]
    back = [(x, -width(x, -1)) for x in reversed(xs)]
    outline = []
    for ring in (front, back):
        for a, b in zip(ring, ring[1:]):
            n = max(1, round(math.dist(a, b) / 0.3))
            outline += [(a[0] + (b[0] - a[0]) * i / n, a[1] + (b[1] - a[1]) * i / n) for i in range(n)]
        outline.append(ring[-1])
    count = len(outline)
    out = []
    for i in range(count):
        a, b = outline[i - 1], outline[(i + 1) % count]
        d = math.dist(a, b)
        out.append((-(b[1] - a[1]) / d, (b[0] - a[0]) / d))
    length = [0.0]
    for i in range(count):
        length.append(length[-1] + math.dist(outline[i], outline[(i + 1) % count]))

    def lip(i):
        (x, z), (ox, oz) = outline[i % count], out[i % count]
        hang = 0.62 + 0.12 * math.sin(length[i % count] * 1.9) + 0.07 * math.sin(length[i % count] * 4.7)
        points = []
        for o, y in ((0, 0), (0.2, -0.05), (0.34, -0.18), (0.4, -0.36), (0.38, -hang), (0.1, -hang - 0.05)):
            points.append((x + ox * o, height(x, z) + y, z + oz * o))
        tilt = [(0.1, 1), (0.4, 0.9), (0.8, 0.6), (1, 0.15), (1, -0.1), (0.1, -1)]
        return points, [(ox * t / math.hypot(t, u), u / math.hypot(t, u), oz * t / math.hypot(t, u)) for t, u in tilt]

    def edge(i, o, top):  # on the wall, o outside the outline
        (x, z), (ox, oz) = outline[i % count], out[i % count]
        return x + ox * o, height(x, z) - 0.3 if top else -14, z + oz * o

    down = [0, 0.2, 0.4, 0.6, 0.9, 1.2]
    for i in range(count):
        (p, n), (q, k) = lip(i), lip(i + 1)
        for j in range(5):
            u0, u1 = length[i] / 3, length[i + 1] / 3
            m.quad(GRASS, [p[j], q[j], q[j + 1], p[j + 1]], [n[j], k[j], k[j + 1], n[j + 1]],
                   [(u0, down[j] / 3), (u1, down[j] / 3), (u1, down[j + 1] / 3), (u0, down[j + 1] / 3)])
    planks, i = [], 0
    while i < count:  # one plank: flat, a little in or out
        j = min(count, i + rnd.choice((3, 4, 5)))
        a, b = outline[i], outline[j % count]
        o, o2, u = rnd.uniform(-0.1, 0.16), rnd.uniform(-0.5, -0.2), rnd.random()
        # Beside the bridge the planks stay clear of its walls: crossing them they would flicker.
        if min(a[0], b[0]) > START + 0.01:
            clear = BRIDGE + 0.12 - min(abs(a[1]), abs(b[1]))
            o, o2 = max(o, clear), max(o2, clear)
        planks.append((i, j % count, o, o2))

        d = math.dist(a, b)
        n = (-(b[1] - a[1]) / d, 0, (b[0] - a[0]) / d)
        quad = [edge(i, o, True), edge(j, o, True), edge(j, o2, False), edge(i, o2, False)]
        m.quad(WOOD, quad, [n] * 4, [(u, 0), (u + d * 0.4, 0), (u + d * 0.4, 5), (u, 5)])
        i = j
    # The step between two planks: one face for both, turned away from the one that sticks out.
    for (i, _, o, o2), (_, _, before, before2) in zip(planks, planks[-1:] + planks[:-1]):
        ox, oz = out[i]
        s = 1 if before + before2 > o + o2 else -1
        side = (oz * s, 0, -ox * s)
        m.quad(WOOD, [edge(i, before, True), edge(i, o, True), edge(i, o2, False), edge(i, before2, False)], [side] * 4,
               [(0, 0), (0.1, 0), (0.1, 5), (0, 5)])
    # Cloths on the camera's side, like on the other islands.
    for cloth, x, w, y, h in (("cloth_stripes_blue", -3.6, 1.1, -1.3, 1.5), ("cloth_gingham_pink", -0.6, 1.5, -1.6, 2.0),
                              ("cloth_flowers_sage", 2.6, 1.0, -1.2, 1.7)):
        za, zb = width(x, 1) + 0.24, width(x + w, 1) + 0.24
        m.quad(cloth, [(x, y, za), (x + w, y, zb), (x + w, y - h, zb), (x, y - h, za)], [(0, 0, 1)] * 4,
               [(0, 0), (w, 0), (w, h), (0, h)])
    m.write("TER_Puzzle_Land_01")


def plate():
    m = Mesh()
    r = HOLE - 0.008
    box(m, BLUE, (-r, -0.1, -r), (r, 0, r))
    m.write("PRP_Puzzle_Plate_01")


def lever():
    m = Mesh()
    m.revolve(WOOD, 0, 0, 0, [(0.26, -0.05), (0.26, 0.07), (0.23, 0.1), (0, 0.1)])
    m.revolve(PINK, 0, 0.1, 0, [(0.16, 0), (0.16, 0.05), (0.11, 0.11), (0, 0.13)])
    m.write("PRP_Puzzle_Lever_Base_01")
    m = Mesh()  # turns around the origin
    m.revolve(WOOD, 0, 0, 0, [(0.035, 0), (0.028, 0.62), (0, 0.62)], 16)
    m.sphere(GOLD, 0, 0.66, 0, 0.085)
    m.write("PRP_Puzzle_Lever_Handle_01")


LETTERS = {  # convex strokes, in a square from -1 to 1
    "M": [[(-1, -1), (-0.62, -1), (-0.62, 1), (-1, 1)], [(0.62, -1), (1, -1), (1, 1), (0.62, 1)],
          [(-0.62, 1), (-0.62, 0.38), (0, -0.55), (0, 0.08)], [(0.62, 1), (0.62, 0.38), (0, -0.55), (0, 0.08)]],
    "A": [[(-1, -1), (-0.58, -1), (0.0, 0.62), (0.0, 1), (-0.24, 1)], [(1, -1), (0.58, -1), (0.0, 0.62), (0.0, 1), (0.24, 1)],
          [(-0.45, -0.5), (0.45, -0.5), (0.32, -0.12), (-0.32, -0.12)]],
}


def letter_box(letter, paint):
    m = Mesh()
    source = json.loads((OUT / "PRP_Block_Letter_A.gltf").read_text())   # its wooden block, without the letters
    data = (OUT / "PRP_Block_Letter_A.bin").read_bytes()
    primitive = source["meshes"][0]["primitives"][0]

    def read(index, form, size):
        a = source["accessors"][index]
        start = source["bufferViews"][a["bufferView"]].get("byteOffset", 0)
        return [struct.unpack_from(form, data, start + i * size) for i in range(a["count"])]

    at = primitive["attributes"]
    position, normals, uvs = read(at["POSITION"], "<3f", 12), read(at["NORMAL"], "<3f", 12), read(at["TEXCOORD_0"], "<2f", 8)
    index = [i[0] for i in read(primitive["indices"], "<H", 2)]
    m.parts[WOOD] = [(position[i], normals[i], uvs[i]) for i in index]
    half, middle, size = 0.309, 0.315, 0.165
    # Of each side: where a letter's x, its y and its front point. The top reads from the camera's side.
    for right, up, front in (((1, 0, 0), (0, 1, 0), (0, 0, 1)), ((-1, 0, 0), (0, 1, 0), (0, 0, -1)),
                             ((0, 0, -1), (0, 1, 0), (1, 0, 0)), ((0, 0, 1), (0, 1, 0), (-1, 0, 0)),
                             ((1, 0, 0), (0, 0, -1), (0, 1, 0))):
        def point(p, depth):
            c = [right[i] * p[0] * size + up[i] * p[1] * size + front[i] * depth for i in range(3)]
            return c[0], c[1] + (0.3 if front[1] else middle), c[2]
        for stroke in LETTERS[letter]:
            for i in range(1, len(stroke) - 1):
                m.triangle(paint, [point(stroke[k], half) for k in (0, i, i + 1)], [front] * 3, [stroke[k] for k in (0, i, i + 1)])
            cx, cy = (sum(p[i] for p in stroke) / len(stroke) for i in (0, 1))
            for a, b in zip(stroke, stroke[1:] + stroke[:1]):
                nx, ny = b[1] - a[1], a[0] - b[0]
                if nx * ((a[0] + b[0]) / 2 - cx) + ny * ((a[1] + b[1]) / 2 - cy) < 0:
                    nx, ny = -nx, -ny
                d = math.hypot(nx, ny)
                n = tuple((right[i] * nx + up[i] * ny) / d for i in range(3))
                m.quad(paint, [point(a, half), point(b, half), point(b, half - 0.03), point(a, half - 0.03)], [n] * 4,
                       [a, b, b, a])
    m.write(f"PRP_Puzzle_Box_{letter}")


def place():
    """The puzzle's entities, just before "game" in the scene; the ones of an earlier run are replaced."""
    text = SCENE.read_text()
    scene = json.loads(text)
    a = math.radians(YAW)

    def at(x, y, z):
        return [round(ORIGIN[0] + x * math.cos(a) + z * math.sin(a), 3), round(TOP + y, 3),
                round(ORIGIN[1] - x * math.sin(a) + z * math.cos(a), 3)]

    def entity(name, model, x, y, z, **more):
        e = {"id": name, "transform": {"position": at(x, y, z), "rotation": [0, YAW, 0]}}
        if model:
            e["mesh_renderer"] = {"model": f"models/world/{model}.gltf", "casts_shadows": True}
        e.update(more)
        return e

    lever_z = -0.75
    new = [entity("puzzle_land", "TER_Puzzle_Land_01", 0, 0, 0, collider={"shape": "mesh"})]
    for i, x in enumerate(SLOTS, 1):
        new.append(entity(f"puzzle_plate_{i}", "PRP_Puzzle_Plate_01", x, -0.04, 0))
        new.append(entity(f"puzzle_plate_{i}_body", None, x, -0.036, 0, collider={"shape": "box", "size": [0.68, 0.1, 0.76]}))
    for i, (letter, x) in enumerate(BOXES, 1):
        new.append(entity(f"puzzle_box_{i}", f"PRP_Puzzle_Box_{letter}", x, 0, 0))
        new[-1]["transform"]["scale"] = [BOX] * 3
        new.append(entity(f"puzzle_box_{i}_body", None, x, 0.275, 0, collider={"shape": "box", "size": [0.56, 0.55, 0.56]}))
    new.append(entity("puzzle_lever", "PRP_Puzzle_Lever_Base_01", LEVER, 0, lever_z))
    new.append(entity("puzzle_lever_handle", "PRP_Puzzle_Lever_Handle_01", LEVER, 0.16, lever_z))
    new[-1]["transform"]["rotation"] = [0, YAW, 35]
    # The sculpture of a mother with her baby, behind the holes: what the word says.
    new.append({"id": "puzzle_mother", "transform": {"position": [round(make_mother.LEFT[0], 3), TOP, round(make_mother.LEFT[1], 3)],
                                                     "rotation": [0, round(make_mother.YAW, 2), 0]},
                "mesh_renderer": {"model": "models/world/PRP_Puzzle_Mother_01.gltf", "casts_shadows": True}})
    new.append({"id": "puzzle", "script": {"path": "scripts/puzzle.lua", "properties": {
        "path": "world_path", "word": "MAMA", "letters": [b[0] for b in BOXES], "gate": "gate", "ground": TOP,
        "slots": [round(S0 + x, 3) for x in SLOTS], "lever": S0 + LEVER, "first": S0 - 5.0, "last": S0 + 8.0,
        "push_speed": 0.6,
        "view": {"from": 56.5, "full_from": 61.5, "full_to": 72.5, "to": 77.0, "centre": S0, "pull": 0.55,
                 "yaw": 45, "distance": 1.35, "tilt": -11, "rise": 1.5}}}})
    entities = [e for e in scene["entities"] if not e["id"].startswith("puzzle")]
    i = next(i for i, e in enumerate(entities) if e["id"] == "game")
    scene["entities"] = entities[:i] + new + entities[i:]
    SCENE.write_text(json.dumps(scene, indent=1) + ("\n" if text.endswith("\n") else ""))


if __name__ == "__main__":
    land()
    plate()
    lever()
    letter_box("M", BLUE)
    letter_box("A", PINK)
    make_mother.make()
    place()
