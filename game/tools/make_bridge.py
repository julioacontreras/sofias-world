#!/usr/bin/env python3
"""Builds the last bridge, up to the castle, from big toy bricks that fall one by one (scripts/bridge.lua): the bricks'
models into ../models/world (PRP_Bridge_<shape>_<colour>_01) and their entities, with a collider per row, into the
dream world's scene, in place of the quilted arches; it also cuts that stretch out of the route's collider
(COL_Route), gives the castle's hill a floor of its own from the bridge on, and puts the lane at those heights. Standard library only; it can be run again.

    python3 game/tools/make_bridge.py
"""
import base64
import json
import math
import random
import re
import struct

from make_bear_wall import BEVEL, BLUE, GAP, HEIGHT, MINT, PINK, RADIUS, STUD, TIP, YELLOW
from make_gate import OUT, Mesh

SCENE = OUT.parent.parent / "scenes" / "dream_world.json"
START, END = (49.0, 4.05, -34.0), (40.838, 12.03, -77.529)   # the middle of the way, at the height of the feet; 60 rows
HILL, HILL_TOP = (40.0, -82.0), 12.0   # the castle's hill is flat and green from END to here, where COL_Route goes on
ARCHES = range(5, 11)             # cir_bridge_arch_01_<n> stood here
COLOURS = {"Blue": BLUE, "Yellow": YELLOW, "Pink": PINK, "Mint": MINT}
SHAPES = {"Long": (2, 4), "Cross": (4, 2), "Half": (2, 2), "Curb": (1, 2)}   # studs across, studs along
ROW = 2 * STUD
SINK = 0.06                       # the bricks' tops below the feet, which stand on the studs
PIERS, BOTTOM = 6, -13.0          # how many, and where they end, under the clouds
LAND = (191.5, 3.98)              # the checkpoint before it: s on the lane (path.lua), height

FLAT = math.hypot(END[0] - START[0], END[2] - START[2])
SLOPE = math.atan2(END[1] - START[1], FLAT)
YAW = math.degrees(math.atan2(START[0] - END[0], START[2] - END[2]))
AHEAD = ((END[0] - START[0]) / FLAT, (END[2] - START[2]) / FLAT)
ROWS = round(FLAT / math.cos(SLOPE) / ROW)


def at(along, side, up):
    """along the slope, side to the right, up from it."""
    flat = along * math.cos(SLOPE) - up * math.sin(SLOPE)
    return [round(START[0] + AHEAD[0] * flat - AHEAD[1] * side, 3), round(START[1] + along * math.sin(SLOPE) + up * math.cos(SLOPE), 3),
            round(START[2] + AHEAD[1] * flat + AHEAD[0] * side, 3)]


def models():
    for shape, (across, along) in SHAPES.items():
        for name, colour in COLOURS.items():
            m = Mesh()  # its origin in the middle of the bottom, "along" is Z
            z, y = along * STUD / 2 - GAP, HEIGHT - GAP
            m.slab(colour, [(-z, GAP), (z, GAP), (z, y), (-z, y)], 0, across * STUD / 2 - GAP, BEVEL)
            for i in range(across):
                for k in range(along):
                    m.revolve(colour, (i + 0.5 - across / 2) * STUD, y, (k + 0.5 - along / 2) * STUD,
                              [(RADIUS, -0.01), (RADIUS, TIP - 0.015), (RADIUS - 0.015, TIP), (0, TIP)], 14)
            m.write(f"PRP_Bridge_{shape}_{name}_01")


def entities():
    rnd = random.Random(4)
    tilt = [round(math.degrees(SLOPE), 3), round(YAW, 3), 0]
    new, last = [], {}

    def brick(shape, position, rotation, group, scale=None):
        colour = rnd.choice([c for c in COLOURS if c not in last.get(group, [])])
        last[group] = [colour] + last.get(group, [])[:1]
        e = {"id": f"bridge_brick_{group}_{len(new) + 1}", "transform": {"position": position, "rotation": rotation}}
        if scale:
            e["transform"]["scale"] = [scale] * 3
        e["mesh_renderer"] = {"model": f"models/world/PRP_Bridge_{shape}_{colour}_01.gltf", "casts_shadows": True}
        new.append(e)

    deck, beam = -SINK - HEIGHT, -SINK - 2 * HEIGHT
    row = 0
    while row < ROWS:  # what one walks on: four lines of bricks, every second one half a brick further
        for line in range(4):
            side, part = (line - 1.5) * 2 * STUD, "edge" if line in (0, 3) else "deck"
            if line % 2 and row == 0:
                brick("Half", at(ROW / 2, side, deck), tilt, part)
            first = row + line % 2
            if first + 2 <= ROWS:
                brick("Long", at((first + 1) * ROW, side, deck), tilt, part)
            elif first < ROWS:
                brick("Half", at((first + 0.5) * ROW, side, deck), tilt, part)
        row += 2
    for row in range(ROWS):
        for side in (-2 * STUD, 2 * STUD):
            brick("Cross", at((row + 0.5) * ROW, side, beam), tilt, "beam")
        if row % 2 and row < ROWS - 1:
            for side in (-3.5 * STUD, 3.5 * STUD):
                brick("Curb", at((row + 0.5) * ROW, side, -SINK), tilt, "curb")
    for pier in range(PIERS):
        x, y, z = at((pier + 0.5) * ROWS * ROW / PIERS, 0, beam)
        y -= 2 * HEIGHT - 0.1
        while y > BOTTOM:
            brick("Cross", [x, round(y, 3), z], [0, round(YAW, 3), 0], "pier", 2)
            y -= 2 * HEIGHT
    for row in range(ROWS):
        new.append({"id": f"bridge_floor_{row + 1}", "transform": {"position": at((row + 0.5) * ROW, 0, -0.15), "rotation": tilt},
                    "collider": {"shape": "box", "size": [3.4, 0.3, ROW]}})
    # The hill's own floor, which stays when the bridge is gone.
    length = math.dist(HILL, (END[0], END[2])) + 0.1
    new.append({"id": "bridge_hill", "transform": {
        "position": [round(END[0] + AHEAD[0] * length / 2, 3), HILL_TOP - 0.25, round(END[2] + AHEAD[1] * length / 2, 3)],
        "rotation": [0, round(YAW, 3), 0]}, "collider": {"shape": "box", "size": [4.4, 0.5, round(length, 3)]}})
    return new


def cut_collider():
    """Takes the triangles between the bridge's ends out of the route; the vertices stay."""
    file = OUT / "COL_Route.gltf"
    g = json.loads(file.read_text())
    head, data = g["buffers"][0]["uri"].split(",", 1)
    data = bytearray(base64.b64decode(data))
    primitive = g["meshes"][0]["primitives"][0]
    points, index = (g["accessors"][i] for i in (primitive["attributes"]["POSITION"], primitive["indices"]))
    where, first = (g["bufferViews"][a["bufferView"]].get("byteOffset", 0) for a in (points, index))
    p = [struct.unpack_from("<3f", data, where + 12 * i) for i in range(points["count"])]
    old = struct.unpack_from(f"<{index['count']}I", data, first)

    def on_bridge(corners):
        x, z = (sum(p[i][k] for i in corners) / 3 - START[k] for k in (0, 2))
        along, side = x * AHEAD[0] + z * AHEAD[1], x * AHEAD[1] - z * AHEAD[0]
        return 0.3 < along < FLAT - 0.3 and abs(side) < 2.2

    keep = [i for t in range(0, len(old), 3) if not on_bridge(old[t:t + 3]) for i in old[t:t + 3]]
    if len(keep) == len(old):
        return
    struct.pack_into(f"<{len(keep)}I", data, first, *keep)
    index["count"] = len(keep)
    g["buffers"][0]["uri"] = head + "," + base64.b64encode(data).decode()
    file.write_text(json.dumps(g))
    print("cut", (len(old) - len(keep)) // 3, "triangles out of the route's collider")


def lane_heights(first):
    """The lane (scripts/world_path.lua) follows the bridge up and then the hill."""
    file = OUT.parent.parent / "scripts" / "world_path.lua"
    last, hill = first + FLAT, first + FLAT + math.dist(HILL, (END[0], END[2]))
    n = -1

    def height(m):
        nonlocal n
        n += 1
        s = n / 2
        if not first < s < hill:
            return m[0]
        y = START[1] + (s - first) / FLAT * (END[1] - START[1]) if s < last else HILL_TOP
        return f"{m[1]}{y:.3f}{m[3]}"

    file.write_text(re.sub(r"(?m)^(\{[-\d.]+,)([-\d.]+)(,)", height, file.read_text()))


def place():
    text = SCENE.read_text()
    scene = json.loads(text)
    gone = {f"cir_bridge_arch_01_{n}" for n in ARCHES}
    old = [e for e in scene["entities"] if not e["id"].startswith("bridge") and e["id"] not in gone]
    lane = (OUT.parent.parent / "scripts" / "world_path.lua").read_text()
    points = [[float(v) for v in p.split(",")] for p in re.findall(r"\{\s*([-\d., ]+)\}", lane)]
    s = min(range(len(points)), key=lambda i: math.dist(points[i][:3], START)) / 2
    s += (START[0] - points[round(s * 2)][0]) * AHEAD[0] + (START[2] - points[round(s * 2)][2]) * AHEAD[1]
    new = entities()
    new.append({"id": "bridge", "script": {"path": "scripts/bridge.lua", "properties": {
        "path": "world_path", "first": round(s, 2), "last": round(s + FLAT, 2), "trigger": 0.2, "behind": 3.6, "warning": 0.6,
        "lead": 2.8, "ride_speed": [2.2, 3.1], "foot_speed": [1.8, 2.7]}}})
    for e in old:
        checkpoints = e.get("script", {}).get("properties", {}).get("checkpoints")
        if checkpoints:  # the one on the bridge moves to the land before it
            before = [c for c in checkpoints if c[0] < LAND[0]]
            after = [c for c in checkpoints if c[0] > s + FLAT + 8]
            checkpoints[:] = before + [list(LAND), [round(s + FLAT + 1.5, 1), HILL_TOP]] + after   # and one right behind it
    lane_heights(s)
    i = next(i for i, e in enumerate(old) if e["id"] == "game")
    scene["entities"] = old[:i] + new + old[i:]
    SCENE.write_text(json.dumps(scene, indent=1) + ("\n" if text.endswith("\n") else ""))
    print(len(new), "entities, s", round(s, 2), "to", round(s + FLAT, 2))


if __name__ == "__main__":
    models()
    cut_collider()
    place()
