#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 The Tropo Deck Authors
"""Where one survey ends and the next begins (build_mappack.py --sea).

The sea-floor map is put together from surveys and grids that were each made for themselves, years apart. Laid side by side
they don't quite meet: the next one is a metre deeper, or a coarse grid cuts the corner of a steep shore, and every contour
stops at the join, or runs along it. So the poorer of two is brought to the better where they meet: moved up or down by as
much as they differ there, less and less with the distance from the join, and not at all beyond a few hundred metres. The
better one isn't touched. (Known as delta surface fill, for joining height models.)

Also here: the smoothing of a survey's depths before contours are drawn through them, by never more than a given amount.

Only the sea floor is compared. A laser survey has the land as well, a grid of 25 m has the shore's cells as water, and
what a cliff is to the one and two metres of sea to the other says nothing of the sea floor beside it: brought to that, a
whole bay came out metres too shallow. So what stands higher than high water (ABOVE) has no part in any of this.

Everything is worked out from places on the ground, not from tiles, so two tiles side by side get the same answer.
"""
import collections

try:
    import numpy as np
except ImportError:  # said in plain words by build_mappack.py
    np = None


ABOVE = 2.5  # metres above chart datum: higher than this is land (high water springs is 2 m or so on this coast)


def box(a, r):
    """The mean of the (2r + 1) x (2r + 1) values round each one of a 2-D array; past its edge there is nothing (0)"""
    n = 2 * r + 1
    for axis in (0, 1):
        c = np.cumsum(a, axis=axis, dtype=np.float64)
        size = a.shape[axis]
        hi = np.minimum(np.arange(size) + r, size - 1)
        lo = np.arange(size) - r - 1
        a = np.take(c, hi, axis=axis)
        low = np.take(c, np.maximum(lo, 0), axis=axis)
        if axis:
            low[:, lo < 0] = 0.0
        else:
            low[lo < 0] = 0.0
        a = (a - low) / n
    return a


def tent(a, r):
    """The mean of the values round each one, the nearer the more: what is 2r + 1 or more away has no part in it"""
    return box(box(a, r), r)


def _spread(d, w, reach):
    """What a difference is round where it is known: (its value, how much of it there is), both 2-D. d: the difference; w: how
    much of each cell it is known in (0 to 1). It is 1 at the edge of what is known, and falls to nothing at reach cells
    from it; round something small it reaches only as far as that is wide."""
    num = np.zeros(d.shape, dtype=np.float64)
    den = np.zeros(d.shape, dtype=np.float64)
    fall = np.zeros(d.shape, dtype=np.float64)
    known = w * d
    r, k = max(1, reach // 2), 1.0
    steps = [r]
    while r > 1:
        r = max(1, r // 2)
        steps.append(r)
    for r in reversed(steps):  # the nearest counts for the most
        m = tent(w, r)
        num += k * tent(known, r)
        den += k * m
        np.maximum(fall, np.minimum(1.0, 2.0 * m), out=fall)
        k *= 0.2
    return num / np.maximum(den, 1e-9), np.where(den > 1e-9, fall, 0.0)


def spread(d, w, far, near, usual):
    """The correction for the poorer of two surveys, from where both are known. d: the better less the poorer; w: how much of
    each cell both are known in. A difference up to usual (metres) dies out over far cells; the rest of a bigger one, which is
    a slope the poorer one got wrong and not the whole sea floor, over near cells."""
    d = np.where(w > 0, d, 0.0)
    part = np.clip(d, -usual, usual)
    value, fall = _spread(part, w, far)
    out = value * fall
    rest = d - part
    if np.abs(rest).max() > 0.05:
        value, fall = _spread(rest, w, near)
        out += value * fall
    return out.astype(np.float32)


def smooth(d, known, r, most):
    """Depths to draw contours through: the noise of a survey taken off them, but no depth changed by more than most (metres),
    which is less than the survey itself may be out: what is steep or stands up stays as it was surveyed. d: depths (anything where they aren't known); known: where they
    are; r: how far round each one is looked, in pixels (2r)"""
    w = known.astype(np.float32)
    d = np.where(known, d, 0.0).astype(np.float32)
    whole = bool(known.all())

    def mean(k):
        a = tent(d, k)
        # (past the edge of the array there is nothing either)
        return a / np.maximum(tent(w, k), 1e-6)
    out = d + np.clip(mean(r) - d, -most, most)
    return (out if whole else np.where(known, out, np.nan)).astype(np.float32)


class Joins:
    """The corrections of a coast's sources, worked out on a grid of 30 m cells, a piece at a time as it is wanted.

    sources: finest first. Each has sample(query), and join: (far, near, usual) as spread() takes them, in metres, or None for
    one that is never changed. query(lon, lat) makes what sample() takes."""
    Z = 12  # the grid: Web Mercator pixels at this zoom, 30.6 m here
    SIDE = 512  # cells to a piece's side,
    EDGE = 64  # and of the pieces round it that it is worked out with (2 km)
    BLOCK = 64  # cells to a side that a source is asked for at once

    def __init__(self, sources, query, cell, keep=24):
        self.sources = sources
        self.query = query
        self.cell = cell  # metres to a cell
        self.keep = keep
        self.pieces = collections.OrderedDict()
        self.tell = None  # told whose the depths of a piece are: (piece, piece, source's number at each cell, how much of it)
        self.steps = {}  # how far two sources were apart where they met: (finer's name, coarser's) -> [cells, sum, sum of squares]

    def _places(self, x0, y0, w, h, n):
        """The longitudes and latitudes of a block's cells, n x n places in each"""
        size = 256.0 * (1 << self.Z)
        i = (np.arange(w * n) + 0.5) / n + x0
        j = (np.arange(h * n) + 0.5) / n + y0
        lon = i / size * 360.0 - 180.0
        lat = np.degrees(np.arctan(np.sinh(np.pi * (1.0 - 2.0 * j / size))))
        return np.meshgrid(lon, lat)

    def _look(self, s, x0, y0, side):
        """A source's sea floor on a piece's cells: (mean depth, how much of the cell it is known in), or None"""
        if not s.fine:  # a grid: its value at each cell's middle, all at once
            v = s.sample(self.query(*self._places(x0, y0, side, side, 1)))
            if v is None:
                return None
            with np.errstate(invalid="ignore"):
                ok = v > -ABOVE  # (the sea floor: not the land, and not where there is nothing)
            return (np.where(ok, v, 0.0).astype(np.float32), ok.astype(np.float32)) if ok.any() else None
        n = 3  # a survey is finer than the cells: a few places in each; and most of a map has none, which is asked first
        value = share = None
        for by in range(0, side, self.BLOCK):
            for bx in range(0, side, self.BLOCK):
                q = self.query(*self._places(x0 + bx, y0 + by, self.BLOCK, self.BLOCK, n))
                v = s.sample(q) if s.near(q) else None
                if v is None:
                    continue
                with np.errstate(invalid="ignore"):
                    ok = v > -ABOVE
                if not ok.any():
                    continue
                if value is None:
                    value = np.zeros((side, side), dtype=np.float32)
                    share = np.zeros((side, side), dtype=np.float32)
                count = ok.reshape(self.BLOCK, n, self.BLOCK, n).sum(axis=(1, 3))
                total = np.where(ok, v, 0.0).reshape(self.BLOCK, n, self.BLOCK, n).sum(axis=(1, 3))
                value[by:by + self.BLOCK, bx:bx + self.BLOCK] = total / np.maximum(count, 1)
                share[by:by + self.BLOCK, bx:bx + self.BLOCK] = count / float(n * n)
        return None if value is None else (value, share)

    def _make(self, cx, cy):
        """{source's number: its correction} of a piece, with its edge; only of those that show and have one"""
        side = self.SIDE + 2 * self.EDGE
        x0, y0 = cx * self.SIDE - self.EDGE, cy * self.SIDE - self.EDGE
        out = {}
        best = None  # the depths of the finer ones, each as it was corrected,
        have = None  # how much of each cell they are known in
        owner = None  # and whose they are
        for k, s in enumerate(self.sources):
            if best is not None and have.min() >= 0.5:
                break  # nothing coarser shows here
            got = self._look(s, x0, y0, side)
            if got is None:
                continue
            value, share = got
            if best is not None and s.join and (share > 0).any():
                both = np.where((share >= 0.5) & (have > 0), have, 0.0)
                if both.any():
                    d = best - value
                    far, near, usual = s.join
                    c = spread(d, both, max(2, int(far / self.cell)), max(2, int(near / self.cell)), usual)
                    if np.abs(c).max() > 0.02:
                        out[k] = c
                    own = np.zeros(both.shape, dtype=bool)  # (the pieces' edges are in the next ones too)
                    own[self.EDGE:-self.EDGE, self.EDGE:-self.EDGE] = both[self.EDGE:-self.EDGE, self.EDGE:-self.EDGE] > 0.5
                    for o in np.unique(owner[own]):  # said at the end of the run
                        here = d[own & (owner == o)]
                        t = self.steps.setdefault((self.sources[int(o)].name, s.name), [0, 0.0, 0.0])
                        t[0] += here.size
                        t[1] += float(here.sum())
                        t[2] += float((here * here).sum())
                    value = value + c
            if best is None:
                best, have = np.where(share > 0, value, 0.0), share.copy()
                owner = np.full(share.shape, k, dtype=np.int16)
            else:
                new = (have < 0.5) & (share >= 0.5)
                best = np.where(new, value, best)
                have = np.where(new, share, have)
                owner = np.where(new, k, owner)
        if self.tell is not None:
            mid = (slice(self.EDGE, -self.EDGE), slice(self.EDGE, -self.EDGE))
            self.tell(cx, cy, None if best is None else owner[mid], None if best is None else have[mid])
        return out

    def piece(self, cx, cy):
        key = (cx, cy)
        if key in self.pieces:
            self.pieces.move_to_end(key)
            return self.pieces[key]
        got = self.pieces[key] = self._make(cx, cy)
        if len(self.pieces) > self.keep:
            self.pieces.popitem(last=False)
        return got

    def at(self, lon, lat):
        """The corrections at some places (2-D arrays): {source's number: metres to add}, only those that aren't nought"""
        size = 256.0 * (1 << self.Z)
        x = (lon + 180.0) / 360.0 * size
        y = (1.0 - np.arcsinh(np.tan(np.radians(lat))) / np.pi) / 2.0 * size
        cx0, cx1 = int(x.min() // self.SIDE), int(x.max() // self.SIDE)
        cy0, cy1 = int(y.min() // self.SIDE), int(y.max() // self.SIDE)
        out = {}
        for cy in range(cy0, cy1 + 1):
            for cx in range(cx0, cx1 + 1):
                here = None
                if cx0 != cx1 or cy0 != cy1:  # these places are in more pieces than one: each has its own
                    here = (x >= cx * self.SIDE) & (x < (cx + 1) * self.SIDE) & \
                           (y >= cy * self.SIDE) & (y < (cy + 1) * self.SIDE)
                    if not here.any():
                        continue
                got = self.piece(cx, cy)
                if not got:
                    continue
                fx, fy = x - cx * self.SIDE + self.EDGE - 0.5, y - cy * self.SIDE + self.EDGE - 0.5
                last = self.SIDE + 2 * self.EDGE - 2
                i, j = np.clip(fx.astype(np.int32), 0, last), np.clip(fy.astype(np.int32), 0, last)
                u, v = (fx - i).astype(np.float32), (fy - j).astype(np.float32)
                for k, c in got.items():
                    c = (c[j, i] * (1 - u) + c[j, i + 1] * u) * (1 - v) + (c[j + 1, i] * (1 - u) + c[j + 1, i + 1] * u) * v
                    if here is not None:
                        c = np.where(here, c, out.get(k, 0.0))
                    out[k] = c
        return out
