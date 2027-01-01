#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 The Tropo Deck Authors
#
# world_pack.py - the world for the card of a T-Deck or a T-Display P4, in the packs that their maps are read from: maps/world/<zoom>/<cx>_<cy>.tdp,
# JPEGs of 256 x 256. It is drawn from world.map, the file that Tropo Pi and Tropo Tab draw theirs from as they go (tropo-pi, pi/maps/world.map;
# world_map.py made that): the land in the colours satellites see it in, coasts, lakes, rivers and the countries' borders, no names. All of it down
# to zoom 7, New Zealand to zoom 10. A tile that is all sea isn't in it.
#
#   python3 world_pack.py world.map OUT            (OUT/world/0 .. 10: copy the folder world into maps on the card)
#
# Needs numpy, Pillow and opencv-python-headless.

import hashlib
import io
import json
import multiprocessing
import os
import struct
import sys
import zlib

import cv2
import numpy as np
from PIL import Image

TOP, HOME, BOX = 7, 10, (165.5, -47.8, 179.3, -33.9)    # all of the world down to TOP; New Zealand, in that box, down to HOME (main/tiles.h has the same numbers)
ROWS = 22, 90                                           # of TOP: from 75 north to 60 south. The ice beyond is there to the zoom before
LEVELS, COLOUR = (9, 6, 4, 2, 0), 6                     # the zooms that it has lines for, and the last that it has colours for
SEA, SHORE, BORDER, EDGE = (16, 48, 74), (52, 120, 168), (255, 233, 168), (20, 22, 18)      # (the firmware turns SEA into the sea of the map that it is under)
OVER = 4                                                # drawn so many times as large, then made smaller
LINES, COLOURS = 1, 0
LAND, LAKES, RIVERS, BORDERS, DISPUTED = 1, 2, (5, 4, 3), 6, 7
QUALITY = 74
HDR = 32                                                # bytes before the list of a file's tiles


class World:
    def __init__(self, path):
        with open(path, "rb") as f:
            self.b = f.read()
        if self.b[:4] != b"TWM1":
            raise SystemExit("that isn't a map of the world")
        n, text = struct.unpack_from("<II", self.b, 4)
        self.at = {k: (a, m) for k, a, m in struct.iter_unpack("<III", self.b[12:12 + 12 * n]) if m}
        self.says = json.loads(self.b[12 + 12 * n:12 + 12 * n + text])
        self.lines, self.pictures = {}, {}

    def piece(self, what, z, x, y):
        a = self.at.get(what << 28 | z << 24 | y << 12 | x)
        return self.b[a[0]:a[0] + a[1]] if a else None

    def has(self, what, z, x, y):
        return what << 28 | z << 24 | y << 12 | x in self.at

    def read(self, z, x, y):
        """{kind: [points in 4096ths of the tile]}, and "all" where it is land all over; None: sea"""
        if (z, x, y) in self.lines:
            return self.lines[z, x, y]
        b = self.piece(LINES, z, x, y)
        out = None
        if b:
            out, p = {}, 0

            def count():
                nonlocal p
                v = s = 0
                while True:
                    a = b[p]
                    p += 1
                    v |= (a & 127) << s
                    s += 7
                    if a < 128:
                        return v
            while p < len(b):
                what = b[p]
                p += 1
                if not what:
                    out["all"] = True
                    continue
                end, runs, px, py = count() + p, out.setdefault(what, []), 0, 0
                while p < end:
                    q = np.empty((count(), 2), np.int32)
                    for i in range(len(q)):
                        v = count()
                        px += v >> 1 ^ -(v & 1)
                        v = count()
                        py += v >> 1 ^ -(v & 1)
                        q[i] = px, py
                    runs.append(q)
        if len(self.lines) > 300:
            self.lines.clear()
        self.lines[z, x, y] = out
        return out

    def colour(self, z, x, y):
        if (z, x, y) not in self.pictures:
            if len(self.pictures) > 300:
                self.pictures.clear()
            b = self.piece(COLOURS, z, x, y)
            self.pictures[z, x, y] = np.asarray(Image.open(io.BytesIO(b)).convert("RGB")) if b else None
        return self.pictures[z, x, y]


def level(w, z, x, y):
    for q in LEVELS:
        if q <= z and (q != LEVELS[0] or w.has(LINES, q, x >> z - q, y >> z - q)):
            return q


def draw(w, z, x, y):
    """A tile as 256 x 256 dots; None: nothing but sea"""
    q = level(w, z, x, y)
    d = w.read(q, x >> z - q, y >> z - q)
    if not d:
        return None
    k, S = 1 << z - q, 256 * OVER
    at = np.array([(x & k - 1) * 4096, (y & k - 1) * 4096]) / k
    # to dots, in 16ths of one (cv2's shift)
    def runs(what, more=0):
        out = []
        for p in d.get(what, ()):
            f = (p - at) * (S * k / 4096)
            if f[:, 0].max() < -more or f[:, 1].max() < -more or f[:, 0].min() > S + more or f[:, 1].min() > S + more:
                continue
            out.append(np.round(np.clip(f, -60000, 60000) * 16).astype(np.int32))
        return out
    land = np.full((S, S), 255 if d.get("all") else 0, np.uint8)
    shore = runs(LAND, 8 * OVER)
    if not d.get("all") and shore:
        cv2.fillPoly(land, shore, 255, cv2.LINE_8, 4)
    lakes = runs(LAKES, 8 * OVER)
    if lakes:
        wet = np.zeros_like(land)
        cv2.fillPoly(wet, lakes, 255, cv2.LINE_8, 4)
        land[wet > 0] = 0
    if not land.any() and not shore:
        return None
    # The colours: those of the last zoom there are, with a dot of its neighbours round it, made larger smoothly
    c = min(z, COLOUR)
    m, n, cx, cy = 1 << z - c, 1 << c, x >> z - c, y >> z - c
    pad = np.zeros((258, 258, 3), np.float32)
    weight = np.zeros((258, 258), np.float32)
    for i in (-1, 0, 1):
        for j in (-1, 0, 1):
            t = w.colour(c, (cx + i) % n, cy + j) if 0 <= cy + j < n else None
            if t is None:
                continue
            to = np.s_[max(0, 1 + 256 * j):min(258, 257 + 256 * j), max(0, 1 + 256 * i):min(258, 257 + 256 * i)]
            of = np.s_[max(0, -1 - 256 * j):max(0, -1 - 256 * j) + to[0].stop - to[0].start, max(0, -1 - 256 * i):max(0, -1 - 256 * i) + to[1].stop - to[1].start]
            pad[to] = t[of]
            weight[to] = 1
    side, a, b = 256 / m, (x & m - 1) * 256 / m + 1, (y & m - 1) * 256 / m + 1
    g = (np.arange(256, dtype=np.float32) + 0.5) * side / 256 - 0.5
    gx, gy = np.meshgrid(g + a, g + b)
    col = cv2.remap(pad, gx.astype(np.float32), gy.astype(np.float32), cv2.INTER_CUBIC if m > 1 else cv2.INTER_LINEAR, borderMode=cv2.BORDER_REPLICATE)
    some = cv2.remap(weight, gx.astype(np.float32), gy.astype(np.float32), cv2.INTER_LINEAR, borderMode=cv2.BORDER_REPLICATE)
    # (lighter in the dark greens than the satellites see them: these are small screens, and the sun is on them)
    col = np.where(some[..., None] > 0.5, 248 * (np.clip(col, 0, 255) / 255) ** 0.8, (78, 92, 66))
    share = cv2.resize(land, (256, 256), interpolation=cv2.INTER_AREA).astype(np.float32)[..., None] / 255
    out = col * share + np.array(SEA, np.float32) * (1 - share)

    def line(lines, color, width, closed=False, dash=None):
        nonlocal out
        ink = np.zeros((S, S), np.uint8)
        for p in lines:
            if dash:                                    # (so much on, so much off, along it)
                f = p.astype(np.float64) / 16
                s = np.concatenate([[0], np.cumsum(np.hypot(*np.diff(f, axis=0).T))])
                on, all_ = dash[0] * OVER, sum(dash) * OVER
                for t in np.arange(0, s[-1], all_):
                    u = np.unique(np.concatenate([[t, min(t + on, s[-1])], s[(s > t) & (s < t + on)]]))
                    cv2.polylines(ink, [np.round(np.stack([np.interp(u, s, f[:, 0]), np.interp(u, s, f[:, 1])], 1) * 16).astype(np.int32)], False, 255, max(1, round(width * OVER)), cv2.LINE_8, 4)
            else:
                cv2.polylines(ink, [p], closed, 255, max(1, round(width * OVER)), cv2.LINE_8, 4)
        v = cv2.resize(ink, (256, 256), interpolation=cv2.INTER_AREA).astype(np.float32)[..., None] / 255
        out = out * (1 - v) + np.array(color, np.float32) * v

    if z >= 4:
        for what, width in zip(RIVERS, (0.6, 0.8, 1.1)):
            if what != RIVERS[0] or z >= 8:
                line(runs(what, 20), SHORE, width)
    line(lakes, SHORE, 0.7, True)
    line(shore, SHORE, 0.9, True)
    for what, dash in ((BORDERS, None), (DISPUTED, (4, 3))):
        lines, width = runs(what, 40), 0.5 if z < 2 else 0.8 if z < 4 else 1.2 if z < 6 else 1.5
        if lines:
            if z > 1:
                line(lines, EDGE, width + 1.2)
            line(lines, BORDER, width, dash=dash)
    return np.clip(out + 0.5, 0, 255).astype(np.uint8)


def jpeg(px):
    b = io.BytesIO()
    Image.fromarray(px).save(b, "JPEG", quality=QUALITY, subsampling=0, optimize=True)      # (baseline: what TJpgDec and the P4's own chip read)
    return b.getvalue()


def tile(job):
    global W
    path, z, x, y = job
    if "W" not in globals():
        W = World(path)
    px = draw(W, z, x, y)
    return (z, x, y), None if px is None or (np.abs(px.astype(int) - SEA).max() < 3) else jpeg(px)


def number(lon, lat, z):
    n = 1 << z
    return int((lon + 180) / 360 * n), int((1 - np.arcsinh(np.tan(np.radians(lat))) / np.pi) / 2 * n)


def jobs(path):
    for z in range(HOME + 1):
        (x0, y0), (x1, y1) = (number(BOX[0], BOX[3], z), number(BOX[2], BOX[1], z)) if z > TOP else ((0, ROWS[0]), ((1 << z) - 1, ROWS[1])) if z == TOP else ((0, 0), ((1 << z) - 1,) * 2)
        for y in range(y0, y1 + 1):
            for x in range(x0, x1 + 1):
                yield path, z, x, y


def pack(z, cx, cy, tiles):
    """A block of 64 x 64, as build_mappack.py writes them: TDPK, version 1, the zoom, format 1 (JPEG), the block, a mark of how it was made, a checksum and how many; then
    where each is, and they themselves"""
    index, data, at = bytearray(8 * 4096), [], HDR + 8 * 4096
    for (x, y), t in sorted(tiles.items(), key=lambda q: (q[0][1], q[0][0])):
        struct.pack_into("<II", index, (y * 64 + x) * 8, at, len(t))
        data.append(t)
        at += len(t)
    data = b"".join(data)
    mark = hashlib.sha256(index + data).digest()[:HDR - 24]
    return b"TDPK" + struct.pack("<HBBII", 1, z, 1, cx, cy) + mark + struct.pack("<II", zlib.crc32(data, zlib.crc32(index)), len(tiles)) + bytes(index) + data


def main(path, out):
    blocks, n, size = {}, {}, {}
    with multiprocessing.Pool() as pool:
        for (z, x, y), b in pool.imap_unordered(tile, jobs(path), 32):
            if b:
                blocks.setdefault((z, x >> 6, y >> 6), {})[x & 63, y & 63] = b
                n[z], size[z] = n.get(z, 0) + 1, size.get(z, 0) + len(b)
    for (z, cx, cy), tiles in sorted(blocks.items()):
        os.makedirs(os.path.join(out, "world", str(z)), exist_ok=True)
        with open(os.path.join(out, "world", str(z), "%d_%d.tdp" % (cx, cy)), "wb") as f:
            f.write(pack(z, cx, cy, tiles))
    with open(os.path.join(out, "world", "info.txt"), "w", encoding="ascii") as f:
        f.write("The world: Natural Earth, LINZ, NASA Blue Marble\n")
    for z in sorted(n):
        print("zoom %2d: %5d tiles, %6.1f kB each, %5.1f MB" % (z, n[z], size[z] / n[z] / 1e3, size[z] / 1e6))


if __name__ == "__main__":
    if len(sys.argv) != 3:
        raise SystemExit("world_pack.py world.map OUT")
    main(*sys.argv[1:])
