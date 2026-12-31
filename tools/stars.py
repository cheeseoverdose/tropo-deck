#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 The Tropo Deck Authors
#
# stars.py - what Star fix on the T-Display P4 knows beforehand: main/p4/star_data.inc, for main/p4/starfix.c
#
#   python3 tools/stars.py ../tropo-tab NATURAL_EARTH
#
# The first two are taken from Tropo Tab, which has the same page:
#
#   the stars             web/stars.json: the Yale Bright Star Catalogue (Hoffleit and Warren, 5th edition) down to magnitude 5.6, each where it is in
#                         2027. Seven bytes each here: how far round (24 bits of a circle), how far up (24 bits of half of one) and how bright
#   how gravity leans     assets/new-zealand.lean: the slope of LINZ's NZGeoid2016 (Toitu Te Whenua Land Information New Zealand, CC BY 4.0), every
#                         minute of arc: 1.8 km. The firmware has all of that for the North Island and 10 km off its shores; and for the rest of New
#                         Zealand, and 25 km off its shores, a point every three minutes: those that fit all of them best when it is read off in straight
#                         lines between. Tropo Tab's own two maps can go on the card (docs/t-display-p4.md)
#   where the land is     ne_10m_land.geojson and ne_10m_minor_islands.geojson of Natural Earth (public domain), from
#                         github.com/nvkelso/natural-earth-vector, geojson/: nothing of it is in the firmware, only which points are left out
#
# Needs numpy, scipy and pillow.
import json
import os
import struct
import sys
import zlib

import numpy as np
from scipy.linalg import solveh_banded
from scipy.ndimage import binary_erosion, distance_transform_edt

EVERY = 3
NONE = -128             # there is nothing known at that point (starfix.c knows it by its first number)
OUT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "main", "p4", "star_data.inc")


def fit(v, k):
    """Of every k-th row, what fits all the rows best when it is read off in straight lines between those"""
    n = (v.shape[0] - 1) // k + 1
    b = v[::k].astype(float)
    d, off = np.ones(n), 0.0
    for j in range(1, k):
        w = 1 - j / k
        b[:-1] += w * v[j::k][:n - 1]
        b[1:] += (1 - w) * v[j::k][:n - 1]
        d[:-1] += w * w
        d[1:] += (1 - w) ** 2
        off += w * (1 - w)
    return solveh_banded(np.stack([np.r_[0, np.full(n - 1, off)], d]), b)


def shore(folder, south, west, step, rows, cols):
    """How far each point is from land, km"""
    from PIL import Image, ImageDraw
    fine = 6
    im = Image.new("1", (cols * fine, rows * fine))
    d = ImageDraw.Draw(im)
    for name in ("ne_10m_land", "ne_10m_minor_islands"):
        with open(os.path.join(folder, name + ".geojson"), encoding="utf-8") as f:
            for one in json.load(f)["features"]:
                g = one["geometry"]
                for p in g["coordinates"] if g["type"] == "MultiPolygon" else [g["coordinates"]]:
                    for turn in (0, 360):                       # (some of it is east of the date line)
                        xy = [(((q[0] + turn - west) / step + 0.5) * fine, ((q[1] - south) / step + 0.5) * fine) for q in p[0]]
                        x, y = [q[0] for q in xy], [q[1] for q in xy]
                        if max(x) > 0 and min(x) < im.width and max(y) > 0 and min(y) < im.height:
                            d.polygon(xy, fill=1)
    km = step * 111.19 / fine
    far = distance_transform_edt(~np.array(im), sampling=(km, km * np.cos(np.radians(41))))
    return far.reshape(rows, fine, cols, fine).min(axis=(1, 3))


def squeeze(v, keep, south, west, step, unit):
    """A map of only some points: its head, a bit for each point that is there, and how much more each number is than those before it say"""
    r, c = np.where(keep.any(1))[0], np.where(keep.any(0))[0]
    r0, r1, c0, c1 = r[0], r[-1] + 1, c[0], c[-1] + 1
    v, keep = v[r0:r1, c0:c1].astype(np.int64), keep[r0:r1, c0:c1]
    n, m = keep.shape
    at, out = np.zeros((n + 1, m + 1, 2), np.int64), np.zeros((n, m, 2), np.uint8)
    for i in range(n):
        for j in range(m):
            say = at[i, j + 1] + at[i + 1, j] - at[i, j]        # as steep as it was: what isn't there goes on like that, and takes no room
            if keep[i, j]:
                out[i, j] = (v[i, j] - say) & 255
                say = v[i, j]
            at[i + 1, j + 1] = say
    head = struct.pack("<8sIIiiII", b"LEANMAP1", n, m, south + r0 * step, west + c0 * step, step, unit)
    return n, m, zlib.compress(head + np.packbits(keep, bitorder="little").tobytes() + out.tobytes(), 9)


def rows(b):
    return "".join("\t" + " ".join("%d," % v for v in b[i:i + 40]) + "\n" for i in range(0, len(b), 40))


def main(tab, earth):
    with open(os.path.join(tab, "app", "src", "main", "python", "tropotab", "web", "stars.json"), encoding="utf-8") as f:
        stars = json.load(f)
    assert all(a[2] <= b[2] for a, b in zip(stars, stars[1:])), "the brightest first"
    packed = b"".join((round(r[0] / 360 * (1 << 24)) % (1 << 24)).to_bytes(3, "little") + round((r[1] / 180 + 0.5) * ((1 << 24) - 1)).to_bytes(3, "little") +
                      bytes([round((r[2] + 2) / 0.04)]) for r in stars)
    named = [r[3] if r[3].isascii() else "" for r in stars if r[2] < 2.3]
    with open(os.path.join(tab, "app", "src", "main", "assets", "new-zealand.lean"), "rb") as f:
        b = f.read()
    magic, n, m, south, west, step, unit = struct.unpack("<8sIIiiII", b[:32])
    assert magic == b"LEANMAP1" and (n - 1) % EVERY == 0 and (m - 1) % EVERY == 0
    q = np.frombuffer(b, np.int8, offset=32).reshape(n, m, 2)
    assert q[..., 0].min() > NONE
    far = shore(earth, south / 3600, west / 3600, step / 3600, n, m)
    lon, lat = np.meshgrid((west + np.arange(m) * step) / 3600, (south + np.arange(n) * step) / 3600)
    # the North Island: what is north and east of the middle of Cook Strait
    north = (lat > -41.75) & (lon > 172.4) & ((lon > 174.45) | (lat > -40.35)) & ~((lon < 174.55) & (lat < -40.9)) & (far <= 10)
    few = np.stack([np.round(fit(fit(q[..., k].astype(float), EVERY).T, EVERY).T) for k in (0, 1)], axis=2)
    rest = ((far <= 25) & ~binary_erosion(north, iterations=EVERY + 1))[::EVERY, ::EVERY]
    maps = [("ni", squeeze(q, north, south, west, step, unit)), ("nz", squeeze(few, rest, south, west, step * EVERY, unit))]
    with open(OUT, "w", encoding="utf-8") as o:
        o.write("// SPDX-License-Identifier: MIT\n// Copyright (c) 2026 The Tropo Deck Authors\n// Made by tools/stars.py, which says what it is and whose\n")
        o.write("#define STARS %d\nstatic const uint8_t star_rows[STARS][7] = {\n%s};\n" % (len(stars), "".join("\t" + " ".join("{ %s }," % ", ".join(map(str, packed[i * 7:i * 7 + 7]))
                                                                                                           for i in range(k, min(len(stars), k + 6))) + "\n" for k in range(0, len(stars), 6))))
        o.write("#define STAR_NAMED %d\nstatic const char star_names[] =\n%s;\n" % (len(named), "\n".join('\t"%s"' % "".join(v + "\\0" for v in named[i:i + 10]) for i in range(0, len(named), 10))))
        o.write('#define LEAN_OF "LINZ, NZGeoid2016, CC BY 4.0"\n')
        for name, (r, c, z) in maps:
            o.write("#define LEAN_%s_ROWS %du\n#define LEAN_%s_COLS %du\nstatic const uint8_t lean_%s[%d] = {\n%s};\n" % (name.upper(), r, name.upper(), c, name, len(z), rows(z)))
    print("%d stars, %d bytes; %d with names" % (len(stars), len(packed), len(named)))
    for name, (r, c, z) in maps:
        print("how gravity leans, %s: %d by %d, %d bytes packed" % (name, r, c, len(z)))
    back = np.stack([np.array([np.interp(np.arange(m) / EVERY, np.arange(few.shape[1]), r) for r in np.array([np.interp(np.arange(n) / EVERY, np.arange(few.shape[0]), c) for c in few[..., k].T]).T]) for k in (0, 1)], axis=2)
    off = np.hypot(*np.moveaxis((back - q) * unit / 1000 * 30.9, 2, 0))[(far <= 0) & ~north]
    print("the rest of New Zealand, against all of LINZ's points on its land: %.0f m at half of them, %.0f m at 19 of 20" % tuple(np.quantile(off, [.5, .95])))


if __name__ == "__main__":
    main(sys.argv[1], sys.argv[2])
