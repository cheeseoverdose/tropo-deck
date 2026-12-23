#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 The Tropo Deck Authors
"""The sea-floor map for the T-Deck: build_mappack.py --sea (docs/maps.md, The sea floor).

A third pack beside the topo maps and the aerial photos, <out>/maps/sea/<z>/<x//64>_<y//64>.tdp, in the topo
pack's own format: the topo map with the sea filled in. Depth tints, a contour for every metre where the survey
is good enough for one, spot depths, and the names of the reefs, rocks and bays. It covers the east Coromandel
coast and its islands (AREAS), out to 10 km from the shore or 50 m of water, whichever comes first (--shore-km and
--max-depth set others). Depths are metres below chart datum, about the lowest tide, as on a chart. The names aren't in
the tiles but beside them, in names.txt (write_names()): each screen writes them in its own letters. The topo map's own
are taken off it for that, where they can be (sea_print.py).

This file is the drawing: what a tile of depths looks like. The depths themselves come from the sources in
sea_sources.py. Not for navigation: it is made from open survey data of very different ages and quality, and
none of it is corrected the way a chart is.
"""
import collections
import itertools
import math
import os
import re
import struct
import unicodedata
import zlib

try:
    import numpy as np
except ImportError:  # said in plain words by build_mappack.py
    np = None
from PIL import Image, ImageDraw, ImageFont

import sea_print

_MEDIANCUT = getattr(getattr(Image, "Quantize", Image), "MEDIANCUT")  # older Pillows keep these on Image itself
_NODITHER = getattr(getattr(Image, "Dither", Image), "NONE")

MAX_DEPTH = 50.0  # metres below chart datum: the map stops there,
SHORE_M = 10000.0  # or this far from the shore, whichever comes first (run() sets both from the command)
DRIES = 2.5  # the shore is painted up to this far above chart datum (about high water at springs)
PAD = 16  # pixels of a tile's neighbours that are looked at when it's drawn (contours, spot depths)

Q_NONE, Q_ESTIMATE, Q_SURVEY = 0, 1, 2  # how good a depth is: none, a coarse grid or a chart, a modern survey
NODATA = -32768  # in the kept depths (tenths of a metre)

# Depth tints, the shallowest first: what dries at low water, then 0-2, 2-5, 5-10, 10-20, 20-30 and past 30 m
TINT_EDGES = (0.0, 2.0, 5.0, 10.0, 20.0, 30.0)
TINTS = ((230, 232, 196), (214, 241, 243), (191, 230, 241), (168, 216, 238), (144, 199, 233), (121, 182, 226),
         (101, 165, 217))
MINOR = (74, 131, 192)  # a contour
INDEX = (30, 82, 154)  # every fifth one
MAJOR = (12, 46, 116)  # every tenth
SOUNDING = (14, 34, 94)
SOUNDING_EST = (70, 92, 140)  # a spot depth from a coarse grid
CLOSED = (200, 16, 16)  # round and across the areas closed to fishing (marine reserves, high protection areas)
HALO = (255, 255, 255)
SEA_TOL = 14  # how far (in 0-255 steps) a topo pixel may be from the sea's colour and still count as sea
SPOT = 72  # pixels between spot depths


def intervals(z):
    """The contours drawn at a zoom: (every, the darker ones, the darkest ones), in metres"""
    if z >= 15:
        return 1, 5, 10
    if z == 14:
        return 2, 10, 20
    if z == 13:
        return 5, 10, 20
    if z == 12:
        return 10, 20, 40
    return 20, 40, 40


# ---- Where things are -------------------------------------------------------------------------------------------
def tile_lonlat(z, x, y, pad=0):
    """The longitude and latitude of every pixel's middle in a tile (and pad pixels round it): two 2-D arrays"""
    n = 256.0 * (1 << z)
    i = np.arange(-pad, 256 + pad, dtype=np.float64) + 0.5
    lon = (x * 256 + i) / n * 360.0 - 180.0
    lat = np.degrees(np.arctan(np.sinh(np.pi * (1.0 - 2.0 * (y * 256 + i) / n))))
    return np.meshgrid(lon, lat)


def lonlat_to_px(lon, lat, z):
    """World pixels at a zoom (floats)"""
    n = 256.0 * (1 << z)
    la = math.radians(lat)
    return (lon + 180.0) / 360.0 * n, (1.0 - math.log(math.tan(la) + 1.0 / math.cos(la)) / math.pi) / 2.0 * n


# ---- The numbers of the spot depths: 5 x 7, and 3 x 5 for the tenths -----------------------------------------------
_BIG = {
    "0": ("01110", "10001", "10001", "10001", "10001", "10001", "01110"),
    "1": ("00100", "01100", "00100", "00100", "00100", "00100", "01110"),
    "2": ("01110", "10001", "00001", "00010", "00100", "01000", "11111"),
    "3": ("11110", "00001", "00001", "01110", "00001", "00001", "11110"),
    "4": ("00010", "00110", "01010", "10010", "11111", "00010", "00010"),
    "5": ("11111", "10000", "11110", "00001", "00001", "10001", "01110"),
    "6": ("00110", "01000", "10000", "11110", "10001", "10001", "01110"),
    "7": ("11111", "00001", "00010", "00100", "00100", "01000", "01000"),
    "8": ("01110", "10001", "10001", "01110", "10001", "10001", "01110"),
    "9": ("01110", "10001", "10001", "01111", "00001", "00010", "01100"),
}
_SMALL = {
    "0": ("111", "101", "101", "101", "111"),
    "1": ("010", "110", "010", "010", "111"),
    "2": ("111", "001", "111", "100", "111"),
    "3": ("111", "001", "011", "001", "111"),
    "4": ("101", "101", "111", "001", "001"),
    "5": ("111", "100", "111", "001", "111"),
    "6": ("111", "100", "111", "101", "111"),
    "7": ("111", "001", "010", "010", "010"),
    "8": ("111", "101", "111", "101", "111"),
    "9": ("111", "101", "111", "001", "111"),
}
_glyphs = {}


def _glyph(table, ch):
    key = (id(table), ch)
    if key not in _glyphs:
        _glyphs[key] = np.array([[c == "1" for c in row] for row in table[ch]], dtype=bool)
    return _glyphs[key]


def spot_mask(depth, exact):
    """A spot depth's picture (a 2-D array of booleans). As on a chart the metres are whole, never rounded up, and
    in shallow water surveyed closely (exact) the tenths follow, smaller and lower."""
    tenths = int(math.floor(depth * 10 + 1e-6))
    whole, tenth = tenths // 10, tenths % 10
    parts = [_glyph(_BIG, c) for c in str(whole)]
    small = _glyph(_SMALL, str(tenth)) if exact and whole < 21 else None
    w = sum(p.shape[1] + 1 for p in parts) - 1 + (small.shape[1] + 1 if small is not None else 0)
    m = np.zeros((9, w), dtype=bool)
    at = 0
    for p in parts:
        m[0:7, at:at + p.shape[1]] = p
        at += p.shape[1] + 1
    if small is not None:
        m[4:9, at:at + 3] = small
    return m


# ---- Lettering in the tiles ------------------------------------------------------------------------------------------
_fonts = {}
_words = {}


def _font(size):
    if size not in _fonts:
        try:
            _fonts[size] = ImageFont.load_default(size=size)  # Pillow's own: the same letters on every computer
        except TypeError:  # an older Pillow: its small bitmap font
            _fonts[size] = ImageFont.load_default()
    return _fonts[size]


def letters(text, size=17):
    """Lettering as a picture: how much of each pixel the letters cover (0 to 255), so their edges are smooth. Only
    NO FISHING, and the made-up coast's topo map, are lettered here: the names of places are in names.txt. Pillow's
    own font has no macrons, so they are drawn: a bar over the letter."""
    if (text, size) in _words:
        return _words[(text, size)]
    font = _font(size)
    plain, bars = "", []
    for ch in unicodedata.normalize("NFD", text):
        if ch == "\u0304":
            if plain:
                bars.append(len(plain) - 1)
        elif not unicodedata.combining(ch):
            plain += ch
    plain = plain.encode("latin-1", "replace").decode("latin-1")
    probe = ImageDraw.Draw(Image.new("L", (1, 1)))
    x0, y0, x1, y1 = probe.textbbox((0, 0), plain, font=font)
    w, h = max(1, x1 - x0 + 2), max(1, y1 - y0 + 4)
    img = Image.new("L", (w, h), 0)
    d = ImageDraw.Draw(img)
    d.text((1 - x0, 3 - y0), plain, font=font, fill=255)
    for i in bars:
        a = d.textlength(plain[:i], font=font)
        b = d.textlength(plain[:i + 1], font=font)
        bx0, by0, bx1, by1 = d.textbbox((1 - x0 + a, 3 - y0), plain[i], font=font)
        top = max(0, min(by0, 3) - 2) if plain[i].isupper() else max(0, by0 - 2)
        d.line([(int(round(1 - x0 + a)) + 1, top), (int(round(1 - x0 + b)) - 1, top)], fill=255)
    m = np.asarray(img).copy()
    _words[(text, size)] = m
    return m


def _grow(m):
    """Lettering with every pixel's eight neighbours added (the white round it)"""
    g = np.zeros((m.shape[0] + 2, m.shape[1] + 2), dtype=m.dtype)
    for dy in (0, 1, 2):
        for dx in (0, 1, 2):
            part = g[dy:dy + m.shape[0], dx:dx + m.shape[1]]
            np.maximum(part, m, out=part)
    return g


def _stamp(out, mask, left, top, colour):
    """Put a mask's pixels on a 256 x 256 picture at (left, top), which may be partly or wholly off it"""
    h, w = mask.shape
    x0, y0 = max(0, left), max(0, top)
    x1, y1 = min(256, left + w), min(256, top + h)
    if x0 >= x1 or y0 >= y1:
        return
    part = mask[y0 - top:y1 - top, x0 - left:x1 - left]
    if part.dtype == bool:
        out[y0:y1, x0:x1][part] = colour
        return
    cover = part[:, :, None].astype(np.float32) / 255.0
    under = out[y0:y1, x0:x1].astype(np.float32)
    out[y0:y1, x0:x1] = np.round(under + (np.array(colour, dtype=np.float32) - under) * cover).astype(np.uint8)


# ---- Areas closed to fishing ----------------------------------------------------------------------------------------
class Closed:
    """A marine reserve or a high protection area: its name, its outlines and the holes in them (islands), each a
    list of (lon, lat)"""

    def __init__(self, name, outer, holes=()):
        self.name = name
        self.outer = [list(r) for r in outer]
        self.holes = [list(r) for r in holes]
        lons = [p[0] for r in self.outer for p in r]
        lats = [p[1] for r in self.outer for p in r]
        self.box = (min(lons), min(lats), max(lons), max(lats))
        self._px = {}

    def px(self, z):
        if z not in self._px:
            self._px[z] = tuple([[lonlat_to_px(lon, lat, z) for lon, lat in r] for r in rings]
                                for rings in (self.outer, self.holes))
        return self._px[z]

    def tiles(self, z):
        """The tiles at a zoom that any of it is in"""
        x0, y0 = lonlat_to_px(self.box[0], self.box[3], z)
        x1, y1 = lonlat_to_px(self.box[2], self.box[1], z)
        return [(x, y) for y in range(int(y0) // 256, int(y1) // 256 + 1)
                for x in range(int(x0) // 256, int(x1) // 256 + 1) if closed_masks([self], z, x, y) is not None]


def closed_masks(areas, z, x, y):
    """(what's inside any of the areas, the lines round them) in a tile, or None. A line is drawn just inside the
    area it goes round, so two that touch keep a line each."""
    P = 3
    n = 256 + 2 * P
    inside = np.zeros((256, 256), dtype=bool)
    line = np.zeros((256, 256), dtype=bool)
    any_ = False
    for a in areas:
        x0, y0 = lonlat_to_px(a.box[0], a.box[3], z)
        x1, y1 = lonlat_to_px(a.box[2], a.box[1], z)
        if x1 < x * 256 or x0 > x * 256 + 256 or y1 < y * 256 or y0 > y * 256 + 256:
            continue
        outer, holes = a.px(z)
        masks = []
        for rings in (outer, holes):
            img = Image.new("1", (n, n), 0)
            d = ImageDraw.Draw(img)
            for r in rings:
                if len(r) >= 3:
                    d.polygon([(px - x * 256 + P, py - y * 256 + P) for px, py in r], fill=1)
            masks.append(np.asarray(img, dtype=bool))
        m = masks[0]
        if not m[P:-P, P:-P].any():
            continue
        any_ = True
        core = m
        for _ in range(2 if z >= 13 else 1):
            c = core.copy()
            c[1:] &= core[:-1]
            c[:-1] &= core[1:]
            c[:, 1:] &= core[:, :-1]
            c[:, :-1] &= core[:, 1:]
            core = c
        inside |= (m & ~masks[1])[P:-P, P:-P]
        line |= (m & ~core)[P:-P, P:-P]
    return (inside, line) if any_ else None


def closed_labels(areas, z, at_sea):
    """"No fishing", over and over across each area, so it's on the screen wherever in it the map is: the middle of
    each, in world pixels. None where the area's own name goes, in its middle, which says so too (write_names())."""
    def within(a, wx, wy):
        m = closed_masks([a], z, wx // 256, wy // 256)
        return m is not None and bool(m[0][wy % 256, wx % 256])
    out = []
    if z < 13:
        return out
    half = letters("NO FISHING").shape[1] // 2
    for a in areas:
        x0, y0 = lonlat_to_px(a.box[0], a.box[3], z)
        x1, y1 = lonlat_to_px(a.box[2], a.box[1], z)
        mx, my = lonlat_to_px((a.box[0] + a.box[2]) / 2, (a.box[1] + a.box[3]) / 2, z)
        for r in range(int(y0) // 160, int(y1) // 160 + 1):
            for c in range(int(x0) // 300, int(x1) // 300 + 1):
                wx, wy = c * 300 + 75 + (150 if r % 2 else 0), r * 160 + 80
                if (wx, wy) in out or (abs(wx - mx) < 130 and abs(wy - my) < 45):
                    continue
                if at_sea(wx, wy) and all(within(a, wx + k, wy) for k in (0, -half, half)):
                    out.append((wx, wy))  # the words are inside the area from end to end
    return out


# ---- Drawing a tile ------------------------------------------------------------------------------------------------
def sea_colour(base, where, default):
    """The colour the topo map gives the sea in this tile: the commonest among the pixels known to be sea"""
    px = base[where]
    if len(px) < 40:
        return np.array(default, dtype=np.int16)
    key = (px[:, 0].astype(np.int32) >> 2 << 12) | (px[:, 1].astype(np.int32) >> 2 << 6) | (px[:, 2] >> 2)
    top = np.bincount(key).argmax()
    return px[key == top].mean(axis=0).astype(np.int16)


def around(mask, r):
    """The pixels within r of one of the mask's"""
    m = mask
    for _ in range(r):
        g = m.copy()
        g[1:] |= m[:-1]
        g[:-1] |= m[1:]
        g[:, 1:] |= m[:, :-1]
        g[:, :-1] |= m[:, 1:]
        m = g
    return m


def wet_mask(dep, inside):
    """Where the map is drawn: inside its limits, with a depth, no deeper than MAX_DEPTH, no higher than the shore"""
    with np.errstate(invalid="ignore"):
        return inside & np.isfinite(dep) & (dep <= MAX_DEPTH) & (dep > -DRIES)


def draw_tile(base, dep, qual, inside, z, x, y, words=(), sea_default=(206, 228, 242), at_sea=None, closed=None,
              marks=()):
    """A sea-floor tile: the topo tile base (256 x 256 x 3) with its sea drawn from the depths. dep (metres below
    chart datum, NaN for none), qual and inside (within the map's limits) are the tile's with PAD pixels of its
    neighbours all round. words: where NO FISHING goes at this zoom, as closed_labels() has it. marks: where the rocks
    and reefs with a name are (world pixels), whose crosses go over the map: no spot depth is put under one.
    at_sea(wx, wy): is the topo map's pixel there (in world pixels) sea? Asked for a spot depth's own place, in this
    tile or the next. closed: what closed_masks() gives for the areas closed to fishing. Returns the picture, or None
    when there's no sea floor to draw here (the topo tile is all there is to show)."""
    P = PAD
    mid = (slice(P, P + 256), slice(P, P + 256))
    wet = wet_mask(dep, inside)
    w = wet[mid]
    if not w.any() and closed is None:
        return None
    d = dep[mid]
    out = base.copy()
    with np.errstate(invalid="ignore"):
        colour = sea_colour(base, w & (d > 1.0), sea_default)
        like = np.abs(base.astype(np.int16) - colour).max(axis=2) <= SEA_TOL
        paint = w & like
        band = np.digitize(np.nan_to_num(d, nan=0.0), TINT_EDGES)
    tint = np.array(TINTS, dtype=np.uint8)[band]
    out[paint] = tint[paint]
    # The topo map's own names and lines on the sea are a mix of ink and its light sea at their edges. The sea in it is
    # made as dark as the sea is here, or every letter had a pale rim. (Ink on the sea: as dark as the sea or darker,
    # and no greener or redder. What is on land isn't.)
    b = base.astype(np.int16)
    ink = w & ~like & (b <= colour + SEA_TOL).all(axis=2) & (b[..., 2] >= b[..., 1] - 6) & (b[..., 1] >= b[..., 0] - 6)
    ink &= around(paint, 6)
    out[ink] = np.minimum(255.0, base[ink] * (tint[ink] / np.maximum(colour, 1).astype(np.float32))).astype(np.uint8)

    # Contours: a pixel whose depth is on the other side of a level from the pixel to its right or below
    gy, gx = np.gradient(np.nan_to_num(dep, nan=0.0))
    steep = np.hypot(gx, gy)[mid]  # metres a pixel
    right = dep[P:P + 256, P + 1:P + 257]
    below = dep[P + 1:P + 257, P:P + 256]
    ok = np.isfinite(d) & inside[mid] & paint & np.isfinite(right) & np.isfinite(below)
    ok &= w | wet[P:P + 256, P + 1:P + 257] | wet[P + 1:P + 257, P:P + 256]
    wx = (np.arange(256) + x * 256)[None, :]
    wy = (np.arange(256) + y * 256)[:, None]
    dash = ((wx + wy) // 3) % 2 == 0  # a contour from a coarse grid is broken: an estimate, not a survey
    solid = (qual[mid] >= Q_SURVEY) | dash
    every, darker, darkest = intervals(z)
    with np.errstate(invalid="ignore"):
        for step, colour, room in ((every, MINOR, 2.4), (darker, INDEX, 1.6), (darkest, MAJOR, 0.0)):
            k = np.floor(d / step)
            line = ok & ((k != np.floor(right / step)) | (k != np.floor(below / step)))
            if room:
                line &= steep * room <= step  # on a steep face only the darker contours are kept: no solid blue
            line &= solid
            if step < 5:
                line &= qual[mid] >= Q_SURVEY  # a coarse grid doesn't know the sea floor to the metre
            out[line] = colour

    # Closed to fishing: a line round it, and thin broken diagonals across its water
    if closed is not None:
        across = ((wx - wy) % 28 == 0) & ((wx % 6) < 3)
        out[closed[0] & like & across] = CLOSED
        out[closed[1]] = CLOSED

    # Spot depths, on a grid that every tile agrees on (every other row moved half a step along), clear of the words and
    # of the named rocks
    m = letters("NO FISHING")
    boxes = [(wx_ - x * 256 - m.shape[1] // 2, wy_ - y * 256 - m.shape[0] // 2) for wx_, wy_ in words]
    clear = [(a - 2, b - 2, a + m.shape[1] + 2, b + m.shape[0] + 2) for a, b in boxes] + \
        [(a - x * 256 - 6, b - y * 256 - 6, a - x * 256 + 7, b - y * 256 + 7) for a, b in marks]
    half = SPOT // 2
    r0 = (y * 256 - P) // SPOT
    for r in range(r0, (y * 256 + 256 + P) // SPOT + 1):
        py = r * SPOT + half - y * 256
        off = half if r % 2 else 0
        c0 = (x * 256 - P - off) // SPOT
        for c in range(c0, (x * 256 + 256 + P - off) // SPOT + 1):
            px = c * SPOT + half + off - x * 256
            if not (-P + 9 <= px < 256 + P - 9 and -P + 6 <= py < 256 + P - 6):
                continue
            j, i = py + P, px + P
            if not (wet[j, i] and wet[j - 5, i - 8] and wet[j - 5, i + 8] and wet[j + 5, i - 8] and wet[j + 5, i + 8]):
                continue
            v = float(dep[j, i])
            if v < 0.05:
                continue
            exact = qual[j, i] >= Q_SURVEY
            if v < 1.0 and not exact:
                continue  # a coarse grid doesn't know where the shore is to the pixel
            if at_sea is not None:
                wx_, wy_ = px + x * 256, py + y * 256
                if sum(at_sea(wx_ + a, wy_ + b) for a, b in ((0, 0), (-6, -4), (6, -4), (-6, 4), (6, 4))) < 4:
                    continue  # on land, whatever a coarse grid says
            spot = spot_mask(v, exact)
            left, top = px - spot.shape[1] // 2, py - 4
            if any(left < c_[2] and left + spot.shape[1] > c_[0] and top < c_[3] and top + 9 > c_[1] for c_ in clear):
                continue
            _stamp(out, spot, left, top, SOUNDING if exact else SOUNDING_EST)
    for left, top in boxes:
        _stamp(out, _grow(m), left - 1, top - 1, HALO)
        _stamp(out, m, left, top, CLOSED)
    return out


COLOURS = 128  # to a tile at least: the topo maps' 64 are LINZ's own few, and here there are its lines' soft edges too
_OWN = None


def encode(pic, colors):
    """A tile as the T-Deck reads it (build_mappack.encode_tile()): how many colours, each as RGB565, and the pixels'
    numbers zipped. What is drawn here keeps its own colours to the last pixel, and the rest of them are shared out among
    the topo map's: with one palette chosen for the whole picture, a corner of deep water in a tile full of land came out
    in a colour of the land's."""
    global _OWN
    if _OWN is None:
        _OWN = np.unique([r << 16 | g << 8 | b for r, g, b in TINTS + (MINOR, INDEX, MAJOR, SOUNDING, SOUNDING_EST, CLOSED,
                                                                       HALO)])
    p = pic.reshape(-1, 3).astype(np.int32)
    key = p[:, 0] << 16 | p[:, 1] << 8 | p[:, 2]
    at = np.minimum(np.searchsorted(_OWN, key), len(_OWN) - 1)
    mine = _OWN[at] == key
    here = np.unique(at[mine])
    number = np.zeros(len(_OWN), dtype=np.uint8)
    number[here] = np.arange(len(here))
    out = np.empty(65536, dtype=np.uint8)
    out[mine] = number[at[mine]]
    palette = [(int(k) >> 16, int(k) >> 8 & 255, int(k) & 255) for k in _OWN[here]]
    if not mine.all():
        rest = Image.fromarray(pic.reshape(-1, 3)[~mine][None, :, :])
        room = max(2, min(256, colors) - len(here))
        q = rest.quantize(colors=room, method=_MEDIANCUT, dither=_NODITHER)
        used = q.getextrema()[1] + 1
        pal = q.getpalette()[:3 * used]
        out[~mine] = np.asarray(q)[0] + len(here)
        palette += [tuple(pal[3 * i:3 * i + 3]) for i in range(used)]
    head = bytearray([len(palette) & 0xFF])
    for r, g, b in palette:
        head += struct.pack("<H", (r & 0xF8) << 8 | (g & 0xFC) << 3 | b >> 3)
    return bytes(head) + zlib.compress(out.tobytes(), 9)


# ---- The depths of a zoom from the zoom below: each pixel the mean of its four -----------------------------------
def shrink(dep, qual, inside):
    """Four tiles' worth (512 x 512) down to one"""
    with np.errstate(invalid="ignore"):
        d = dep.reshape(256, 2, 256, 2)
        n = np.isfinite(d).sum(axis=(1, 3))
        s = np.nansum(d, axis=(1, 3))
        out = np.where(n > 0, s / np.maximum(n, 1), np.nan).astype(np.float32)
    q = qual.reshape(256, 2, 256, 2)
    qmin = np.where(q == Q_NONE, 255, q).min(axis=(1, 3))
    qo = np.where(qmin == 255, Q_NONE, qmin).astype(np.uint8)
    io = inside.reshape(256, 2, 256, 2).any(axis=(1, 3))
    return out, qo, io


class Depths:
    """The depths of the tiles made so far, kept in a folder (tenths of a metre, zlib) with the latest in memory"""

    def __init__(self, folder, keep=96):
        self.folder = folder
        self.keep = keep
        self.mem = {}
        self.order = []
        self.have = {}  # zoom -> the tiles (x, y) kept

    def _path(self, z, x, y):
        return os.path.join(self.folder, str(z), str(x), "%d.sea" % y)

    def put(self, z, x, y, dep, qual, inside):
        with np.errstate(invalid="ignore"):
            dm = np.where(np.isfinite(dep), np.clip(np.round(dep * 10.0), -32000, 32000), NODATA).astype("<i2")
        data = zlib.compress(dm.tobytes() + qual.astype(np.uint8).tobytes() + np.packbits(inside).tobytes(), 3)
        path = self._path(z, x, y)
        os.makedirs(os.path.dirname(path), exist_ok=True)
        with open(path + ".tmp", "wb") as f:
            f.write(data)
        os.replace(path + ".tmp", path)
        self.have.setdefault(z, set()).add((x, y))
        self._remember((z, x, y), (dep.astype(np.float32), qual.astype(np.uint8), inside.astype(bool)))

    def _remember(self, key, value):
        self.mem[key] = value
        self.order.append(key)
        while len(self.order) > self.keep:
            old = self.order.pop(0)
            if old not in self.order:
                self.mem.pop(old, None)

    def get(self, z, x, y):
        """(depths, quality, inside) of a tile, or None when it has none"""
        key = (z, x, y)
        if key in self.mem:
            return self.mem[key]
        if (x, y) not in self.have.get(z, ()):
            return None
        with open(self._path(z, x, y), "rb") as f:
            raw = zlib.decompress(f.read())
        dm = np.frombuffer(raw, dtype="<i2", count=65536).reshape(256, 256)
        dep = np.where(dm == NODATA, np.nan, dm / 10.0).astype(np.float32)
        qual = np.frombuffer(raw, dtype=np.uint8, count=65536, offset=131072).reshape(256, 256)
        inside = np.unpackbits(np.frombuffer(raw, dtype=np.uint8, offset=196608))[:65536].reshape(256, 256).astype(bool)
        self._remember(key, (dep, qual, inside))
        return self.mem[key]

    def padded(self, z, x, y):
        """A tile's depths with PAD pixels of its eight neighbours round it"""
        P = PAD
        n = 256 + 2 * P
        dep = np.full((n, n), np.nan, dtype=np.float32)
        qual = np.zeros((n, n), dtype=np.uint8)
        inside = np.zeros((n, n), dtype=bool)
        for dy in (-1, 0, 1):
            for dx in (-1, 0, 1):
                t = self.get(z, x + dx, y + dy)
                if t is None:
                    continue
                # the part of this neighbour that falls in the padded square
                sx0, sx1 = (256 - P, 256) if dx < 0 else ((0, 256) if dx == 0 else (0, P))
                sy0, sy1 = (256 - P, 256) if dy < 0 else ((0, 256) if dy == 0 else (0, P))
                tx0 = 0 if dx < 0 else (P if dx == 0 else P + 256)
                ty0 = 0 if dy < 0 else (P if dy == 0 else P + 256)
                dep[ty0:ty0 + sy1 - sy0, tx0:tx0 + sx1 - sx0] = t[0][sy0:sy1, sx0:sx1]
                qual[ty0:ty0 + sy1 - sy0, tx0:tx0 + sx1 - sx0] = t[1][sy0:sy1, sx0:sx1]
                inside[ty0:ty0 + sy1 - sy0, tx0:tx0 + sx1 - sx0] = t[2][sy0:sy1, sx0:sx1]
        return dep, qual, inside

    def parents(self, z):
        """Make zoom z - 1 from zoom z: returns its tiles"""
        done = set()
        for px, py in sorted({(x // 2, y // 2) for x, y in self.have.get(z, ())}):
            dep = np.full((512, 512), np.nan, dtype=np.float32)
            qual = np.zeros((512, 512), dtype=np.uint8)
            inside = np.zeros((512, 512), dtype=bool)
            for dy in (0, 1):
                for dx in (0, 1):
                    t = self.get(z, 2 * px + dx, 2 * py + dy)
                    if t is not None:
                        dep[dy * 256:dy * 256 + 256, dx * 256:dx * 256 + 256] = t[0]
                        qual[dy * 256:dy * 256 + 256, dx * 256:dx * 256 + 256] = t[1]
                        inside[dy * 256:dy * 256 + 256, dx * 256:dx * 256 + 256] = t[2]
            self.put(z - 1, px, py, *shrink(dep, qual, inside))
            done.add((px, py))
        return done


# ---- A made-up coast, for the tests and for pictures of the firmware's screens ---------------------------------------
class MadeUp(sea_print.Printed):
    """A coast that isn't anywhere: a shore running north-east with a bay, an island with a reef off it, two
    pinnacles and a rock awash, 50 m of water about 2 km out. Surveyed to the west, a coarse grid to the
    east. --synthetic draws it where the firmware's pretend walk goes (host/sim_main.c)."""

    LAT0, LON0 = -39.2000, 175.5600
    BBOX = (175.545, -39.218, 175.605, -39.172)  # lon0, lat0, lon1, lat1: every tile in it is packed, land too
    every = True
    closed = ()
    title = "Made-up coast"
    credit = "Made up: not a real place"
    names = (("The Pinnacle", 1650, 900), ("Lee Reef", 905, 770), ("Awash Rock", 1050, 96), ("Outer Pin", 1250, 1100))
    # what its topo map prints: the name, where its middle is, its colour, what it is, and the place it belongs to
    places = (("Sample Bay", 1500, 330, (0, 110, 180), "BAY", 1500, 330), ("Bird Island", 640, 700, (20, 20, 20), "ISLD", 780, 520),
              ("Sample Head", 1080, 150, (20, 20, 20), "PNT", 1080, -20))
    faces = {"upright": lambda size: _font(size)}
    HIGH = 24  # pixels: its topo map's letters, at the zoom each was made for

    def __init__(self):
        self._start()
        for own, zooms, rough in ((13, (10, 11, 12), (10, 11)), (15, (13, 14, 15, 16), (13,))):
            em = self.HIGH / 5.0 * 156543.03392 / (1 << own) * math.cos(math.radians(self.LAT0))
            names = [sea_print.Name(n, 5.0, code, *self.lonlat(t, u)) for n, _, _, _, code, t, u in self.places]
            self.series += (sea_print.Series(lambda z, x, y, own=own: self.topo(z, x, y, (206, 228, 242), own), own, zooms,
                                             em, rough, names),)
        self.closed = [Closed("Made-up Marine Reserve", [[self.lonlat(t, u) for t, u in (
            (1150.0, 1000.0), (1500.0, 1000.0), (1500.0, 1500.0), (1150.0, 1500.0))]])]

    def _tu(self, lon, lat):
        x = (np.asarray(lon, dtype=np.float64) - self.LON0) * 111320.0 * math.cos(math.radians(self.LAT0))
        y = (np.asarray(lat, dtype=np.float64) - self.LAT0) * 110950.0
        t = x * 0.7385 + y * 0.6743  # metres along the shore, north-east
        s = x * 0.6743 - y * 0.7385  # and out from the walk's line, south-east
        coast = 330 + 150 * np.sin(t / 420.0) + 60 * np.sin(t / 130.0 + 1.0) - 240 * np.exp(-((t - 1500) / 330.0) ** 2)
        return x, y, t, s - coast

    def lonlat(self, t, u):
        """Where a point (t along the shore, u out from it, as _tu gives them) is: a few steps of guess and correct"""
        lon, lat = self.LON0, self.LAT0
        for _ in range(12):
            x, y, tt, uu = self._tu(lon, lat)
            dt, du = t - float(tt), u - float(uu)
            dx, dy = dt * 0.7385 + du * 0.6743, dt * 0.6743 - du * 0.7385
            lon += dx / (111320.0 * math.cos(math.radians(self.LAT0)))
            lat += dy / 110950.0
        return lon, lat

    def depth(self, lon, lat):
        """Metres below chart datum (above it: negative), and how good"""
        x, y, t, u = self._tu(lon, lat)
        up = np.maximum(u, 0.0)
        d = np.where(u > 0, 13.0 * (1.0 - np.exp(-up / 260.0)) + up / 50.0, u * 0.25)
        hump = lambda t0, u0, r: np.exp(-(((t - t0) ** 2 + (u - u0) ** 2) / float(r * r)))
        d = d - 44.0 * hump(780, 520, 120)  # the island
        d = d - 9.0 * np.exp(-((t - 900) / 60.0) ** 2 - ((u - 760) / 170.0) ** 2)  # its reef
        d = d - 25.0 * hump(1650, 900, 42) - 14.0 * hump(1250, 1100, 35)  # the pinnacles
        d = d - 6.2 * hump(1050, 90, 18)  # the rock awash
        rough = 0.35 * np.sin(x / 37.0) * np.cos(y / 29.0) + 0.2 * np.sin((x + y) / 17.0)
        d = np.where(u > 0, d + rough * np.minimum(1.0, up / 80.0), d * (1.0 + 0.4 * np.sin(x / 300.0) * np.cos(y / 260.0)))
        q = np.where(t < 2150, Q_SURVEY, Q_ESTIMATE).astype(np.uint8)
        return d.astype(np.float32), q

    def inside(self, lon, lat):
        """Within SHORE_M of the shore"""
        x, y, t, u = self._tu(lon, lat)
        return u <= SHORE_M

    def topo(self, z, x, y, sea, own=15):
        """A tile of its topo maps: land with contours and a shoreline, the flat sea, and three names. own: the zoom the
        map was made for, 15 its 1:50,000 one and 13 its 1:250,000; as on LINZ's, the print is half as high at each zoom
        out from there"""
        lon, lat = tile_lonlat(z, x, y)
        d, _ = self.depth(lon, lat)
        land = d < -2.0
        img = np.empty((256, 256, 3), dtype=np.uint8)
        img[:] = sea
        h = -d
        bush = (np.sin(lon * 4000.0) * np.cos(lat * 3700.0) > 0.25) & land
        img[land] = (236, 238, 220)
        img[bush] = (200, 224, 180)
        k = np.floor(h / 20.0)
        line = land.copy()
        line[:-1, :-1] &= (k[:-1, :-1] != k[:-1, 1:]) | (k[:-1, :-1] != k[1:, :-1])
        line[-1, :] = line[:, -1] = False
        img[line] = (190, 130, 80)
        shore = np.zeros_like(land)
        shore[:-1, :-1] = (land[:-1, :-1] != land[:-1, 1:]) | (land[:-1, :-1] != land[1:, :-1])
        img[shore] = (40, 70, 120)
        for text, t, u, colour, _, _, _ in self.places:
            plon, plat = self.lonlat(t, u)
            wx, wy = lonlat_to_px(plon, plat, z)
            m = letters(text, max(3, self.HIGH >> max(0, own - z)))
            _stamp(img, m, int(round(wx)) - x * 256 - m.shape[1] // 2, int(round(wy)) - y * 256 - m.shape[0] // 2,
                   colour)
        return img

    def name_points(self):
        """(lon, lat, text, kind, rank) for write_names()"""
        return [self.lonlat(t, u) + (text, "p", 1 if i else 0) for i, (text, t, u) in enumerate(self.names)] + \
            [((c.box[0] + c.box[2]) / 2, (c.box[1] + c.box[3]) / 2, c.name, "x", 0) for c in self.closed]

    def tilt(self, lon, lat):
        """Its lettering is along the tiles' rows"""
        return 0.0

    def tiles(self, z):
        x0, y0 = lonlat_to_px(self.BBOX[0], self.BBOX[3], z)
        x1, y1 = lonlat_to_px(self.BBOX[2], self.BBOX[1], z)
        return [(x, y) for y in range(int(y0) // 256, int(y1) // 256 + 1)
                for x in range(int(x0) // 256, int(x1) // 256 + 1)]

    def sample(self, lon, lat):
        dep, qual = self.depth(lon, lat)
        return dep, qual, self.inside(lon, lat)


# ---- The pack ------------------------------------------------------------------------------------------------------
NAME_ZOOM = {0: 12, 1: 13, 2: 14}  # the first zoom a name of each rank is shown at (0: the best known)
CLOSED_ZOOM = 11  # and the areas closed to fishing
OVERVIEW_Z = 11  # the zoom the whole map is also saved at as one picture, to look over on the computer


def in_lines(text, most=16):
    """A name the way a map has it: a long one in two lines, or three, with a | where they part. Best before a bracket
    or after one, after a slash or a colon (a double name); else with its lines about as long as each other."""
    words = text.split()
    text = " ".join(words)
    if len(text) <= most:
        return text
    places = [i for i in range(1, len(words)) if words[i] != "/"]
    good = {i for i in places if words[i][0] == "(" or words[i - 1][-1] in "/):"}
    best = None
    for cut in itertools.combinations(places, min(1 if len(text) <= 36 else 2, len(places))):
        parts = [" ".join(words[i:j]) for i, j in zip((0,) + cut, cut + (len(words),))]
        lengths = [len(p) for p in parts]
        score = (max(lengths) + (6 if good and not good & set(cut) else 0), -min(lengths))
        if best is None or score < best[0]:
            best = (score, max(lengths), "|".join(parts))
    return best[2] if best[1] <= 0.75 * len(text) else text


def write_names(path, points, printed=()):
    """names.txt, the names that go with the tiles. They aren't drawn into them: whatever shows the map (the T-Deck,
    the T-Display P4, the Pi's page) writes them over it in its own letters, the same size and as sharp at every zoom.
    A line each, between tabs, the most important first: latitude, longitude, kind, rank (0 the best known), the first
    and the last zoom it is shown at, and the name (UTF-8), with a | where a long one goes on in a new line. The kinds:
    p a rock, a reef or a pinnacle, which gets a cross; w water, a bay or a passage; a an island, a point, a beach or a
    town; x an area closed to fishing. After w or a may come where the topo map had the name, a side and a latitude and
    longitude, as in a<-36.993500,175.901000: < it ends there, > it starts there, ^ it stands on it, v it hangs from it,
    o its middle is there. That's where it is written while that is on the screen; else on the other side of its place, or
    over it. In capitals, W A: the topo map has the name in it too, and at these zooms it is too small to read there.
    points: (lon, lat, text, kind, rank); printed: the topo map's own, as sea_print.Printed.written() gives them. Returns
    how many there are"""
    rows = []
    for lon, lat, text, kind, rank in points:
        if kind == "x":
            rows.append(((-1, text), lat, lon, kind, rank, CLOSED_ZOOM, 22, text + ": no fishing"))
        else:
            rows.append(((rank, text), lat, lon, kind, rank, NAME_ZOOM.get(rank, 14), 22, text))
    for o, lon, lat, kind, at, rank, z0, z1, text in printed:
        rows.append(((o, text), lat, lon, kind + ("%s%.6f,%.6f" % (at[0], at[2], at[1]) if at else ""), rank, z0, z1, text))
    with open(path + ".part", "w", encoding="utf-8", newline="\n") as f:
        f.write("# names 1\n")
        for _, lat, lon, kind, rank, z0, z1, text in sorted(rows):
            f.write("%.6f\t%.6f\t%s\t%d\t%d\t%d\t%s\n" % (lat, lon, kind, rank, z0, z1,
                                                         text if "|" in text else in_lines(text)))
    os.replace(path + ".part", path)
    return len(rows)


def base_tile(field, z, x, y, top, sea):
    """The topo tile under a sea tile. Closer in than the topo maps go (top), the part of their closest tile,
    magnified, smoothly: its names and its shore without steps."""
    if z <= top:
        return field.base(z, x, y, sea)
    k = z - top
    parent = field.base(top, x >> k, y >> k, sea, z)
    if parent is None:
        return None
    ox, oy = (x & ((1 << k) - 1)) * 256, (y & ((1 << k) - 1)) * 256
    big = Image.fromarray(parent).resize((256 << k, 256 << k), Image.BILINEAR)
    return np.asarray(big.crop((ox, oy, ox + 256, oy + 256)))


def build(a, bm, field, outdir, workdir, say=None, overview=None):
    """The whole sea pack from a field (the depths, the limits, the topo tiles under them and the names): the
    depths at the closest zoom, each zoom above it from the one below, then every tile drawn and packed, a file
    for each block of 64 x 64 as the topo pack has. Returns (tiles packed, bytes, tiles whose topo map wouldn't
    come). overview: a file to save the whole map in as one picture (zoom OVERVIEW_Z)."""
    say = say or bm.say
    store = Depths(workdir)
    zmin, zmax = a.min_zoom, a.max_zoom
    todo = list(field.tiles(zmax))
    sea = tuple(getattr(field, "sea_rgb", bm.SEA))
    say("zoom %d: the depths of %s" % (zmax, bm.plural(len(todo), "tile")))
    kept = 0
    for n, (x, y) in enumerate(todo):
        lon, lat = tile_lonlat(zmax, x, y)
        dep, qual, inside = field.sample(lon, lat)
        if getattr(field, "every", False) or wet_mask(dep, inside).any():
            store.put(zmax, x, y, dep, qual, inside)
            kept += 1
        if n and n % 500 == 0:
            say("  %d / %d" % (n, len(todo)))
    say("  %s with sea floor to draw" % bm.plural(kept, "tile"))
    for z in range(zmax, zmin, -1):
        store.parents(z)
    points = list(field.name_points())
    closed = list(getattr(field, "closed", ()))
    # the tiles of each zoom. An area closed to fishing is drawn whole, past the depths too: a line that stopped would
    # look like its end
    want = {z: {t for c in closed for t in c.tiles(z)} | store.have.get(z, set()) for z in range(zmin, zmax + 1)}
    more = field.names_off(want, sea, say)
    field.get_ready({z: want[z] | more.get(z, set()) for z in want}, say)
    total = size = lost = 0
    whole = {}
    seen = collections.OrderedDict()  # the latest topo tiles, as "is this pixel sea?"

    def sea_pixels(z, x, y):
        if (z, x, y) not in seen:
            try:
                b = base_tile(field, z, x, y, a.topo_top, sea)
            except Exception as e:
                if type(e).__name__ != "Failed":
                    raise
                b = None
            seen[(z, x, y)] = None if b is None else \
                np.abs(b.astype(np.int16) - np.array(sea, dtype=np.int16)).max(axis=2) <= SEA_TOL
            if len(seen) > 64:
                seen.popitem(last=False)
        return seen[(z, x, y)]

    for z in range(zmin, zmax + 1):
        def at_sea(wx, wy, z=z):
            t = sea_pixels(z, wx // 256, wy // 256)
            return t is None or bool(t[wy % 256, wx % 256])

        words = closed_labels(closed, z, at_sea)
        crosses = [tuple(int(round(v)) for v in lonlat_to_px(p[0], p[1], z)) for p in points
                   if p[3] == "p" and z >= NAME_ZOOM.get(p[4], 14)]
        blocks = {}
        shut = {t for c in closed for t in c.tiles(z)}
        beside = more.get(z, set())  # these have the rest of a name in them, and no sea floor
        for x, y in want[z] | beside:
            blocks.setdefault((x // bm.BLOCK, y // bm.BLOCK), []).append((x, y))
        zdir = os.path.join(outdir, str(z))
        count = 0
        wrote = set()
        for cx, cy in sorted(blocks):
            tiles = sorted(blocks[(cx, cy)], key=lambda t: (t[1], t[0]))
            items = {}
            missing = False
            for x, y in tiles:
                try:
                    base = base_tile(field, z, x, y, a.topo_top, sea)
                except Exception as e:
                    if type(e).__name__ != "Failed":  # the builder's "this tile wouldn't come"
                        raise
                    lost += 1
                    missing = True
                    continue  # the T-Deck shows its topo tile there; the next run tries again
                plain = base is None
                if plain:
                    base = np.empty((256, 256, 3), dtype=np.uint8)
                    base[:] = sea
                here = [[p for p in some if -80 < p[0] - x * 256 < 336 and -80 < p[1] - y * 256 < 336]
                        for some in (words, crosses)]
                pic = draw_tile(base, *store.padded(z, x, y), z, x, y, here[0], sea, at_sea,
                                closed_masks(closed, z, x, y) if (x, y) in shut else None, here[1])
                if pic is None:
                    if (plain or not getattr(field, "every", False)) and (x, y) not in beside:
                        continue
                    pic = base
                if overview and z == OVERVIEW_Z:
                    whole[(x, y)] = pic
                items[(x, y)] = encode(pic, max(COLOURS, a.colors))
            if items:
                sig = bm.block_sig("td%s|sea3|%s|c%d" % (bm.VERSION, field.title, a.colors), "sea", z, tiles)
                size += bm.write_block(zdir, z, cx, cy, items, bm.FMT_PALETTE, bm.NOSIG if missing else sig)
                count += len(items)
                wrote.add("%d_%d.tdp" % (cx, cy))
        if count and not lost:  # what an earlier run with wider limits left at this zoom isn't this map's
            for f in os.listdir(zdir):
                if re.match(r"\d+_\d+\.tdp$", f) and f not in wrote:
                    os.remove(os.path.join(zdir, f))
        say("zoom %d: %s" % (z, bm.plural(count, "tile")))
        total += count
    if overview and whole:
        x0, y0 = min(k[0] for k in whole), min(k[1] for k in whole)
        x1, y1 = max(k[0] for k in whole), max(k[1] for k in whole)
        img = Image.new("RGB", ((x1 - x0 + 1) * 256, (y1 - y0 + 1) * 256), sea)
        for (x, y), pic in whole.items():
            img.paste(Image.fromarray(pic), ((x - x0) * 256, (y - y0) * 256))
        try:
            img.save(overview)
            say("The whole map as one picture, to look over: %s" % overview)
        except OSError:
            pass
    return total, size, lost


def run(a, bm, net):
    """build_mappack.py --sea. Returns the exit code."""
    global SHORE_M, MAX_DEPTH
    import shutil
    import tempfile
    import time
    started = time.time()
    if not 11 <= a.max_zoom <= 17 or a.min_zoom > a.max_zoom or a.min_zoom < 8:
        raise bm.Halt("The sea floor's zooms: --max-zoom from 11 to 17 (16 is 2 m a pixel), --min-zoom from 8")
    if a.shore_km is not None:
        if not 1.0 <= a.shore_km <= 20.0:
            raise bm.Halt("--shore-km goes from 1 to 20")
        SHORE_M = a.shore_km * 1000.0
    if a.max_depth is not None:
        if not 5.0 <= a.max_depth <= 200.0:
            raise bm.Halt("--max-depth goes from 5 to 200 metres")
        MAX_DEPTH = a.max_depth
    outdir = os.path.join(a.out, "maps", "sea")
    try:
        os.makedirs(outdir, exist_ok=True)
    except OSError as e:
        raise bm.Halt("Can't make the folder %s: %s. Is that the card's drive letter?" % (outdir, e.strerror or e))
    bm.say("Tropo Deck map builder %s: the sea floor" % bm.VERSION)
    bm.say("It goes out to %g km from the shore or %g m of water, whichever comes first." % (SHORE_M / 1000, MAX_DEPTH))
    bm.say("The map goes to %s (%s)." % (outdir, bm.free_text(outdir)))
    overview = None
    if a.synthetic:
        field = MadeUp()
        work = tempfile.mkdtemp(prefix="sea-work-")
    else:
        import sea_sources
        field = sea_sources.real(a, bm, net)
        work = os.path.join(a.cache, "sea", "work")
        overview = os.path.join(a.cache, "sea", "overview.png")
        if a.check:
            return field.check()
        bm.stay_awake()
    try:
        total, size, lost = build(a, bm, field, outdir, work, overview=overview)
    finally:
        if a.synthetic:
            shutil.rmtree(work, ignore_errors=True)
    if total:
        write_names(os.path.join(outdir, "names.txt"), field.name_points(), field.written())
        bm.say("The names are in names.txt, beside the tiles: the T-Deck, the T-Display P4 and the Pi write them on "
               "the map themselves, sharp at every zoom. One with software from before 24 December 2026 shows none of "
               "them: update it first.")
    if hasattr(field, "report"):
        field.report()
    if total:
        with open(os.path.join(outdir, "info.txt"), "w", encoding="utf-8") as f:
            # The first line is what the T-Deck's Settings shows (24 characters)
            f.write("%s %s\n" % (field.title[:13], time.strftime("%Y-%m-%d")))
            f.write("Sea floor: metres below chart datum, to %g km from shore or %g m deep\n"
                    % (SHORE_M / 1000, MAX_DEPTH))
            f.write("%s\n" % field.credit)
            f.write("Not for navigation\n")
            if getattr(field, "closed_note", ""):
                f.write("%s\n" % field.closed_note)
            f.write("zoom %d-%d\n" % (a.min_zoom, a.max_zoom))
    bm.say("%s: %s, %.1f MB in %s, %s" % ("Done" if not lost else "Finished, but not complete",
                                          bm.plural(total, "tile"), size / 1e6, outdir,
                                          bm.how_long(time.time() - started)))
    if lost:
        bm.say("%s of the topo map wouldn't come, so their sea floor isn't drawn (the T-Deck shows the topo map "
               "there). Run the same command again: it only asks for what's missing." % bm.plural(lost, "tile"))
        return 3
    return 0 if total else 1

