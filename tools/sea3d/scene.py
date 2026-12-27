#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 The Tropo Deck Authors
"""What goes over the ground of the 3D sea floor on the T-Display P4, in one file for its card (main/p4/sea3d.h says how it lies): the
names, the soundings, the shore, the reserve, the tide, the places to go to and which survey is where. Made from the Pi's map:

    python3 scene.py coromandel-to-tauranga /media/card/maps/sea3d/scene.bin

The Pi works out the tide for any day from its waves (tides.json; pi/sea3d/geo.js). Here the highs and lows are worked out beforehand,
to the end of the year given with --tides (2031 if none is).
"""
import argparse
import datetime as dt
import json
import math
import os
import struct

import numpy as np
from PIL import Image

SIDE, EDGE, NONE = 525, 6, 65535
# The screen's letters for long vowels, a dash and an apostrophe (main/p4/draw.h)
LETTERS = {"ā": 0x80, "ē": 0x81, "ī": 0x82, "ō": 0x83, "ū": 0x84, "Ā": 0x85, "Ē": 0x86, "Ī": 0x87, "Ō": 0x88, "Ū": 0x89, "–": 0x8A, "’": 0x8B}


def text(s, n):
    b = bytes(LETTERS.get(c, ord(c) if ord(c) < 128 else ord("?")) for c in s)
    return b[:n - 1].ljust(n, b"\0")


# ---- How high the ground is, for what lies on it: from the squares of 2 m cells --------------------------------------
class Ground:
    def __init__(self, folder, world):
        self.folder, self.world, self.squares = folder, world, {}

    def square(self, i, j):
        if (i, j) not in self.squares:
            path = os.path.join(self.folder, "t", f"1_{i}_{j}.png")
            self.squares[i, j] = None
            if os.path.exists(path):
                p = np.asarray(Image.open(path))
                z = p[:SIDE].astype(np.int64) << 8 | p[SIDE:2 * SIDE]
                steps = np.where(z & 1, -((z + 1) >> 1), z >> 1)
                h = np.cumsum(np.cumsum(steps, 1), 0) & 65535
                self.squares[i, j] = np.where(h == NONE, np.nan, h * self.world["step"][1] - self.world["offset"][1])
        return self.squares[i, j]

    def at(self, x, y):
        side = 1024.0
        i, j = int((x - self.world["x"]) // side), int((y - self.world["y"]) // side)
        q = self.square(i, j)
        if q is None:
            return None
        a = (x - self.world["x"] - i * side) / 2 + EDGE
        b = (self.world["y"] + (j + 1) * side - y) / 2 + EDGE
        c, r = int(a), int(b)
        u, v = a - c, b - r
        h = q[r:r + 2, c:c + 2]
        w = np.array([[(1 - u) * (1 - v), u * (1 - v)], [(1 - u) * v, u * v]])
        ok = np.isfinite(h)
        return float((h[ok] * w[ok]).sum() / w[ok].sum()) if w[ok].sum() > 0 else None


def along(line, step):
    out = []
    for (ax, ay), (bx, by) in zip(line, line[1:]):
        n = max(1, round(math.hypot(bx - ax, by - ay) / step))
        out += [(ax + (bx - ax) * k / n, ay + (by - ay) * k / n) for k in range(n)]
    return out + [line[-1]]


# ---- The tide (pi/sea3d/geo.js, Tide) ----------------------------------------------------------------------------------
NODE = {"-": (1, 0, 0), "MM": (1, -0.13, 0), "MF": (1.043, 0.414, -23.7), "O1": (1.009, 0.187, 10.8), "K1": (1.006, 0.115, -8.9),
        "M2": (1, -0.037, -2.1), "K2": (1.024, 0.286, -17.7), "J1": (1.013, 0.198, -12.9), "OO1": (1.122, 0.636, -36.7)}
RATE = (360, 13.17639648, 0.98564736, 0.11140353, 0.00004708)
HIGH, LOW, RATIO, MEAN, TAURANGA = -23, -17, 1.18, 1.1, 1.13


def tides(known, first, last):
    """The highs and lows from one day to another (days since 1970): (minute since 1970, centimetres over chart datum, whether it is a high)"""
    R, out = math.pi / 180, []
    day = first
    while day < last:					# a week at a time: the node hardly moves in one
        mid = day + 3.5
        d = mid + 2440587.5 - 2451545
        moon, sun, near = 218.3164477 + RATE[1] * d, 280.4664567 + RATE[2] * d, 83.3532465 + RATE[3] * d
        node, p1, hour = (125.0445479 - 0.05295377 * d) * R, 282.93768 + RATE[4] * d, 360 * ((d + 0.5) % 1)
        P, W, A, B = [], [], [], []
        for _, l, s, h, p, q, rule, a, b in known["waves"]:
            f, u = 1.0, 0.0
            for k in rule.split(" "):
                if k == "M2/2":
                    f *= math.sqrt(1 - 0.037 * math.cos(node))
                    u -= 1.05 * math.sin(node)
                    continue
                n = NODE[k]
                f *= n[0] + n[1] * math.cos(node)
                u += n[2] * math.sin(node)
            P.append(((l * (hour + sun - moon) + s * moon + h * sun + p * near + q * p1 + u) % 360) * R)
            W.append((l * (RATE[0] + RATE[2] - RATE[1]) + s * RATE[1] + h * RATE[2] + p * RATE[3] + q * RATE[4]) * R)
            A.append(a * f)
            B.append(b * f)
        P, W, A, B = (np.array(v) for v in (P, W, A, B))
        t = np.arange(0, 7 * 144 + 1) / 144 - 3.5

        def slope(at):
            q = P + np.multiply.outer(at, W)
            return (W * (B * np.cos(q) - A * np.sin(q))).sum(-1)

        v = slope(t)
        for k in np.nonzero(v[:-1] * v[1:] < 0)[0]:
            a, b, up = t[k], t[k + 1], v[k] > 0
            for _ in range(20):
                m = (a + b) / 2
                if (slope(np.array(m)) > 0) == up:
                    a = m
                else:
                    b = m
            q = P + W * a
            h = known["mean"] + float((A * np.cos(q) + B * np.sin(q)).sum())
            out.append((int(round((mid + a) * 1440)) + (HIGH if up else LOW), round((MEAN + RATIO * (h - TAURANGA)) * 100), int(up)))
        day += 7
    return out


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("map", help="the Pi's map: its folder")
    ap.add_argument("out", help="scene.bin")
    ap.add_argument("--tides", type=int, default=2031, help="the last year with tides")
    a = ap.parse_args()

    def read(name):
        with open(os.path.join(a.map, name), encoding="utf-8") as f:
            return json.load(f)

    about = read("about.json")
    W = about["world"]
    CX, CY = W["cx"], W["cy"]
    ground = Ground(a.map, W)
    # the names. What belongs on the water comes last: rock crosses, the bays that count for least and the far-off waters
    pins = read("pinnacles.json")
    taken, land, wet = {p[0] for p in pins if p[0]}, [], []
    for n, second, x, y, kind, rank, *far in read("names.json"):
        if n in taken:
            continue
        one = struct.pack("<4f4B32s28s", x - CX, y - CY, 0, 0, ord(kind), min(rank, 3), 1, 1 if far else 0, text(n, 32), text(second or "", 28))
        (wet if kind == "+" or kind == "w" and (rank >= 2 or far) else land).append(one)
    names = land + [struct.pack("<4f4B32s28s", x - CX, y - CY, d, stands, ord("p"), rank, known, 0, text(n, 32), text("", 28)) for n, known, x, y, d, stands, rank in pins] + wet
    reserve = [(q[1], q[2]) for q in read("reserve.json")]
    names.append(struct.pack("<4f4B32s28s", 433670.8 - CX, 5876266.3 - CY, 0, 0, ord("x"), 0, 1, 0, text("Tūhua Marine Reserve", 32), text("No fishing", 28)))
    points, lines = [], []

    def line(p, kind, loop):
        lines.append(struct.pack("<2I2BH", len(points), len(p), kind, loop, 0))
        points.extend(p)

    for shore in read("shore.json"):
        line([(x - CX, y - CY, 2.4) for x, y in shore], 0, 1)
    run = []						# the reserve's edge, on the ground
    for x, y in along(reserve, 24) + [(None, None)]:
        h = None if x is None else ground.at(x, y)
        if h is not None:
            run.append((x - CX, y - CY, h + 0.6))
            continue
        if len(run) > 1:
            line(run, 2, 0)
        run = []
    spots = read("spots.json")
    first = (dt.date.today() - dt.date(1970, 1, 1)).days - 7
    tide = tides(read("tides.json"), first, (dt.date(a.tides + 1, 1, 1) - dt.date(1970, 1, 1)).days)
    places, surveys, ring = about["places"], about.get("surveys", []), W["ring"]
    b = struct.pack("<4s4H3I", b"TR3D", 2, len(names), len(lines), len(tide), len(spots), len(points), len(reserve))
    b += struct.pack("<4f2I", ring[0] - CX, ring[1] - CY, -ring[2] if ring[3:] and ring[3] else ring[2], W.get("far", 123000), len(places), len(surveys))
    b += b"".join(struct.pack("<2f", x - CX, y - CY) for x, y in reserve) + b"".join(names) + b"".join(lines)
    b += b"".join(struct.pack("<3f", *p) for p in points) + b"".join(struct.pack("<IhH", *t) for t in tide)
    b += b"".join(struct.pack("<2f2H", x - CX, y - CY, min(65535, round(d * 10)), r) for x, y, d, r in spots)
    b += b"".join(struct.pack("<5f32s", x - CX, y - CY, far, yaw, tilt, text(n, 32)) for n, _, x, y, far, yaw, tilt in places)
    # (a box's text ends in the kind of depth it speaks for: nothing for a ship's, 6 for an estimate from a coarse grid)
    b += b"".join(struct.pack("<4f47sB", q[0] - CX, q[1] - CY, q[2] - CX, q[3] - CY, text(q[4], 47), q[5] if len(q) > 5 else 0) for q in surveys)
    with open(a.out, "wb") as f:
        f.write(b)
    print(f"{len(names)} names, {len(lines)} lines of {len(points)} points, {len(spots)} soundings, {len(places)} places, {len(surveys)} surveys, "
          f"tides from {dt.datetime(1970, 1, 1) + dt.timedelta(minutes=tide[0][0])} to {dt.datetime(1970, 1, 1) + dt.timedelta(minutes=tide[-1][0])}: {len(b) / 1e6:.1f} MB")


if __name__ == "__main__":
    main()
