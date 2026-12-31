"""Drapes the girl's patchwork quilt over the bed and over her, with Blender's cloth simulation, and writes
../models/world/ROOM_Quilt_01. The bed's sizes come from make_room.py, her pose from make_sleep.py.

    python3 game/tools/make_sleep.py --mesh /tmp/body.json
    blender -b --factory-startup -P game/tools/make_room_cloth.py -- /tmp/body.json
"""
import json
import math
import sys
from pathlib import Path

import bpy
from mathutils import Vector

sys.path.insert(0, str(Path(__file__).resolve().parent))
import make_room
from make_room import FAR, FOOT, GIRL, GIRL_SCALE, HEAD, NEAR, TOP, Mesh

PATCH = 0.19                      # side of a patch
ALONG, ACROSS = 8, 9              # patches from her chest to the foot, patches across
ROUGH, MORE = 4, 3                # cells of a patch in the simulation, and what each is divided into after it
FINE = ROUGH * MORE
EDGE = GIRL[0] + 0.12              # where the quilt ends, below her shoulders
SKEW = -5                         # degrees: not quite straight on the bed
BAND = 1                          # patches of the turned-down edge
FRAMES = 100
LOWER = 45                        # frames in which its upper edge is laid down on her


def blender(p):                   # the game's +Y up to Blender's +Z up
    return p[0], -p[2], p[1]


def solid(name, points, faces, thickness):
    mesh = bpy.data.meshes.new(name)
    mesh.from_pydata([blender(p) for p in points], [], faces)
    o = bpy.data.objects.new(name, mesh)
    bpy.context.collection.objects.link(o)
    return o, thickness


def collide(o, thickness):
    bpy.context.view_layer.objects.active = o
    o.modifiers.new("Collision", "COLLISION")
    o.collision.thickness_outer = thickness
    o.collision.thickness_inner = 0.05
    o.collision.cloth_friction = 60


def box(name, low, high, bevel):
    bpy.ops.mesh.primitive_cube_add(size=1)
    o = bpy.context.object
    o.name = name
    a, b = Vector(blender(low)), Vector(blender(high))
    o.location, o.scale = (a + b) / 2, [abs(c) for c in b - a]
    bpy.ops.object.transform_apply(scale=True)
    m = o.modifiers.new("Bevel", "BEVEL")
    m.width, m.segments = bevel, 4
    collide(o, 0.012)


def body(path):
    data = json.loads(Path(path).read_text())
    points = [[p[i] * GIRL_SCALE + GIRL[i] for i in range(3)] for p in data["points"]]
    o, _ = solid("girl", points, data["triangles"], 0)
    m = o.modifiers.new("Remesh", "REMESH")   # one closed, simpler skin
    m.mode, m.voxel_size = "VOXEL", 0.012
    s = o.modifiers.new("Smooth", "SMOOTH")
    s.iterations = 6
    d = bpy.context.evaluated_depsgraph_get()
    mesh = bpy.data.meshes.new_from_object(o.evaluated_get(d))
    simple = bpy.data.objects.new("body", mesh)
    bpy.context.collection.objects.link(simple)
    bpy.data.objects.remove(o)
    collide(simple, 0.014)


def main():
    bpy.ops.object.select_all(action="SELECT")
    bpy.ops.object.delete()
    box("mattress", (FOOT, 0.25, FAR), (HEAD, TOP, NEAR), 0.05)
    box("frame", (FOOT - 0.06, 0.2, FAR - 0.07), (HEAD, 0.35, NEAR + 0.07), 0.02)
    box("floor", (-6, -0.2, -1), (1, 0.0, 6), 0.01)
    body(sys.argv[sys.argv.index("--") + 1])

    nu, nv = ALONG * ROUGH, ACROSS * ROUGH
    c, s = math.cos(math.radians(SKEW)), math.sin(math.radians(SKEW))
    middle = (FAR + NEAR) / 2 + 0.06
    points = []
    for j in range(nv + 1):
        for i in range(nu + 1):
            x, z = -i / ROUGH * PATCH, (j / ROUGH - ACROSS / 2) * PATCH
            points.append((EDGE + x * c - z * s, TOP + 0.34, middle + x * s + z * c))
    at = lambda i, j: j * (nu + 1) + i
    quilt, _ = solid("quilt", points, [(at(i, j), at(i + 1, j), at(i + 1, j + 1), at(i, j + 1)) for j in range(nv) for i in range(nu)], 0)
    # The edge is held and put down where she and the bed are; the rest falls.
    bpy.context.view_layer.update()
    graph, scene = bpy.context.evaluated_depsgraph_get(), bpy.context.scene
    held = [j for j in range(nv + 1) if FAR + 0.05 < points[at(0, j)][2] < NEAR - 0.05]
    quilt.hide_set(True)
    quilt.hide_viewport = True
    graph = bpy.context.evaluated_depsgraph_get()
    height = []
    for j in held:
        x, _, z = points[at(0, j)]
        hit, spot, *_ = scene.ray_cast(graph, Vector(blender((x, 2, z))), Vector((0, 0, -1)))
        height.append(spot.z)
    quilt.hide_viewport = False
    quilt.hide_set(False)
    height = [sum(height[max(0, k - 2):k + 3]) / len(height[max(0, k - 2):k + 3]) for k in range(len(height))]
    print("edge", [round(h, 3) for h in height[::3]])
    group = quilt.vertex_groups.new(name="held")
    group.add([at(0, j) for j in held], 1, "REPLACE")
    quilt.shape_key_add(name="Basis")
    down = quilt.shape_key_add(name="down")
    for j, h in zip(held, height):
        down.data[at(0, j)].co.z = h + 0.03
    down.value = 0
    down.keyframe_insert("value", frame=1)
    down.value = 1
    down.keyframe_insert("value", frame=LOWER)
    m = quilt.modifiers.new("Cloth", "CLOTH")
    m.settings.vertex_group_mass = "held"
    k = m.settings
    k.quality, k.mass, k.air_damping = 12, 0.6, 5
    k.tension_stiffness = k.compression_stiffness = 30
    k.shear_stiffness, k.bending_stiffness = 15, 9
    k.bending_damping, k.tension_damping = 5, 10
    m.collision_settings.collision_quality = 3
    m.collision_settings.distance_min = 0.012
    m.collision_settings.use_self_collision = True
    m.collision_settings.self_distance_min = 0.02
    m.point_cache.frame_end = FRAMES
    scene.frame_end = FRAMES
    for f in range(1, FRAMES + 1):
        scene.frame_set(f)
    done = quilt.evaluated_get(bpy.context.evaluated_depsgraph_get()).to_mesh()
    flat = [(v.co.x, v.co.z, -v.co.y) for v in done.vertices]
    rows = [finer([Vector(flat[at(i, j)]) for i in range(nu + 1)]) for j in range(nv + 1)]
    columns = [finer(list(c)) for c in zip(*rows)]
    write([list(r) for r in zip(*columns)], nu * MORE, nv * MORE)


def finer(line):
    """A smooth curve through the points, MORE steps from one to the next."""
    line = [line[0] * 2 - line[1], *line, line[-1] * 2 - line[-2]]
    out = []
    for a, b, c, d in zip(line, line[1:], line[2:], line[3:]):
        for k in range(MORE):
            t = k / MORE
            out.append((b * 2 + (c - a) * t + (a * 2 - b * 5 + c * 4 - d) * t * t + (b * 3 - a - c * 3 + d) * t ** 3) / 2)
    return out + [line[-2]]


def write(P, nu, nv):
    """Padding between the seams, a turned-down edge and a border round it."""
    def normals(Q):
        out = []
        for j in range(nv + 1):
            row = []
            for i in range(nu + 1):
                u = Q[j][min(i + 1, nu)] - Q[j][max(i - 1, 0)]
                v = Q[min(j + 1, nv)][i] - Q[max(j - 1, 0)][i]
                row.append(u.cross(v).normalized())
            out.append(row)
        return out

    N = normals(P)
    if sum(N[nv // 2][i].y for i in range(nu)) < 0:
        N = [[-n for n in row] for row in N]
        sign = -1
    else:
        sign = 1

    def padding(i, j):
        a, b = (i / FINE) % 1, (j / FINE) % 1
        puff = (max(0, math.sin(math.pi * a)) * max(0, math.sin(math.pi * b))) ** 0.42
        return 0.004 + 0.02 * puff

    Q = [[P[j][i] + N[j][i] * padding(i, j) for i in range(nu + 1)] for j in range(nv + 1)]
    M = [[n * sign for n in row] for row in normals(Q)]
    m = Mesh()

    def sheet(material, Q, M, i0, i1, repeat):
        for j in range(nv):
            for i in range(i0, i1):
                corner = ((i, j), (i + 1, j), (i + 1, j + 1), (i, j + 1))
                m.quad(material, [tuple(Q[b][a]) for a, b in corner], [tuple(M[b][a]) for a, b in corner],
                       [(a / FINE * repeat, b / FINE * repeat) for a, b in corner])

    sheet("patches", Q, M, 0, nu, 0.25)
    under = [[P[j][i] - N[j][i] * 0.004 for i in range(nu + 1)] for j in range(nv + 1)]
    sheet("sheet", under, [[-n for n in row] for row in N], 0, nu, 0.5)

    # The edge at her shoulders is turned down: a thick band of yellow check over the first patches.
    w = round(BAND * FINE * 0.8)
    top = [[P[j][i] + N[j][i] * (0.012 + 0.034 * max(0, math.sin(math.pi * min(1, (i + 0.4) / (w + 0.8)))) ** 0.45) for i in range(nu + 1)] for j in range(nv + 1)]
    band = [[n * sign for n in row] for row in normals(top)]
    sheet("gingham_yellow", top, band, 0, w, 0.45)
    for i in (0, w):
        m.tube("gingham_pink", [tuple(P[j][i] + N[j][i] * 0.014) for j in range(nv + 1)], 0.0135, 10)
    border = [(i, 0) for i in range(w, nu)] + [(nu, j) for j in range(nv)] + [(i, nv) for i in range(nu, w - 1, -1)]
    m.tube("felt_blue", [tuple(P[j][i] + N[j][i] * 0.003) for i, j in border], 0.0125, 10)
    for j in (0, nv):
        m.tube("gingham_yellow", [tuple(P[j][i] + N[j][i] * 0.014) for i in range(w + 1)], 0.018, 10)
    m.write("ROOM_Quilt_01")
    places = {}                   # for the buttons and stars sewn on it
    for name, i, j in (("button_pink", 2.5, 4.5), ("button_mint", 5.5, 4.0), ("star_1", 1.5, 6.5), ("star_2", 3.5, 7.5), ("star_3", 6.5, 3.5), ("star_4", 6.5, 7.5)):
        a, b = round(i * FINE), round(j * FINE)
        p, n = P[b][a] + N[b][a] * 0.018, N[b][a]
        places[name] = [[round(c, 4) for c in p], [round(c, 4) for c in n]]
    (make_room.GAME / "tools" / "quilt_places.json").write_text(json.dumps(places, indent=1) + "\n")


main()
