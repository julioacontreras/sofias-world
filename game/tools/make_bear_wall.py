#!/usr/bin/env python3
"""Generates the wall that only the bear can jump, made of big toy bricks with studs, into ../models/world
(PRP_Brick_Wall_01, its origin on the ground, the path going through it along +X) and puts it with its
collider into the dream world's scene. The girl jumps 0.8 m and the bear three times that (jump_speed of
player.lua and bear.lua in the scene); the wall is between the two. Standard library only.

    python3 game/tools/make_bear_wall.py
"""
import json
import re

import make_gate

GAME = make_gate.OUT.parent.parent
SCENE = GAME / "scenes" / "dream_world.json"
S = 92.5                          # where on the lane (path.lua)
STUD = 0.375                      # from one stud to the next; everything else follows a toy brick's proportions
HEIGHT, RADIUS, TIP = STUD * 1.2, STUD * 0.3, STUD * 0.21
GAP, BEVEL = 0.003, 0.018
YELLOW = "yellow"
PINK, MINT, BLUE = make_gate.PINK, make_gate.MINT, make_gate.BLUE
make_gate.MATERIALS.update({      # shiny plastic: base color (linear), roughness, normal map
    PINK: ((0.8146, 0.2215, 0.3247), 0.3, "paint_n"),
    MINT: ((0.2215, 0.6294, 0.5841), 0.3, "paint_n"),
    BLUE: ((0.1877, 0.3349, 0.7610), 0.3, "paint_n"),
    YELLOW: ((0.90, 0.56, 0.12), 0.3, "paint_n"),
})
ROWS = [  # from the ground up: (studs along the wall, colour); the joints never line up
    [(4, BLUE), (4, YELLOW)],
    [(2, PINK), (4, MINT), (2, BLUE)],
    [(4, YELLOW), (4, PINK)],
    [(2, MINT), (4, BLUE), (2, YELLOW)],
]


def wall():
    m = make_gate.Mesh()
    width = sum(studs for studs, _ in ROWS[0]) * STUD
    for row, bricks in enumerate(ROWS):
        z, y = -width / 2, row * HEIGHT
        for studs, colour in bricks:
            z0, z1, y0, y1 = z + GAP, z + studs * STUD - GAP, y + GAP, y + HEIGHT - GAP
            m.slab(colour, [(z0, y0), (z1, y0), (z1, y1), (z0, y1)], 0, STUD - GAP, BEVEL)
            if row == len(ROWS) - 1:  # the others are inside the brick above
                for i in range(studs):
                    for x in (-STUD / 2, STUD / 2):
                        m.revolve(colour, x, y1, z + (i + 0.5) * STUD,
                                  [(RADIUS, -0.01), (RADIUS, TIP - 0.015), (RADIUS - 0.015, TIP), (0, TIP)], 24)
            z += studs * STUD
    m.write("PRP_Brick_Wall_01")
    return len(ROWS) * HEIGHT - GAP + TIP


def main():
    height = wall()
    lane = (GAME / "scripts" / "world_path.lua").read_text()
    points = [[float(v) for v in p.split(",")] for p in re.findall(r"\{\s*([-\d., ]+)\}", lane)]
    x, y, z, heading = points[round(S * 2)][:4]
    ground = y - 0.03
    new = [
        {"id": "bear_wall_bricks", "transform": {"position": [x, round(ground, 3), z], "rotation": [0, heading, 0]},
         "mesh_renderer": {"model": "models/world/PRP_Brick_Wall_01.gltf", "casts_shadows": True}},
        {"id": "bear_wall", "transform": {"position": [x, round(ground + height / 2, 3), z], "rotation": [0, heading, 0]},
         "collider": {"shape": "box", "size": [STUD * 2, round(height, 3), 3.4]}},
    ]
    text = SCENE.read_text()
    scene = json.loads(text)
    entities = [e for e in scene["entities"] if not e["id"].startswith("bear_wall")]
    i = next(i for i, e in enumerate(entities) if e["id"] == "game")
    scene["entities"] = entities[:i] + new + entities[i:]
    SCENE.write_text(json.dumps(scene, indent=1) + ("\n" if text.endswith("\n") else ""))
    print(f"a wall of {height:.2f} m at s = {S}")


if __name__ == "__main__":
    main()
