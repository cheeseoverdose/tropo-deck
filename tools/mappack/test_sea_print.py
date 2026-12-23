#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 The Tropo Deck Authors
"""Tests of sea_print.py: a made-up map with names printed on it, some in two lines, tilted, across a shoreline or partly
on land. They have to be found where they are and nowhere else, come off cleanly, and be listed where they were."""
import collections
import math
import os
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
try:
    import numpy as np
except ImportError:
    print("numpy isn't here: the sea-floor map needs it, so its tests are passed over")
    sys.exit(0)
from PIL import Image, ImageDraw, ImageFont  # noqa: E402

import sea_print as sp  # noqa: E402

fails = checks = 0


def check(ok, what):
    global fails, checks
    checks += 1
    if not ok:
        fails += 1
        print("FAIL: " + what)


SEA, LAND, BLACK, BLUE, SHORE = (218, 228, 244), (236, 238, 220), (28, 26, 28), (0, 137, 190), (0, 120, 175)
Z = 15
X0, Y0 = 32380 * 256, 19990 * 256  # the made-up map's top left corner, in world pixels at Z
W, H = 6 * 256, 5 * 256


def font(size):
    try:
        return ImageFont.load_default(size=size)
    except TypeError:
        return None


FACES = {"slanted": lambda size: font(size)}
EM = 30.0  # pixels to a size of 5


def em_metres(lat):
    return EM / 5.0 * 156543.03392 / (1 << Z) * math.cos(math.radians(lat))


class Failed(Exception):
    """The builder's word for a tile that won't come (it is known by its name)"""


class Map:
    """The map: the sea, land to the west, and what is printed on it"""

    def __init__(self, tilt=0.0, edge=0):
        self.tilt = tilt
        self.edge = edge  # how wide a white edge the letters have, to stand out by
        self.lost = set()  # tiles that won't come
        self.img = Image.new("RGB", (W, H), SEA)
        d = ImageDraw.Draw(self.img)
        d.rectangle([0, 0, 380, H], fill=LAND)
        for k in range(12):  # contours, and houses on the land
            d.line([(0, 90 + 100 * k), (370, 30 + 100 * k)], fill=(205, 150, 90), width=2)
            d.rectangle([40 + 27 * k, 700 + 9 * k, 46 + 27 * k, 706 + 9 * k], fill=BLACK)
        d.line([(380, 0), (380, H)], fill=SHORE, width=3)
        d.ellipse([900, 640, 960, 690], fill=LAND, outline=SHORE, width=3)
        self.bare = np.asarray(self.img).copy()
        self.names = []
        self.at = {}

    def word(self, text, cx, cy, colour, size=5.0, em=None):
        """Print a line with its middle here"""
        f = font(int(round(em or EM * size / 5.0)))
        x0, y0, x1, y1 = f.getbbox(text)
        for wide, ink in ((self.edge, (255, 255, 255)), (0, colour)) if self.edge else ((0, colour),):
            m = Image.new("L", (x1 - x0 + 40, y1 - y0 + 40), 0)
            ImageDraw.Draw(m).text((20 - x0, 20 - y0), text, font=f, fill=255, stroke_width=wide)
            if self.tilt:
                m = m.rotate(self.tilt, Image.BICUBIC, expand=True)
            self.img.paste(Image.new("RGB", m.size, ink), (int(round(cx - m.width / 2)), int(round(cy - m.height / 2))), m)

    def name(self, text, code, place, lines, colour=BLACK, size=5.0, listed=None):
        """A name with its place, and its lines where they are printed: [(words, x, y)]"""
        for words, x, y in lines:
            self.word(words, x, y, colour, size)
        lon, lat = sp.px_to_lonlat(X0 + place[0], Y0 + place[1], Z)
        self.names.append(sp.Name(listed or text, size, code, lon, lat))
        self.at[listed or text] = lines

    def tile(self, z, x, y):
        assert z == Z
        a, b = x * 256 - X0, y * 256 - Y0
        if (a >> 8, b >> 8) in self.lost:
            self.asked = getattr(self, "asked", 0) + 1
            raise Failed("no answer")
        if not (0 <= a < W and 0 <= b < H):
            return None
        return Image.fromarray(np.asarray(self.img)[b:b + 256, a:a + 256]).convert("RGBA")


class Coast(sp.Printed):
    faces = FACES

    def __init__(self, m, zooms=(13, 14, 15, 16), names=None):
        self.m = m
        lat = m.names[0].lat if m.names else -36.0
        self.series = (sp.Series(m.tile, Z, zooms, em_metres(lat), (13,), m.names if names is None else names),)
        self._start()

    def tilt(self, lon, lat):
        return self.m.tilt


def tiles(z, x0=0, y0=0, x1=W, y1=H):
    """The tiles at a zoom that a part of the map is on"""
    k = 2.0 ** (z - Z)
    return {(x, y) for y in range(int((Y0 + y0) * k) // 256, int((Y0 + y1 - 1) * k) // 256 + 1)
            for x in range(int((X0 + x0) * k) // 256, int((X0 + x1 - 1) * k) // 256 + 1)}


def whole(coast, z, at=None):
    """The map at a zoom, put together from its tiles"""
    k = Z - z
    out = np.zeros((H >> k, W >> k, 3), np.uint8)
    for x, y in tiles(z):
        t = coast.base(z, x, y, SEA, at)
        a, b = x * 256 - (X0 >> k), y * 256 - (Y0 >> k)
        out[max(0, b):b + 256, max(0, a):a + 256] = t[max(0, -b):max(0, -b) + out.shape[0] - max(0, b),
                                                      max(0, -a):max(0, -a) + out.shape[1] - max(0, a)]
    return out


def dark(a):
    return a.max(axis=2) < 130


def main():
    said = []
    if font(20) is None:
        print("This Pillow's own lettering has one size only: these tests are passed over")
        return 0

    # ---- what a name may look like on the map
    check([f[0] for f in sp.printed_forms("Mount  Hicks (Saint Davids Dome)")] == [
        "Mount Hicks (Saint Davids Dome)", "Mt Hicks (Saint Davids Dome)", "Mount Hicks / Saint Davids Dome",
        "Mt Hicks / Saint Davids Dome"], "Mount is printed Mt")
    check([f[0] for f in sp.printed_forms("Motutere/Castle Rock")] == ["Motutere/Castle Rock", "Motutere / Castle Rock"],
          "a slash has room round it")
    check(sp.printed_forms("Shoe Island") == [("Shoe Island",) * 2], "most names are as they're listed")
    check(sp.printed_forms("T\u016bhua Bay") == [("T\u016bhua Bay",) * 2, ("Tuhua Bay", "T\u016bhua Bay")],
          "and one with a long vowel may be printed without its bar, and is written with it")
    s = sp.settings("Shoe Island (Motuhoa)")
    check(("Shoe Island (Motuhoa)",) in s and ("Shoe Island", "(Motuhoa)") in s and ("Shoe", "Island", "(Motuhoa)") in s
          and (None, "Shoe", "Island", "(Motuhoa)") in s, "a name is in one line, in two or in three, or its words apart")
    check(sp.handles("Atiu or Middle Island") == ["Middle", "Atiu"] and sp.handles("The Island") == ["Island"],
          "a name is looked for by the words that are its own")

    for tilt, edge in ((0.0, 0), (1.9, 0), (1.9, 2)):
        m = Map(tilt, edge)
        # (the place, then where the print is: beside it, some way off)
        m.name("Shoe Island (Motuhoa)", "ISLD", (930, 665), [("Shoe Island", 740, 620), ("(Motuhoa)", 740, 661)])
        m.name("Middle Island", "ISLD", (1240, 300), [("Middle Island", 1100, 262)])
        m.name("Riddle Island", "ISLD", (1100, 420), [("Riddle Island", 1230, 440)])
        m.name("Mercury Bay", "BAY", (700, 300), [("Mercury Bay", 640, 330)], BLUE, 6.0)
        m.name("Shore Bay", "BAY", (420, 900), [("Shore Bay", 395, 900)], BLUE)  # the shoreline goes through it
        m.name("Port Town", "POPL", (300, 500), [("Port Town", 330, 470)])  # its end is on the water
        m.name("Inland", "LOC", (150, 1000), [("Inland", 170, 1040)])
        m.name("Mercury", "LOC", (600, 380), [("Mercury", 560, 800)])
        m.name("Tuhua Reef", "MRFM", (640, 1180), [("Tuhua Reef", 760, 1200)], BLUE, listed="T\u016bhua Reef")
        # printed with the bar of its long vowel, which LINZ's list hasn't (and Pillow's lettering neither)
        m.name("Kuaotunu", "PNT", (1100, 1180), [("Kuaotunu", 1200, 1160)])
        u = 1200 - font(int(EM)).getlength("Kuaotunu") / 2 + font(int(EM)).getlength("K")
        ImageDraw.Draw(m.img).rectangle([u + 3, 1146, u + 13, 1147], fill=BLACK)
        m.name("Wide Reach", "PEN", (1000, 1000), [("Wide", 800, 1010), ("Reach", 935, 1010 - 135 * math.tan(math.radians(tilt)))])
        sea_ = {k: v for k, v in m.at.items() if k not in ("Port Town", "Inland")}
        absent = sp.Name("Never There", 5.0, "ISLD", *sp.px_to_lonlat(X0 + 800, Y0 + 500, Z))
        stream = sp.Name("Shoe Stream", 5.0, "STRM", *sp.px_to_lonlat(X0 + 800, Y0 + 500, Z))
        coast = Coast(m, names=m.names + [absent, stream])
        want = {z: tiles(z) for z in (13, 14, 15, 16)}
        more = coast.names_off(want, SEA, said.append)
        sr = coast.series[0]
        found = {f.name.text: f for f in sr.sheet.found}
        check(set(found) == set(m.at), "every name on the map is found, and none that isn't (%s; tilt %s)" % (
            sorted(set(found) ^ set(m.at)), tilt))
        for text, lines in m.at.items():
            f = found.get(text)
            if f is None:
                continue
            off = max(math.hypot(x - X0 - p[1], y - Y0 - p[2]) for (_, x, y, _, _), p in zip(f.lines, lines))
            check(len(f.lines) == len(lines) and off < 3.0, "%s is found where it is (%.1f pixels off, %s)" % (text, off, f.rows))
        check(found["Shoe Island (Motuhoa)"].rows == ("Shoe Island", "(Motuhoa)") and found["Wide Reach"].rows == ("Wide Reach",),
              "in the lines it is printed in")
        check([n.text for n in sr.left] == ["Never There"], "the ones that aren't found are known (%s)" % [n.text for n in sr.left])
        check(more == {}, "no more tiles are wanted when the whole map is there")
        inland_ = found.get("Inland")
        under_ = set() if inland_ is None else {(x, y) for z_ in (15,) for x, y in coast.lettered.get(z_, ())}
        check(inland_ is not None and coast._under(inland_, sr.own, 15, want[15])[0] <= under_ and under_ <= want[15],
              "and every tile a name was taken off is known, the ones on the land too: they are in the pack whatever is in them")

        # ---- off the map
        was, now = m.bare, whole(coast, 15)
        water = np.zeros((H, W), bool)
        water[:, 390:] = True
        gone = np.abs(now.astype(int) - was)[water].max(axis=1)
        check((gone > 12).mean() < 0.0004 and (now[200:560, 480:] == SEA).all(), "the water is as if nothing had been printed "
              "on it (%.3f %% of it isn't; tilt %s)" % (100 * (gone > 12).mean(), tilt))
        check(dark(np.asarray(m.img)[:, 390:]).sum() > 5000 and dark(now[:, 390:]).sum() == 0, "no black is left there")
        def shore(a, b):  # how much of the shoreline is there, between these rows
            return (np.abs(now[a:b, 377:385].astype(int) - SHORE).max(axis=2) < 60).any(axis=1).mean()
        check(shore(840, 960) > 0.55, "most of a shoreline through a name stays")
        check(shore(455, 486) > 0.6, "and all but what was under the letters, where they were black (%.2f)" % shore(455, 486))
        check(dark(now[690:830, 30:360]).sum() == dark(was[690:830, 30:360]).sum(), "the houses on the land stay")
        left = np.abs(now[:, :370].astype(int) - was[:, :370]).max(axis=2) > 60
        check(edge or left.sum() < 0.25 * dark(np.asarray(m.img)[420:520, 230:380]).sum() + 400, "and little shows where a name "
              "was on land (%d pixels)" % left.sum())

        def wet(a):  # what has the sea's own colour
            return np.abs(a[:, :372].astype(int) - SEA).max(axis=2) <= 14
        pond = int((wet(now) & ~wet(was)).sum())
        check(pond < 40, "and none of the land is water for it: the pale edge of a letter is no sea (%d pixels; edge %d)"
              % (pond, edge))

        # ---- at the other zooms: made from the map at its own size
        for z in (14, 13):
            a = whole(coast, z)
            k = 1 << (15 - z)
            mean = now.reshape(H // k, k, W // k, k, 3).mean(axis=(1, 3))
            check(np.abs(a - mean).max() <= 2.0, "zoom %d is zoom 15 made smaller" % z)

        # ---- what the screens are given to write
        rows, own = {}, {}
        for o, lon, lat, kind, at, rank, z0, z1, text in coast.written():
            own[text] = [round(v - v0) for v, v0 in zip(sp.lonlat_to_px(lon, lat, Z), (X0, Y0))]
            x, y = sp.lonlat_to_px(*(at[1:] if at else (lon, lat)), Z)
            rows.setdefault(text, []).append((x - X0, y - Y0, kind + (at[0] if at else ""), rank, z0, z1))
        check(set(rows) == {"Shoe Island|(Motuhoa)", "Middle Island", "Riddle Island", "Mercury Bay", "Shore Bay", "Port Town",
                            "Inland", "Mercury", "Wide Reach", "Never There", "T\u016bhua Reef", "Kuaotunu"}, "every name is there to write, "
              "long vowels and all (%s)" % sorted(rows))
        x, y, kind, rank, z0, z1 = rows["Shoe Island|(Motuhoa)"][0]
        check(kind == "a<" and rank == 1 and (z0, z1) == (13, 22) and abs(x - 822) < 14 and abs(y - 640) < 14,
              "one printed to the left of its place ends where it did (%s)" % (rows["Shoe Island|(Motuhoa)"],))
        check(own["Shoe Island|(Motuhoa)"] == [930, 665] and own["Never There"] == [800, 500],
              "and its own place is said as well (%s)" % own)
        x, y, kind = rows["Riddle Island"][0][:3]
        check(kind == "a>" and abs(x - 1135) < 14 and abs(y - 440) < 14, "one to the right starts where it did (%s)" % rows["Riddle Island"])
        check(rows["Inland"][0][2] == "av" and abs(rows["Inland"][0][1] - 1025) < 12, "one under it hangs from there (%s)" % rows["Inland"])
        check(rows["Mercury Bay"][0][2][0] == "w" and rows["Port Town"][0][2][0] == "a", "what is in blue is water")
        check(rows["Never There"] == [rows["Never There"][0][:2] + ("A", 1, 13, 13)], "one still in the picture is written over it "
              "where it's too small to read (%s)" % rows["Never There"])
        orders = {r[-1]: r[0] for r in coast.written()}
        check(orders["Mercury Bay"] < orders["Middle Island"] < orders["Inland"], "the biggest first, and the sea before the land")
    check(any("11 found and taken off; 1 weren't" in t for t in said), "what was found is said (%s)" % said)

    # ---- the edge of the sea floor: a name is whole, or it is left alone
    m = Map()
    m.name("Edge Island", "ISLD", (620, 300), [("Edge Island", 700, 300)])  # 620 to 780: over the edge between two tiles at 768
    m.name("Far Island", "ISLD", (1200, 300), [("Far Island", 1100, 300)])  # 1030 to 1170, over the one at 1024
    m.name("Mid Island", "ISLD", (930, 60), [("Mid Island", 900, 100)])  # 830 to 970
    coast = Coast(m)
    want = {z: tiles(z, 0, 0, 768 if z > 14 else 1024, 512) for z in (13, 14, 15, 16)}
    more = coast.names_off(want, SEA, said.append)
    off = {z: sorted(f.name.text for f in v) for z, v in coast.series[0].off.items()}
    check(off[15] == off[16] == ["Edge Island"] and off[13] == off[14] == ["Edge Island", "Mid Island"],
          "only a name with most of it on the map comes off it (%s)" % off)
    check(more.get(15) == {((X0 >> 8) + 3, (Y0 >> 8) + 1)}, "and the tile with the rest of it is asked for (%s)" % more.get(15))
    a = np.asarray(coast.base(15, (X0 >> 8) + 3, (Y0 >> 8) + 1, SEA))
    b = np.asarray(coast.base(15, (X0 >> 8) + 4, (Y0 >> 8) + 1, SEA))
    check(not dark(a).any() and dark(b).any(), "that one is clean, and the other name's tile isn't")
    ends = {r[-1]: r[-2] for r in coast.written()}
    check(ends == {"Edge Island": 22, "Mid Island": 14, "Far Island": 13}, "it is written as far in as it is off (%s)" % ends)

    # ---- a tile that won't come: the names on it stay, the rest come off, and it is asked for once while they're looked for
    m = Map()
    m.name("Shoe Island", "ISLD", (930, 665), [("Shoe Island", 740, 640)])
    m.name("Middle Island", "ISLD", (1240, 300), [("Middle Island", 1150, 300)])
    m.lost = {(4, 1)}
    coast = Coast(m)
    coast.names_off({z: tiles(z) for z in (13, 14, 15, 16)}, SEA, said.append)
    check([f.name.text for f in coast.series[0].sheet.found] == ["Shoe Island"] and m.asked == 1, "a tile that won't come loses no "
          "name but its own (%d asked)" % getattr(m, "asked", 0))
    try:
        coast.base(14, ((X0 >> 8) + 4) >> 1, ((Y0 >> 8) + 1) >> 1, SEA)
        check(False, "and what would be made from it isn't")
    except Failed:
        check(True, "and what would be made from it isn't")

    # ---- LINZ's tiles of a map stop a zoom short of its own size: the closest zoom it is shown at is used for it
    class Short(Map):
        def __init__(self, how):
            super().__init__()
            self.how, self.first = how, set()
            self.name("Shoe Island", "ISLD", (930, 665), [("Shoe Island", 740, 640)], size=9.0)

        def tile(self, z, x, y):
            if z == Z and self.how != "there":
                self.first.add((x, y))
                if self.how == "refused":
                    raise Failed("HTTP 400")
                return None if self.how == "nothing" else Image.new("RGBA", (256, 256), (0, 0, 0, 0))
            k = 1 << (Z - z)
            big = Image.new("RGB", (256 * k, 256 * k), SEA)
            big.paste(self.img, (X0 - x * 256 * k, Y0 - y * 256 * k))
            return big.reduce(k).convert("RGBA")
    for how in ("there", "nothing", "blank", "refused"):
        m = Short(how)
        coast = Coast(m, (13, 14))
        del said[:]
        coast.names_off({z: tiles(z) for z in (13, 14)}, SEA, said.append)
        s = coast.series[0]
        told = any("LINZ doesn't have its 1:50,000 map at zoom 15: zoom 14's is used" in t for t in said)
        check((s.own, told) == ((15, False) if how == "there" else (14, True)) and len(m.first) <= 4,
              "a map's own size is asked for before it's counted on (%s: zoom %d, %d asked)" % (how, s.own, len(m.first)))
        check([f.name.text for f in s.sheet.found] == ["Shoe Island"], "its names are found on what there is (%s)" % how)
        a, b = whole(coast, 14), whole(coast, 13)
        want = np.asarray(Image.fromarray(m.bare).reduce(2)).astype(int)
        check(np.abs(a.astype(int) - want)[:, 200:].max() <= 12 and np.abs(a.astype(int) - want)[:, :180].max() <= 2,
              "all of it is there, the land too, without the name (%s)" % how)
        check(np.abs(b.astype(int) - a.reshape(H // 4, 2, W // 4, 2, 3).mean(axis=(1, 3))).max() <= 2, "and so at the zoom before it")

    # ---- a longer name has the print a shorter one would fit; and of two alike each has its own
    m = Map()
    m.name("Tairua Harbour", "ISLD", (700, 300), [("Tairua Harbour", 800, 300)])
    m.name("Tairua", "POPL", (640, 330), [("Tairua", 700, 700)])
    m.name("Rabbit Island", "ISLD", (1200, 200), [("Rabbit Island", 1300, 200)])
    m.name("Rabbit Island", "ISLD", (1200, 1000), [("Rabbit Island", 1300, 1000)], listed="Rabbit  Island")
    coast = Coast(m)
    coast.names_off({z: tiles(z) for z in (13, 14, 15, 16)}, SEA, said.append)
    got = sorted((f.name.text, int(f.lines[0][1] - X0 + 0.5) // 10, int(f.lines[0][2] - Y0 + 0.5) // 50) for f in coast.series[0].sheet.found)
    check([g[0] for g in got] == ["Rabbit  Island", "Rabbit Island", "Tairua", "Tairua Harbour"] and got[0][2] == 20 and got[1][2] == 4
          and got[2][2] == 14 and got[3][2] == 6, "each name has its own print (%s)" % got)

    # ---- names that are like others on the map, but aren't on it: not taken for them
    m = Map()
    m.word("Kokumata Point", 700, 300, BLACK)
    m.word("Awanui Point", 700, 1150, BLACK)
    m.word("North Head", 1000, 500, BLACK)
    m.word("Hahei Beach", 620, 800, BLACK)  # LINZ's list hasn't these four
    m.name("Kokohi Point", "PNT", (560, 330), [])
    m.name("Awaroa Point", "PNT", (560, 1180), [])
    m.name("South Head", "PNT", (860, 520), [])
    m.name("Hahei", "LOC", (600, 840), [("Hahei", 1100, 1000)])
    m.name("Long Shore Bay", "BAY", (1200, 200), [("Long Shore Bay", 1250, 160)], BLUE)
    m.name("Shore Bay", "BAY", (1280, 200), [])
    ImageDraw.Draw(m.img).line([(1130, 150), (1200, 172)], fill=SHORE, width=3)  # so the shorter one fits better
    coast = Coast(m)
    coast.names_off({z: tiles(z) for z in (13, 14, 15, 16)}, SEA, said.append)
    got = {f.name.text: (int(f.lines[0][1] - X0), int(f.lines[0][2] - Y0)) for f in coast.series[0].sheet.found}
    check(set(got) == {"Hahei", "Long Shore Bay"} and abs(got["Hahei"][0] - 1100) < 4, "a name isn't found in another that is "
          "like it, or longer (%s)" % got)

    # ---- a name LINZ prints twice, once on each sheet: twice on the screen only when that's a good way across it
    m = Map()
    m.name("Long Island", "ISLD", (1200, 200), [("Long Island", 1300, 200)])
    m.name("Long Island", "ISLD", (1200, 900), [("Long Island", 1300, 900)])
    m.name("Long Island", "BAY", (1200, 560), [("Long Island", 1300, 560)], BLUE)  # another sort of place
    coast = Coast(m)
    coast.names_off({z: tiles(z) for z in (13, 14, 15, 16)}, SEA, said.append)
    got = sorted((r[3], r[6], r[7]) for r in coast.written())
    check(len(coast.series[0].sheet.found) == 3 and got == [("a", 13, 22), ("a", 15, 22), ("w", 13, 22)], "one printed twice is "
          "there once until they are well apart (%s)" % got)

    # ---- nothing to look for them with, or no list: the map stays as it is, and the names go over it where it's too small
    m = Map()
    m.name("Shoe Island", "ISLD", (930, 665), [("Shoe Island", 740, 640)])
    m.name("Some Hill", "HILL", (200, 300), [("Some Hill", 200, 330)])
    coast = Coast(m)
    coast.faces = {}
    del said[:]
    check(coast.names_off({z: tiles(z) for z in (13, 14, 15, 16)}, SEA, said.append) == {} and any("no Arial" in t for t in said),
          "with no lettering to look for them with, that's said (%s)" % said)
    check((whole(coast, 15) == np.asarray(m.img)).all(), "and the map is LINZ's own")
    check([(r[8],) + r[3:5] + r[6:8] for r in coast.written()] == [("Shoe Island", "A", None, 13, 13)], "with the names of the sea and shore "
          "over it where its print is too small (%s)" % coast.written())
    coast = Coast(m)
    coast.series[0].names = None
    check(coast.names_off({15: tiles(15)}, SEA, said.append) == {} and coast.written() == [], "without LINZ's list nothing is done")
    check((whole(coast, 15) == np.asarray(m.img)).all(), "and the map is LINZ's own then too")

    # ---- the real lettering, where there is some
    real = sp.Lettering()
    if real:
        for style in real.styles("ISLD"):
            w = real.width("Ruamahuaiti Island", style) / style[1]
            check(abs(w - 8.56) < 0.12, "%s is as wide as LINZ's print (%.2f)" % (real.faces[style[0]], w))
    else:
        print("(no Arial or one of its likes here)")
    print("%d checks, %d failed" % (checks, fails))
    return 1 if fails else 0


if __name__ == "__main__":
    sys.exit(main())
