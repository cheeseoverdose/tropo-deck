# SPDX-License-Identifier: MIT
# Copyright (c) 2026 The Tropo Deck Authors
#
# Coasts, lakes, rivers and borders of the world as small tiles of Web Mercator: vec-<set>.pickle, {(z, x, y): bytes}
# A tile: groups, each a byte (what), a varint (how many bytes), then lines or rings: a varint (how many points), then steps in x and y from the point before, zigzag varints, in 4096ths of
# the tile's side. what: 0 all of it is land (nothing after it), 1 land, 2 lakes, 3 4 5 rivers (great, middling, small), 6 borders, 7 borders in dispute. No tile: all of it is sea
import json, math, pickle, sys, time
import numpy as np, shapely
from shapely.geometry import shape, Polygon, MultiPolygon, LineString
t0 = time.time(); say = lambda *a: print("%5.0f s" % (time.time() - t0), *a, flush=True)
def merc(a):
    a = np.asarray(a, float)[:, :2]
    s = np.sin(np.radians(np.clip(a[:, 1], -85.0511287, 85.0511287)))
    return np.stack([(a[:, 0] + 180) / 360, .5 - np.log((1 + s) / (1 - s)) / (4 * math.pi)], 1)
def to(g): return shapely.transform(g, merc)
def ne(name): return [(q["properties"], shape(q["geometry"])) for q in json.load(open("ne/%s.geojson" % name))["features"] if q["geometry"] and q["geometry"]["coordinates"]]
def nz(name):                                     # LINZ's: rings, the outer ones clockwise
    out = []
    for _, rings in json.load(open(name)):
        outer, holes = [], []
        for r in rings:
            if len(r) < 4: continue
            (holes if shapely.is_ccw(shapely.linearrings(r)) else outer).append(r)
        ps = [Polygon(r) for r in outer]
        for h in holes:
            for i, p in enumerate(ps):
                if p.contains(shapely.Point(h[0])) or p.intersects(shapely.Point(h[0])): ps[i] = Polygon(p.exterior.coords, [list(q.coords) for q in p.interiors] + [h]); break
        out += [q for p in ps for q in shapely.get_parts(p.buffer(0)) if q.geom_type == "Polygon"]
    return out
land = [p for n in ("ne_10m_land", "ne_10m_minor_islands") for _, g in ne(n) for p in shapely.get_parts(g)]
SQUARE = shapely.box(-180, -85.05, 180, 85.05)     # (of Antarctica what is on the map: its coast goes off the end of it, and what is left there would cross itself)
land = [q for p in land for q in ([p] if SQUARE.contains(p) else [k for k in shapely.get_parts(p.intersection(SQUARE)) if k.geom_type == "Polygon"])]
lakes = [p for _, g in ne("ne_10m_lakes") for p in shapely.get_parts(g.buffer(0))]
nzl, nzw = nz("nz-land.json"), nz("nz-lakes.json")
box = shapely.box(164, -54, 180, -28).union(shapely.box(-180, -54, -174, -28)).difference(shapely.box(167.5, -29.5, 168.4, -28.5))         # (New Zealand's own; not Norfolk Island)
keep = lambda ps: [p for p in ps if not box.contains(p.representative_point())]
a, b = len(land), len(lakes)
land, lakes = keep(land) + nzl, keep(lakes) + nzw
say("land", a, "->", len(land), "lakes", b, "->", len(lakes))
rivers = [(p["scalerank"], q) for p, g in ne("ne_10m_rivers_lake_centerlines") if p["featurecla"] == "River" for q in shapely.get_parts(g) if not q.intersects(shapely.box(172, -42, 179, -34))]
nzrivers = [q for r, q in rivers if q.intersects(shapely.box(166, -48, 174.6, -40.4))]
lines = [(7 if p["FEATURECLA"] not in ("International boundary (verify)",) else 6, q) for p, g in ne("ne_10m_admin_0_boundary_lines_land") if p["FEATURECLA"] not in ("Overlay limit", "Lease limit") for q in shapely.get_parts(g)]
def joined(ls):                                   # (those of a kind that end where another begins, as one)
    return [(k, q) for k in sorted({k for k, _ in ls}) for q in shapely.get_parts(shapely.line_merge(shapely.MultiLineString([q for w, q in ls if w == k])))]
a = len(rivers), len(lines), sum(len(q.coords) for _, q in lines)
rivers, lines = joined(rivers), joined(lines)
say("rivers", a[0], "->", len(rivers), "borders", a[1], "->", len(lines), a[2], "points ->", sum(len(q.coords) for _, q in lines))
land, lakes, nzland = [np.array([to(p) for p in ps], object) for ps in (land, lakes, nzl)]
for ps in (land, lakes, nzland):
    for i in np.flatnonzero(~shapely.is_valid(ps)): say("mended:", ps[i].bounds, shapely.is_valid_reason(ps[i])); ps[i] = ps[i].buffer(0)
nzlakes = np.array([to(p) for p in nzw], object)
rr, rg = np.array([r for r, _ in rivers]), np.array([to(g) for _, g in rivers], object)
br, bg = np.array([r for r, _ in lines]), np.array([to(g) for _, g in lines], object)
nzr = np.array([to(g) for g in nzrivers], object)

def var(v, o):
    while v > 127: o.append(v & 127 | 128); v >>= 7
    o.append(v)
def group(what, runs, close):                     # runs: integer points
    o, px, py = bytearray(), 0, 0
    for r in runs:
        d = np.any(np.diff(r, axis=0) != 0, axis=1); r = r[np.concatenate([[True], d])]
        if close and len(r) > 1 and (r[0] == r[-1]).all(): r = r[:-1]
        if len(r) < (3 if close else 2): continue
        var(len(r), o)
        for x, y in r.tolist():
            for v in (x - px, y - py): var(v * 2 if v >= 0 else -v * 2 - 1, o)
            px, py = x, y
    if not o: return b""
    h = bytearray([what]); var(len(o), h)
    return bytes(h + o)
EXT, BUF = 4096, 64
def cut(gs, b):
    g = shapely.clip_by_rect(gs, *b)
    ok = ~shapely.is_empty(g)
    return g, ok
def level(z, top, land, lakes, rivers, borders, tol, islet, pond, only=None):
    """All of the tiles of a zoom, for the zooms from it up to top"""
    px = 256 * 2 ** top
    L = [g for p in shapely.simplify(land, tol / px, preserve_topology=True) for g in shapely.get_parts(p) if g.geom_type == "Polygon" and g.area * px * px >= islet]
    W = [g for p in shapely.simplify(lakes, tol / px, preserve_topology=True) for g in shapely.get_parts(p) if g.geom_type == "Polygon" and g.area * px * px >= pond]
    R = [(w, shapely.simplify(g, tol / px)) for w, g in rivers]; B = [(w, shapely.simplify(g, tol / px)) for w, g in borders]
    out = {}
    def polys(gs):
        for g in gs:
            for p in shapely.get_parts(g):
                if p.geom_type == "Polygon":
                    yield p.exterior
                    yield from p.interiors
    def down(L, W, R, B, zz, x, y):
        if not (len(L) or len(B)): return
        if zz == z:
            n = 2 ** z
            at = lambda c: np.round((np.asarray(c)[:, :2] * n - [x, y]) * EXT).astype(int)
            o, whole = b"", False
            if len(L) == 1 and L[0].geom_type == "Polygon" and not len(L[0].interiors):
                whole = L[0].area >= .99999 * ((1 + 2 * BUF / EXT) / n) ** 2 or L[0].area >= .99999 * min(1, (1 + 2 * BUF / EXT) / n) * min(1, (1 + 2 * BUF / EXT) / n)
            o += b"\0" if whole else group(1, [at(r.coords) for r in polys(L)], True)
            o += group(2, [at(r.coords) for r in polys(W)], True)
            for k in (3, 4, 5): o += group(k, [at(c.coords) for w, g in R if w == k for c in shapely.get_parts(g) if c.geom_type == "LineString"], False)
            for k in (6, 7): o += group(k, [at(c.coords) for w, g in B if w == k for c in shapely.get_parts(g) if c.geom_type == "LineString"], False)
            if o: out[z, x, y] = o
            return
        n = 2 ** (zz + 1)
        for dy in (0, 1):
            for dx in (0, 1):
                cx, cy, e = 2 * x + dx, 2 * y + dy, BUF / EXT / 2 ** z                     # (as much more round it as the tiles at the end have)
                if only is not None and not only.intersects(shapely.box(cx / n, cy / n, (cx + 1) / n, (cy + 1) / n)): continue
                b = (cx / n - e, cy / n - e, (cx + 1) / n + e, (cy + 1) / n + e)
                def of(gs):
                    if not len(gs): return gs
                    g, ok = cut(gs, b); return g[ok]
                def of2(gs):
                    if not gs: return gs
                    g, ok = cut(np.array([q for _, q in gs], object), b); return [(gs[i][0], g[i]) for i in np.flatnonzero(ok)]
                down(of(L), of(W), of2(R), of2(B), zz + 1, cx, cy)
    down(np.array(L, object), np.array(W, object), R, B, 0, 0, 0)
    if only is not None:                          # (a part closer in than the rest: what has nothing on it there is sea, and says so)
        n = 2 ** z
        for x in range(n):
            for y in range(n):
                if (z, x, y) not in out and only.intersects(shapely.box((x + .001) / n, (y + .001) / n, (x + .999) / n, (y + .999) / n)): out[z, x, y] = b""
    say("zoom %d (to %d): %d tiles, %.0f kB" % (z, top, len(out), sum(map(len, out.values())) / 1e3))
    return out
def river(upto, cls): return [(3 if r <= cls[0] else 4 if r <= cls[1] else 5, g) for r, g in zip(rr, rg) if r <= upto]
borders = list(zip(br, bg))
if __name__ == "__main__":
    full = {}
    full.update(level(0, 1, land, lakes, [], borders, .3, .3, 6))
    full.update(level(2, 3, land, lakes, river(1, (3, 6)), borders, .3, .2, 5))
    full.update(level(4, 5, land, lakes, river(5, (2, 4)), borders, .3, .1, 4))
    full.update(level(6, 8, land, lakes, river(9, (3, 6)), borders, .3, .02, 8))
    b = shapely.box(166 / 360 + .5, 0, 1, 1); s = to(shapely.box(166, -53.5, 180, -28.5)); w = to(shapely.box(-180, -45.5, -175, -28.5))
    full.update(level(9, 12, nzland, nzlakes, [(4, g) for g in nzr], [], .4, 2, 40, only=s.union(w)))
    pickle.dump(full, open("vec-full.pickle", "wb"))
    small = {}
    small.update(level(0, 1, land, lakes, [], borders, .35, .4, 8))
    small.update(level(2, 3, land, lakes, [], borders, .4, .3, 8))
    small.update(level(4, 5, land, lakes, river(3, (2, 4)), borders, .4, .2, 6))
    pickle.dump(small, open("vec-deck.pickle", "wb"))
    least = {}
    least.update(level(0, 1, land, lakes, [], borders, .4, .5, 10))
    least.update(level(2, 3, land, lakes, [], borders, .45, .4, 10))
    least.update(level(4, 4, land, lakes, [], borders, .5, .4, 14))
    pickle.dump(least, open("vec-p4.pickle", "wb"))
