#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 The Tropo Deck Authors
"""The sea-floor map for the T-Deck: build_mappack.py --sea (docs/maps.md, The sea floor).

A third pack beside the topo maps and the aerial photos, <out>/maps/sea/<z>/<x//64>_<y//64>.tdp, in the topo
pack's own format: the topo map with the sea filled in. Depth tints, a contour for every metre where the survey
is good enough for one, spot depths, and the names of the reefs, rocks and bays. It covers the east Coromandel
coast and its islands (AREAS in sea_sources.py), out to 50 km from the shore (--shore-km sets another), however deep
that is. Depths are metres below chart datum, about the lowest tide, as on a chart. Of the mainland only what is within
1 km of the sea is kept (INLAND_M). The names aren't in the tiles but beside them, in names.txt (write_names()): each
screen writes them in its own letters. The topo map's own are taken off it for that, where they can be (sea_print.py).

This file is the drawing: what a tile of depths looks like. The depths themselves come from the sources in
sea_sources.py, joined where they meet (sea_join.py). Not for navigation: it is made from open survey data of very
different ages and quality, and none of it is corrected the way a chart is.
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

import sea_join
import sea_print

_MEDIANCUT = getattr(getattr(Image, "Quantize", Image), "MEDIANCUT")  # older Pillows keep these on Image itself
_NODITHER = getattr(getattr(Image, "Dither", Image), "NONE")

EVERY_DEPTH, FAR_OUT = math.inf, 50000.0
MAX_DEPTH = EVERY_DEPTH  # metres below chart datum: how deep the map goes (--max-depth sets a limit),
SHORE_M = FAR_OUT  # and how far from the shore (run() sets both from the command)
INLAND_M = 1000.0  # how much of the mainland is kept, from the sea in: the rest of it is one plain colour
DRIES = sea_join.ABOVE  # the shore is painted up to this far above chart datum (about high water at springs)
PAD = 20  # pixels of a tile's neighbours that are looked at when it's drawn (contours, spot depths)

# How good a depth is: none; the ocean grid (a value every kilometre or so); worked out from a chart's soundings; a grid of
# 20 or 25 m made from ships' sonar; a survey; a survey good to a third of a metre or better on a grid of 2.5 m or finer
Q_NONE, Q_ROUGH, Q_ESTIMATE, Q_GRID, Q_SURVEY, Q_BEST = 0, 1, 2, 3, 4, 5
NODATA = -(1 << 31)  # in the kept depths (hundredths of a metre)

# Depth tints, the shallowest first: what dries at low water, then 0-2, 2-5, 5-10 and so on, and past 1000 m
TINT_EDGES = (0.0, 2.0, 5.0, 10.0, 20.0, 30.0, 50.0, 100.0, 200.0, 500.0, 1000.0)
TINTS = ((230, 232, 196), (214, 241, 243), (191, 230, 241), (168, 216, 238), (144, 199, 233), (121, 182, 226),
         (101, 165, 217), (87, 151, 207), (75, 138, 196), (65, 125, 185), (56, 112, 173), (48, 100, 161))


def exact(rgb):
    """A colour as a screen has it: the T-Deck's tiles keep 5 bits of red, 6 of green and 5 of blue. What is drawn here is
    drawn in such colours, so each is known again by whatever shows the map, and can be shown as another (write_colours())"""
    r, g, b = (int(v) for v in rgb)
    return (r >> 3 << 3 | r >> 5, g >> 2 << 2 | g >> 6, b >> 3 << 3 | b >> 5)


def packed(rgb):
    """The same as the two bytes it is in a tile"""
    return (int(rgb[0]) & 0xF8) << 8 | (int(rgb[1]) & 0xFC) << 3 | int(rgb[2]) >> 3


SOUNDING = exact((14, 34, 94))
SOUNDING_EST = exact((70, 92, 140))  # a spot depth that isn't from a survey, in water not too dark for it
CLOSED = exact((200, 16, 16))  # round and across the areas closed to fishing (marine reserves, high protection areas)
HALO = exact((255, 255, 247))  # round a number or a cross. Not the topo map's own white: that is its paper (colours.txt)
LAND = exact((238, 236, 226))  # the mainland further in than INLAND_M
ROCK = exact((12, 20, 60))  # the cross on a charted rock
SEA_TOL = 14  # how far (in 0-255 steps) a topo pixel may be from the sea's colour and still count as sea
SPOT = 72  # pixels between spot depths
ROCK_ZOOM = 14  # the first zoom with the chart's rocks on it

# What a line in the water is: nothing; a contour of a survey, every fifth and every tenth one; one of anything less, and
# every tenth; the map grid. How far each is from the water's own colour towards INK, in the shallows and in deep water
NO_LINE, FINE, FIFTH, TENTH, PALE, PALE_TENTH, GRID = range(7)
INK = (8, 34, 100)
STRENGTH = ((0.0, 0.0), (0.44, 0.62), (0.72, 0.86), (0.94, 1.0), (0.32, 0.52), (0.62, 0.8), (0.13, 0.2))
STEPS = 4  # how many shades a line's soft edge has

# The other colours the same map can be shown in, "Dark": black water with bright lines, the shallows blue, as on a plotter.
# The tiles are in the colours above; colours.txt, beside them, says what each becomes (write_colours())
DARK_TINTS = ((52, 74, 40), (22, 78, 138), (14, 60, 116), (8, 44, 94), (4, 30, 70), (2, 18, 46), (0, 8, 24), (0, 0, 0),
              (0, 0, 0), (0, 0, 0), (0, 0, 0), (0, 0, 0))
DARK_INK = (70, 180, 255)
DARK_STRENGTH = ((0.0, 0.0), (0.55, 0.62), (0.8, 0.86), (1.0, 1.0), (0.45, 0.5), (0.75, 0.8), (0.16, 0.14))
DARK = {SOUNDING: (235, 240, 245), SOUNDING_EST: (150, 170, 195), CLOSED: (255, 70, 70), HALO: (0, 0, 0), LAND: (58, 40, 12),
        ROCK: (255, 255, 255)}
DARK_TOPO = ((58, 40, 12), (255, 255, 255))  # the topo map's own colours, by how dark each is: its paper, its black ink
DARK_SEA = (26, 32, 42)  # and its own sea, where there are no depths: not the black of deep water that has them
DARK_NAMES = ((255, 255, 255), (0, 0, 0), (140, 203, 255), (255, 106, 106))  # letters, round them; of water; of closed areas

# The contours of each quality at each zoom: (every so many metres, the kind of line, and how many pixels apart they are
# when they start to fade, and when they are gone: on a steep face the fine ones make way for the others)
_FAR = ((20, PALE, 3.6, 2.2), (100, PALE_TENTH, 2.0, 1.2), (500, TENTH, 0.0, 0.0))
_ROUGH = ((10, PALE, 3.6, 2.2), (50, PALE_TENTH, 2.0, 1.2), (500, PALE_TENTH, 0.0, 0.0))
CONTOURS = {
    15: {Q_SURVEY: ((1, FINE, 3.6, 2.2), (5, FIFTH, 2.6, 1.6), (10, TENTH, 2.0, 1.2), (50, TENTH, 0.0, 0.0)),
         Q_GRID: ((2, PALE, 3.6, 2.2), (10, PALE_TENTH, 2.0, 1.2), (50, PALE_TENTH, 0.0, 0.0)),
         Q_ESTIMATE: ((5, PALE, 3.6, 2.2), (10, PALE_TENTH, 2.0, 1.2), (50, PALE_TENTH, 0.0, 0.0)), Q_ROUGH: _ROUGH},
    14: {Q_SURVEY: ((2, FINE, 3.6, 2.2), (10, TENTH, 2.0, 1.2), (50, TENTH, 0.0, 0.0)),
         Q_GRID: ((2, PALE, 3.6, 2.2), (10, PALE_TENTH, 2.0, 1.2), (50, PALE_TENTH, 0.0, 0.0)),
         Q_ESTIMATE: ((5, PALE, 3.6, 2.2), (10, PALE_TENTH, 2.0, 1.2), (50, PALE_TENTH, 0.0, 0.0)), Q_ROUGH: _ROUGH},
    13: {Q_SURVEY: ((5, FINE, 3.6, 2.2), (10, FIFTH, 2.6, 1.6), (50, TENTH, 0.0, 0.0)),
         Q_GRID: ((5, PALE, 3.6, 2.2), (10, PALE_TENTH, 2.0, 1.2), (50, TENTH, 0.0, 0.0)),
         Q_ESTIMATE: ((10, PALE, 3.6, 2.2), (50, PALE_TENTH, 0.0, 0.0)), Q_ROUGH: _ROUGH},
    12: {Q_SURVEY: ((10, FINE, 3.6, 2.2), (50, TENTH, 2.0, 1.2), (100, TENTH, 0.0, 0.0)),
         Q_GRID: ((10, PALE, 3.6, 2.2), (50, PALE_TENTH, 2.0, 1.2), (100, TENTH, 0.0, 0.0)),
         Q_ESTIMATE: _FAR, Q_ROUGH: _FAR},
    11: {Q_SURVEY: ((20, FINE, 3.6, 2.2), (100, TENTH, 2.0, 1.2), (500, TENTH, 0.0, 0.0)),
         Q_GRID: _FAR, Q_ESTIMATE: _FAR, Q_ROUGH: _FAR},
}
# Metres: how far a depth may be moved, for the sake of a clean line. Less than a survey itself may be out (0.2 m, the best
# of them), and under a tenth of the step between two lines at every zoom
CONTOURS[16] = CONTOURS[15]
# a metre a pixel: where the survey is good enough for it, a line every half metre, paler than the metres'
CONTOURS[17] = dict(CONTOURS[15])
CONTOURS[17][Q_BEST] = ((0.5, PALE, 3.6, 2.2), (1, FINE, 3.0, 1.8), (5, FIFTH, 2.6, 1.6), (10, TENTH, 2.0, 1.2), (50, TENTH, 0.0, 0.0))
STEADY = {15: 0.1, 14: 0.2, 13: 0.4, 12: 0.8, 11: 1.5}
DETAIL_Z = 17  # from this zoom in, a metre a pixel, the map has tiles only where a survey is that fine: elsewhere zoom 16 is
#                all there is to show, and the screens magnify it


def levels(z, quality):
    """The contours drawn at a zoom of depths this good, as CONTOURS has them"""
    table = CONTOURS[min(17, max(11, z))]
    return table.get(quality) or table[min(quality, Q_SURVEY)]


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


_LOOKS = None


def _shades(tints, ink, strength):
    """Every colour the water and the lines in it have: the tints, then for each kind of line and each shade of it the tints
    with that much of the ink in them"""
    rows = [np.array(tints, dtype=np.float64)]
    deep = (np.arange(len(tints)) / (len(tints) - 1.0))[:, None]
    for kind in range(1, len(strength)):
        strong = strength[kind][0] + (strength[kind][1] - strength[kind][0]) * deep
        for shade in range(1, STEPS + 1):
            rows.append(rows[0] + (np.array(ink) - rows[0]) * strong * shade / STEPS)
    return np.round(np.concatenate(rows)).astype(np.int64)


def looks():
    """The colours of the water and of the lines in it, by look(): a row for each. No two the same, nor the same as any
    other colour drawn here: each is a colour a tile can keep exactly"""
    global _LOOKS
    if _LOOKS is None:
        used = {packed(c) for c in DARK}
        out = []
        for c in _shades(TINTS, INK, STRENGTH).tolist():
            # the nearest colour that isn't taken: a step of green, of blue, of red...
            for dr, dg, db in sorted(((r, g, b) for r in (0, 8, -8) for g in (0, 4, -4, 8, -8) for b in (0, 8, -8)),
                                     key=lambda d: (abs(d[0]) + abs(d[1]) + abs(d[2]), d)):
                near = exact(tuple(min(255, max(0, v + d)) for v, d in zip(c, (dr, dg, db))))
                if packed(near) not in used:
                    break
            used.add(packed(near))
            out.append(near)
        _LOOKS = np.array(out, dtype=np.uint8)
    return _LOOKS


def write_colours(path, sea_rgb):
    """colours.txt, the other colours the map can be shown in. The T-Deck, the T-Display P4 and the Pi read it, and offer the
    map in these as well as in its own. "# colours 1", the name of them, then a line for each thing, between tabs: sea, the
    topo map's own sea colour and what it becomes; land, what the topo map's white paper becomes and what its black ink (every
    other colour of its, by how dark it is); name, the names' letters and what is round them; water and closed, the names of
    water and of the areas closed to fishing; then c, one of the sea floor's own colours as a tile has it (four hex digits:
    5 bits of red, 6 of green, 5 of blue) and what it becomes"""
    def six(c):
        return "%02x%02x%02x" % tuple(int(v) for v in c)
    rows = ["# colours 1", "Dark", "sea\t%s\t%s" % (six(sea_rgb), six(DARK_SEA)),
            "land\t%s\t%s" % (six(DARK_TOPO[0]), six(DARK_TOPO[1])), "name\t%s\t%s" % (six(DARK_NAMES[0]), six(DARK_NAMES[1])),
            "water\t%s" % six(DARK_NAMES[2]), "closed\t%s" % six(DARK_NAMES[3])]
    pairs = list(zip(looks().tolist(), _shades(DARK_TINTS, DARK_INK, DARK_STRENGTH).tolist())) + list(DARK.items())
    rows += ["c\t%04x\t%04x" % (packed(a), packed(b)) for a, b in sorted((tuple(a), tuple(b)) for a, b in pairs)]
    with open(path + ".part", "w", encoding="utf-8", newline="\n") as f:
        f.write("\n".join(rows) + "\n")
    os.replace(path + ".part", path)


def look(band, kind, shade):
    """Which of looks() a pixel has: its depth's tint, the kind of line on it, and how much of one (0 to STEPS)"""
    row = np.where(shade > 0, (kind.astype(np.int32) - 1) * STEPS + shade, 0)
    return row * len(TINTS) + band


def _shift(a, dy, dx):
    """An array moved over, its edge repeated"""
    h, w = a.shape
    return a[np.clip(np.arange(h) - dy, 0, h - 1)][:, np.clip(np.arange(w) - dx, 0, w - 1)]


def contours(dep, qual, z, x, y):
    """The contours of a tile: the kind of line on each of its pixels and how much of one there is (0 to STEPS). dep and
    qual are its depths, and how good they are, with PAD pixels of its neighbours round them: a line that goes on into the
    next tile meets it there. A line runs where the depth is exactly its own, soft at its edges, and as wide on a flat bottom
    as on a steep one. A survey's depths are smoothed first by up to STEADY, or its noise would break the line up. What is
    less than a grid gets broken lines: an estimate. Returns (the kinds, how much, the depths the lines were drawn through)"""
    P = PAD
    kinds, much = np.zeros((256, 256), dtype=np.uint8), np.zeros((256, 256), dtype=np.uint8)
    known = np.isfinite(dep)
    mid = (slice(P, P + 256), slice(P, P + 256))
    q = qual[mid]
    if not known[mid].any():
        return kinds, much, dep[mid]
    survey = known & (qual >= Q_SURVEY)
    if z <= 12:
        dep = sea_join.smooth(dep, known, 2, STEADY[max(11, z)])
    elif survey.any():  # only the survey, and what is close beside it: the rest is smooth already
        even = sea_join.smooth(dep, known, 5, STEADY[min(15, z)])
        near = np.minimum(1.0, 6.0 * sea_join.tent(survey.astype(np.float32), 4)).astype(np.float32)
        dep = dep + near * (even - dep)
    a = dep[P - 1:P + 257, P - 1:P + 257]
    d = a[1:-1, 1:-1]
    with np.errstate(invalid="ignore", divide="ignore"):
        lo = hi = a
        for m in ((slice(None, -1), slice(None)), (slice(None), slice(None, -1))):  # the least and the most round each
            for _ in (0, 1):
                n = tuple(slice(1, None) if v.stop == -1 else v for v in m)
                lo, hi = np.fmin(lo[m], lo[n]), np.fmax(hi[m], hi[n])
        gy, gx = 0.5 * (a[2:, 1:-1] - a[:-2, 1:-1]), 0.5 * (a[1:-1, 2:] - a[1:-1, :-2])
        steep = np.maximum(np.hypot(gx, gy), 1e-5)  # metres a pixel
        low, high = float(np.nanmin(lo)), float(np.nanmax(hi))
        broad = dash = None
        for k in np.unique(q[known[mid]]):
            if k == Q_NONE:
                continue
            here = q == k
            for step, kind, start, gone in levels(z, int(k)):
                if math.floor(low / step) == math.floor(high / step) or high <= 0.0:
                    continue  # no line of these in the tile
                n = np.rint(d / step)
                at = n * step
                on = here & (lo <= at) & (hi >= at) & (n > 0)
                if not on.any():
                    continue
                # where the depth goes from one side of the level to the other, between a pixel and the next: the line is
                # there, and a pixel to either side of that at the most, however flat the bottom is
                side = a > np.pad(at, 1, mode="edge")
                cross = np.zeros(a.shape, dtype=bool)
                cross[:, :-1] |= side[:, :-1] != side[:, 1:]
                cross[:-1, :] |= side[:-1, :] != side[1:, :]
                cross[:, 1:] |= cross[:, :-1].copy()
                cross[1:, :] |= cross[:-1, :].copy()
                on &= cross[1:-1, 1:-1]
                if not on.any():
                    continue
                wide = 0.95 if kind in (TENTH, PALE_TENTH) else 0.62 if kind == FIFTH else 0.5
                cover = wide + 0.5 - np.abs(d - at) / steep
                if start:
                    if broad is None:  # how steep it is about here: the lines come and go slowly, not pixel by pixel
                        g = np.zeros(dep.shape, dtype=np.float32)
                        g[1:-1, 1:-1] = np.hypot(dep[1:-1, 2:] - dep[1:-1, :-2], dep[2:, 1:-1] - dep[:-2, 1:-1]) * 0.5
                        ok = np.isfinite(g)
                        g[~ok] = 0.0
                        broad = np.maximum(sea_join.tent(g, 4)[mid] / np.maximum(sea_join.tent(ok.astype(np.float32), 4)[mid],
                                                                                0.02), 1e-6)
                    cover = np.minimum(cover, 1.0) * np.clip((step / broad - gone) / (start - gone), 0.0, 1.0)
                if k <= Q_ESTIMATE:
                    if dash is None:  # along the line, whichever way it runs
                        wx, wy = np.meshgrid(np.arange(256.0) + (x * 256) % 5760, np.arange(256.0) + (y * 256) % 5760)
                        ax, ay = np.abs(gx), np.abs(gy)
                        run = np.where(ay > 2.4 * ax, wx, np.where(ax > 2.4 * ay, wy, np.where(gx * gy < 0, wx + wy, wx - wy) * 0.75))
                        dash = run % 9.0 < 5.5
                    cover = np.where(dash, cover, 0.0)
                shade = np.rint(np.clip(np.nan_to_num(cover, nan=0.0), 0.0, 1.0) * STEPS).astype(np.uint8)
                on &= (shade > 0) & (shade >= much)
                kinds[on] = kind
                much[on] = shade[on]
    return kinds, much, d


def draw_tile(base, dep, qual, inside, z, x, y, words=(), sea_default=(206, 228, 242), at_sea=None, closed=None,
              marks=(), rocks=(), grid=None):
    """A sea-floor tile: the topo tile base (256 x 256 x 3; None where there is only sea) with its sea drawn from the
    depths. dep (metres below chart datum, NaN for none), qual and inside (within the map's limits) are the tile's with PAD
    pixels of its neighbours all round. words: where NO FISHING goes at this zoom, as closed_labels() has it. marks: where the
    rocks and reefs with a name are (world pixels), whose crosses go over the map: no spot depth is put under one. rocks: the
    charts' rocks, (world pixels, the depth over it or None). at_sea(wx, wy): is the topo map's pixel there (in world pixels)
    sea? Asked for a spot depth's own place, in this tile or the next. closed: what closed_masks() gives for the areas closed
    to fishing. grid: how far each pixel is from the map grid's lines (from the upright ones, from the level ones; pixels).
    Returns the picture, or None when there's no sea floor to draw here (the topo tile is all there is to show)."""
    P = PAD
    mid = (slice(P, P + 256), slice(P, P + 256))
    wet = wet_mask(dep, inside)
    w = wet[mid]
    if not w.any() and closed is None:
        return None
    d = dep[mid]
    kinds, much, even = contours(dep, qual, z, x, y)
    with np.errstate(invalid="ignore"):  # the tints change where the lines are
        band = np.digitize(np.nan_to_num(even, nan=0.0), TINT_EDGES)
    line = None if grid is None else np.minimum(*grid)
    if base is None:  # nothing but sea
        out = np.empty((256, 256, 3), dtype=np.uint8)
        out[:] = sea_default
        like, paint, ink = np.ones((256, 256), dtype=bool), w, None
        if line is not None and not w.all():  # past the map's edge the grid goes on, as on the topo map
            c = np.clip(1.2 - line, 0.0, 1.0)[..., None]
            out = np.round(out + (np.array((128, 196, 226), dtype=np.float32) - out) * c).astype(np.uint8)
    else:
        out = base.copy()
        with np.errstate(invalid="ignore"):
            colour = sea_colour(base, w & (d > 1.0), sea_default)
        like = np.abs(base.astype(np.int16) - colour).max(axis=2) <= SEA_TOL
        if grid is not None:
            # The topo map's own grid line with sea on both sides of it is sea: the line is drawn again below, all of one
            # strength. (LINZ's runs a little askew to the tiles' pixels, and came out in dashes, dark and light)
            wide = 1 << max(0, z - 15)  # (closer in than the topo maps go, theirs is magnified, and its lines with it)
            for far, (dy, dx) in zip(grid, ((0, 4 * wide), (4 * wide, 0))):
                like = like | ((far < 2.3 * wide) & _shift(like, dy, dx) & _shift(like, -dy, -dx))
        paint = w & like
        # The topo map's own names and lines on the sea are a mix of ink and its light sea at their edges. The sea in it is
        # made as dark as the sea is here, or every letter had a pale rim. (Ink on the sea: as dark as the sea or darker,
        # and no greener or redder. What is on land isn't.)
        b = base.astype(np.int16)
        ink = w & ~like & (b <= colour + SEA_TOL).all(axis=2) & (b[..., 2] >= b[..., 1] - 6) & (b[..., 1] >= b[..., 0] - 6)
        ink &= around(paint, 6)
        tint = np.array(TINTS, dtype=np.uint8)[band[ink]]
        out[ink] = np.minimum(255.0, base[ink] * (tint / np.maximum(colour, 1).astype(np.float32))).astype(np.uint8)

    out = not_own(out)  # (what follows is known by its colours: nothing of the topo map's may have one of them)
    if line is not None:
        c = np.rint(np.clip(1.0 - line, 0.0, 1.0) * STEPS).astype(np.uint8)
        free = much == 0
        kinds[free] = GRID
        much[free] = c[free]
    code = look(band, kinds, much)
    out[paint] = looks()[code[paint]]

    # Closed to fishing: a line round it, and thin broken diagonals across its water
    if closed is not None:
        wx = (np.arange(256) + x * 256)[None, :]
        wy = (np.arange(256) + y * 256)[:, None]
        across = ((wx - wy) % 28 == 0) & ((wx % 6) < 3)
        out[closed[0] & like & across] = CLOSED
        out[closed[1]] = CLOSED

    # The charts' rocks: a cross, and the depth over it. Not where the topo map has one, or land
    boxes = []
    for wx_, wy_, over in rocks:
        px, py = wx_ - x * 256, wy_ - y * 256
        if not (-40 <= px < 296 and -40 <= py < 296) or (at_sea is not None and not all(
                at_sea(wx_ + a, wy_ + b) for a, b in ((0, 0), (-4, 0), (4, 0), (0, -4), (0, 4)))):
            continue
        cross = np.zeros((7, 7), dtype=bool)
        cross[3, :] = cross[:, 3] = True
        _stamp(out, _grow(cross), px - 4, py - 4, HALO)
        _stamp(out, cross, px - 3, py - 3, ROCK)
        boxes.append((px - 6, py - 6, px + 7, py + 7))
        if over is not None and over >= 0.05 and z > ROCK_ZOOM:
            spot = spot_mask(over, True)
            left, top = px + 6, py - 4
            _stamp(out, _grow(spot), left - 1, top - 1, HALO)
            _stamp(out, spot, left, top, ROCK)
            boxes.append((left - 2, top - 2, left + spot.shape[1] + 2, top + 11))

    # Spot depths, on a grid that every tile agrees on (every other row moved half a step along), clear of the words and
    # of the rocks
    m = letters("NO FISHING")
    signs = [(wx_ - x * 256 - m.shape[1] // 2, wy_ - y * 256 - m.shape[0] // 2) for wx_, wy_ in words]
    clear = boxes + [(a - 2, b - 2, a + m.shape[1] + 2, b + m.shape[0] + 2) for a, b in signs] + \
        [(a - x * 256 - 6, b - y * 256 - 6, a - x * 256 + 7, b - y * 256 + 7) for a, b in marks]
    half = SPOT // 2
    for r in range((y * 256 - P) // SPOT, (y * 256 + 256 + P) // SPOT + 1):
        py = r * SPOT + half - y * 256
        off = half if r % 2 else 0
        for c in range((x * 256 - P - off) // SPOT, (x * 256 + 256 + P - off) // SPOT + 1):
            px = c * SPOT + half + off - x * 256
            if not (-P + 8 <= px < 256 + P - 8 and -P + 6 <= py < 256 + P - 6):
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
            if qual[j, i] == Q_ROUGH and (r % 4 or c % 2):
                continue  # one that has a value every kilometre says as much with fewer
            if at_sea is not None and not (base is None and 6 <= px < 250 and 4 <= py < 252):
                wx_, wy_ = px + x * 256, py + y * 256
                if sum(at_sea(wx_ + a, wy_ + b) for a, b in ((0, 0), (-6, -4), (6, -4), (-6, 4), (6, 4))) < 4:
                    continue  # on land, whatever a coarse grid says
            spot = spot_mask(v, exact)
            left, top = px - spot.shape[1] // 2, py - 4
            if any(left < c_[2] and left + spot.shape[1] > c_[0] and top < c_[3] and top + 9 > c_[1] for c_ in clear):
                continue
            _clear(out, _grow(spot), left - 1, top - 1, band, paint)
            _stamp(out, spot, left, top, SOUNDING if exact or v >= 50.0 else SOUNDING_EST)
    for left, top in signs:
        _stamp(out, _grow(m), left - 1, top - 1, HALO)
        _stamp(out, m, left, top, CLOSED)
    return out


def _clear(out, mask, left, top, band, paint):
    """Take the lines out from under a number: the water's own colour there"""
    h, w = mask.shape
    x0, y0 = max(0, left), max(0, top)
    x1, y1 = min(256, left + w), min(256, top + h)
    if x0 >= x1 or y0 >= y1:
        return
    part = mask[y0 - top:y1 - top, x0 - left:x1 - left] & paint[y0:y1, x0:x1]
    out[y0:y1, x0:x1][part] = np.array(TINTS, dtype=np.uint8)[band[y0:y1, x0:x1][part]]


COLOURS = 96  # to a tile, of the topo map's: LINZ's own few, and its lines' soft edges
_OWN = None
_TAKEN = None


def own_colours():
    """Every colour that is drawn here, as (r, g, b)"""
    return [tuple(int(v) for v in c) for c in looks().tolist()] + [SOUNDING, SOUNDING_EST, CLOSED, HALO, LAND, ROCK]


def _taken():
    """Which of the 65,536 colours a tile can keep are drawn here, and for each of those the nearest that isn't"""
    global _TAKEN
    if _TAKEN is None:
        own = {packed(c) for c in own_colours()}
        mine = np.zeros(65536, dtype=bool)
        mine[sorted(own)] = True
        other = np.zeros((65536, 3), dtype=np.uint8)
        steps = sorted(((r, g, b) for r in (0, 1, -1) for g in (0, 1, -1, 2, -2) for b in (0, 1, -1)),
                       key=lambda d: (2 * abs(d[0]) + abs(d[1]) + 2 * abs(d[2]), d))  # (a step of green is half one of red)
        for code in own:
            r, g, b = code >> 11, code >> 5 & 63, code & 31
            for dr, dg, db in steps:
                r2, g2, b2 = r + dr, g + dg, b + db
                if 0 <= r2 < 32 and 0 <= g2 < 64 and 0 <= b2 < 32 and (r2 << 11 | g2 << 5 | b2) not in own:
                    break
            else:
                raise ValueError("no colour free beside %04x" % code)
            other[code] = (r2 << 3 | r2 >> 2, g2 << 2 | g2 >> 4, b2 << 3 | b2 >> 2)
        _TAKEN = (mine, other)
    return _TAKEN


def not_own(pic):
    """A picture of the topo map with none of the colours that are drawn here: a pixel of it that would be kept as one of
    those gets the colour next to it, a step the eye can't see. Whatever shows the map in its other colours (colours.txt)
    knows the sea floor's pixels by their colour, and a stream or a grid line on the land that happened to have the
    colour of 30 m of water came out as black as that is there."""
    mine, other = _taken()
    code = (pic[..., 0].astype(np.uint16) & 0xF8) << 8 | (pic[..., 1].astype(np.uint16) & 0xFC) << 3 | pic[..., 2] >> 3
    hit = mine[code]
    if not hit.any():
        return pic
    out = pic.copy()
    out[hit] = other[code[hit]]
    return out


def encode(pic, colors):
    """A tile as the T-Deck reads it (build_mappack.encode_tile()): how many colours, each as RGB565, and the pixels'
    numbers zipped. What is drawn here keeps its own colours to the last pixel, and the rest of them are shared out among
    the topo map's: with one palette chosen for the whole picture, a corner of deep water in a tile full of land came out
    in a colour of the land's."""
    global _OWN
    if _OWN is None:
        _OWN = np.unique([int(r) << 16 | int(g) << 8 | int(b) for r, g, b in own_colours()])
    p = pic.reshape(-1, 3).astype(np.int32)
    key = p[:, 0] << 16 | p[:, 1] << 8 | p[:, 2]
    at = np.minimum(np.searchsorted(_OWN, key), len(_OWN) - 1)
    mine = _OWN[at] == key
    here = np.flatnonzero(np.bincount(at[mine], minlength=len(_OWN)))
    if len(here) > 224:  # (every depth there is, on one tile: the faintest shades go)
        keep = np.sort(np.argsort(-np.bincount(at[mine], minlength=len(_OWN)), kind="stable")[:224])
        rgb = np.stack([_OWN >> 16, _OWN >> 8 & 255, _OWN & 255], axis=1)
        nearest = keep[np.abs(rgb[:, None, :] - rgb[keep][None, :, :]).sum(axis=2).argmin(axis=1)]
        at, here = np.where(mine, nearest[at], at), keep
    number = np.zeros(len(_OWN), dtype=np.uint8)
    number[here] = np.arange(len(here))
    out = np.empty(65536, dtype=np.uint8)
    out[mine] = number[at[mine]]
    palette = [(int(k) >> 16, int(k) >> 8 & 255, int(k) & 255) for k in _OWN[here]]
    if not mine.all():
        rest = Image.fromarray(pic.reshape(-1, 3)[~mine][None, :, :])
        room = max(2, min(256 - len(here), colors))
        q = rest.quantize(colors=room, method=_MEDIANCUT, dither=_NODITHER)
        used = q.getextrema()[1] + 1
        pal = not_own(np.array(q.getpalette()[:3 * used], dtype=np.uint8).reshape(1, used, 3))[0]
        out[~mine] = np.asarray(q)[0] + len(here)
        palette += [tuple(int(v) for v in c) for c in pal]
    head = bytearray([len(palette) & 0xFF])
    for r, g, b in palette:
        head += struct.pack("<H", (r & 0xF8) << 8 | (g & 0xFC) << 3 | b >> 3)
    return bytes(head) + zlib.compress(out.tobytes(), 9)


# ---- The depths of a zoom from the zoom below: each pixel the mean of its four -----------------------------------
def shrink(dep, qual, inside):
    """Four tiles' worth (512 x 512) down to one. Each pixel is the mean of its four: of those that are sea floor, where
    some are (a laser survey has the cliff as well as the water under it, and a pixel of both came out as high as the
    cliff, and dry: zoomed out, the sea stopped a pixel short of every steep shore); else of the land they are."""
    with np.errstate(invalid="ignore"):
        d = dep.reshape(256, 2, 256, 2)
        wet = d > -DRIES
        n = wet.sum(axis=(1, 3))
        s = np.where(wet, d, 0.0).sum(axis=(1, 3), dtype=np.float64)
        dry = np.isfinite(d).sum(axis=(1, 3))
        out = np.where(n > 0, s / np.maximum(n, 1), np.where(dry > 0, np.nansum(d, axis=(1, 3)) / np.maximum(dry, 1), np.nan))
        out = out.astype(np.float32)
    q = qual.reshape(256, 2, 256, 2)
    qmin = np.where(q == Q_NONE, 255, q).min(axis=(1, 3))
    qo = np.where(qmin == 255, Q_NONE, qmin).astype(np.uint8)
    io = inside.reshape(256, 2, 256, 2).any(axis=(1, 3))
    return out, qo, io


class Depths:
    """The depths of the tiles made so far, kept in a folder (hundredths of a metre, zlib) with the latest in memory"""

    def __init__(self, folder, keep=240):
        self.folder = folder
        self.keep = keep
        self.mem = collections.OrderedDict()
        self.have = {}  # zoom -> the tiles (x, y) kept

    def _path(self, z, x, y):
        return os.path.join(self.folder, str(z), str(x), "%d.sea" % y)

    def put(self, z, x, y, dep, qual, inside):
        with np.errstate(invalid="ignore"):
            dm = np.where(np.isfinite(dep), np.clip(np.round(dep * 100.0), -2e9, 2e9), NODATA).astype("<i4")
        dm[:, 1:] = dm[:, 1:] - dm[:, :-1]  # each less the one before it in its row: that packs small
        data = zlib.compress(dm.tobytes() + qual.astype(np.uint8).tobytes() + np.packbits(inside).tobytes(), 1)
        path = self._path(z, x, y)
        os.makedirs(os.path.dirname(path), exist_ok=True)
        with open(path + ".tmp", "wb") as f:
            f.write(data)
        os.replace(path + ".tmp", path)
        self.have.setdefault(z, set()).add((x, y))
        self._remember((z, x, y), (dep.astype(np.float32), qual.astype(np.uint8), inside.astype(bool)))

    def _remember(self, key, value):
        self.mem[key] = value
        self.mem.move_to_end(key)
        while len(self.mem) > self.keep:
            self.mem.popitem(last=False)
        return value

    def get(self, z, x, y):
        """(depths, quality, inside) of a tile, or None when it has none"""
        key = (z, x, y)
        if key in self.mem:
            self.mem.move_to_end(key)
            return self.mem[key]
        if (x, y) not in self.have.get(z, ()):
            return self.other(z, x, y)
        with open(self._path(z, x, y), "rb") as f:
            raw = zlib.decompress(f.read())
        dm = np.cumsum(np.frombuffer(raw, dtype="<i4", count=65536).reshape(256, 256), axis=1, dtype=np.int32)
        dep = np.where(dm == NODATA, np.nan, dm / 100.0).astype(np.float32)
        qual = np.frombuffer(raw, dtype=np.uint8, count=65536, offset=262144).reshape(256, 256)
        inside = np.unpackbits(np.frombuffer(raw, dtype=np.uint8, offset=327680))[:65536].reshape(256, 256).astype(bool)
        return self._remember(key, (dep, qual, inside))

    def other(self, z, x, y):
        """A tile that isn't kept"""
        return None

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

    def parent(self, z, x, y):
        """Make a tile from the four a zoom closer"""
        dep = np.full((512, 512), np.nan, dtype=np.float32)
        qual = np.zeros((512, 512), dtype=np.uint8)
        inside = np.zeros((512, 512), dtype=bool)
        for dy in (0, 1):
            for dx in (0, 1):
                t = self.get(z + 1, 2 * x + dx, 2 * y + dy)
                if t is not None:
                    dep[dy * 256:dy * 256 + 256, dx * 256:dx * 256 + 256] = t[0]
                    qual[dy * 256:dy * 256 + 256, dx * 256:dx * 256 + 256] = t[1]
                    inside[dy * 256:dy * 256 + 256, dx * 256:dx * 256 + 256] = t[2]
        self.put(z, x, y, *shrink(dep, qual, inside))

    def parents(self, z):
        """Make zoom z - 1 from zoom z: returns its tiles"""
        done = {(x // 2, y // 2) for x, y in self.have.get(z, ())}
        for px, py in sorted(done):
            self.parent(z - 1, px, py)
        return done


def _over(tiles):
    """The tiles a zoom further out that these are in"""
    return {(x // 2, y // 2) for x, y in tiles}


def _under(tiles):
    """The tiles a zoom closer in that these are made of"""
    return {(2 * x + i, 2 * y + j) for x, y in tiles for i in (0, 1) for j in (0, 1)}


class Floor(Depths):
    """The depths of a whole map. Those of a tile with a survey in it are worked out at the closest zoom, kept, and averaged
    for the zooms above. Most of a wide map is grids with a value every 20 m or more, though: those are smooth between their
    values, and are worked out as a tile is drawn, at every fourth pixel or every other one (node()), with nothing kept."""
    WHOLE = 13  # at this zoom and further out every tile is worked out whole, for those further out to be made from

    def __init__(self, folder, field, keep=240):
        Depths.__init__(self, folder, keep)
        self.field = field
        self.smooth = hasattr(field, "ground")
        self.partial = set()  # the zooms that have tiles only where a survey is
        self.nodes = {}

    def node(self, z):
        """How many pixels apart the depths of a tile with no survey in it are worked out at a zoom (4 m at the most, and
        the grids have a value every 20: nothing of theirs is lost between), and what each pixel has of them: (pixels, weights,
        the nearest to each pixel)"""
        step = 4 if z >= 17 else 2 if z == 16 else 1
        if step not in self.nodes:
            n = (256 + 2 * PAD) // step + 1
            at = (np.arange(256 + 2 * PAD) + 0.5) / step
            i = np.minimum(at.astype(np.int64), n - 2)
            between = np.zeros((256 + 2 * PAD, n), dtype=np.float32)
            between[np.arange(len(at)), i] = 1.0 - (at - i)
            between[np.arange(len(at)), i + 1] = at - i
            self.nodes[step] = (step, between, np.minimum(np.round(at).astype(np.int64), n - 1))
        return self.nodes[step]

    def work_out(self, want, say):
        """Everything that is kept. want: zoom -> the map's tiles. Returns zoom -> those with sea floor in them, as far as
        that is known before they're drawn"""
        zmax, zmin = max(want), min(want)
        f = self.field
        if not self.smooth or zmax <= self.WHOLE:
            todo = sorted(want[zmax], key=lambda t: (t[1], t[0]))
            say("zoom %d: the depths of %d tiles" % (zmax, len(todo)))
            for n, (x, y) in enumerate(todo):
                dep, qual, inside = f.sample(*tile_lonlat(zmax, x, y))
                if getattr(f, "every", False) or wet_mask(dep, inside).any():
                    self.put(zmax, x, y, dep, qual, inside)
                if n and n % 1000 == 0:
                    say("  %d / %d" % (n, len(todo)))
            for z in range(zmax, zmin, -1):
                self.parents(z)
            return {z: set(self.have.get(z, ())) for z in range(zmin, zmax + 1)}
        # The tiles with a survey in or beside them, at each zoom. From DETAIL_Z in only those are the map's, and they are
        # looked for only under those of the zoom before
        base = min(zmax, DETAIL_Z - 1)
        found = {base: {t for t in want[base] if f.surveyed(base, *t)}}
        for z in range(base + 1, zmax + 1):
            found[z] = {t for t in _under(found[z - 1]) & want[z] if f.surveyed(z, *t)}
            self.partial.add(z)
        with_survey = {}
        for z in range(zmax, max(zmin, self.WHOLE + 1) - 1, -1):
            here = found[z] if z in found else {t for t in want[z] if f.surveyed(z, *t)}
            with_survey[z] = here | _over(with_survey.get(z + 1, ()))
        want = dict(want)
        for z in self.partial:
            want[z] = set(with_survey[z])
        say("zoom %d: %d tiles, %d of them with a survey in them%s" % (base, len(want[base]), len(with_survey[base]), "".join(
            "; zoom %d: those %d" % (z, len(want[z])) for z in sorted(self.partial))))
        last = min(with_survey)
        keep = {z: _under(with_survey[z - 1]) if z > last else set(with_survey[z]) for z in with_survey}
        if last == self.WHOLE + 1 and zmin <= self.WHOLE:
            with_survey[self.WHOLE] = _over(with_survey[last])
            keep[last] = _under(with_survey[self.WHOLE])
            keep[self.WHOLE] = want[self.WHOLE] | with_survey[self.WHOLE]
        for z in sorted(keep, reverse=True):
            todo = sorted(keep[z], key=lambda t: (t[1] >> 3, t[0] >> 3, t[1], t[0]))
            for n, (x, y) in enumerate(todo):
                if z == zmax:
                    d, q, i = self._smooth(z, x, y)
                    d, q = f.with_surveys(*tile_lonlat(z, x, y, PAD), d, q)
                    self.put(z, x, y, *(v[PAD:PAD + 256, PAD:PAD + 256] for v in (d, q, i)))
                elif (x, y) in with_survey[z]:
                    self.parent(z, x, y)
                else:
                    self.put(z, x, y, *self._ground(z, x, y))
                if n and n % 1000 == 0:
                    say("  %d / %d" % (n, len(todo)))
        for z in range(self.WHOLE, zmin, -1):
            self.parents(z)
        return want

    def _ground(self, z, x, y):
        """A tile's depths with no survey in them, each pixel worked out for itself"""
        dep, qual = self.field.ground(*tile_lonlat(z, x, y))
        return dep, qual, self.field.within(*tile_lonlat(z, x, y))

    def _smooth(self, z, x, y):
        """A tile's depths with PAD pixels round it, from every fourth pixel"""
        n = 256.0 * (1 << z)
        step, A, nearest = self.node(z)
        i = np.arange(-PAD, 256 + PAD + 1, step, dtype=np.float64)
        lon = (x * 256 + i) / n * 360.0 - 180.0
        lat = np.degrees(np.arctan(np.sinh(np.pi * (1.0 - 2.0 * (y * 256 + i) / n))))
        lon, lat = np.meshgrid(lon, lat)
        dep, qual = self.field.ground(lon, lat)
        known = np.isfinite(dep)
        if known.all():
            d = A @ dep @ A.T
        else:
            d = A @ np.where(known, dep, 0.0).astype(np.float32) @ A.T
            w = A @ known.astype(np.float32) @ A.T
            d = np.where(w > 0.6, d / np.maximum(w, 0.01), np.nan).astype(np.float32)
        edge = self.field.within(lon, lat, soft=True)
        inside = np.ones(d.shape, dtype=bool) if edge.min() > 0.5 else (A @ edge.astype(np.float32) @ A.T) > 0.5
        return d, qual[nearest][:, nearest], inside

    def other(self, z, x, y):
        if not self.smooth or z <= self.WHOLE:
            return None
        P = PAD
        d, q, i = self._smooth(z, x, y)
        mid = (slice(P, P + 256), slice(P, P + 256))
        return self._remember((z, x, y), (d[mid], q[mid], i[mid]))

    def padded(self, z, x, y):
        if self.smooth and z > self.WHOLE and (x, y) not in self.have.get(z, ()):
            return self._smooth(z, x, y)
        return Depths.padded(self, z, x, y)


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
NAMES_HEAD = "# names 1"  # the first line of names.txt: what the rest of it is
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
    _write_lines(path, [name_line(*r[1:]) for r in sorted(rows)])
    return len(rows)


def name_line(lat, lon, kind, rank, z0, z1, text):
    """A line of names.txt"""
    return "%.6f\t%.6f\t%s\t%d\t%d\t%d\t%s" % (lat, lon, kind, rank, z0, z1, text if "|" in text else in_lines(text))


def _write_lines(path, lines):
    with open(path + ".part", "w", encoding="utf-8", newline="\n") as f:
        f.write("\n".join([NAMES_HEAD] + lines) + "\n")
    os.replace(path + ".part", path)


def add_names(path, rows):
    """The local names that have a position, put in a names.txt that is there already: rows as sea_sources.read_names() has
    them. Each goes among the others of its rank, as write_names() would have it, and takes the place of one that had its
    name thereabouts. The topo map's own stay as they are. Returns how many there are, and how many the map didn't have"""
    from sea_sources import SAME, plain
    with open(path, encoding="utf-8", newline="") as f:
        head, *lines = f.read().split("\n")
    if head != NAMES_HEAD:
        raise ValueError("%s isn't a list of names this builder knows" % path)
    lines = [line.split("\t") for line in lines if line]

    def local(q):
        return len(q) == 7 and q[2] in ("p", "w", "a")
    n = new = 0
    for name, lat, lon, kind, rank, _, _ in rows:
        if lat is None:
            continue
        rest = [q for q in lines if not (local(q) and plain(q[6].replace("|", " ")) == plain(name)
                                         and abs(float(q[0]) - lat) < SAME and abs(float(q[1]) - lon) < SAME)]
        n, new = n + 1, new + (len(rest) == len(lines))
        before = [i for i, q in enumerate(rest)
                  if q[2:3] == ["x"] or (local(q) and (int(q[3]), q[6].replace("|", " ")) < (rank, name))]
        lines = rest
        lines.insert(before[-1] + 1 if before else 0,
                     name_line(lat, lon, kind, rank, NAME_ZOOM.get(rank, 14), 22, name).split("\t"))
    _write_lines(path, ["\t".join(q) for q in lines])
    return n, new


def names_only(a, bm):
    """build_mappack.py --sea --names-only: the local names on a map that is made already. No tile is drawn again and nobody
    is asked for anything. Returns the exit code"""
    from sea_sources import read_names
    path = os.path.join(a.out, "maps", "sea", "names.txt")
    if not os.path.isfile(path):
        raise bm.Halt("There is no sea-floor map with its names beside it (%s): make the map first, with the same command "
                      "without --names-only. Is that the card's drive letter?" % path)
    rows = read_names(os.path.join(os.path.dirname(os.path.abspath(__file__)), "sea_names.csv"))
    try:
        n, new = add_names(path, rows)
    except (OSError, ValueError) as e:
        raise bm.Halt("The names couldn't be put on the map: %s" % (getattr(e, "strerror", None) or e))
    bm.say("Done: the names of sea_names.csv that have a position are on the map in %s: %d of them, %d new. Its tiles are "
           "as they were." % (os.path.dirname(path), n, new))
    bm.say("The T-Deck and the T-Display P4 have them the next time the card goes in. For the Pi: its GPS page, Sea floor "
           "map, Load newer, and pick this map's folder: only the names are sent.")
    return 0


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
    """The whole sea pack from a field (the depths, the limits, the topo tiles under them and the names): the depths, then
    every tile drawn and packed, a file for each block of 64 x 64 as the topo pack has. Returns (tiles packed, bytes, tiles
    whose topo map wouldn't come). overview: a file to save the whole map in as one picture (zoom OVERVIEW_Z)."""
    say = say or bm.say
    zmin, zmax = a.min_zoom, a.max_zoom
    want = {z: set(field.tiles(z)) for z in range(zmin, zmax + 1)}
    if hasattr(field, "plan"):
        at = min(zmax, DETAIL_Z - 1)
        field.plan(at, want[at])
    sea = tuple(getattr(field, "sea_rgb", bm.SEA))
    store = Floor(workdir, field)
    want = store.work_out(want, say)
    points = list(field.name_points())
    closed = list(getattr(field, "closed", ()))
    # the tiles of each zoom. An area closed to fishing is drawn whole, past the depths too: a line that stopped would
    # look like its end
    want = {z: {t for c in closed for t in c.tiles(z)} | want[z] for z in want}
    # and those with land in them: the land by the shore and the islands, which are the map's whether there is sea floor in
    # the tile or not (shore); and the rest of the mainland, all one colour (inland), in which there is none to draw
    shore, inland = {z: set() for z in want}, {z: set() for z in want}
    if hasattr(field, "cover"):
        for z in want:
            if z not in store.partial:
                shore[z], inland[z] = field.cover(z)
                want[z] = want[z] - inland[z]
    pictured = {z: want[z] | shore[z] for z in want}
    named = dict(pictured)
    for z in sorted(store.partial):  # where such a zoom has no tile the one before it is shown: a name is off both, or on both
        named[z] = _under(named[z - 1])
    more = field.names_off(named, sea, say)
    # A name that was taken off the map is written by the screens instead: so every tile it was on is in the pack, with or
    # without sea floor, or the topo pack's own tile showed there, the name still in it, and the screen wrote it again
    lettered = getattr(field, "lettered", {})
    more = {z: (more.get(z, set()) | lettered.get(z, set())) - inland[z] for z in want}
    field.get_ready({z: pictured[z] | more[z] for z in want}, say)
    total = size = lost = 0
    whole = {}
    seen = collections.OrderedDict()  # the latest topo tiles, as "is this pixel sea?"
    plain_land = np.empty((256, 256, 3), dtype=np.uint8)
    plain_land[:] = LAND
    flat = encode(plain_land, COLOURS)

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
        crosses = _by_tile(crosses, 80)
        rocks = _by_tile([tuple(int(round(v)) for v in lonlat_to_px(r[0], r[1], z)) + (r[2],)
                          for r in getattr(field, "rocks", ())] if z >= ROCK_ZOOM else (), 40)
        blocks = {}
        shut = {t for c in closed for t in c.tiles(z)}
        beside = more[z]  # these have a name in them that was taken off, or the rest of one
        if z in store.partial:
            beside = set()
        for x, y in pictured[z] | beside | inland[z]:
            blocks.setdefault((x // bm.BLOCK, y // bm.BLOCK), []).append((x, y))
        zdir = os.path.join(outdir, str(z))
        count = 0
        wrote = set()
        todo = sum(len(t) for t in blocks.values()) - len(inland[z])
        done = 0
        for cx, cy in sorted(blocks):
            tiles = sorted(blocks[(cx, cy)], key=lambda t: (t[1], t[0]))
            items = {}
            missing = False
            for x, y in tiles:
                if (x, y) in inland[z]:
                    items[(x, y)] = flat
                    continue
                done += 1
                if done % 2000 == 0:
                    say("  zoom %d: %d / %d" % (z, done, todo))
                try:
                    base = base_tile(field, z, x, y, a.topo_top, sea)
                except Exception as e:
                    if type(e).__name__ != "Failed":  # the builder's "this tile wouldn't come"
                        raise
                    lost += 1
                    missing = True
                    continue  # the T-Deck shows its topo tile there; the next run tries again
                pic = None
                if (x, y) in want[z]:
                    pic = draw_tile(base, *store.padded(z, x, y), z, x, y,
                                    [p for p in words if -80 < p[0] - x * 256 < 336 and -80 < p[1] - y * 256 < 336], sea,
                                    at_sea, closed_masks(closed, z, x, y) if (x, y) in shut else None,
                                    crosses.get((x, y), ()), rocks.get((x, y), ()),
                                    field.grid(z, x, y) if hasattr(field, "grid") else None)
                if pic is None:
                    if base is None or (not getattr(field, "every", False) and (x, y) not in beside
                                        and (x, y) not in shore[z]):
                        continue
                    pic = not_own(base)
                gone = field.cut(z, x, y) if hasattr(field, "cut") else None
                if gone is not None:
                    pic = pic.copy()
                    pic[gone] = LAND
                if overview and z == OVERVIEW_Z:
                    whole[(x, y)] = pic
                items[(x, y)] = encode(pic, max(COLOURS, a.colors))
            if items:
                sig = bm.block_sig("td%s|sea4|%s|c%d" % (bm.VERSION, field.title, a.colors), "sea", z, tiles)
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


def _by_tile(points, reach):
    """Points in world pixels, by the tiles they are in or within reach of: (x, y) -> [point]"""
    out = {}
    for p in points:
        for y in range((p[1] - reach) // 256, (p[1] + reach) // 256 + 1):
            for x in range((p[0] - reach) // 256, (p[0] + reach) // 256 + 1):
                out.setdefault((x, y), []).append(p)
    return out


def how_far():
    """The map's limits, in words"""
    return "out to %g km from the shore" % (SHORE_M / 1000) + (
        " or %g m of water, whichever comes first" % MAX_DEPTH if math.isfinite(MAX_DEPTH) else ", however deep")


def run(a, bm, net):
    """build_mappack.py --sea. Returns the exit code."""
    global SHORE_M, MAX_DEPTH
    import shutil
    import tempfile
    import time
    started = time.time()
    if a.names_only:
        return names_only(a, bm)
    if not 11 <= a.max_zoom <= 17 or a.min_zoom > a.max_zoom or a.min_zoom < 8:
        raise bm.Halt("The sea floor's zooms: --max-zoom from 11 to 17 (1 m a pixel, as fine as any survey), --min-zoom from 8")
    SHORE_M, MAX_DEPTH = FAR_OUT, EVERY_DEPTH
    if a.shore_km is not None:
        if not 1.0 <= a.shore_km <= 100.0:
            raise bm.Halt("--shore-km goes from 1 to 100")
        SHORE_M = a.shore_km * 1000.0
    if a.max_depth is not None:
        if not a.max_depth >= 5.0:
            raise bm.Halt("--max-depth is 5 metres or more (leave it out for no limit)")
        MAX_DEPTH = a.max_depth
    outdir = os.path.join(a.out, "maps", "sea")
    try:
        os.makedirs(outdir, exist_ok=True)
    except OSError as e:
        raise bm.Halt("Can't make the folder %s: %s. Is that the card's drive letter?" % (outdir, e.strerror or e))
    bm.say("Tropo Deck map builder %s: the sea floor" % bm.VERSION)
    bm.say("It goes %s." % how_far())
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
        shutil.rmtree(work, ignore_errors=True)  # the depths worked out on the way: gigabytes of them, and made again in minutes
    if total:
        write_colours(os.path.join(outdir, "colours.txt"), getattr(field, "sea_rgb", bm.SEA))
        write_names(os.path.join(outdir, "names.txt"), field.name_points(), field.written())
        bm.say("The names are in names.txt, beside the tiles, and the dark colours in colours.txt: the T-Deck, the "
               "T-Display P4 and the Pi write the names on the map themselves, sharp at every zoom, and offer both sets "
               "of colours. One with software from before the afternoon of 24 December 2026 has no dark colours, and "
               "from before the 24th no names either: update it first.")
    if hasattr(field, "report"):
        field.report()
    if total:
        with open(os.path.join(outdir, "info.txt"), "w", encoding="utf-8") as f:
            # The first line is what the T-Deck's Settings shows (24 characters)
            f.write("%s %s\n" % (field.title[:13], time.strftime("%Y-%m-%d")))
            f.write("Sea floor: metres below chart datum, %s\n" % how_far())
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

