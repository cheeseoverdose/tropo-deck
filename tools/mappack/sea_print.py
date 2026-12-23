#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 The Tropo Deck Authors
"""The names printed on LINZ's topo maps: where each one is, and the map without them (build_mappack.py --sea).

A topo tile is a picture, and the names on it are part of the picture. At the zoom it was made for they are sharp; any
other makes them smaller, and rough, or bigger, and soft. Where a name is printed over the sea there is nothing under it
but sea, so it can be taken off, and written again by whatever shows the map, in its own letters (sea.write_names()).

LINZ lists the names on its maps with the place each belongs to and the size it is printed in, but not where on the paper
the printing is. That is looked for here by its shape: the name is drawn in lettering of the same make (Arial, whose
letters are as wide as LINZ's), at the size and the tilt it must have, and laid over every place round about. Where it
fits, and no other name fits better, that is the name. A name that isn't found is left on the map as it is.
"""
import collections
import math
import re
import unicodedata

try:
    import numpy as np
except ImportError:  # said in plain words by build_mappack.py
    np = None
from PIL import Image, ImageDraw, ImageFilter, ImageFont

import sea_join

# LINZ prints most of its names in Helvetica, upright or slanted, some of them a fifth narrower. Arial's letters are as
# wide, and near enough in shape; the others here were made to be as wide as either. The first a computer has is used.
FONTS = {
    "slanted": ("ariali.ttf", "Arial Italic.ttf", "LiberationSans-Italic.ttf", "Arimo-Italic.ttf",
                "texgyreheros-italic.otf", "NimbusSans-Italic.otf", "FreeSansOblique.ttf"),
    "upright": ("arial.ttf", "Arial.ttf", "LiberationSans-Regular.ttf", "Arimo-Regular.ttf",
                "texgyreheros-regular.otf", "NimbusSans-Regular.otf", "FreeSans.ttf"),
}
NARROW = 0.82  # how wide the narrow kind is
STYLES = (("slanted", 1.0), ("slanted", NARROW), ("upright", 1.0), ("upright", NARROW))

EM = 24.1  # metres of the ground to one unit of a name's size in LINZ's lists, at 1:50,000: how high its letters are
REACH = 22.0  # how far from its place a name is looked for, in heights of its letters (to the side; up and down, less)
SURE = 0.62  # how well the lettering has to fit (1: exactly) before it is taken for the name,
LINE = 0.5  # each line of it on its own,
INKED = 0.92  # and how much of its letters has to have ink under it, a few of them at a time;
ALL_INKED = 0.965  # and where that's less than this, the fit has to be better by UNSURE. Tried on a made-up LINZ map of
UNSURE = 0.08  # this coast, all but two of 358 names were found and none in the wrong place: a right one through which
# a shoreline goes fits no better than 0.65 but has 0.97 of its letters inked, and the best wrong ones 0.66 and 0.94.

# LINZ's letters for what a name belongs to (desc_code in its lists)
WATER = {"BAY", "STRA", "ESTY", "LAKE", "SWMP", "SPR", "FALL", "GLCR", "STRM", "WWAY"}  # printed in blue
EITHER = {"MRFM", "ROCK", "BNK", "WRCK"}  # reefs, rocks, banks and wrecks: in blue or in black
PEOPLES = {"POPL", "TOWN", "METR", "USAT", "SBRB", "LOC", "HSTD", "FARM", "MCUL", "HUT", "CGND", "BLDG", "UNIV", "PA", "HIST",
           "CEM", "AIR", "BDGE", "WHF", "LTH", "MINE", "DAM", "TUNL", "RSTN", "RLYF", "RDRF", "PARK", "SKI", "RC"}  # upright
RUNS = {"STRM", "WWAY", "GORG", "RNGE", "RDGE", "FRST", "PPLN", "TWAY", "TRCK"}  # along what they name: not looked for
SHORE = {"ISLD", "PNT", "PEN", "ISTH", "BCH", "CLIF", "CAVE", "LTH", "POPL", "TOWN", "METR", "USAT", "SBRB", "LOC", "BAY",
         "STRA", "ESTY"} | EITHER  # of the sea, the shore and the towns

Name = collections.namedtuple("Name", "text size code lon lat")


def lonlat_to_px(lon, lat, z):
    """World pixels at a zoom (floats)"""
    n = 256.0 * (1 << z)
    la = math.radians(lat)
    return (lon + 180.0) / 360.0 * n, (1.0 - math.log(math.tan(la) + 1.0 / math.cos(la)) / math.pi) / 2.0 * n


def px_to_lonlat(x, y, z):
    n = 256.0 * (1 << z)
    return float(x) / n * 360.0 - 180.0, math.degrees(math.atan(math.sinh(math.pi * (1.0 - 2.0 * float(y) / n))))


# ---- Lettering -----------------------------------------------------------------------------------------------------
class Lettering:
    """Pictures of words, in lettering like LINZ's. faces: {"slanted": a font file or a function of a size in pixels that
    gives the font, "upright": the same}; None: the first of FONTS that this computer has."""

    def __init__(self, faces=None):
        self.faces = {}
        for kind, files in FONTS.items():
            for f in ((faces or {}).get(kind),) if faces is not None else files:
                if f is None:
                    continue
                try:
                    self.font(f, 20)
                except OSError:
                    continue
                self.faces[kind] = f
                break
        self.sized = {}
        self.kept = collections.OrderedDict()  # the latest pictures

    def __bool__(self):
        return bool(self.faces)

    @staticmethod
    def font(face, size):
        return face(size) if callable(face) else ImageFont.truetype(face, size)

    def styles(self, code):
        """The kinds of lettering to try for a name, the likeliest first"""
        have = [s for s in STYLES if s[0] in self.faces]
        return sorted(have, key=lambda s: s[0] != ("upright" if code in PEOPLES else "slanted"))

    def _sized(self, style, size):
        key = (style[0], size)
        if key not in self.sized:
            if len(self.sized) > 400:
                self.sized.clear()
            self.sized[key] = self.font(self.faces[style[0]], size)
        return self.sized[key]

    def width(self, text, style):
        """How wide a text is, in heights of its letters"""
        return self._sized(style, 200).getlength(text) / 200.0 * style[1]

    def picture(self, text, em, style, tilt=0.0, soft=0.5):
        """How much of each pixel the letters cover (0 to 1), a little soft, with a margin round them. The middle of the
        letters is the middle of the picture. em: their height in pixels; tilt: degrees, anticlockwise"""
        key = (text, round(em, 2), style, round(tilt, 2), soft)
        if key in self.kept:
            return self.kept[key]
        big = max(2, int(math.ceil(48.0 / em)))
        font = self._sized(style, max(4, int(round(em * big))))
        x0, y0, x1, y1 = font.getbbox(text)
        side, over = int(em * big * 0.22), int(em * big * 0.16)
        w, h = max(1, x1 - x0) + 2 * side, max(1, y1 - y0) + 2 * over
        img = Image.new("L", (w, h), 0)
        ImageDraw.Draw(img).text((side - x0, over - y0), text, font=font, fill=255)
        if style[1] != 1.0:
            img = img.resize((max(1, int(round(w * style[1]))), h), Image.BOX)
        if abs(tilt) > 0.05:
            img = img.rotate(tilt, Image.BICUBIC, expand=True)
        img = img.filter(ImageFilter.GaussianBlur(soft * big))
        # to pixels: a whole number of big ones to each, and the same middle
        w, h = (int(math.ceil(v / big)) * big for v in img.size)
        even = Image.new("L", (w, h), 0)
        even.paste(img, ((w - img.width) // 2, (h - img.height) // 2))
        out = self.kept[key] = np.asarray(even.reduce(big)).astype(np.float32) / 255.0
        if len(self.kept) > 300:
            self.kept.popitem(last=False)
        return out


# ---- Laying one picture over another -------------------------------------------------------------------------------
def _round_up(n):
    """The next size that the Fourier transform is quick at"""
    while True:
        m = n
        for p in (2, 3, 5):
            while m % p == 0:
                m //= p
        if m == 1:
            return n
        n += 1


class Ink:
    """A picture of the ink on a piece of map, ready to have words laid over it"""

    def __init__(self, k):
        self.k = k
        self.shape = tuple(_round_up(v) for v in k.shape)
        self.f = np.fft.rfft2(k, self.shape)
        self.sums = []
        for a in (k, k * k):
            s = np.zeros((k.shape[0] + 1, k.shape[1] + 1), dtype=np.float64)
            s[1:, 1:] = a.cumsum(axis=0, dtype=np.float64).cumsum(axis=1)
            self.sums.append(s)

    def fit(self, t):
        """How well a word's picture fits at each place it can be laid (by its top left corner): 1 exactly, 0 not at all.
        Print much fainter than ink counts for less: a smudge of the right shape isn't a name."""
        h, w = t.shape
        H, W = self.k.shape
        if h > H or w > W:
            return np.zeros((1, 1), dtype=np.float32)
        d = t - t.mean()
        e = float((d * d).sum())
        c = np.fft.irfft2(self.f * np.conj(np.fft.rfft2(d, self.shape)), self.shape)[:H - h + 1, :W - w + 1]
        m, q = (s[h:, w:] - s[:-h, w:] - s[h:, :-w] + s[:-h, :-w] for s in self.sums)
        v = q - m * m / (h * w)
        return c / np.sqrt(e * np.maximum(v, 0.12 * e))


def peaks(r, n, apart, least):
    """The n best places in what fit() gave, no two nearer than apart (rows, columns): (score, row, column)"""
    r = r.copy()
    out = []
    while len(out) < n:
        j, i = np.unravel_index(int(r.argmax()), r.shape)
        if r[j, i] < least:
            break
        out.append((float(r[j, i]), int(j), int(i)))
        r[max(0, j - apart[0]):j + apart[0] + 1, max(0, i - apart[1]):i + apart[1] + 1] = -9.0
    return out


def smaller(a, f):
    """A picture at 1/f of its size, each pixel the mean of f x f"""
    if f == 1:
        return a
    h, w = a.shape[0] // f, a.shape[1] // f
    return a[:h * f, :w * f].reshape(h, f, w, f).mean(axis=(1, 3))


def grown(m, r):
    """The pixels within r of one of the mask's, straight or across a corner"""
    for _ in range(r):
        g = m.copy()
        g[1:] |= m[:-1]
        g[:-1] |= m[1:]
        m = g.copy()
        m[:, 1:] |= g[:, :-1]
        m[:, :-1] |= g[:, 1:]
    return m


def fill(rgb, hole, bad):
    """What was likely under the hole: each pixel the mean of those beside it, from the edge in; and what couldn't be
    filled. bad: pixels that aren't to be spread into it"""
    out = rgb.astype(np.float32)
    known = ~(hole | bad)
    left = hole.copy()
    for _ in range(40):
        if not left.any():
            break
        total = np.zeros(out.shape, dtype=np.float32)
        count = np.zeros(left.shape, dtype=np.float32)
        for dy, dx in ((0, 1), (0, -1), (1, 0), (-1, 0), (1, 1), (1, -1), (-1, 1), (-1, -1)):
            a = (slice(max(0, dy), left.shape[0] + min(0, dy)), slice(max(0, dx), left.shape[1] + min(0, dx)))
            b = (slice(max(0, -dy), left.shape[0] + min(0, -dy)), slice(max(0, -dx), left.shape[1] + min(0, -dx)))
            k = known[b].astype(np.float32)
            total[a] += out[b] * k[..., None]
            count[a] += k
        now = left & (count > 0)
        if not now.any():
            break
        out[now] = total[now] / count[now][:, None]
        known = known | now
        left &= ~now
    return np.round(out).astype(np.uint8), left


# ---- How a name may be set -----------------------------------------------------------------------------------------
def printed_forms(text):
    """The ways a name in LINZ's list may be printed: "Mount" is, as "Mt"; a second name after a slash or in brackets,
    whichever the list has; and on an older sheet without the long vowels' bars. [(as printed, as it is written)]: those
    bars belong there, on that map too"""
    text = " ".join(text.split())
    out = [text]
    if re.search(r"\bMount\b", text):
        out.append(re.sub(r"\bMount\b", "Mt", text))
    for t in list(out):
        m = re.match(r"^(.*\S)\s*\((.+)\)$", t)
        if m:
            out.append("%s / %s" % m.groups())
        elif "/" in t:
            out.append(re.sub(r"\s*/\s*", " / ", t))
    bare = [("".join(c for c in unicodedata.normalize("NFD", t) if c != "\u0304"), t) for t in out]
    return list(collections.OrderedDict.fromkeys([(t, t) for t in out] + bare))


def settings(text):
    """The ways a name may be set: in one line, in two, and a long one in three. And, a big area's, in one with its words
    well apart: those are given word by word, after a None"""
    words = text.split()
    n = len(words)
    out = [(text,)]
    if n in (2, 3) and "/" not in words and min(map(len, words)) > 2:
        out.append((None,) + tuple(words))
    for i in range(1, n):
        if words[i] != "/":
            out.append((" ".join(words[:i]), " ".join(words[i:])))
    if len(text) > 18:
        for i in range(1, n - 1):
            for j in range(i + 1, n):
                if words[i] != "/" and words[j] != "/":
                    out.append((" ".join(words[:i]), " ".join(words[i:j]), " ".join(words[j:])))
    return out


COMMON = {"island", "islands", "point", "bay", "rock", "rocks", "head", "beach", "harbour", "stream", "peninsula", "cove",
          "reef", "passage", "channel", "the", "te", "or", "of", "/", "nga", "mt", "hill", "river"}


def handles(text):
    """The words of a name to look for it by when it isn't in one line: those that say which it is, the longest first"""
    words = sorted((w for w in text.split() if w.lower().strip("()") not in COMMON and len(w) > 2), key=len, reverse=True)
    return words[:2] or [max(text.split(), key=len)]


class Found:
    """A name found on the map: the lines it is set in, each with its middle and its picture; how well it fits; and
    what's round it"""

    def __init__(self, name, rows, style, em, tilt, lines, score, colour):
        self.name = name
        self.rows = rows  # its lines as they are read; lines has the words of one apart, where they stand apart
        self.style = style
        self.em = em
        self.tilt = tilt
        self.lines = lines  # [(text, x, y, width, height)]: the middle of each in world pixels, its size in pixels
        self.score = score
        self.colour = colour  # "black" or "blue"
        self.over_sea = 0.0  # how much of what is round it is sea
        self.patch = None  # (x, y, mask, picture): the map without it

    def frame(self, x, y):
        """A place's position along the lines and across them, from the middle of the first (pixels)"""
        a = math.radians(self.tilt)
        dx, dy = x - self.lines[0][1], y - self.lines[0][2]
        return dx * math.cos(a) - dy * math.sin(a), dx * math.sin(a) + dy * math.cos(a)

    def unframe(self, u, v):
        a = math.radians(self.tilt)
        return (self.lines[0][1] + u * math.cos(a) + v * math.sin(a),
                self.lines[0][2] - u * math.sin(a) + v * math.cos(a))

    def box(self):
        """(left, top, right, bottom) of all of it, along and across its lines"""
        at = [self.frame(x, y) + (w, h) for _, x, y, w, h in self.lines]
        return (min(u - w / 2 for u, v, w, h in at), min(v - h / 2 for u, v, w, h in at),
                max(u + w / 2 for u, v, w, h in at), max(v + h / 2 for u, v, w, h in at))

    def corners(self):
        """The world pixels it takes up, its box's four corners' (left, top, right, bottom)"""
        l, t, r, b = self.box()
        p = [self.unframe(u, v) for u, v in ((l, t), (r, t), (l, b), (r, b))]
        return min(q[0] for q in p), min(q[1] for q in p), max(q[0] for q in p), max(q[1] for q in p)

    def hold(self, x, y):
        """Where to write the name so it is where LINZ has it, whatever its size: (x, y, side). At the end of it that is
        nearest its place (x, y), which side says: "<" it ends there, ">" it starts there, "^" it stands on it, "v" it
        hangs from it, "o" it is round it, the place being under the name itself."""
        l, t, r, b = self.box()
        u, v = self.frame(x, y)
        m = 0.35 * self.em
        if u > r - m and (u > r or not t <= v <= b):
            return self.unframe(r, (t + b) / 2) + ("<",)
        if u < l + m and (u < l or not t <= v <= b):
            return self.unframe(l, (t + b) / 2) + (">",)
        if v > b:
            return self.unframe(u, b) + ("^",)
        if v < t:
            return self.unframe(u, t) + ("v",)
        return self.unframe((l + r) / 2, (t + b) / 2) + ("o",)


# ---- One of LINZ's map series --------------------------------------------------------------------------------------
class Sheet:
    """One of LINZ's map series, at the zoom it is nearest its own size at. tile(x, y) gives a tile's picture (256 x 256
    x 3) or None; em: metres of the ground to one unit of a name's size; tilt(lon, lat): how far the lettering, which runs
    along the map's grid, is turned from a tile's own rows there (degrees, anticlockwise)"""

    def __init__(self, tile, z, em, sea, tilt, lettering):
        self.tile = tile
        self.z = z
        self.em = em
        self.sea = tuple(int(v) for v in sea)
        self.tilt = tilt
        self.lettering = lettering
        self.found = []
        self.by_tile = {}  # (x, y) -> the names with a part of them in it

    # -- the picture
    def picture(self, x0, y0, w, h):
        """A piece of the map, by its top left corner in world pixels"""
        out = np.empty((h, w, 3), dtype=np.uint8)
        out[:] = self.sea
        for ty in range(y0 >> 8, ((y0 + h - 1) >> 8) + 1):
            for tx in range(x0 >> 8, ((x0 + w - 1) >> 8) + 1):
                t = self.tile(tx, ty)
                if t is None:
                    continue
                ax, ay = max(x0, tx << 8), max(y0, ty << 8)
                bx, by = min(x0 + w, (tx + 1) << 8), min(y0 + h, (ty + 1) << 8)
                out[ay - y0:by - y0, ax - x0:bx - x0] = t[ay - (ty << 8):by - (ty << 8), ax - (tx << 8):bx - (tx << 8)]
        return out

    def black(self, rgb):
        """How much of each pixel is black ink. Every other colour on the map is bright in one of its three parts at
        least: the blues in blue, the browns in red, the greens in green."""
        top = float(max(self.sea))
        return np.clip((0.86 * top - rgb.max(axis=2).astype(np.float32)) / (0.72 * top), 0.0, 1.0)

    def blue(self, rgb):
        """How much of each pixel is blue ink"""
        r, b = rgb[..., 0].astype(np.float32), rgb[..., 2].astype(np.float32)
        pale = self.sea[2] - self.sea[0] + 6.0
        return np.clip((b - r - pale) / 150.0, 0.0, 1.0)

    # -- finding a name
    def size(self, name):
        """How high a name's letters are, in pixels"""
        return name.size * self.em / (156543.03392 / (1 << self.z) * math.cos(math.radians(name.lat)))

    def window(self, name):
        """The piece of map a name is looked for in (left, top, width, height), all of it in whole steps of 24 pixels"""
        em = self.size(name)
        x, y = lonlat_to_px(name.lon, name.lat, self.z)
        half = REACH * em + min(8.0, 0.28 * len(name.text)) * em
        up = 0.75 * REACH * em + em
        x0, y0 = int((x - half) // 24) * 24, int((y - up) // 24) * 24
        return x0, y0, int((x + half) // 24 + 1) * 24 - x0, int((y + up) // 24 + 1) * 24 - y0

    def look(self, name, without=()):
        """The best place for a name: a Found, or None. without: names whose print is somebody else's."""
        em = self.size(name)
        if not 5.0 <= em <= 400.0:
            return None
        x0, y0, w, h = self.window(name)
        rgb = self.picture(x0, y0, w, h)
        order = ("blue",) if name.code in WATER else ("black", "blue") if name.code in EITHER else ("black",)
        best = None
        for colour in order:
            k = getattr(self, colour)(rgb)
            if colour == "blue":
                k = np.where(self.black(rgb) > 0.3, 0.0, k).astype(np.float32)
            for other in without:
                for line in other.lines:
                    _, cx, cy, lw, lh = line
                    k[max(0, int(cy - lh / 2 - y0)):max(0, int(cy + lh / 2 - y0) + 1),
                      max(0, int(cx - lw / 2 - x0)):max(0, int(cx + lw / 2 - x0) + 1)] = 0.0
            if float(k.sum()) < em * 0.4 * len(name.text.replace(" ", "")) * 0.1:
                continue  # next to no ink of this colour about
            got = self._look(name, k, em, x0, y0, colour)
            if got is not None and (best is None or got.score > best.score):
                best = got
            if best is not None and best.score >= 0.78:
                break
        return best

    def _look(self, name, k, em, x0, y0, colour):
        tilt = self.tilt(name.lon, name.lat)
        px, py = lonlat_to_px(name.lon, name.lat, self.z)
        f = max(1, int(em // 12.5))
        far = Ink(smaller(k, f))
        best = None

        def near(cx, cy):
            """What a place loses for being far from the name's own: two places of a name each have their own"""
            return 0.05 * min(1.0, math.hypot(cx - px, cy - py) / (REACH * em))

        for style in self.lettering.styles(name.code):
            for text, written in printed_forms(name.text):
                tried = set()
                for whole in (True, False):
                    if best is not None and best[0] >= 0.8:
                        break
                    for handle in ([text] if whole else handles(text)):
                        if handle in tried or len(handle) > 34:
                            continue
                        tried.add(handle)
                        t = self.lettering.picture(handle, em / f, style, tilt)
                        r = far.fit(t)
                        apart = (max(1, t.shape[0] // 2), max(1, t.shape[1] // 3))
                        for s, j, i in peaks(r, 3 if whole else 6, apart, 0.45):
                            cx, cy = (i + t.shape[1] / 2.0) * f, (j + t.shape[0] / 2.0) * f
                            got = self._set(k, text, handle, whole, em, style, tilt, cx, cy, f, colour == "black")
                            if got is None:
                                continue
                            score = got[0] - near(got[2][0][1] + x0, got[2][0][2] + y0)
                            if best is None or score > best[0]:
                                best = (score, got, style, written)
                            if score >= 0.82:
                                break
            if best is not None and best[0] >= 0.77:
                break
        if best is None:
            return None
        (score, rows, lines, scale), style, words = best[1], best[2], best[3].split()
        lines = [(t, x + x0, y + y0, w, h) for t, x, y, w, h in lines]
        rows = tuple(" ".join(words.pop(0) for _ in r.split()) for r in rows)
        return Found(name, rows, style, em * scale, tilt, lines, best[0], colour)

    def _line(self, k, text, em, style, tilt, cx, cy, tx, ty):
        """The best place for one line within tx and ty pixels of a middle: (score, x, y) or None"""
        t = self.lettering.picture(text, em, style, tilt)
        h, w = t.shape
        x0, y0 = int(round(cx - w / 2.0 - tx)), int(round(cy - h / 2.0 - ty))
        x1, y1 = int(round(cx + w / 2.0 + tx)) + 1, int(round(cy + h / 2.0 + ty)) + 1
        ax, ay, bx, by = max(0, x0), max(0, y0), min(k.shape[1], x1), min(k.shape[0], y1)
        if bx - ax < w or by - ay < h:
            return None
        r = Ink(k[ay:by, ax:bx]).fit(t)
        j, i = np.unravel_index(int(r.argmax()), r.shape)
        return float(r[j, i]), ax + i + w / 2.0, ay + j + h / 2.0

    def _inked(self, k, text, em, style, tilt, cx, cy):
        """Is there ink under every letter? (how much of them is on ink, of the few letters side by side that have the
        least; how much ink goes on past the end of the line, for a longer name is a wrong one: 1 is as much as in it).
        Another name with some letters the same fits nearly as well as the right one, and one with a shoreline through it
        fits badly though it is right. But only the right one has ink under all of it."""
        t = self.lettering.picture(text, em, style, tilt)
        h, w = t.shape
        side = int(0.75 * em) + 2
        x0, y0 = int(round(cx - w / 2.0)) - side, int(round(cy - h / 2.0)) - 2
        m = np.zeros((h + 4, w + 2 * side), dtype=np.float32)
        ax, ay, bx, by = max(0, x0), max(0, y0), min(k.shape[1], x0 + m.shape[1]), min(k.shape[0], y0 + m.shape[0])
        if ax >= bx or ay >= by:
            return 0.0, 0.0
        m[ay - y0:by - y0, ax - x0:bx - x0] = k[ay:by, ax:bx]
        within = m[2:-2, side:-side]
        dark = np.sort(within[t > 0.5])
        m = np.minimum(1.0, m / max(0.45, float(dark[len(dark) * 9 // 10]) if len(dark) else 1.0))
        thick = m.copy()  # a pixel to every side: the letters are only like LINZ's
        for a, b in ((slice(1, None), slice(None, -1)), (slice(None, -1), slice(1, None))):
            np.maximum(thick[a], m[b], out=thick[a])
        wide = thick.copy()
        for a, b in ((slice(1, None), slice(None, -1)), (slice(None, -1), slice(1, None))):
            np.maximum(wide[:, a], thick[:, b], out=wide[:, a])
        n = max(1, int(round(w / (1.4 * em))))
        least = 1.0
        for i in range(n):
            a, b = w * i // n, w * (i + 1) // n
            part = t[:, a:b]
            total = float(part.sum())
            if total < 1.0:
                continue
            best = 0.0
            for dy in (-1, 0, 1):
                for dx in (-1, 0, 1):
                    under = wide[2 + dy:2 + dy + h, side + dx + a:side + dx + b]
                    best = max(best, float(np.minimum(part, under).sum()) / total)
            least = min(least, best)
        usual = float(t.sum()) / max(1.0, w - 0.44 * em)  # ink to a column of pixels
        gap, room = int(0.1 * em), int(0.55 * em)
        edge = int(0.22 * em)
        past = [m[2:-2, side + w - edge + gap:side + w - edge + gap + room], m[2:-2, max(0, side + edge - gap - room):side + edge - gap]]
        return least, max(float(p.sum()) / max(1, p.shape[1]) for p in past) / max(1e-6, usual)

    def _set(self, k, text, handle, whole, em, style, tilt, cx, cy, f, alone):
        """The best way of setting a name in lines with one of its words here: (score, its lines, where each is, scale) or
        None. alone: only names are in this ink, so more of it past the end of a line is more of the name"""
        a = math.radians(tilt)
        right, down = (math.cos(a), -math.sin(a)), (math.sin(a), math.cos(a))
        width = self.lettering.width
        best = None
        for lines in ((text,),) if whole else settings(text):
            apart = lines[0] is None  # words side by side, not lines one under another
            lines = lines[1:] if apart else lines
            at = next((n for n, t in enumerate(lines) if (" %s " % handle) in (" %s " % t)), None)
            if at is None:
                continue
            before = lines[at][:(" %s " % lines[at]).index(" %s " % handle)]
            off = (width(before, style) + width(handle, style) / 2.0 - width(lines[at], style) / 2.0) * em
            slack = 0.25 * em + f + 1
            got = [None] * len(lines)
            first = self._line(k, lines[at], em, style, tilt, cx - off * right[0], cy - off * right[1], slack, slack)
            if first is None or first[0] < 0.5:
                continue
            got[at] = first
            for n in sorted(range(len(lines)), key=lambda n: abs(n - at)):
                if n == at:
                    continue
                by = n + (1 if n < at else -1)  # the line it stands next to, which has its place already
                if apart:  # from an ordinary gap to one of three letters' height
                    step = (n - by) * ((width(lines[n], style) + width(lines[by], style)) / 2.0 + 1.6) * em
                    room, high, way = 1.4 * em, 0.15 * em, right
                else:
                    step, room = (n - by) * 1.3 * em, abs(width(lines[n], style) - width(lines[by], style)) * em / 2.0 + 0.5 * em
                    high, way = 0.35 * em, down
                got[n] = self._line(k, lines[n], em, style, tilt, got[by][1] + step * way[0], got[by][2] + step * way[1],
                                    room, high)
                if got[n] is None or got[n][0] < 0.45:
                    break
            if any(g is None or g[0] < 0.45 for g in got):
                continue
            weight = [width(t, style) for t in lines]
            score = sum(g[0] * v for g, v in zip(got, weight)) / sum(weight)
            if best is None or score > best[0]:
                best = (score, lines, got, weight, (text,) if apart else lines)
        if best is None or best[0] < 0.5:
            return None
        # and now closely: LINZ's own size is a hair more or less
        _, lines, got, weight, rows = best
        close = None
        for way in (0, 1, -1):
            for n in range(1, 3) if way else (0,):
                scale = 1.0 + 0.015 * n * way
                now = [self._line(k, t, em * scale, style, tilt, g[1], g[2], 3 + 0.015 * w * em, 2.5)
                       for t, g, w in zip(lines, got, weight)]
                if any(g is None for g in now):
                    break
                score = sum(g[0] * v for g, v in zip(now, weight)) / sum(weight)
                if close is not None and score <= close[0]:
                    break
                close = (score, now, scale)
            if close is not None and close[0] >= 0.9:
                break
        if close is None or min(g[0] for g in close[1]) < LINE:
            return None
        score, now, scale = close
        size = em * scale
        inked, more = 1.0, 0.0
        for t, g in zip(lines, now):
            a, b = self._inked(k, t, size, style, tilt, g[1], g[2])
            inked, more = min(inked, a), max(more, b)
        score += 2.0 * min(0.0, inked - INKED) - (UNSURE if inked < ALL_INKED else 0.0) - (0.1 if more > 0.5 and alone else 0.0)
        return score, rows, [(t, g[1], g[2], w * size, size) for t, g, w in zip(lines, now, weight)], scale

    def find(self, names, say=None):
        """Look for every name; keeps those it's sure of. Where two would have the same print, the one with more letters
        on it has it ("Tairua" fits "Tairua Harbour" too), or the better fit; the other is looked for again elsewhere."""
        def strength(f):
            return -f.score * math.sqrt(sum(len(r) for r in f.rows))
        got = []
        for n, name in enumerate(names):
            f = self.look(name)
            if f is not None and f.score >= SURE:
                got.append(f)
            if say and n and n % 100 == 0:
                say("  %d / %d" % (n, len(names)))
        kept = []
        waiting = sorted(got, key=strength)
        turns = collections.Counter()
        while waiting:
            f = waiting.pop(0)
            clash = [o for o in kept if self._meet(f, o)]
            if not clash:
                kept.append(f)
                continue
            turns[id(f.name)] += 1
            if turns[id(f.name)] > 3:
                continue
            again = self.look(f.name, [o for o in kept if self._about(f.name, o)])
            if again is not None and again.score >= SURE:
                waiting.append(again)
                waiting.sort(key=strength)
        self.found = kept
        return kept

    @staticmethod
    def _meet(a, b):
        """Is a line of one on a line of the other?"""
        for _, x, y, w, h in a.lines:
            for _, X, Y, W, H in b.lines:
                if abs(x - X) < (w + W) / 2.0 - 0.35 * a.em and abs(y - Y) < (h + H) / 2.0 - 0.45 * a.em:
                    return True
        return False

    def _about(self, name, o):
        x0, y0, w, h = self.window(name)
        l, t, r, b = o.corners()
        return l < x0 + w and r > x0 and t < y0 + h and b > y0

    # -- the map without them
    def lift(self, f):
        """Work out what the map is without a name: its patch, and how much of what is round it is sea"""
        l, t, r, b = (int(math.floor(v)) for v in f.corners())
        x0, y0, w, h = l - 12, t - 12, r - l + 25, b - t + 25
        rgb = self.picture(x0, y0, w, h)
        black, blue = self.black(rgb), self.blue(rgb)
        letters = np.zeros((h, w), dtype=bool)
        lined = np.zeros((h, w), dtype=bool)  # the strips its lines are in
        for text, cx, cy, _, _ in f.lines:
            m = self.lettering.picture(text, f.em, f.style, f.tilt, 0.4)
            i, j = int(round(cx - m.shape[1] / 2.0)) - x0, int(round(cy - m.shape[0] / 2.0)) - y0
            a = (slice(max(0, j), min(h, j + m.shape[0])), slice(max(0, i), min(w, i + m.shape[1])))
            part = m[a[0].start - j:a[0].stop - j, a[1].start - i:a[1].stop - i]
            letters[a] |= part > 0.06
            e = max(1, int(0.14 * f.em))  # (the picture's margin; but over the top a long vowel may have a bar)
            lined[a[0].start:max(a[0].start, a[0].stop - e), a[1].start + e:max(a[1].start + e, a[1].stop - e)] = True
        sea = np.abs(rgb.astype(np.int16) - np.array(self.sea, dtype=np.int16)).max(axis=2) <= 14
        near = grown(letters, 6) & ~grown(letters, 3)
        # Which of it is over the sea: where what is round the letters is water. Not every pixel of the sea's colour is: the
        # soft edge of a blue letter on white paper passes through that very colour, and with those counted a bay's name
        # printed on the land left a band of water there when it was taken off. So a thin line of it is no sea (solid), and
        # a part of the name is over the sea where a good share of what is round its letters, half an em each way, is
        solid = sea & ~grown(~sea, 2)
        r = max(6, int(0.5 * f.em))
        ring = sea_join.box(near.astype(np.float32), r)
        over = (sea_join.box((solid & near).astype(np.float32), r) > 0.25 * ring) & (ring > 0)
        brown = rgb[..., 0].astype(np.int16) - rgb[..., 2] > 60  # the land's contours
        plain = (black < 0.1) & (blue < 0.15) & ~brown
        round_it = max(1.0, float(near.sum()))
        f.over_sea = float((sea & near).sum()) / round_it
        ink, other = (black, blue) if f.colour == "black" else (blue, black)
        keep = (other > 0.35) & (ink < 0.3)  # a shoreline, or a name, in the other ink
        wide = grown(letters, 2)
        hole = grown(wide & (ink > 0.1), 2) & grown(letters, 3)
        wet = np.zeros_like(hole)
        if over.any():
            # Over the sea there is nothing to lose: all round the letters goes, and any white they were given to stand out
            # by, and any part of one that is off its place. (Land is what is plain, and no sea, clear of the letters)
            wet = grown(sea, 6) & over & ~(grown(plain & ~sea & ~grown(letters, 5), 8) & ~sea)
            hole |= grown(letters, 4) & wet
            if f.colour == "black":
                hole |= grown(lined & (ink > 0.06), 2) & wet
        hole &= ~keep
        # The land's lines aren't spread into it, unless they are nearly all there is round it
        lines = (blue > 0.12) | brown if float((plain & near).sum()) > 0.4 * round_it else np.zeros_like(brown)
        usual = float(np.median(black[near])) if near.any() else 0.0  # (a steep, dark hillside is no ink)
        rgb[hole & wet] = self.sea
        out, left = fill(rgb, hole & ~wet, (black > usual + 0.12) | lines)
        out[left & over] = self.sea
        hole &= ~(left & ~over)
        flat = hole & (np.abs(out.astype(np.int16) - np.array(self.sea, dtype=np.int16)).max(axis=2) <= 12)
        out[flat] = self.sea
        f.patch = (x0, y0, hole, out)

    def lift_all(self):
        self.by_tile = {}
        for f in self.found:
            self.lift(f)
            x0, y0, hole, _ = f.patch
            for ty in range(y0 >> 8, ((y0 + hole.shape[0] - 1) >> 8) + 1):
                for tx in range(x0 >> 8, ((x0 + hole.shape[1] - 1) >> 8) + 1):
                    self.by_tile.setdefault((tx, ty), []).append(f)

    def clean(self, x, y, off):
        """A tile without the names in off (of those found), or None where there's no map"""
        t = self.tile(x, y)
        here = [f for f in self.by_tile.get((x, y), ()) if f in off]
        if t is None or not here:
            return t
        t = t.copy()
        for f in here:
            x0, y0, hole, pic = f.patch
            ax, ay = max(x0, x << 8), max(y0, y << 8)
            bx, by = min(x0 + hole.shape[1], (x + 1) << 8), min(y0 + hole.shape[0], (y + 1) << 8)
            if ax >= bx or ay >= by:
                continue
            m = hole[ay - y0:by - y0, ax - x0:bx - x0]
            t[ay - (y << 8):by - (y << 8), ax - (x << 8):bx - (x << 8)][m] = pic[ay - y0:by - y0, ax - x0:bx - x0][m]
        return t


# ---- The topo map under the sea floor ------------------------------------------------------------------------------
FAR = 40  # how many names are shown when the map is zoomed right out
AGAIN = 500  # pixels: how far apart one name has to be to be there twice (LINZ prints it on each sheet it is on)


class Series:
    """One of LINZ's map series. get(z, x, y) gives a tile's picture (RGBA) or None; own: the zoom it is nearest its own
    size at; zooms: those the sea floor has it under; em: metres of the ground to one unit of a name's size; rough: the
    zooms at which its print is too small to read; names: LINZ's list of them (Name), or None when that didn't come"""

    def __init__(self, get, own, zooms, em, rough, names=None):
        self.get = get
        self.own = own
        self.zooms = zooms
        self.em = em
        self.rough = rough
        self.names = names
        self.sheet = None
        self.off = {}  # zoom -> the names that are off its tiles
        self.left = []  # names that were looked for and not found: still in the picture

    def scale(self):
        return "50,000" if self.em < 60 else "250,000"


def _part(a, at, n):
    """One of the n x n parts of a tile: at is its (row, column)"""
    k = a.shape[0] // n
    return a[at[0] * k:(at[0] + 1) * k, at[1] * k:(at[1] + 1) * k]


class Printed:
    """What a coast's topo map is (sea_sources.Coast, and the made-up one in sea.py): the tiles that go under the sea
    floor, each zoom's made from the map at its own size, without the names that could be taken off it."""

    series = ()
    faces = None  # the lettering to look for the names with: Lettering's own, or the made-up coast's
    workers = 1

    def _start(self):
        self.tiles_kept = collections.OrderedDict()
        self.bases = collections.OrderedDict()

    def nothing(self, s, x, y):
        """Is it known, without asking for it, that one of a series' own tiles has nothing on it but sea?"""
        return False

    def gone(self, s, x, y):
        """And that nothing of it will be shown?"""
        return False

    def kept(self, lon, lat, reach):
        """Is a place on land that is shown, or no further than reach (metres) from it?"""
        return True

    def of(self, z):
        """The series that is the map at a zoom, or None"""
        return next((s for s in self.series if z in s.zooms), None)

    def raw(self, s, x, y, sea_rgb):
        """A series' own tile, as it comes (256 x 256 x 3), or None where there's no map; the latest are kept"""
        key = (s.own, x, y)
        if key in self.tiles_kept:
            self.tiles_kept.move_to_end(key)
            return self.tiles_kept[key]
        got = None if self.nothing(s, x, y) else flat(s.get(s.own, x, y), sea_rgb)
        self.tiles_kept[key] = got
        if len(self.tiles_kept) > 500:
            self.tiles_kept.popitem(last=False)
        return got

    def base(self, z, x, y, sea_rgb, at=None):
        """The topo tile under a sea tile. at: the zoom it is for, where that is closer in and this will be magnified"""
        at = z if at is None else at
        key = (at, z, x, y)
        if key in self.bases:  # a tile is wanted again by each of the four tiles drawn over it a zoom closer
            self.bases.move_to_end(key)
            return self.bases[key]
        s = self.of(z)
        off = s.off.get(at, ())
        k = s.own - z

        def own(X, Y):
            if self.gone(s, X, Y):
                return None
            t = self.raw(s, X, Y, sea_rgb)
            return t if t is None or not off else s.sheet.clean(X, Y, off)
        if k <= 0:
            got = own(x, y) if k == 0 else flat(s.get(z, x, y), sea_rgb)
        else:  # from the map at its own size: smoother than LINZ's own smaller tiles, whose lines break up
            n = 1 << k
            got = None
            big = np.empty((256, 256, 3), dtype=np.uint8)
            big[:] = sea_rgb
            side = 256 // n
            for j in range(n):
                for i in range(n):
                    t = own(x * n + i, y * n + j)
                    if t is not None:
                        big[j * side:(j + 1) * side, i * side:(i + 1) * side] = np.asarray(Image.fromarray(t).reduce(n))
                        got = big
        self.bases[key] = got
        if len(self.bases) > 48:
            self.bases.popitem(last=False)
        return got

    # -- the names
    def names_off(self, tiles, sea_rgb, say):
        """Find the names printed on the maps under the sea floor's tiles (zoom -> (x, y)) and take them off. Returns the
        tiles the sea floor needs besides, zoom -> (x, y): where a name goes on past its edge, half of it would be left"""
        more = {}
        self.lettered = {}  # zoom -> every tile that a name taken off at that zoom was on
        lettering = Lettering(self.faces)
        for s in self.series:
            s.off, s.left = {}, []
            zooms = [z for z in s.zooms if tiles.get(z)]
            if zooms and s.own > max(zooms) and not self._there(s, tiles[max(zooms)], max(zooms), sea_rgb):
                say("LINZ doesn't have its 1:%s map at zoom %d: zoom %d's is used" % (s.scale(), s.own, max(zooms)))
                s.own = max(zooms)
            if not zooms or s.names is None:
                continue
            near = [n for n in s.names if n.code not in RUNS and self._near(s, n, zooms[0], tiles[zooms[0]])
                    and self.kept(n.lon, n.lat, 6.0 * n.size * s.em)]
            if not near or not lettering:
                s.left = near
                continue
            s.sheet = Sheet(self._seen(s, sea_rgb), s.own, s.em, sea_rgb, self.tilt, lettering)
            say("Looking for the %d names printed on the 1:%s map here, to write them again sharp" % (len(near), s.scale()))
            windows = [s.sheet.window(n) for n in near]
            self.fetch(s, {(x, y) for a, b, w, h in windows for y in range(b >> 8, ((b + h - 1) >> 8) + 1)
                           for x in range(a >> 8, ((a + w - 1) >> 8) + 1)}, say)
            found = s.sheet.find(near, say)
            s.sheet.lift_all()
            before = set(found)
            for z in zooms:
                off = set()
                for f in found:
                    under, share = self._under(f, s.own, z, tiles[z])
                    if f in before and share >= 0.5:
                        off.add(f)
                        more.setdefault(z, set()).update(under - tiles[z])
                        self.lettered.setdefault(z, set()).update(under)
                s.off[z] = before = off
            here = s.off[zooms[0]]
            got = {id(f.name) for f in here}
            s.left = [n for n in near if id(n) not in got]
            say("  %d found and taken off; %d weren't found, or are off this map's edge, and stay as LINZ printed them" % (
                len(here), len(s.left)))
        if any(s.names is not None for s in self.series) and not lettering:
            say("This computer has no Arial, so the topo map's own names are left as LINZ printed them.")
        return {z: t for z, t in more.items() if t}

    def _there(self, s, tiles, z, sea_rgb):
        """Does LINZ have a map at its own size, where that is closer in than any zoom it is shown at? A map's tiles stop at
        about that, and if they stop one short, all of it would be blank. Four places are asked for where the closest
        zoom it is shown at (z) has land"""
        def land(t):
            return np.zeros((256, 256), bool) if t is None else \
                np.abs(t.astype(np.int16) - np.array(sea_rgb, dtype=np.int16)).max(axis=2) > 12
        asked = 0
        k = 1 << (s.own - z)
        for x, y in sorted(tiles):
            try:
                t = land(flat(s.get(z, x, y), sea_rgb))
                share, j, i = max((_part(t, (j, i), k).mean(), j, i) for j in range(k) for i in range(k))
                if share < 0.3:
                    continue
                asked += 1
                if land(self.raw(s, x * k + i, y * k + j, sea_rgb)).mean() > 0.1:
                    return True
            except Exception as e:
                if type(e).__name__ != "Failed":  # the builder's "this tile wouldn't come"
                    raise
            if asked == 4:
                break
        return not asked

    def _seen(self, s, sea_rgb):
        """A series' tiles to look for names on. One that won't come is taken for sea, and not asked for again: a name on
        it isn't found, and stays; the tiles made from it are missing, and are said to be (sea.build())"""
        lost = set()

        def tile(x, y):
            if (x, y) in lost:
                return None
            try:
                return self.raw(s, x, y, sea_rgb)
            except Exception as e:
                if type(e).__name__ != "Failed":  # the builder's "this tile wouldn't come"
                    raise
                lost.add((x, y))
                return None
        return tile

    def fetch(self, s, tiles, say):
        """Get many of a series' tiles at once (they're kept on this computer); one that won't come is seen to later"""
        if self.workers < 2 or not tiles:
            return
        from concurrent.futures import ThreadPoolExecutor

        tiles = [t for t in tiles if not self.nothing(s, *t)]
        if not tiles:
            return

        def one(t):
            try:
                s.get(s.own, *t)
            except Exception as e:  # Halt and Stopped as well: they are raised again in the main thread
                return e
            return None
        say("  the map at its own size: %d tiles (kept on this computer afterwards)" % len(tiles))
        with ThreadPoolExecutor(max_workers=self.workers) as pool:
            for n, e in enumerate(pool.map(one, sorted(tiles))):
                if e is not None and type(e).__name__ in ("Halt", "Stopped", "FetchLimit", "KeyboardInterrupt"):
                    raise e
                if n and n % 500 == 0:
                    say("  %d / %d" % (n, len(tiles)))

    def get_ready(self, tiles, say):
        """Get what the topo map under these tiles (zoom -> (x, y)) is made from, many at a time"""
        for s, want in self.below(tiles):
            self.fetch(s, want, say)

    def below(self, tiles):
        """The tiles of each series, at its own size, that tiles (zoom -> (x, y)) are made from: [(series, tiles)]"""
        out = []
        for s in self.series:
            want = set()
            for z in s.zooms:
                k = s.own - z
                for x, y in tiles.get(z, ()):
                    if k < 0:
                        want.add((x >> -k, y >> -k))
                    else:
                        want.update(((x << k) + i, (y << k) + j) for i in range(1 << k) for j in range(1 << k))
            out.append((s, {t for t in want if not self.gone(s, *t)}))
        return out

    @staticmethod
    def _near(s, n, z, tiles):
        """Could a name's print be on any of these tiles?"""
        x, y = lonlat_to_px(n.lon, n.lat, z)
        r = REACH * n.size * s.em / (156543.03392 / (1 << z) * math.cos(math.radians(n.lat)))
        return any((tx, ty) in tiles for ty in range(int((y - 0.75 * r) // 256), int((y + 0.75 * r) // 256) + 1)
                   for tx in range(int((x - r) // 256), int((x + r) // 256) + 1))

    @staticmethod
    def _under(f, own, z, tiles):
        """The tiles at a zoom that a name is on, and how much of it is on those the map has"""
        k = 2.0 ** (z - own)
        l, t, r, b = f.corners()
        l, t, r, b = (l - 4) * k, (t - 4) * k, (r + 4) * k, (b + 4) * k
        under, share = set(), 0.0
        for ty in range(int(t // 256), int(b // 256) + 1):
            for tx in range(int(l // 256), int(r // 256) + 1):
                under.add((tx, ty))
                if (tx, ty) in tiles:
                    share += (min(r, tx * 256 + 256) - max(l, tx * 256)) * (min(b, ty * 256 + 256) - max(t, ty * 256))
        return under, share / max(1e-6, (r - l) * (b - t))

    def written(self):
        """The topo map's own names that the screens write: those taken off it, at every zoom they are off, each with where
        LINZ had it; and those that couldn't be, over the top at the zooms where the print is too small to read.
        [(order, lon, lat, kind, (side, lon, lat) or None, rank, first zoom, last zoom, name)], for sea.write_names()"""
        out = []
        for s in self.series:
            zooms = [z for z in s.zooms if z in s.off] or list(s.zooms)
            here = sorted(s.off.get(zooms[0], ()), key=lambda f: (-f.name.size, -f.over_sea, f.name.text))
            done, put = {}, {}
            for i, f in enumerate(here):
                x, y, side = f.hold(*lonlat_to_px(f.name.lon, f.name.lat, s.own))
                lon, lat = px_to_lonlat(x, y, s.own)
                last = max(z for z in zooms if f in s.off[z])
                first = zooms[0] + (1 if zooms[0] <= 10 and i >= FAR else 0)
                same = put.setdefault((f.name.text, f.name.code), [])
                near = min((math.hypot(x - a, y - b) for a, b in same), default=1e9)
                while first <= last and near * 2.0 ** (first - s.own) < AGAIN:
                    first += 1
                if first > last or not self.kept(f.name.lon, f.name.lat, 0.0):
                    continue
                same.append((x, y))
                out.append((order(f.name.size, f.over_sea), f.name.lon, f.name.lat, "w" if f.colour == "blue" else "a",
                            (side, lon, lat), 1 if f.name.size >= 5.0 else 2, first,
                            22 if last == max(self.series[-1].zooms) else last, "|".join(f.rows)))
                done.setdefault(f.name.text, []).append((f.name.lon, f.name.lat))
            many = 0
            for n in sorted(s.left, key=lambda n: (-n.size, n.text)):
                if n.code not in SHORE or not self.on_map(n.lon, n.lat) or any(
                        abs(a - n.lon) < 0.05 * s.em / EM and abs(b - n.lat) < 0.05 * s.em / EM for a, b in done.get(n.text, ())):
                    continue  # (a name may be listed once for each sheet it is on)
                many += 1
                done.setdefault(n.text, []).append((n.lon, n.lat))
                for z in s.rough:
                    if z in s.zooms and (z > 10 or len(here) + many <= FAR):
                        out.append((order(n.size, 1.0), n.lon, n.lat, "W" if n.code in WATER else "A", None,
                                    1 if n.size >= 5.0 else 2, z, z, n.text))
        return out

    def on_map(self, lon, lat):
        """Is a place within the sea floor's limits?"""
        return True


def order(size, over_sea):
    """Where the topo map's own names come among the rest, whose ranks go from 0 (the best known) to 2: by the size LINZ
    prints them in, and those of the land after those of the sea"""
    return (0.3 if size >= 6.0 else 0.6 if size >= 5.0 else 1.1 if size >= 4.5 else 1.6) + (0.0 if over_sea >= 0.5 else 0.3)


def flat(img, sea_rgb):
    """A tile's picture as 256 x 256 x 3, the sea where it has nothing; None for none"""
    if img is None:
        return None
    if isinstance(img, np.ndarray):
        return img
    rgba = img.convert("RGBA")
    if rgba.size != (256, 256):
        rgba = rgba.resize((256, 256))
    bg = Image.new("RGBA", rgba.size, tuple(sea_rgb) + (255,))
    return np.asarray(Image.alpha_composite(bg, rgba).convert("RGB"))
