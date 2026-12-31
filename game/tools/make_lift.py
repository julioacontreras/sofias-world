#!/usr/bin/env python3
"""Generates the puzzle for two after the bear's wall into ../models/world and puts it in the dream world's scene:
PRP_Lift_Block_01 (a block of big toy bricks across the path, too high for the bear, with a tunnel only the
girl fits into and steps down behind it), PRP_Lift_Tower_Bear_01 / _Girl_01 (the two lifts, brick towers that wait in
the ground: he sits on the one in front, she stands with the lever on the one inside) and PRP_Hurdle_01, a low wall
before it to practise the bear's jump. scripts/lift.lua runs it. Standard library only.

    python3 game/tools/make_lift.py

The block's own space, in studs: i along the lane from its front, k toward the camera, rows upward.
"""
import json
import math
import random
import re

import make_gate
import make_puzzle  # noqa: F401  (its materials)
from make_bear_wall import BEVEL, BLUE, GAP, HEIGHT, MINT, PINK, RADIUS, STUD, TIP, YELLOW
from make_gate import OUT, Mesh

SCENE = OUT.parent.parent / "scenes" / "dream_world.json"
S0 = 118.5                        # the middle of the block on the lane (path.lua)
LONG, WIDE, ROWS = 12, 8, 7       # studs, studs, rows
TUNNEL = 3                        # rows high
SHAFT = range(7, 10)              # studs along the block where the girl's lift goes up
BACK = 2                          # studs of wall behind the tunnel
PILLARS = (0, 3, 6)               # studs along; between them the tunnel is open toward the camera
STEP = 2                          # studs, of the steps behind it
PAD = 5                           # studs along, of the bear's lift
FRONT = -LONG * STUD / 2
TOP = ROWS * HEIGHT
FEET = 0.07                       # colliders end this much above the bricks, almost at the top of the studs
REST = 0.075                      # the lifts' tops above the ground while they wait
HURDLE, LOW = 110.5, 107.0        # on the lane: the practice wall and the low wall of cubes (wall_3)
COLOURS = [BLUE, YELLOW, PINK, MINT]


def bricks(m, solid, long, wide, rows, rnd, colours=COLOURS, inset=0.0, bare=()):
    """Fills the cells where solid(i, k, row) with bricks that overlap those below, and puts studs on the top ones."""
    paint = {}
    for row in range(rows):
        shift = 2 * (row % 2)
        taken = set()

        def free(i, k, a, b):
            return all((i + p, k + q) not in taken and i + p < long and k + q < wide and solid(i + p, k + q, row)
                       for p in range(a) for q in range(b))

        for i in range(long):
            for k in range(wide):
                if not free(i, k, 1, 1):
                    continue
                deep = 2 if k % 2 == row % 2 else 1
                want = 4 - (i + shift) % 4
                a, b = next((a, b) for a, b in ((want, deep), (2, deep), (1, deep), (want, 1), (1, 1))
                            if a > 0 and free(i, k, a, b))
                cells = [(i + p, k + q) for p in range(a) for q in range(b)]
                taken.update(cells)
                near = {paint.get(c) for p, q in cells for c in
                        ((p - 1, q, row), (p, q - 1, row), (p + 1, q, row), (p, q + 1, row), (p, q, row - 1))}
                colour = rnd.choice([c for c in colours if c not in near] or colours)
                paint.update({(p, q, row): colour for p, q in cells})
                if all(solid(p + x, q + y, row + z) for p, q in cells
                       for x, y, z in ((1, 0, 0), (-1, 0, 0), (0, 1, 0), (0, -1, 0), (0, 0, 1), (0, 0, -1))):
                    continue  # nobody sees it
                z0, z1 = (k - wide / 2) * STUD + GAP, (k + b - wide / 2) * STUD - GAP
                z0, z1 = max(z0, -wide / 2 * STUD + inset), min(z1, wide / 2 * STUD - inset)
                x0, x1 = max(i * STUD + GAP, inset), min((i + a) * STUD - GAP, long * STUD - inset)
                y0, y1 = row * HEIGHT + GAP, (row + 1) * HEIGHT - GAP
                m.slab(colour, [(z0, y0), (z1, y0), (z1, y1), (z0, y1)], (x0 + x1) / 2, (x1 - x0) / 2, BEVEL)
                for p, q in cells:
                    if not solid(p, q, row + 1) and (p, q) not in bare:
                        m.revolve(colour, (p + 0.5) * STUD, y1, (q + 0.5 - wide / 2) * STUD,
                                  [(RADIUS, -0.01), (RADIUS, TIP - 0.015), (RADIUS - 0.015, TIP), (0, TIP)], 20)


def block(i, k, row):
    if not (0 <= i < LONG + STEP * (ROWS - 1) and 0 <= k < WIDE and 0 <= row < ROWS):
        return False
    if i >= LONG:
        return row < ROWS - 1 - (i - LONG) // STEP
    if i in SHAFT:
        return k < BACK
    if i < SHAFT[0] and row < TUNNEL:
        return k < BACK or (k >= WIDE - 2 and i in PILLARS)
    return True


def flat_disc(m, colour, x, z, r, y):
    m.revolve(colour, x, y, z, [(r, -0.01), (r, 0.008), (r - 0.012, 0.016), (0, 0.016)], 28)


def towers():
    """Their origin is in the middle of the top. What belongs on each is drawn on it."""
    for name, long, wide in (("Bear", PAD, WIDE), ("Girl", len(SHAFT), WIDE - BACK)):
        m = Mesh()
        inside = lambda i, k, row: 0 <= i < long and 0 <= k < wide and 0 <= row < ROWS
        bare = {(i, k) for i in range(1, long - 1) for k in range(1, wide - 1)}
        if name == "Girl":
            bare = {(1, k) for k in range(wide)} | {(i, k) for i in range(long) for k in range(0, 4)}
        bricks(m, inside, long, wide, ROWS, random.Random(5), [MINT], 0.015, bare)
        x = long * STUD / 2
        if name == "Bear":  # a paw
            flat_disc(m, PINK, x, 0.22, 0.32, TOP - GAP)
            for dx, dz, r in ((-0.36, -0.12, 0.10), (-0.14, -0.31, 0.12), (0.14, -0.31, 0.12), (0.36, -0.12, 0.10)):
                flat_disc(m, PINK, x + dx, dz, r, TOP - GAP)
        else:  # two small shoes; the lane is not in the middle of this one
            for dx in (-0.09, 0.09):
                flat_disc(m, PINK, x + dx, -LANE_IN_SHAFT - 0.05, 0.07, TOP - GAP)
                flat_disc(m, PINK, x + dx, -LANE_IN_SHAFT + 0.09, 0.05, TOP - GAP)
        m.parts = {c: [((p[0] - x, p[1] - TOP, p[2]), n, uv) for p, n, uv in v] for c, v in m.parts.items()}
        m.write(f"PRP_Lift_Tower_{name}_01")


LANE_IN_SHAFT = BACK * STUD / 2   # the middle of the girl's lift, toward the camera from the lane


def models():
    m = Mesh()
    bricks(m, block, LONG + STEP * (ROWS - 1), WIDE, ROWS, random.Random(11))
    m.parts = {c: [((p[0] + FRONT, p[1], p[2]), n, uv) for p, n, uv in v] for c, v in m.parts.items()}
    m.write("PRP_Lift_Block_01")
    m = Mesh()
    bricks(m, lambda i, k, row: 0 <= i < 2 and 0 <= k < WIDE and 0 <= row < 2, 2, WIDE, 2, random.Random(2))
    m.parts = {c: [((p[0] - STUD, p[1], p[2]), n, uv) for p, n, uv in v] for c, v in m.parts.items()}
    m.write("PRP_Hurdle_01")
    towers()


def place():
    lane = (OUT.parent.parent / "scripts" / "world_path.lua").read_text()
    points = [[float(v) for v in p.split(",")] for p in re.findall(r"\{\s*([-\d., ]+)\}", lane)]

    def frame(s):
        x, y, z, heading = points[round(s * 2)][:4]
        a = math.radians(heading)
        return (lambda u, v, w: [round(x + u * math.cos(a) + w * math.sin(a), 3), round(y - 0.03 + v, 3),
                                 round(z - u * math.sin(a) + w * math.cos(a), 3)]), heading

    at, yaw = frame(S0)

    def entity(name, model, u, v, w, size=None, **more):
        e = {"id": name, "transform": {"position": at(u, v, w), "rotation": [0, yaw, 0]}}
        if model:
            e["mesh_renderer"] = {"model": f"models/world/{model}.gltf", "casts_shadows": True}
        if size:
            e["collider"] = {"shape": "box", "size": [round(c, 3) for c in size]}
        e.update(more)
        return e

    def solid(name, x0, x1, y0, y1, z0=-1.7, z1=1.7):
        return entity(name, None, (x0 + x1) / 2, (y0 + y1) / 2, (z0 + z1) / 2, [x1 - x0, y1 - y0, z1 - z0])

    up = TOP + FEET
    shaft0, shaft1 = (FRONT + i * STUD for i in (SHAFT[0], SHAFT[-1] + 1))
    wall = (BACK - WIDE / 2) * STUD
    new = [entity("lift_block", "PRP_Lift_Block_01", 0, 0, 0),
           solid("lift_block_roof", FRONT, shaft0, TUNNEL * HEIGHT, up, z0=wall),
           solid("lift_block_back", FRONT, shaft1, 0, up, z1=wall),
           solid("lift_block_end", shaft1, -FRONT, 0, up)]
    for n in range(ROWS - 1):
        x = -FRONT + n * STEP * STUD
        new.append(solid(f"lift_step_{n + 1}", x, x + STEP * STUD, 0, (ROWS - 1 - n) * HEIGHT + FEET))
    pad, seat = FRONT - PAD * STUD / 2, (shaft0 + shaft1) / 2
    kinematic = {"rigid_body": {"type": "kinematic"}}
    thick = 0.6
    for name, x, z, long, wide in (("bear", pad, 0, PAD * STUD, 3.4), ("girl", seat, LANE_IN_SHAFT, len(SHAFT) * STUD, (WIDE - BACK) * STUD)):
        new.append(entity(f"lift_{name}", f"PRP_Lift_Tower_{name.title()}_01", x, REST, z))
        new.append(entity(f"lift_{name}_body", None, x, REST + 0.02 - thick / 2, z, [long - 0.02, thick, wide - 0.02], **kinematic))
    # Keeps both from going back over the edge once they are up; below the ground until then.
    new.append(entity("lift_fence", None, FRONT - PAD * STUD - 0.1, -20, 0, [0.1, 5, 3.4]))
    lever_z = -0.47
    new.append(entity("lift_lever", "PRP_Puzzle_Lever_Base_01", seat, REST, lever_z))
    new.append(entity("lift_lever_handle", "PRP_Puzzle_Lever_Handle_01", seat, REST + 0.16, lever_z))
    new[-1]["transform"]["rotation"] = [0, yaw, 35]
    new.append({"id": "lift", "script": {"path": "scripts/lift.lua", "properties": {
        "path": "world_path", "bear_s": round(S0 + pad, 3), "girl_s": round(S0 + seat, 3), "rise": round(TOP - REST, 3),
        "fence": round(at(0, 0, 0)[1] + up + 2.5, 3), "seconds": 4.5,
        "view": {"from": 111.5, "full_from": 114.5, "full_to": 122.0, "to": 127.0, "centre": S0 - 0.6, "pull": 0.6,
                 "yaw": -93, "distance": 1.35, "tilt": 3, "rise": 0.5}}}})

    at, yaw = frame(HURDLE)
    height = 2 * HEIGHT
    new.append(entity("hurdle", "PRP_Hurdle_01", 0, 0, 0))
    new.append(entity("hurdle_body", None, 0, (height + FEET) / 2, 0, [2 * STUD, height + FEET, 3.4]))

    text = SCENE.read_text()
    scene = json.loads(text)
    entities = [e for e in scene["entities"] if not e["id"].startswith(("lift", "hurdle"))]
    # The low wall of cubes that stood where the block is now.
    low, turn = frame(LOW)
    cubes = [e for e in entities if re.fullmatch(r"wall_3_\d", e["id"])]
    for n, e in enumerate(cubes):
        e["transform"]["position"] = low(0, 0, round((n - (len(cubes) - 1) / 2) * 0.56, 3))
        e["transform"]["rotation"][1] = round(turn + (n * 37 % 7 - 3), 2)
    body = next(e for e in entities if e["id"] == "wall_3")
    body["transform"].update(position=low(0, 0.24, 0), rotation=[0, turn, 0])
    for e in entities:  # debug runs jump over it there
        p = e.get("script", {}).get("properties", {})
        for key in ("autoride_jumps", "autoplay_jumps"):
            if key in p:
                p[key] = [LOW - 1.2 if 104 < s < 118 else s for s in p[key]]
    i = next(i for i, e in enumerate(entities) if e["id"] == "game")
    scene["entities"] = entities[:i] + new + entities[i:]
    SCENE.write_text(json.dumps(scene, indent=1) + ("\n" if text.endswith("\n") else ""))


if __name__ == "__main__":
    models()
    place()
