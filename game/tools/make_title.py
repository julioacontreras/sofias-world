"""The game's title, "Sofia's World": ui/title.png (the letters), ui/title_trail.png (the golden dust behind them) and
ui/spark.png (one star; scripts/menu.lua makes them twinkle). And the drawings on the cards under it: ui/play_keyboard.png,
ui/play_camera.png and ui/play_voice.png; the gear of the settings, ui/settings.png; and the microphone of the prompts,
ui/microphone.png.

The letters' shapes are traced from tools/title_drawing.png, which says "Sophia's": sofia() takes out its "ph" and
draws an "f" in the same style. They are painted again at three times its size: cream with a
gradient and a bevel, a brown rim and a thick lower edge. Needs numpy, which Blender's Python has:
  /Applications/Blender.app/Contents/Resources/5.3/python/bin/python3.13 tools/make_title.py [icons]
With "icons" it only draws the cards' icons, the gear and the microphone.
"""
import math
import struct
import sys
import zlib
from pathlib import Path

import numpy as np

GAME = Path(__file__).resolve().parent.parent
SCALE, FINE = 3, 2          # size against the drawing; the shapes are worked out FINE times finer still
rnd = np.random.default_rng(5)


def read_png(path):
    data, i, body = path.read_bytes(), 8, b""
    while i < len(data):
        n, kind = struct.unpack(">I4s", data[i:i + 8])
        if kind == b"IHDR":
            w, h, depth, colour = struct.unpack(">IIBB", data[i + 8:i + 18])
            assert depth == 8 and colour in (2, 6)
        if kind == b"IDAT":
            body += data[i + 8:i + 8 + n]
        i += n + 12
    ch = 3 if colour == 2 else 4
    raw, out = zlib.decompress(body), np.zeros((h, w * ch), int)
    for y in range(h):
        kind, line = raw[y * (w * ch + 1)], raw[y * (w * ch + 1) + 1:(y + 1) * (w * ch + 1)]
        up, row = out[y - 1] if y else [0] * (w * ch), [0] * (w * ch)
        for x, v in enumerate(line):
            a, b, c = row[x - ch] if x >= ch else 0, int(up[x]), int(up[x - ch]) if x >= ch else 0
            if kind == 4:
                p = a + b - c
                pa, pb, pc = abs(p - a), abs(p - b), abs(p - c)
                guess = a if pa <= pb and pa <= pc else b if pb <= pc else c
            else:
                guess = (0, a, b, (a + b) // 2)[kind]
            row[x] = (v + guess) & 255
        out[y] = row
    return out.reshape(h, w, ch)[..., :3].astype(float)


def write_png(name, rgba):
    a = np.clip(np.round(rgba), 0, 255).astype(np.uint8)
    h, w, _ = a.shape
    raw = b"".join(b"\0" + a[y].tobytes() for y in range(h))
    chunk = lambda kind, data: struct.pack(">I", len(data)) + kind + data + struct.pack(">I", zlib.crc32(kind + data))
    (GAME / "ui" / name).write_bytes(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 6, 0, 0, 0))
                                     + chunk(b"IDAT", zlib.compress(raw, 9)) + chunk(b"IEND", b""))
    print("ui/" + name, w, "x", h)


def blur(a, sigma):
    r = int(sigma * 3 + 1)
    k = np.exp(-0.5 * (np.arange(-r, r + 1) / sigma) ** 2)
    k /= k.sum()
    for axis in (0, 1):
        pad = [(0, 0)] * a.ndim
        pad[axis] = (r, r)
        p = np.pad(a, pad, "edge")
        a = sum(w * np.take(p, np.arange(i, i + a.shape[axis]), axis) for i, w in enumerate(k))
    return a


def enlarge(a, n):
    h, w = a.shape
    y, x = (np.arange(h * n) + 0.5) / n - 0.5, (np.arange(w * n) + 0.5) / n - 0.5

    def cubic(a, t, axis):
        i = np.floor(t).astype(int)
        f = t - i
        out = 0
        for k in range(-1, 3):
            d = np.abs(f - k)
            c = np.where(d <= 1, 1.5 * d ** 3 - 2.5 * d ** 2 + 1, np.where(d < 2, -0.5 * d ** 3 + 2.5 * d ** 2 - 4 * d + 2, 0))
            out = out + np.take(a, np.clip(i + k, 0, a.shape[axis] - 1), axis) * (c[:, None] if axis == 0 else c)
        return out

    return cubic(cubic(a, y, 0), x, 1)


def shrink(a, n):
    h, w = a.shape[0] // n, a.shape[1] // n
    return a[:h * n, :w * n].reshape(h, n, w, n, -1).mean((1, 3))


def distance(mask):
    """To the nearest pixel of the mask (jump flooding)."""
    h, w = mask.shape
    Y, X = np.mgrid[:h, :w].astype(np.int32)
    by, bx = np.where(mask, Y, -9999), np.where(mask, X, -9999)
    best = ((by - Y).astype(float) ** 2 + (bx - X).astype(float) ** 2)
    step = 64                                   # farther than 128 pixels does not matter here
    while step:
        for dy in (-step, 0, step):
            for dx in (-step, 0, step):
                if dy or dx:
                    ys, xs = np.clip(np.arange(h) + dy, 0, h - 1), np.clip(np.arange(w) + dx, 0, w - 1)
                    cy, cx = by[ys][:, xs], bx[ys][:, xs]
                    d = (cy - Y).astype(float) ** 2 + (cx - X).astype(float) ** 2
                    k = d < best
                    by, bx, best = np.where(k, cy, by), np.where(k, cx, bx), np.where(k, d, best)
        step //= 2
    return np.sqrt(best)


def letters(a):
    """The cream of the letters, without the stars and the dust: a smooth field, 0 at their edge."""
    light = a @ [0.3, 0.6, 0.1]
    Y, X = np.mgrid[:a.shape[0], :a.shape[1]]                   # a pale cloud touches the S and the o
    cloud = (X > 98) & (X < 143.5) & (Y > 69) & (Y < np.interp(X, (90, 107.4, 120.3, 138.5, 144), (66.5, 79.4, 91.5, 110, 115)))
    light = np.where(cloud, 75, light)
    cream = (light > 138) & (a[..., 0] > a[..., 2] + 4)
    h, w = cream.shape
    keep, seen = np.zeros_like(cream), np.zeros_like(cream)
    for y, x in zip(*np.nonzero(cream)):
        if seen[y, x]:
            continue
        part, stack = [], [(y, x)]
        seen[y, x] = True
        while stack:
            p = stack.pop()
            part.append(p)
            for q in ((p[0], p[1] + 1), (p[0] + 1, p[1]), (p[0], p[1] - 1), (p[0] - 1, p[1])):
                if 0 <= q[0] < h and 0 <= q[1] < w and cream[q] and not seen[q]:
                    seen[q] = True
                    stack.append(q)
        ys, xs = zip(*part)
        high, wide = max(ys) - min(ys), max(xs) - min(xs)
        dot = 330 < min(xs) and max(xs) < 363 and min(ys) > 30          # the star over the i
        if (len(part) > 800 and wide < 130 and min(xs) > 40) or dot and len(part) > 200 or min(xs) > 420 and high > 25 and len(part) > 200:
            if not (200 < min(xs) < 275 and min(ys) < 70):              # the p and the h (sofia)
                keep[tuple(zip(*part))] = True
    near = keep.copy()
    for _ in range(3):
        near[1:] |= near[:-1].copy(); near[:-1] |= near[1:].copy(); near[:, 1:] |= near[:, :-1].copy(); near[:, :-1] |= near[:, 1:].copy()
    return np.where(near, np.minimum(light, 215), 75) - 146


def sofia(field):
    """The letters' field with an "f" where the drawing has "ph", the line closed up and made a little larger."""
    h, w = field.shape
    line = 169                                                  # above it "Sofia's", below it "World"
    top = np.full((h, w), -71.0)
    top[:, 43:246] = field[:, :203]                             # "So"
    top[:, 291:w - 41] = field[:, 332:]                         # "ia's"
    top[line:] = -71

    # The f: discs along its spine, x, y and radius; then its bar and its foot.
    Y, X = np.mgrid[:h, :w].astype(float)
    d = np.full((h, w), -99.0)
    for stroke in ([(261, 127, 7.2), (261, 110, 7), (261, 88, 7), (261, 70, 7.1), (262, 56, 7.2), (265.5, 45, 6.9), (272, 38.5, 6),
                    (278, 38, 5), (282, 42, 4.6), (282, 47, 4.8), (279.5, 49, 4.3)],
                   [(247.5, 76.5, 1.6), (252, 74.5, 3.3), (261, 74, 4), (271, 74, 3.8), (278, 72.5, 3.2), (283, 69.5, 1.4)],
                   [(249, 134, 1.7), (254, 132.6, 3), (261, 131.5, 4.4), (268, 132.6, 3), (273, 134, 1.7)]):
        for x, y, r in spline(stroke, 160):
            d = np.maximum(d, r - np.hypot(X - x, Y - y))
    top = np.maximum(top, np.clip(d * 45, -71, 69))

    grow = 1.12                                                 # about the middle of the line, a little above its foot
    y, x = (np.arange(h) - 135) / grow + 138, (np.arange(w) - 272) / grow + 271.5
    for axis, t in ((0, y), (1, x)):
        t = np.clip(t, 0, top.shape[axis] - 1.001)
        i = t.astype(int)
        f = t - i
        a, b = np.take(top, i, axis), np.take(top, i + 1, axis)
        f = f[:, None] if axis == 0 else f
        top = a * (1 - f) + b * f
    world = np.full((h, w), -71.0)
    world[line:] = field[line:]
    return np.maximum(top, world)


def smooth(t):
    t = np.clip(t, 0, 1)
    return t * t * (3 - 2 * t)


def title(a):
    n = SCALE * FINE
    inside = blur(enlarge(sofia(letters(a)), n), 0.55 * n) > 0
    h, w = inside.shape
    core = distance(~inside) > 1.5 * n                          # drops the glints on the rim, thinner than any letter
    inside = (distance(core) < 1.5 * n + 0.5)
    inside = distance(distance(inside) >= 1.2 * n) >= 1.2 * n   # and fills the cracks
    inside = blur(inside.astype(float), 0.5 * n) > 0.5
    d = (distance(~inside) - distance(inside)) / n              # in the drawing's pixels, positive inside
    Y = np.mgrid[:h, :w][0] / n

    rgb, alpha = np.zeros((h, w, 3)), np.zeros((h, w))

    def lay(colour, cover):
        nonlocal rgb, alpha
        cover = np.clip(cover, 0, 1)
        total = cover + alpha * (1 - cover)
        rgb = (np.asarray(colour, float) * cover[..., None] + rgb * (alpha * (1 - cover))[..., None]) / np.maximum(total, 1e-6)[..., None]
        alpha = total

    down = lambda f, y: np.concatenate([np.full((round(y * n), w), -99.0), f[:h - round(y * n)]]) if y else f
    over = lambda f, edge: (f + edge) * n + 0.5
    lay((30, 10, 16), 0.55 * smooth((blur(down(d, 5.0), 2.2 * n) + 9) / 9))         # shadow on the room
    deep = 3.4
    for i in range(12, -1, -1):                                                     # the thick lower edge
        y = deep * i / 12
        lay(np.array((58, 27, 12)) + np.array((34, 19, 8)) * (1 - i / 12), over(down(d, y), 4.6))
    lay((66, 31, 13), over(d, 4.6))
    lay((156, 92, 42), over(d, 3.7))
    lay((112, 60, 26), over(d, 2.6))
    lay((78, 38, 16), over(d, 1.2))

    top = np.where(Y < 170, 27, 172)                                                # each line has its own gradient
    t = np.clip((Y - top) / np.where(Y < 170, 125, 56), 0, 1)[..., None]
    face = np.array((255, 247, 219)) * (1 - t) + np.array((240, 205, 146)) * t
    grain = blur(rnd.normal(size=(h // n + 1, w // n + 1)), 3.5)
    face = face + (enlarge(grain, n)[:h, :w] * 60)[..., None] * (1, 1.05, 1.3)
    gy, gx = np.gradient(blur(d, 0.8 * n))
    slope = (gx * 0.55 + gy * 0.83) * n                                             # light from the upper left
    edge = np.exp(-((d - 1.9) / 1.5) ** 2) * (d > 0)
    face = face + (edge * np.clip(slope, 0, 1) * 34)[..., None] - (edge * np.clip(-slope, 0, 1))[..., None] * (34, 52, 66)
    line = np.exp(-((d - 2.3) / 0.38) ** 2) * 0.34                                  # a fine groove inside the edge
    face = face * (1 - line[..., None]) + np.array((196, 142, 84)) * line[..., None]
    lay(np.clip(face, 0, 255), over(d, 0))
    big = np.concatenate([rgb * alpha[..., None], alpha[..., None]], 2)
    small = shrink(big, FINE)
    write_png("title.png", np.concatenate([small[..., :3] / np.maximum(small[..., 3:], 1e-6), small[..., 3:] * 255], 2))
    return h // FINE, w // FINE


# The dust's way round the title, in the drawing's pixels. scripts/menu.lua sends sparks along the same points.
TRAIL = [[(60, 97), (38, 118), (27, 148), (38, 172), (68, 188), (100, 193), (136, 189), (180, 180), (228, 168), (272, 155), (305, 150),
          (347, 151), (387, 159), (423, 170), (459, 175), (490, 166), (511, 145), (517, 121), (508, 100), (487, 92)]]


def spline(points, count):
    p = np.array([points[0]] + points + [points[-1]], float)
    t = np.linspace(0, len(points) - 1 - 1e-6, count)
    i = t.astype(int)
    f = (t - i)[:, None]
    a, b, c, d = (p[i + k] for k in range(4))
    return 0.5 * (2 * b + (c - a) * f + (2 * a - 5 * b + 4 * c - d) * f ** 2 + (3 * b - 3 * c + d - a) * f ** 3)


def trail(h, w):
    glow, dust = np.zeros((h, w)), np.zeros((h, w))
    Y, X = np.mgrid[:h, :w]

    def dot(where, x, y, r, bright):
        r *= SCALE
        x, y = x * SCALE, y * SCALE
        x0, x1, y0, y1 = int(max(0, x - 3 * r - 1)), int(min(w, x + 3 * r + 2)), int(max(0, y - 3 * r - 1)), int(min(h, y + 3 * r + 2))
        if x0 < x1 and y0 < y1:
            where[y0:y1, x0:x1] += bright * np.exp(-((X[y0:y1, x0:x1] - x) ** 2 + (Y[y0:y1, x0:x1] - y) ** 2) / (r * r))

    for points in TRAIL:
        path = spline(points, 5200)
        for k, (x, y) in enumerate(path):
            t = k / len(path)
            fade = min(1, t / 0.08, (1 - t) / 0.08)
            if k % 4 == 0:
                dot(glow, x, y, 3.4, 0.045 * fade)
                dot(glow, x, y, 0.9, 0.09 * fade)
            side = rnd.normal() * (2.4 if rnd.random() < 0.7 else 6.5)
            dot(dust, x + rnd.normal() * 1.5, y + side, rnd.uniform(0.22, 0.5), rnd.uniform(0.15, 0.75) * fade)
        for _ in range(70):
            x, y = path[rnd.integers(len(path))]
            dot(dust, x + rnd.normal() * 6, y + rnd.normal() * 9, rnd.uniform(0.6, 1.1), rnd.uniform(0.5, 1))
    bright = 1 - np.exp(-(glow + dust * 1.2))
    k = np.clip(dust, 0, 1)[..., None]
    rgb = np.array((255, 200, 96)) * (1 - k) + np.array((255, 244, 206)) * k
    write_png("title_trail.png", np.concatenate([rgb, bright[..., None] * 255], 2))


def spark():
    n = 128
    y, x = np.abs((np.mgrid[:n, :n] + 0.5) / n * 2 - 1)
    x = x * 1.25
    star = smooth((0.86 - (x ** 0.5 + y ** 0.5) ** 2 * 0.92) / 0.10)
    glow = 0.75 * np.exp(-(x * x + y * y) / 0.075) * smooth((1 - np.hypot(x, y)) / 0.3)
    cover = 1 - (1 - star) * (1 - glow)
    rgb = np.array((255, 196, 92)) * (1 - star[..., None]) + np.array((255, 245, 210)) * star[..., None]
    write_png("spark.png", np.concatenate([rgb, cover[..., None] * 255], 2))


def icons():
    n = 256                                     # drawn on 64 x 64
    y, x = (np.mgrid[:n, :n] + 0.5) / n * 64

    def frame(x0, y0, x1, y1, r):               # signed distance to a rounded box
        qx, qy = np.abs(x - (x0 + x1) / 2) - (x1 - x0) / 2 + r, np.abs(y - (y0 + y1) / 2) - (y1 - y0) / 2 + r
        return np.hypot(np.maximum(qx, 0), np.maximum(qy, 0)) + np.minimum(np.maximum(qx, qy), 0) - r

    def way(points):
        d = np.full_like(x, 99)
        for (ax, ay), (bx, by) in zip(points, points[1:]):
            t = np.clip(((x - ax) * (bx - ax) + (y - ay) * (by - ay)) / ((bx - ax) ** 2 + (by - ay) ** 2 + 1e-9), 0, 1)
            d = np.minimum(d, np.hypot(x - ax - t * (bx - ax), y - ay - t * (by - ay)))
        return d

    def save(name, shapes):
        d = np.minimum.reduce(shapes)
        write_png(name, np.concatenate([np.full((n, n, 3), 255.0), (np.clip(-d * n / 64 + 0.5, 0, 1) * 255)[..., None]], 2))

    line = lambda d, w=1.15: np.abs(d) - w
    ring = lambda cx, cy, r: np.hypot(x - cx, y - cy) - r
    cord = [(32 + 0.4 * math.sin(t * 3), 22 - 5 * t) if t < 0.5 else (32.4 + 14 * (t - 0.5) * 2 * 0.95, 19 - 4 * smooth((t - 0.5) * 2) - 5 * max(0, t - 0.8) / 0.2 * 0.8)
            for t in np.linspace(0, 1, 24)]
    keys = [frame(a, 28.6, a + 3.6, 32.2, 0.9) for a in np.linspace(9.6, 50.8, 7)]
    keys += [frame(a, 35.6, a + w, 39.2, 0.9) for a, w in ((9.6, 6.4), (19.2, 3.6), (26.0, 3.6), (32.8, 3.6), (39.6, 3.6), (46.4, 8.0))]
    keys += [frame(9.6, 42.6, 13.8, 46.2, 0.9), frame(18.6, 42.6, 45.4, 46.2, 1.2), frame(50.2, 42.6, 54.4, 46.2, 0.9)]
    save("play_keyboard.png", [line(frame(3.5, 22.5, 60.5, 52, 5)), way(cord) - 1.15] + keys)
    glint = [(32 + 7.6 * math.cos(a), 26 + 7.6 * math.sin(a)) for a in np.linspace(math.pi * 1.02, math.pi * 1.5, 12)]
    foot = [(21.5, 47.6), (15.6, 54), (15.2, 57.2), (16.8, 58.6), (47.2, 58.6), (48.8, 57.2), (48.4, 54), (42.5, 47.6)]
    save("play_camera.png", [line(ring(32, 26, 22.5)), line(ring(32, 26, 12.2)), ring(32, 8.6, 1.5), way(glint) - 1.0, way(foot) - 1.15])
    cup = [(32 + 15.5 * math.cos(a), 29 + 15.5 * math.sin(a)) for a in np.linspace(0, math.pi, 24)]
    stand = [way([(47.5, 24)] + cup + [(16.5, 24)]), way([(32, 44.5), (32, 57)]), way([(22, 57.6), (42, 57.6)])]
    save("play_voice.png", [line(frame(22.5, 5, 41.5, 38, 9.5)), way([(28.5, 15), (35.5, 15)]) - 1.0, way([(28.5, 21), (35.5, 21)]) - 1.0]
         + [d - 1.15 for d in stand])
    save("microphone.png", [frame(23, 4, 41, 38, 9)] + [d - 2.6 for d in stand])
    angle, far = np.arctan2(y - 32, x - 32), np.hypot(x - 32, y - 32)
    tooth = smooth((np.cos(angle * 8) + 0.35) / 0.7)
    save("settings.png", [np.maximum(far - 20.5 - 7 * tooth, 9.5 - far)])


if __name__ == "__main__":
    icons()
    if sys.argv[1:] != ["icons"]:
        trail(*title(read_png(GAME / "tools" / "title_drawing.png")))
        spark()
