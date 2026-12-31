#!/usr/bin/env python3
"""Generates the wire sculpture behind the word puzzle into ../models/world: PRP_Puzzle_Mother_01, a mother
with her baby in her arms on a garden fence with flowers. Its shapes are traced from a concept picture (a
screenshot of the puzzle with the sculpture painted in): points are the picture's pixels, brought into the
world through the camera of that screenshot, so it stands where it was painted. Standard library only.

    python3 game/tools/make_mother.py     (then make_puzzle.py, which places it)

The model's space: +X along the fence, +Z toward the camera, the origin on the ground at its left post.
"""
import json
import math
import random
import struct

import make_gate
from make_gate import BLUE, GOLD, PINK, Mesh

WIRE, HAIR, VINE, CORAL, LILAC = "wire", "hair", "vine", "coral", "lilac"
make_gate.MATERIALS.update({
    WIRE: ((0.56, 0.33, 0.36), 0.36, "paint_n"), HAIR: ((0.58, 0.35, 0.48), 0.36, "paint_n"), VINE: ((0.19, 0.30, 0.55), 0.6, "paint_n"),
    CORAL: ((0.85, 0.36, 0.22), 0.6, "paint_n"), LILAC: ((0.58, 0.27, 0.62), 0.6, "paint_n")})

NAME = "PRP_Puzzle_Mother_01"
GROUND = 3.06
SIZE, FOV, EYE, PITCH, TURN = (1344, 762), 44, (12.128, 6.8634, -11.092), -20, 45   # the picture's camera
FLAT = 0.62                       # thickness of the figures against their real depth


# --- From the picture to the model ---------------------------------------------------------------------

def ray(px, py):
    t, p = math.radians(TURN), math.radians(PITCH)
    k = math.tan(math.radians(FOV / 2))
    x, y = (2 * px / SIZE[0] - 1) * k * SIZE[0] / SIZE[1], (1 - 2 * py / SIZE[1]) * k
    forward = (-math.sin(t) * math.cos(p), math.sin(p), -math.cos(t) * math.cos(p))
    right = (math.cos(t), 0, -math.sin(t))
    up = (math.sin(t) * math.sin(p), math.cos(p), math.cos(t) * math.sin(p))
    return [forward[i] + right[i] * x + up[i] * y for i in range(3)]


def on_ground(px, py):
    d = ray(px, py)
    t = (GROUND - EYE[1]) / d[1]
    return EYE[0] + d[0] * t, EYE[2] + d[2] * t


LEFT, RIGHT = on_ground(418, 412), on_ground(957, 383)      # the feet of the posts
LENGTH = math.dist(LEFT, RIGHT)
ALONG = ((RIGHT[0] - LEFT[0]) / LENGTH, (RIGHT[1] - LEFT[1]) / LENGTH)
YAW = math.degrees(math.atan2(-ALONG[1], ALONG[0]))


def flat(px, py):
    """The point of the fence's upright plane at a pixel: along it, height."""
    d = ray(px, py)
    n = (-ALONG[1], ALONG[0])
    t = ((LEFT[0] - EYE[0]) * n[0] + (LEFT[1] - EYE[2]) * n[1]) / (d[0] * n[0] + d[2] * n[1])
    x, z = EYE[0] + d[0] * t - LEFT[0], EYE[2] + d[2] * t - LEFT[1]
    return x * ALONG[0] + z * ALONG[1], EYE[1] + d[1] * t - GROUND


def f(x, y):  # figures: traced on a crop at (555, 112), 4 times enlarged
    return flat(555 + x / 4, 112 + y / 4)


def g(x, y):  # fence: a crop at (385, 250), 3 times enlarged
    return flat(385 + x / 3, 250 + y / 3)


PX = math.dist(f(500, 600), f(600, 600)) / 100        # metres of a pixel of the figures' crop


# --- Wires ---------------------------------------------------------------------------------------------

def spline(points, n):
    """n points between each two, on a Catmull-Rom curve (any number of coordinates)."""
    out = []
    for i in range(len(points) - 1):
        a, b, c, d = points[max(0, i - 1)], points[i], points[i + 1], points[min(len(points) - 1, i + 2)]
        for k in range(n):
            t = k / n
            out.append(tuple(0.5 * (2 * q + (r - p) * t + (2 * p - 5 * q + 4 * r - s) * t * t + (3 * q - p - 3 * r + s) * t ** 3)
                             for p, q, r, s in zip(a, b, c, d)))
    return out + [tuple(points[-1])]


def unit(v):
    d = math.sqrt(sum(c * c for c in v)) or 1.0
    return tuple(c / d for c in v)


def cross(a, b):
    return a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0]


def tube(m, material, points, radius, sides=4, closed=False):
    points = [p for i, p in enumerate(points) if i == 0 or math.dist(p, points[i - 1]) > 1e-4]
    n = len(points)
    if n < 2:
        return
    radii = radius if callable(radius) else lambda t: radius
    rings, side = [], None
    for i, p in enumerate(points):
        a = points[i - 1] if i or closed else p
        b = points[(i + 1) % n] if i < n - 1 or closed else p
        d = unit([b[k] - a[k] for k in range(3)])
        if side is None:
            side = unit(cross(d, (0, 0, 1) if abs(d[2]) < 0.9 else (0, 1, 0)))
        dot = sum(side[k] * d[k] for k in range(3))
        side = unit([side[k] - d[k] * dot for k in range(3)])
        up = cross(d, side)
        ring = []
        for s in range(sides):
            c, e = math.cos(2 * math.pi * s / sides), math.sin(2 * math.pi * s / sides)
            normal = tuple(side[k] * c + up[k] * e for k in range(3))
            r = radii(i / (n - 1))
            ring.append((tuple(p[k] + normal[k] * r for k in range(3)), normal))
        rings.append(ring)
    if closed:
        rings.append(rings[0])
    for i, (a, b) in enumerate(zip(rings, rings[1:])):
        v0, v1 = i % 2 * 0.1, (i + 1) % 2 * 0.1      # back and forth, so neighbours share their vertices
        for s in range(sides):
            q = (a[s], a[(s + 1) % sides], b[(s + 1) % sides], b[s])
            u0, u1 = s * 0.1, (s + 1) * 0.1
            m.quad(material, [v[0] for v in q], [v[1] for v in q], [(u0, v0), (u1, v0), (u1, v1), (u0, v1)])


FILLED = []   # the figures' silhouettes, as quads in the fence's plane


def body(m, sections, around, rings, wire=0.0062, z=0.0, solid=True):
    """A figure's part as a net. A section: the pixels of its two sides in the picture (back, front), its half
    depth in pixels, and optionally how much of its front is a narrow ridge (nose, lips)."""
    rows = [(*a, *b, *(rest + [0])[:2]) for a, b, *rest in sections]
    fine = spline(rows, 4)

    def point(row, angle):
        ax, ay, bx, by, depth, ridge = row
        wide = math.hypot(bx - ax, by - ay) or 1.0
        k = ridge / wide
        c = math.cos(angle)
        t = 0.5 * (1 - k) * (1 + c) + k * math.exp(-(math.remainder(angle, 2 * math.pi) / 0.3) ** 2)
        x, y = f(ax + (bx - ax) * t, ay + (by - ay) * t)
        return x, y, (z + math.sin(angle) * depth) * PX * FLAT

    for k in range(around):
        a = 2 * math.pi * k / around
        edge = k == 0 or 2 * k == around
        tube(m, WIRE, [point(r, a) for r in fine], wire * (1.35 if edge else 1))
    for i in range(rings + 1):
        row = fine[round(i * (len(fine) - 1) / rings)]
        tube(m, WIRE, [point(row, 2 * math.pi * k / 20) for k in range(20)], wire * 0.9, closed=True)
    if solid:
        for a, b in zip(fine, fine[1:]):
            FILLED.append([f(a[0], a[1]), f(a[2], a[3]), f(b[2], b[3]), f(b[0], b[1])])


def strand(m, points, z, radius=0.0085, side=(1, -1)):
    """A lock of hair: pixels, each with its own depth if it has a third number."""
    for s in side:
        curve = spline([(p[0], p[1], p[2] if len(p) > 2 else z) for p in points], 6)
        tube(m, HAIR, [(*f(x, y), s * d * PX * FLAT) for x, y, d in curve], lambda t: radius * (1 - 0.55 * t))


def inside(x, y):
    for q in FILLED:
        hit = False
        for (x0, y0), (x1, y1) in zip(q, q[1:] + q[:1]):
            if (y0 > y) != (y1 > y) and x < x0 + (y - y0) / (y1 - y0) * (x1 - x0):
                hit = not hit
        if hit:
            return True
    return False


# --- The figures ---------------------------------------------------------------------------------------

def mother(m):
    body(m, [((395, 1128), (500, 1138), 60), ((325, 1060), (485, 1075), 130), ((250, 940), (520, 965), 165),
             ((208, 835), (588, 868), 185), ((182, 745), (545, 775), 200), ((165, 660), (455, 690), 205),
             ((178, 580), (415, 620), 170), ((215, 500), (412, 565), 115), ((262, 425), (440, 510), 100),
             ((298, 355), (490, 488), 108), ((312, 290), (535, 425), 122), ((324, 240), (560, 350), 135)], 20, 18)
    body(m, [((500, 525), (555, 580), 26), ((488, 505), (596, 562), 58, 14), ((484, 490), (588, 552), 72, 8),
             ((478, 478), (612, 548), 82, 16), ((470, 462), (606, 535), 92, 10), ((464, 450), (640, 534), 100, 20),
             ((455, 432), (640, 518), 110, 14), ((440, 412), (690, 520), 118, 46), ((420, 385), (700, 480), 128, 34),
             ((390, 340), (708, 430), 142, 16), ((352, 292), (752, 375), 156, 8), ((325, 235), (795, 300), 168),
             ((332, 180), (802, 220), 168), ((372, 122), (770, 145), 152), ((435, 80), (708, 88), 122),
             ((510, 54), (640, 58), 70), ((570, 47), (592, 47), 10)], 22, 17)
    for z in (1, -1):   # her arms: from the shoulder, round the elbow, to the hand under the baby's head
        body(m, [((235, 575), (345, 580), 25), ((190, 680), (385, 680), 62), ((205, 810), (405, 800), 68),
                 ((255, 945), (432, 900), 68), ((320, 1060), (450, 965), 68), ((410, 1132), (475, 992), 68),
                 ((530, 1138), (560, 984), 64), ((690, 1098), (700, 948), 58), ((825, 1020), (800, 912), 48),
                 ((920, 940), (872, 872), 40), ((1005, 868), (925, 815), 44), ((1052, 790), (985, 778), 34),
                 ((1066, 725), (1030, 722), 16)], 12 if z > 0 else 6, 19 if z > 0 else 10, z=150 * z)
    # Fingers around the baby's head.
    for i in range(4):
        strand(m, [(900 + 12 * i, 868 - 6 * i, 175), (962 + 12 * i, 812 - 10 * i, 172), (1012 + 8 * i, 755 - 16 * i, 140),
                   (1030 + 7 * i, 690 - 14 * i, 96)], 0, 0.011)

    # The hair's edge around her face, and the fringe that falls over the forehead.
    for i in range(5):
        o = i * 10
        strand(m, [(485 - o, 492 - o, 112), (482 - o, 425 - o, 130), (508 - o, 362 - o, 146), (565, 328 - o, 160),
                   (650, 316 - o, 168), (738, 286 - o, 158), (792, 236 - o, 122)], 0)
    for i in range(6):
        o = i * 13
        strand(m, [(560 + o, 120 - o * 0.7, 150 - i * 6), (690 + o * 0.9, 150 - o * 0.7, 140 - i * 6), (782 + o * 0.35, 215 - o * 0.7, 110 - i * 5),
                   (862 - o * 0.7, 300 + o * 0.2, 86 - i * 4), (852 - o, 380 + o * 0.2, 70 - i * 4), (735 + o * 0.6, 446 - o * 0.5, 80 - i * 3)], 0)
    # The locks down her back.
    for i in range(7):
        o, d = i * 14, 20 + i * 17
        strand(m, [(318 + o * 0.4, 330 + o * 0.5, d), (210 + o, 398 + o * 0.5, d + 6), (152 + o, 455 + o * 0.4, d + 8),
                   (85 + o, 545, d + 10), (118 + o, 612, d + 8), (62 + o, 690, d + 8), (66 + o, 760, d + 6),
                   (160 + o * 0.4, 800, d), (184 - o * 0.2, 846, d * 0.8), (138, 886 - o * 0.35, d * 0.6), (82 + o * 0.3, 868 - o * 0.2, d * 0.5), (84 + o * 0.35, 838 + o * 0.15, d * 0.4)], 0)
    for points in ([(322, 262), (262, 338), (190, 362), (147, 337)], [(318, 330), (232, 366), (168, 372), (136, 414)],
                   [(300, 372), (190, 392), (150, 440), (160, 482)], [(205, 455), (150, 500), (112, 498), (102, 462)],
                   [(165, 640), (190, 700), (150, 760), (190, 822)]):
        strand(m, points, 30)


def baby(m):
    body(m, [((885, 865), (792, 800), 45), ((948, 852), (764, 782), 68, 12), ((985, 822), (762, 762), 82, 6),
             ((1000, 806), (744, 748), 90, 14), ((1010, 795), (756, 733), 94, 8), ((1020, 782), (744, 716), 98, 14),
             ((1032, 760), (760, 700), 102, 8), ((1044, 735), (762, 678), 106, 22), ((1052, 705), (790, 660), 108, 8),
             ((1040, 655), (816, 625), 104), ((1000, 612), (850, 598), 78), ((935, 586), (900, 584), 14)], 18, 13, 0.0056)
    body(m, [((872, 892), (802, 790), 50), ((785, 925), (738, 795), 78), ((702, 952), (660, 822), 84),
             ((622, 975), (590, 862), 76), ((545, 990), (520, 925), 58), ((482, 990), (470, 962), 30)], 14, 9, 0.0056)
    # The arm it lifts to her, with a little fist.
    body(m, [((745, 905), (755, 835), 26), ((680, 898), (712, 832), 30), ((638, 862), (692, 812), 30),
             ((626, 795), (690, 785), 28), ((630, 735), (684, 738), 24), ((620, 704), (694, 712), 34),
             ((622, 682), (704, 690), 34), ((648, 664), (692, 668), 16)], 8, 10, 0.0056, z=62, solid=False)
    for i in range(4):
        x, z = 658 + i * 9, 40 + i * 14
        strand(m, [(x, 700, z), (x + 2, 674, z), (x + 14, 668 + 3 * i, z), (x + 20, 688 + 3 * i, z), (x + 8, 704, z)], 0, 0.0085, (1,))


# --- The fence -----------------------------------------------------------------------------------------

def fence(m):
    left = spline([g(*p) for p in ((75, 165), (150, 165), (250, 125), (340, 85), (430, 72), (505, 86), (575, 115), (640, 150))], 8)
    right = spline([g(*p) for p in ((1230, 140), (1300, 95), (1370, 60), (1450, 45), (1530, 55), (1600, 90), (1650, 110), (1735, 117))], 8)
    low = 0.13
    for x in (0.0, LENGTH):
        top = (left[0] if x == 0 else right[-1])[1]
        m.revolve(WIRE, x, 0, 0, [(0.085, -0.15), (0.085, 0.03), (0.07, 0.06), (0.066, top + 0.05), (0.095, top + 0.07),
                                  (0.095, top + 0.1), (0.06, top + 0.12), (0.09, top + 0.15), (0.06, top + 0.17)], 16)
        m.sphere(WIRE, x, top + 0.24, 0, 0.095)

    def top_at(x):
        for curve in (left, right):
            for a, b in zip(curve, curve[1:]):
                if a[0] <= x <= b[0]:
                    return a[1] + (b[1] - a[1]) * (x - a[0]) / (b[0] - a[0])
        return 0.9   # behind the figures

    def runs(points, radius, z=0.0):
        run = []
        for p in points + [None]:
            if p and 0 < p[0] < LENGTH and low <= p[1] <= top_at(p[0]) and not inside(*p):
                run.append((p[0], p[1], z))
            else:
                if len(run) > 2:
                    tube(m, WIRE, [run[0], run[-1]] if radius < 0.02 else run, radius, 6)
                run = []

    for curve in (left, right):
        runs([(x, y - 1e-6) for x, y in curve], 0.028)
    runs([(LENGTH * i / 200, low) for i in range(201)], 0.022)
    step = 0.31
    for i in range(-8, int(LENGTH / step) + 9):
        for slope in (1, -1):
            x0 = i * step if slope > 0 else i * step + 0.1
            runs([(x0 + slope * k * 0.012, low + k * 0.0135) for k in range(170)], 0.0105, 0.012 * slope)

    def vine(*points):
        tube(m, VINE, [(x, y, 0.04 + 0.02 * math.sin(i)) for i, (x, y) in enumerate(spline([g(*p) for p in points], 6))],
             lambda t: 0.011 * (1 - 0.5 * t))

    for points in (((180, 425), (150, 340), (180, 260), (160, 200)), ((180, 425), (225, 370), (215, 300), (180, 250), (105, 265)),
                   ((180, 425), (290, 410), (300, 370), (255, 300), (275, 200), (320, 165)), ((130, 380), (180, 425), (130, 415)),
                   ((180, 425), (240, 412), (230, 392)), ((408, 170), (415, 230), (450, 275), (505, 285)),
                   ((408, 170), (440, 235), (495, 245)), ((350, 385), (400, 365), (430, 325), (505, 325)),
                   ((1415, 180), (1415, 235), (1370, 262), (1330, 262)), ((1415, 185), (1480, 200), (1530, 178)),
                   ((1530, 118), (1580, 130), (1602, 200)), ((1302, 330), (1275, 312), (1300, 290), (1390, 265)),
                   ((1302, 330), (1350, 362), (1450, 365)), ((1630, 340), (1625, 280), (1650, 235), (1672, 265)),
                   ((1630, 340), (1580, 325), (1550, 340), (1510, 325)), ((1630, 340), (1670, 372)), ((1630, 340), (1600, 365)),
                   ((1405, 325), (1470, 310), (1505, 300), (1560, 250))):
        vine(*points)

    def flower(x, y, r, petals, material, heart=GOLD, thin=0.45):
        cx, cy = g(x, y)
        r *= 0.3 * PX * 4
        turn = random.random()
        for k in range(petals):
            a = 2 * math.pi * (k + turn) / petals
            ring = []
            for j in range(8):
                b = 2 * math.pi * j / 8
                u, v = r * (0.6 + 0.42 * math.cos(b)), r * thin * math.sin(b)
                ring.append((u * math.cos(a) - v * math.sin(a), cy + u * math.sin(a) + v * math.cos(a)))
            # slab() makes plates across X: turned here to face the camera
            part = Mesh()
            part.slab(material, ring, 0, 0.012, 0.006)
            for p, n, uv in part.parts[material]:
                m.parts.setdefault(material, []).append(((cx + p[2], p[1], 0.07 - p[0]), (n[2], n[1], -n[0]), uv))
        m.sphere(heart, cx, cy, 0.075, r * 0.27)

    for x, y, r, petals, material in (
            (320, 165, 34, 9, CORAL), (408, 170, 36, 9, BLUE), (183, 240, 28, 5, CORAL), (180, 264, 18, 5, LILAC),
            (337, 258, 27, 5, PINK), (292, 297, 24, 5, CORAL), (213, 302, 24, 5, CORAL), (420, 324, 20, 5, PINK),
            (503, 325, 28, 6, PINK), (300, 370, 24, 5, CORAL), (372, 346, 18, 5, PINK), (493, 245, 15, 5, CORAL),
            (180, 425, 24, 7, BLUE), (1415, 175, 34, 7, LILAC), (1530, 115, 20, 5, LILAC), (1640, 180, 30, 6, PINK),
            (1478, 243, 25, 5, CORAL), (1560, 250, 22, 6, LILAC), (1405, 325, 34, 6, CORAL), (1302, 330, 25, 5, PINK),
            (1503, 298, 18, 5, CORAL), (1553, 320, 18, 5, CORAL), (1630, 340, 30, 7, BLUE), (1668, 222, 16, 5, PINK)):
        flower(x, y, r, petals, material, thin=0.3 if petals > 6 else 0.45)


def share_vertices():
    """Writes the model again with indices: a quarter of the size."""
    file = make_gate.OUT / f"{NAME}.gltf"
    scene, data = json.loads(file.read_text()), (make_gate.OUT / f"{NAME}.bin").read_bytes()
    old, accessors, views, out = scene["accessors"], [], [], bytearray()

    def add(blob, kind, component, count, target, **more):
        views.append({"buffer": 0, "byteOffset": len(out), "byteLength": len(blob), "target": target})
        accessors.append({"bufferView": len(views) - 1, "componentType": component, "count": count, "type": kind, **more})
        out.extend(blob)
        return len(accessors) - 1

    for primitive in scene["meshes"][0]["primitives"]:
        names = ("POSITION", "NORMAL", "TEXCOORD_0")
        index = [primitive["attributes"][n] for n in names]
        starts = [scene["bufferViews"][old[i]["bufferView"]]["byteOffset"] for i in index]
        seen, order = {}, []
        for v in range(old[index[0]]["count"]):
            key = tuple(data[s + v * w:s + (v + 1) * w] for s, w in zip(starts, (12, 12, 8)))
            order.append(seen.setdefault(key, len(seen)))
        for k, name in enumerate(names):
            more = {n: old[index[0]][n] for n in ("min", "max")} if k == 0 else {}
            primitive["attributes"][name] = add(b"".join(v[k] for v in seen), old[index[k]]["type"], 5126, len(seen), 34962, **more)
        primitive["indices"] = add(struct.pack(f"<{len(order)}I", *order), "SCALAR", 5125, len(order), 34963)
    scene["accessors"], scene["bufferViews"], scene["buffers"][0]["byteLength"] = accessors, views, len(out)
    file.write_text(json.dumps(scene, indent=1))
    (make_gate.OUT / f"{NAME}.bin").write_bytes(out)


def make():
    random.seed(4)
    m = Mesh()
    mother(m)
    baby(m)
    fence(m)
    m.write(NAME)
    share_vertices()


if __name__ == "__main__":
    make()
    print("at", [round(c, 3) for c in LEFT], "yaw", round(YAW, 2), "length", round(LENGTH, 2))
