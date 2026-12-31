#!/usr/bin/env python3
"""Adds the clip "sleep" to ../models/girl.glb: she lies on her side with her back to the room and her face in the
pillow, her knees bent and her arms drawn in, and breathes; it loops. The clip lays her down itself: the entity
stands where her hips are, +X toward her head and -Z where she faces. Nothing else in the file changes; run again, it
replaces its own clip. Standard library only.

    python3 game/tools/make_sleep.py [--mesh body.json]

--mesh also writes the lying girl's triangles, for the cloth of make_room_cloth.py to fall on.
"""
import json
import math
import struct
import sys
from pathlib import Path

MODEL = Path(__file__).resolve().parent.parent / "models" / "girl.glb"
SECONDS, RATE = 4.4, 20
SHUT = 0.2065             # how far forward her closed lids are
ROLL = 12                 # degrees she is turned from her side toward her front
HIPS = 0.075              # height of her hips over the mattress


# --- quaternions (x, y, z, w) and vectors ------------------------------------------------------

def mul(a, b):
    ax, ay, az, aw = a
    bx, by, bz, bw = b
    return (aw * bx + ax * bw + ay * bz - az * by, aw * by - ax * bz + ay * bw + az * bx,
            aw * bz + ax * by - ay * bx + az * bw, aw * bw - ax * bx - ay * by - az * bz)


def inverse(q):
    return (-q[0], -q[1], -q[2], q[3])


def turn(q, v):
    return mul(mul(q, (*v, 0)), inverse(q))[:3]


def about(axis, degrees):
    a = math.radians(degrees) / 2
    return tuple(math.sin(a) if i == "xyz".index(axis) else 0.0 for i in range(3)) + (math.cos(a),)


def euler(x=0, y=0, z=0):
    return mul(mul(about("y", y), about("x", x)), about("z", z))


def unit(v):
    d = math.sqrt(sum(c * c for c in v))
    return tuple(c / d for c in v)


def arc(a, b):
    a, b = unit(a), unit(b)
    return unit((a[1] * b[2] - a[2] * b[1], a[2] * b[0] - a[0] * b[2], a[0] * b[1] - a[1] * b[0],
                 1 + sum(p * q for p, q in zip(a, b))))


def add(a, b):
    return tuple(p + q for p, q in zip(a, b))


# --- the pose ----------------------------------------------------------------------------------
# Turns are in her own axes as she stands: +X her left, +Y up, +Z forward. A turn carries the bones above it along.

BEND = {
    "Spine": (10, 0, -8), "Chest": (6, 0, -10), "Neck": (6, -4, -7), "Head": (8, -14, -8),
    "UpperLeg_R": (-26, 0, -4), "LowerLeg_R": (38, 0, 0), "UpperLeg_L": (-40, 0, 2), "LowerLeg_L": (56, 0, 0),
    "Foot_L": (24, 0, 0), "Foot_R": (20, 0, 0),
}
POINT = {   # where a bone points
    "UpperArm_R": (0.10, -0.55, 0.80), "LowerArm_R": (0.05, 0.60, 0.80), "Hand_R": (-0.35, 0.40, 0.85),
    "UpperArm_L": (-0.10, -0.66, 0.72), "LowerArm_L": (-0.62, 0.30, 0.70), "Hand_L": (-0.8, 0.25, 0.45),
    "Ponytail_R_01": (0.35, 0.60, -0.70), "Ponytail_R_02": (0.05, 0.65, -0.75), "Ponytail_R_03": (-0.30, 0.70, -0.65), "Ponytail_R_04": (-0.5, 0.6, -0.6),
}
NEXT = {"UpperArm_L": "LowerArm_L", "LowerArm_L": "Hand_L", "UpperArm_R": "LowerArm_R", "LowerArm_R": "Hand_R",
        "Ponytail_R_01": "Ponytail_R_02", "Ponytail_R_02": "Ponytail_R_03", "Ponytail_R_03": "Ponytail_R_04"}


def pose(nodes, parents, breath):
    """Local rotation and translation of every bone for a breath from 0 (out) to 1 (in), and their world places."""
    rest = {}

    def world(i):
        if i not in rest:
            n = nodes[i]
            q, t = tuple(n.get("rotation", (0, 0, 0, 1))), tuple(n.get("translation", (0, 0, 0)))
            if i in parents:
                pq, pt = world(parents[i])
                q, t = mul(pq, q), add(pt, turn(pq, t))
            rest[i] = (q, t)
        return rest[i]

    names = {n["name"]: i for i, n in enumerate(nodes) if i in parents or n["name"] == "Root"}
    for i in names.values():
        world(i)
    c, s = math.cos(math.radians(ROLL)), math.sin(math.radians(ROLL))
    # columns: her left, up and forward in the world: (0, c, -s), (1, 0, 0), (0, -s, -c)
    m = ((0, 1, 0), (c, 0, -s), (-s, 0, -c))
    x = math.sqrt(1 + m[0][0] - m[1][1] - m[2][2]) / 2
    lie = unit((x, (m[0][1] + m[1][0]) / (4 * x), (m[0][2] + m[2][0]) / (4 * x), (m[2][1] - m[1][2]) / (4 * x)))

    delta, place, local = {}, {}, {}

    def go(i, parent):
        name = nodes[i]["name"]
        up = delta[parent] if parent is not None else lie
        q = up
        x, y, z = BEND.get(name, (0, 0, 0))
        if name == "Chest":
            x -= 2.2 * breath
        if name == "Head":
            x += 1.6 * breath
        if name in BEND:
            q = mul(up, euler(x, y, z))
        if name in POINT:
            after = NEXT.get(name)
            a = rest[names[name]][1]
            b = rest[names[after]][1] if after else add(a, turn(rest[i][0], (0, 1, 0)))
            q = mul(lie, arc([q2 - p for p, q2 in zip(a, b)], POINT[name]))
        delta[i] = q
        now = mul(q, rest[i][0])
        t = tuple(nodes[i].get("translation", (0, 0, 0)))
        if parent is None:
            hips = turn(lie, rest[names["Hips"]][1])
            t = (-hips[0], HIPS - hips[1], -hips[2])
            place[i], local[i] = (now, t), (now, t)
        else:
            if name.startswith("Eyelid"):
                t = (t[0], t[1], SHUT)         # closed
            pq, pt = place[parent]
            place[i], local[i] = (now, add(pt, turn(pq, t))), (mul(inverse(pq), now), t)
        for child in nodes[i].get("children", ()):
            go(child, i)

    go(names["Root"], None)
    return names, local, place


# --- the file ----------------------------------------------------------------------------------

def load():
    raw = MODEL.read_bytes()
    n = struct.unpack("<I", raw[12:16])[0]
    return json.loads(raw[20:20 + n]), bytearray(raw[28 + n:])


def save(g, data):
    data += b"\0" * (-len(data) % 4)
    g["buffers"][0]["byteLength"] = len(data)
    text = json.dumps(g, separators=(",", ":")).encode()
    text += b" " * (-len(text) % 4)
    MODEL.write_bytes(struct.pack("<4sII", b"glTF", 2, 28 + len(text) + len(data)) + struct.pack("<I4s", len(text), b"JSON")
                      + text + struct.pack("<I4s", len(data), b"BIN\0") + data)


def read(g, data, i):
    a = g["accessors"][i]
    v = g["bufferViews"][a["bufferView"]]
    form = f'<{ {"SCALAR": 1, "VEC2": 2, "VEC3": 3, "VEC4": 4, "MAT4": 16}[a["type"]]}' + {5126: "f", 5125: "I", 5123: "H", 5121: "B"}[a["componentType"]]
    start = v.get("byteOffset", 0) + a.get("byteOffset", 0)
    return [struct.unpack_from(form, data, start + k * v.get("byteStride", struct.calcsize(form))) for k in range(a["count"])]


def body(g, data, place, path):
    """The girl's triangles in the pose."""
    skin = g["skins"][0]
    inverse_bind = read(g, data, skin["inverseBindMatrices"])
    bones = []
    for joint, m in zip(skin["joints"], inverse_bind):
        q, t = place[joint]
        axes = [turn(q, m[k * 4:k * 4 + 3]) for k in range(3)]
        bones.append((axes, add(t, turn(q, m[12:15]))))
    points, triangles = [], []
    for node in g["nodes"]:
        if "mesh" not in node:
            continue
        for p in g["meshes"][node["mesh"]]["primitives"]:
            first, at = len(points), p["attributes"]
            for v, js, ws in zip(*(read(g, data, at[k]) for k in ("POSITION", "JOINTS_0", "WEIGHTS_0"))):
                total, out = sum(ws), [0, 0, 0]
                for j, w in zip(js, ws):
                    if w:
                        axes, t = bones[j]
                        for k in range(3):
                            out[k] += w / total * (t[k] + sum(axes[c][k] * v[c] for c in range(3)))
                points.append([round(c, 5) for c in out])
            index = [first + i[0] for i in read(g, data, p["indices"])]
            triangles += [index[i:i + 3] for i in range(0, len(index), 3)]
    Path(path).write_text(json.dumps({"points": points, "triangles": triangles}))
    print("body", len(points), "points", [[round(f(p[k] for p in points), 3) for f in (min, max)] for k in range(3)])


def main():
    g, data = load()
    for a in [a for a in g["animations"] if a["name"] == "sleep"]:   # an earlier run's: the end of the file
        g["animations"].remove(a)
        views, accessors, length = a["extras"]["before"]
        del g["bufferViews"][views:], g["accessors"][accessors:], data[length:]
    before = [len(g["bufferViews"]), len(g["accessors"]), len(data)]
    nodes = g["nodes"]
    parents = {c: i for i, n in enumerate(nodes) if "mesh" not in n and n["name"] != "Girl" for c in n.get("children", ())}

    def store(values, kind):
        flat = [c for v in values for c in v]
        g["bufferViews"].append({"buffer": 0, "byteOffset": len(data), "byteLength": len(flat) * 4})
        data.extend(struct.pack(f"<{len(flat)}f", *flat))
        g["accessors"].append({"bufferView": len(g["bufferViews"]) - 1, "componentType": 5126, "count": len(values), "type": kind})
        return len(g["accessors"]) - 1

    count = round(SECONDS * RATE) + 1
    times = store([(i * SECONDS / (count - 1),) for i in range(count)], "SCALAR")
    g["accessors"][times].update(min=[0], max=[SECONDS])
    ends = store([(0,), (SECONDS,)], "SCALAR")
    g["accessors"][ends].update(min=[0], max=[SECONDS])
    frames = []
    for i in range(count):
        t = i / (count - 1)
        breath = math.sin(math.pi * min(1, t / 0.86)) ** 2       # in, out, and a short rest
        names, local, place = pose(nodes, parents, breath)
        frames.append(local)
        if i == 0 and "--mesh" in sys.argv:
            body(g, data, place, sys.argv[sys.argv.index("--mesh") + 1])
            print({n: [round(c, 3) for c in place[i][1]] for n, i in names.items() if n in ("Head", "Hand_L", "Hand_R", "Chest", "Foot_L", "Foot_R")})
    samplers, channels = [], []
    for name, i in sorted(names.items()):
        for path, kind, tracks in (("rotation", "VEC4", [f[i][0] for f in frames]), ("translation", "VEC3", [f[i][1] for f in frames]),
                                   ("scale", "VEC3", [(1, 1, 1)] * count)):
            moving = any(abs(a - b) > 1e-6 for v in tracks for a, b in zip(v, tracks[0]))
            samplers.append({"input": times if moving else ends, "interpolation": "LINEAR",
                             "output": store(tracks if moving else tracks[:1] * 2, kind)})
            channels.append({"sampler": len(samplers) - 1, "target": {"node": i, "path": path}})
    g["animations"].append({"name": "sleep", "samplers": samplers, "channels": channels, "extras": {"before": before}})
    save(g, data)
    print("sleep:", count, "frames,", len(data) - before[2], "bytes more")


if __name__ == "__main__":
    main()
