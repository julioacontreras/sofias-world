#!/usr/bin/env python3
"""Draws the icons of the on-screen keys (ui/*.png): white round-capped strokes on a transparent
background; and ui/shade.png, the soft gradient behind the prompts. Standard library only.

    python3 game/tools/make_ui_icons.py
"""
import math
import struct
import zlib
from pathlib import Path

SIZE = 128
STROKE = 7.5  # half width, pixels
RIGHT = [((28, 64), (100, 64)), ((70, 34), (100, 64)), ((70, 94), (100, 64))]


def distance(px, py, a, b):
    dx, dy = b[0] - a[0], b[1] - a[1]
    t = max(0.0, min(1.0, ((px - a[0]) * dx + (py - a[1]) * dy) / (dx * dx + dy * dy)))
    return math.hypot(px - a[0] - t * dx, py - a[1] - t * dy)


def write_png(path, segments):
    write_alpha(path, lambda x, y: STROKE + 0.5 - min(distance(x + 0.5, y + 0.5, a, b) for a, b in segments))


def write_alpha(path, alpha):
    rows = bytearray()
    for y in range(SIZE):
        rows.append(0)
        for x in range(SIZE):
            rows += bytes((255, 255, 255, round(255 * max(0.0, min(1.0, alpha(x, y))))))

    def chunk(kind, data):
        body = kind + data
        return struct.pack(">I", len(data)) + body + struct.pack(">I", zlib.crc32(body))

    header = struct.pack(">IIBBBBB", SIZE, SIZE, 8, 6, 0, 0, 0)
    path.write_bytes(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", header)
                     + chunk(b"IDAT", zlib.compress(bytes(rows), 9)) + chunk(b"IEND", b""))


out = Path(__file__).resolve().parent.parent / "ui"
out.mkdir(exist_ok=True)
write_png(out / "arrow_right.png", RIGHT)
write_png(out / "arrow_up.png", [tuple((y, SIZE - x) for x, y in s) for s in RIGHT])
write_png(out / "cross.png", [((36, 36), (92, 92)), ((92, 36), (36, 92))])
# A circular arrow: an open ring, clockwise, with its head at the end.
ring = [(64 + 34 * math.cos(math.radians(a)), 66 + 34 * math.sin(math.radians(a))) for a in range(0, 301, 10)]
tip = ring[-1]
write_png(out / "again.png", list(zip(ring, ring[1:]))
          + [(tip, (tip[0] - 2, tip[1] - 24)), (tip, (tip[0] - 24, tip[1] + 3))])
write_png(out / "arrow_left.png", [tuple((SIZE - x, y) for x, y in s) for s in RIGHT])



def loop(points):
    return list(zip(points, points[1:] + points[:1]))


# An open hand, a keyboard and a camera, for playing with the body.
write_png(out / "hand.png", loop([(44, 72), (44, 104), (84, 104), (90, 72)])
          + [((46, 74), (42, 38)), ((58, 70), (57, 26)), ((72, 70), (74, 26)), ((86, 74), (91, 38)),
             ((44, 92), (24, 68))])
write_png(out / "keyboard.png", loop([(18, 36), (110, 36), (110, 94), (18, 94)])
          + [((x, 56), (x + 0.1, 56)) for x in (38, 55, 73, 90)] + [((44, 75), (84, 75))])
lens = [(64 + 15 * math.cos(math.radians(a)), 72 + 15 * math.sin(math.radians(a))) for a in range(0, 360, 20)]
write_png(out / "camera.png", loop([(18, 42), (42, 42), (50, 28), (78, 28), (86, 42), (110, 42), (110, 100), (18, 100)])
          + loop(lens))


def shade(_, y):
    """Full at the top, eased to nothing at the bottom."""
    t = max(0.0, min(1.0, (y / (SIZE - 2) - 0.25) / 0.75))
    return 1 - t * t * (3 - 2 * t)


write_alpha(out / "shade.png", shade)
