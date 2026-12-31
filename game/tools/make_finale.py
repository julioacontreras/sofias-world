#!/usr/bin/env python3
"""Makes what the finale (scripts/finale.lua) needs: the painted night sky effects/night_sky.png, the effects
effects/night.json, rocket.json, firework.json and firework_ring.json, and the lit windows of the castle
(../models/world/ARC_Castle_Lights_<n>, bright copies of its panes just in front of them); and puts the
finale's entities into the dream world's scene. Standard library only; it can be run again.

    python3 game/tools/make_finale.py
"""
import json
import math
import random
import struct
import zlib
from pathlib import Path

GAME = Path(__file__).resolve().parent.parent
WORLD, SCENE = GAME / "models" / "world", GAME / "scenes" / "dream_world.json"
GROUPS = 7                        # the windows light up in this many steps
PANES = ("MAT_Paint_8a5f44", "MAT_Paint_6f9fb8")
SKY, BOUQUET = 2048, 512          # pixels


def smooth(a, b, x):
    t = min(1.0, max(0.0, (x - a) / (b - a)))
    return t * t * (3 - 2 * t)


def night_sky():
    """From deep blue at the top to violet and pink over the horizon, which is in the middle, with stars."""
    keys = [(0.0, (9, 12, 58)), (0.25, (16, 20, 84)), (0.38, (38, 32, 112)), (0.45, (84, 50, 134)), (0.5, (146, 78, 150)), (1.0, (60, 36, 92))]
    grid = random.Random(5)
    noise = [[grid.random() for _ in range(256)] for _ in range(256)]

    def smoke(x, y):
        total = 0
        for size, share in ((260, 0.5), (120, 0.27), (54, 0.15), (24, 0.08)):
            i, j = x / size, y / size * 1.5
            a, b = int(i), int(j)
            s, t = smooth(0, 1, i - a), smooth(0, 1, j - b)
            p, q = noise[b % 256], noise[(b + 1) % 256]
            total += share * ((p[a % 256] * (1 - s) + p[(a + 1) % 256] * s) * (1 - t) + (q[a % 256] * (1 - s) + q[(a + 1) % 256] * s) * t)
        return smooth(0.42, 0.78, total)

    rows = []
    for y in range(SKY):
        v = y / (SKY - 1)
        (a, c), (b, d) = next((p, q) for p, q in zip(keys, keys[1:]) if v <= q[0])
        t = smooth(a, b, v)
        base = [c[i] + (d[i] - c[i]) * t for i in range(3)]
        amount = smooth(0.12, 0.36, v) * (1 - smooth(0.5, 0.56, v)) * 0.75
        row = []
        for x in range(SKY):   # violet and pink smoke
            k = amount * smoke(x, y) if amount > 0 else 0
            row.append([base[0] + (214 - base[0]) * k, base[1] + (84 - base[1]) * k, base[2] + (188 - base[2]) * k])
        rows.append(row)
    rnd = random.Random(12)
    for _ in range(2600):
        x, y = rnd.uniform(3, SKY - 4), rnd.uniform(3, SKY * 0.47)
        size, light = rnd.choice((0.6, 0.6, 0.8, 1.1)), rnd.uniform(60, 230) * (1 - smooth(0.3, 0.47, y / SKY) * 0.8)
        for j in range(int(y) - 2, int(y) + 4):
            for i in range(int(x) - 2, int(x) + 4):
                k = light * math.exp(-((i - x) ** 2 + (j - y) ** 2) / (2 * size * size))
                for c, tint in enumerate((0.95, 0.95, 1.0)):
                    rows[j][i][c] += k * tint
    raw = bytearray()
    for row in rows:
        raw.append(0)
        for p in row:
            raw += bytes(min(255, max(0, round(c))) for c in p) + b"\xff"
    png("night_sky", SKY, raw)


def png(name, size, raw):
    def chunk(kind, data):
        return struct.pack(">I", len(data)) + kind + data + struct.pack(">I", zlib.crc32(kind + data))

    (GAME / "effects" / f"{name}.png").write_bytes(
        b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", size, size, 8, 6, 0, 0, 0))
        + chunk(b"IDAT", zlib.compress(bytes(raw), 9)) + chunk(b"IEND", b""))


def bouquet():
    """The trails of a firework: thin rays from the middle outward, seen from the side as a ball."""
    rnd, half = random.Random(3), BOUQUET / 2
    light = [[0.0] * BOUQUET for _ in range(BOUQUET)]
    for n in range(230):
        angle = (n + rnd.uniform(-0.4, 0.4)) / 230 * 2 * math.pi
        length = half * 0.93 * math.sqrt(1 - rnd.uniform(-0.93, 0.93) ** 2) ** 0.6 * rnd.uniform(0.9, 1)
        strength = rnd.uniform(0.45, 1)
        for s in range(int(length * 2)):
            r = s / 2
            t = r / length
            x, y = half + math.cos(angle) * r, half + math.sin(angle) * r
            k = strength * 0.5 * (0.35 + 0.65 * t ** 1.5) * (1 - smooth(0.96, 1, t)) * min(1, r / 40 + 0.15)
            i, j = int(x), int(y)
            for a, b in ((i, j), (i + 1, j), (i, j + 1), (i + 1, j + 1)):
                light[b][a] += k * (1 - abs(x - a)) * (1 - abs(y - b))
    raw = bytearray()
    for row in light:
        raw.append(0)
        for k in row:
            raw += b"\xff\xff\xff" + bytes([min(255, round(255 * k))])
    png("bouquet", BOUQUET, raw)


def effects():
    def save(name, emitters):
        (GAME / "effects" / f"{name}.json").write_text(json.dumps({"name": name, "emitters": emitters}, indent=1) + "\n")

    # One huge picture behind everything; its opacity is set by the script.
    save("night", [{
        "name": "sky", "local_space": True, "shape": {"type": "point"},
        "spawn": {"rate": 0, "bursts": [{"time": 0, "count": 1}], "loop": False, "duration": 600, "max_particles": 1},
        "motion": {"lifetime": 600, "speed": 0},
        "appearance": {"size": 1000, "rotation": 0, "color": [1, 1, 1], "emissive_intensity": 1},
        "render": {"texture": "effects/night_sky.png", "blend": "alpha", "soft_fade": 0, "camera_fade": 0}}])
    # Moved upward by the script: sparks fall from it.
    save("rocket", [
        {"name": "tail", "shape": {"type": "cone", "angle": 12, "radius": 0.15},
         "spawn": {"rate": 170, "loop": True, "max_particles": 400},
         "motion": {"lifetime": [0.5, 1.2], "speed": [-5, -1], "gravity": 0.25, "drag": 0.8},
         "appearance": {"size": [0.35, 0.7], "color": [[0, [1, 0.9, 0.75]], [1, [1, 0.5, 0.45]]], "opacity": [[0, 1], [1, 0]],
                        "emissive_intensity": 5},
         "render": {"texture": "magic_glow", "soft_fade": 0}}])

    DRAG, LIFE = 1.15, 2.7
    grow = [[i / 7, round(0.02 + 0.98 * (1 - math.exp(-DRAG * LIFE * i / 7)) / (1 - math.exp(-DRAG * LIFE)), 3)] for i in range(8)]

    def burst(name, count, speed, extra):
        reach = 2 * (speed[0] + speed[1]) / 2 / DRAG * (1 - math.exp(-DRAG * LIFE))   # as far as the sparks fly
        save(name, [
            {"name": "flash", "shape": {"type": "point"},
             "spawn": {"rate": 0, "bursts": [{"time": 0, "count": 1}], "loop": False, "duration": 0.1, "max_particles": 1},
             "motion": {"lifetime": 0.55, "speed": 0},
             "appearance": {"size": 34, "color": [1, 1, 1], "opacity": [[0, 1], [1, 0]], "emissive_intensity": 5},
             "render": {"texture": "magic_glow", "soft_fade": 0}},
            {"name": "rays", "shape": {"type": "sphere", "radius": 0.6, "thickness": 0},
             "spawn": {"rate": 0, "bursts": [{"time": 0, "count": count}], "loop": False, "duration": 0.1, "max_particles": count},
             "motion": {"lifetime": [1.9, LIFE], "speed": speed, "gravity": 0.16, "drag": DRAG},
             "appearance": {"size": [0.5, 0.8], "color": [1, 1, 1], "opacity": [[0, 1], [0.6, 0.9], [1, 0]],
                            "emissive": [[0, 1.6], [0.3, 1], [1, 0.45]], "emissive_intensity": 6, "color_variation": 0.35},
             "render": {"mode": "stretched", "stretch": 0.34, "texture": "spark", "soft_fade": 0}},
            {"name": "trails", "shape": {"type": "point"},
             "spawn": {"rate": 0, "bursts": [{"time": 0, "count": 2}], "loop": False, "duration": 0.1, "max_particles": 2},
             "motion": {"lifetime": LIFE, "speed": 0, "gravity": 0.06},
             "appearance": {"size": [reach * 0.93, reach * 1.03], "size_over_life": grow, "color": [1, 1, 1],
                            "opacity": [[0, 1], [0.45, 0.85], [1, 0]], "emissive_intensity": 3.2},
             "render": {"texture": "effects/bouquet.png", "soft_fade": 0}},
            {"name": "glow", "shape": {"type": "point"},
             "spawn": {"rate": 0, "bursts": [{"time": 0, "count": 1}], "loop": False, "duration": 0.1, "max_particles": 1},
             "motion": {"lifetime": 2.2, "speed": 0},
             "appearance": {"size": reach * 1.5, "color": [1, 1, 1], "opacity": [[0, 0.3], [0.4, 0.16], [1, 0]]},
             "render": {"texture": "soft_circle", "soft_fade": 0}},
            {"name": "smoke", "shape": {"type": "sphere", "radius": reach * 0.3},
             "spawn": {"rate": 0, "bursts": [{"time": 0.5, "count": 9}], "loop": False, "duration": 1, "max_particles": 9},
             "motion": {"lifetime": [4, 6], "speed": [0.5, 2], "velocity": [1.5, 0, 0]},
             "appearance": {"size": [16, 28], "size_over_life": [[0, 0.7], [1, 1.5]], "spin": [-6, 6], "color": [1, 1, 1],
                            "opacity": [[0, 0], [0.25, 0.05], [1, 0]]},
             "render": {"texture": "smoke", "soft_fade": 0}}] + extra)

    glitter = {"name": "glitter", "shape": {"type": "sphere", "radius": 13, "thickness": 0.6},
               "spawn": {"rate": 0, "bursts": [{"time": 0.9, "count": 45, "cycles": 3, "interval": 0.35}], "loop": False,
                         "duration": 2, "max_particles": 140},
               "motion": {"lifetime": [0.4, 1.0], "speed": [0.5, 2], "gravity": 0.15},
               "appearance": {"size": [0.7, 1.5], "color": [1, 1, 1], "opacity": [[0, 0], [0.2, 1], [1, 0]], "emissive_intensity": 5},
               "render": {"texture": "magic_star", "soft_fade": 0}}
    burst("firework", 320, [25, 31], [glitter])
    heart = {"name": "heart", "shape": {"type": "sphere", "radius": 0.4, "thickness": 0},
             "spawn": {"rate": 0, "bursts": [{"time": 0, "count": 110}], "loop": False, "duration": 0.1, "max_particles": 110},
             "motion": {"lifetime": [1.5, 2.1], "speed": [9, 11], "gravity": 0.14, "drag": 1.15},
             "appearance": {"size": [0.4, 0.6], "color": [1, 0.8, 0.45], "opacity": [[0, 1], [0.6, 0.9], [1, 0]], "emissive_intensity": 5},
             "render": {"mode": "stretched", "stretch": 0.34, "texture": "spark", "soft_fade": 0}}
    burst("firework_ring", 200, [27, 29], [heart])


def windows():
    g = json.loads((WORLD / "ARC_Castle_Main_01.gltf").read_text())
    data = (WORLD / "ARC_Castle_Main_01.bin").read_bytes()

    def read(i, form, size):
        a = g["accessors"][i]
        v = g["bufferViews"][a["bufferView"]]
        start = v.get("byteOffset", 0) + a.get("byteOffset", 0)
        return [struct.unpack_from(form, data, start + k * v.get("byteStride", size)) for k in range(a["count"])]

    panes = []
    for primitive in g["meshes"][0]["primitives"]:
        if g["materials"][primitive["material"]]["name"] not in PANES:
            continue
        points = read(primitive["attributes"]["POSITION"], "<3f", 12)
        wide = g["accessors"][primitive["indices"]]["componentType"] == 5125
        index = [i[0] for i in read(primitive["indices"], "<I" if wide else "<H", 4 if wide else 2)]
        root = {}

        def find(p):
            while root.setdefault(p, p) != p:
                p = root[p]
            return p

        triangles = [[tuple(round(c, 4) for c in points[i]) for i in index[t:t + 3]] for t in range(0, len(index), 3)]
        for a, b, c in triangles:
            root[find(a)] = find(b)
            root[find(b)] = find(c)
        pieces = {}
        for t in triangles:
            pieces.setdefault(find(t[0]), []).append(t)
        panes += pieces.values()
    random.Random(8).shuffle(panes)
    for n in range(GROUPS):
        out = []
        for pane in panes[n::GROUPS]:
            corners = [p for t in pane for p in t]
            middle = [(min(p[i] for p in corners) + max(p[i] for p in corners)) / 2 for i in range(3)]
            for t in pane:  # a little bigger, so it covers the pane
                q = [[middle[i] + (p[i] - middle[i]) * 1.06 for i in range(3)] for p in t]
                u, v = ([q[k][i] - q[0][i] for i in range(3)] for k in (1, 2))
                normal = [u[1] * v[2] - u[2] * v[1], u[2] * v[0] - u[0] * v[2], u[0] * v[1] - u[1] * v[0]]
                length = math.sqrt(sum(c * c for c in normal))
                if length > 1e-9:
                    out += [(p, [c / length for c in normal]) for p in q]
        blob = b"".join(struct.pack("<3f", *p) for p, _ in out) + b"".join(struct.pack("<3f", *k) for _, k in out)
        name = f"ARC_Castle_Lights_{n + 1:02}"
        (WORLD / f"{name}.bin").write_bytes(blob)
        size = len(out) * 12
        (WORLD / f"{name}.gltf").write_text(json.dumps({
            "asset": {"version": "2.0", "generator": "make_finale.py"}, "extensionsUsed": ["KHR_materials_emissive_strength"],
            "scene": 0, "scenes": [{"nodes": [0]}], "nodes": [{"mesh": 0, "name": name}],
            "meshes": [{"name": name, "primitives": [{"attributes": {"POSITION": 0, "NORMAL": 1}, "material": 0}]}],
            "materials": [{"name": "MAT_Castle_Light", "emissiveFactor": [1, 0.58, 0.2],
                           "extensions": {"KHR_materials_emissive_strength": {"emissiveStrength": 1.6}},
                           "pbrMetallicRoughness": {"baseColorFactor": [0.3, 0.16, 0.06, 1], "metallicFactor": 0, "roughnessFactor": 0.6}}],
            "accessors": [{"bufferView": 0, "componentType": 5126, "count": len(out), "type": "VEC3",
                           "min": [min(p[i] for p, _ in out) for i in range(3)], "max": [max(p[i] for p, _ in out) for i in range(3)]},
                          {"bufferView": 1, "componentType": 5126, "count": len(out), "type": "VEC3"}],
            "bufferViews": [{"buffer": 0, "byteOffset": 0, "byteLength": size, "target": 34962},
                            {"buffer": 0, "byteOffset": size, "byteLength": size, "target": 34962}],
            "buffers": [{"uri": f"{name}.bin", "byteLength": len(blob)}]}, indent=1))
    print(len(panes), "windows")


def place():
    text = SCENE.read_text()
    scene = json.loads(text)
    entities = [e for e in scene["entities"] if not e["id"].startswith("finale")]
    castle = next(e for e in entities if e["id"] == "arc_castle_main_01_1")["transform"]
    next(e for e in entities if e["id"] == "sky")["weather"] = {   # lets the script dim the sky; no clouds of its own
        "state": "clear", "drive_wind": False, "cloud_coverage": 0}
    x, y, z = castle["position"]
    new = [{"id": f"finale_windows_{n + 1}", "transform": castle, "mesh_renderer": {
        "model": f"models/world/ARC_Castle_Lights_{n + 1:02}.gltf", "visible": False, "casts_shadows": False}} for n in range(GROUPS)]
    for n, (dx, dy, dz, colour) in enumerate(((-26, 20, 46, [1, 0.35, 0.72]), (26, 20, 46, [1, 0.35, 0.72]), (0, 42, 40, [0.95, 0.45, 1])), 1):
        new.append({"id": f"finale_lamp_{n}", "transform": {"position": [x + dx, y + dy, z + dz]}, "light": {
            "type": "point", "color": colour, "intensity": 0, "range": 90, "enabled": False, "casts_shadows": False}})
    for n in (1, 2):
        new.append({"id": f"finale_flash_{n}", "transform": {"position": [x, y + 80, z + 20]}, "light": {
            "type": "point", "color": [1, 0.6, 0.9], "intensity": 0, "range": 160, "enabled": False, "casts_shadows": False}})
    new.append({"id": "finale", "script": {"path": "scripts/finale.lua", "properties": {
        "castle": [x, y, z], "view_from": [x, 27, 60], "view_to": [x, 49, z], "leave_after": 1.2, "leave_seconds": 11}}})
    i = next(i for i, e in enumerate(entities) if e["id"] == "game")
    scene["entities"] = entities[:i] + new + entities[i:]
    scene["preload_effects"] = [f"effects/{n}.json" for n in ("night", "rocket", "firework", "firework_ring")]
    SCENE.write_text(json.dumps(scene, indent=1) + ("\n" if text.endswith("\n") else ""))


if __name__ == "__main__":
    (GAME / "effects").mkdir(exist_ok=True)
    night_sky()
    bouquet()
    effects()
    windows()
    place()
