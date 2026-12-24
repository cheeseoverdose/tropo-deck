#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 The Tropo Deck Authors
"""The sea-floor map (build_mappack.py --sea) against a pretend coast on this computer: the made-up coast of
sea.py served the way each real source serves the real one (LINZ Basemaps' height tiles in the NZTM2000Quad grid,
a GeoTIFF depth model, NIWA's image server, the topo map, the LINZ Data Service's names), then the whole map built
from them and checked against the coast it was made from. No real server is asked for anything.

    python3 tools/mappack/test_sea.py        (needs numpy and Pillow; requests only as the builder does)
"""
import argparse
import http.server
import io
import json
import hashlib
import math
import os
import re
import shutil
import struct
import sys
import tempfile
import threading
import warnings
import zipfile
import zlib
from urllib.parse import unquote

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
os.environ["NO_PROXY"] = os.environ["no_proxy"] = "127.0.0.1,localhost"
try:
    import numpy as np
except ImportError:
    print("numpy isn't here: the sea-floor tests are passed over (python -m pip install numpy)")
    sys.exit(0)
import build_mappack as bm  # noqa: E402
import sea  # noqa: E402
import sea_print as sp  # noqa: E402
import sea_sources as ss  # noqa: E402
from PIL import Image, TiffImagePlugin  # noqa: E402

warnings.filterwarnings("ignore", message="Corrupt EXIF data")  # Pillow reading back a tag it wrote itself here
checks = fails = 0
KEY = "k3yK3Yk3y0123456789abcdef"
BMKEY = "c01bmKEYbmkeyBMKEY0123456789"
said = []


def check(ok, what):
    global checks, fails
    checks += 1
    if not ok:
        fails += 1
        print("FAIL: %s" % what)
    return ok


def say(text=""):
    said.append(text)


# ---- The pretend coast, served every way the real one is --------------------------------------------------------
M = sea.MadeUp()
AREAS = (("the made-up coast", ((175.535, -39.235), (175.625, -39.235), (175.625, -39.165), (175.535, -39.165))),)
LIDAR_DEEP = 11.0  # the pretend LiDAR sees the bottom to here
NZTM = (173.0, 0.9996, 1600000.0, 10000000.0)
UTM60 = (177.0, 0.9996, 500000.0, 10000000.0)


def truth(lon, lat):
    return M.depth(np.asarray(lon, dtype=np.float64), np.asarray(lat, dtype=np.float64))[0]


RIVER = (2900.0, 45.0, -900.0)  # a river on the pretend topo map that no survey knows of: how far along the shore it comes
#                                  out, half its width, and how far up it goes (metres)


def topo(z, x, y, own=15):
    img = M.topo(z, x, y, bm.SEA, own)
    _, _, t, u = M._tu(*sea.tile_lonlat(z, x, y))
    img[(np.abs(t - RIVER[0]) < RIVER[1]) & (u < 5.0) & (u > RIVER[2])] = bm.SEA
    return Image.fromarray(img).convert("RGBA")


class Heights:
    """LINZ Basemaps' elevation-coastal tiles: Terrain-RGB in the NZTM2000Quad grid, heights in NZVD2016, exactly
    0.0 m where there is no LiDAR"""

    def __init__(self):
        self.asked = []

    def __call__(self, z, x, y):
        self.asked.append((z, x, y))
        m = ss.QUAD_M0 / (1 << z)
        e = ss.QUAD_E0 + (x * 256 + np.arange(256) + 0.5) * m
        n = ss.QUAD_N0 - (y * 256 + np.arange(256) + 0.5) * m
        ee, nn = np.meshgrid(e, n)
        lon, lat = ss.tm_inverse(ee, nn, *NZTM)
        d = truth(lon, lat)
        h = -(d + ss.CD_BELOW_NZVD)  # NZVD2016
        v = np.round((h.astype(np.float64) + 10000.0) / 0.1).astype(np.int64)
        v[d > LIDAR_DEEP] = 100000  # too deep for the laser: LINZ's "nothing here"
        a = np.zeros((256, 256, 4), dtype=np.uint8)
        a[..., 0], a[..., 1], a[..., 2], a[..., 3] = (v >> 16) & 255, (v >> 8) & 255, v & 255, 255
        return Image.fromarray(a)


def geotiff(path, epsg, cell, box, depths=True, nodata=-9999.0, where=None):
    """A depth model as LINZ exports one: a float GeoTIFF. box: (x0, y0, x1, y1) in the projection."""
    proj = NZTM if epsg == 2193 else UTM60
    nx, ny = int((box[2] - box[0]) / cell), int((box[3] - box[1]) / cell)
    e = box[0] + (np.arange(nx) + 0.5) * cell
    n = box[3] - (np.arange(ny) + 0.5) * cell
    ee, nn = np.meshgrid(e, n)
    lon, lat = ss.tm_inverse(ee, nn, *proj, ell=ss.GRS80 if epsg == 2193 else ss.WGS84)
    d = truth(lon, lat).astype(np.float32)
    v = d if depths else -d
    if where is not None:
        v = np.where(where(lon, lat, d), v, np.float32(nodata))
    ifd = TiffImagePlugin.ImageFileDirectory_v2()
    ifd[33550] = (float(cell), float(cell), 0.0)
    ifd.tagtype[33550] = 12
    ifd[33922] = (0.0, 0.0, 0.0, float(box[0]), float(box[3]), 0.0)
    ifd.tagtype[33922] = 12
    ifd[34735] = (1, 1, 0, 3, 1024, 0, 1, 1, 1025, 0, 1, 1, 3072, 0, 1, epsg)
    ifd.tagtype[34735] = 3
    ifd[42113] = "%g" % nodata
    ifd.tagtype[42113] = 2
    Image.fromarray(v.astype(np.float32)).save(path, tiffinfo=ifd, compression="tiff_lzw")
    return nx, ny


class Niwa:
    """NIWA's image server: heights (the sea floor below zero) on a grid of longitude and latitude"""

    def __init__(self):
        self.urls = []
        self.down = False

    def __call__(self, url):
        self.urls.append(url)
        if self.down:
            return None
        m = re.search(r"bbox=([-\d.]+),([-\d.]+),([-\d.]+),([-\d.]+).*size=(\d+),(\d+)", url)
        lon0, lat0, lon1, lat1 = (float(v) for v in m.groups()[:4])
        nx, ny = int(m.group(5)), int(m.group(6))
        lon = lon0 + (np.arange(nx) + 0.5) * (lon1 - lon0) / nx
        lat = lat1 - (np.arange(ny) + 0.5) * (lat1 - lat0) / ny
        ll, la = np.meshgrid(lon, lat)
        h = -truth(ll, la).astype(np.float32)
        h[ll > 175.70] = np.float32(-3.4028230607370965e38)  # past its edge
        out = io.BytesIO()
        Image.fromarray(h).save(out, "TIFF")
        return out.getvalue()


def chart_features():
    """The made-up coast's chart: soundings every 300 m (many to a feature, the depth as the third number, as S-57
    has them), and the 5, 10, 20 and 30 m contours as lines of short pieces"""
    pts = []
    for t in range(-1200, 3600, 300):
        for u in range(60, 2400, 300):
            lo_, la_ = M.lonlat(float(t), float(u))
            d = float(truth(lo_, la_))
            if d > 0:
                pts.append([lo_, la_, round(d, 1)])
    sound = [{"type": "Feature", "properties": {"fidn": str(i)},
              "geometry": {"type": "MultiPoint", "coordinates": pts[i:i + 40]}} for i in range(0, len(pts), 40)]
    conts = []
    for d in (5.0, 10.0, 20.0, 30.0):
        line = []
        for t in range(-1200, 3600, 60):
            us = np.arange(0.0, 2400.0, 10.0)
            ll = [M.lonlat(float(t), float(us[0])), M.lonlat(float(t), float(us[-1]))]
            lo_ = np.linspace(ll[0][0], ll[1][0], len(us))
            la_ = np.linspace(ll[0][1], ll[1][1], len(us))
            hit = np.nonzero(truth(lo_, la_) >= d)[0]
            if len(hit):
                line.append([float(lo_[hit[0]]), float(la_[hit[0]])])
        conts.append({"type": "Feature", "properties": {"valdco": d},
                      "geometry": {"type": "MultiLineString", "coordinates": [line]}})
    return sound, conts


def tile_in(folder, z, x, y):
    """A packed tile's picture (RGB array) from a pack folder, or None"""
    path = os.path.join(folder, str(z), "%d_%d.tdp" % (x // 64, y // 64))
    try:
        with open(path, "rb") as f:
            data = f.read()
    except OSError:
        return None
    if data[:4] != b"TDPK":
        return None
    off, length = struct.unpack_from("<II", data, 32 + ((y % 64) * 64 + (x % 64)) * 8)
    if not length:
        return None
    t = data[off:off + length]
    n = t[0] or 256
    pal = np.array([((c >> 8) & 0xF8, (c >> 3) & 0xFC, (c << 3) & 0xF8)
                    for c in struct.unpack_from("<%dH" % n, t, 1)], dtype=np.uint8)
    idx = np.frombuffer(zlib.decompress(t[1 + 2 * n:]), dtype=np.uint8).reshape(256, 256)
    return pal[idx]


def lined(img, *kinds):
    """How many pixels of a tile are a line of these kinds (sea.FINE and the rest), at its full strength or nearly"""
    table, n = sea.looks(), len(sea.TINTS)
    rows = np.concatenate([table[((k - 1) * sea.STEPS + shade) * n:][:n] for k in kinds for shade in (sea.STEPS - 1, sea.STEPS)])
    want = {sea.packed(c) for c in rows.tolist()}
    px = img.reshape(-1, 3).astype(np.int32)
    return int(np.isin((px[:, 0] & 0xF8) << 8 | (px[:, 1] & 0xFC) << 3 | px[:, 2] >> 3, list(want)).sum())


def near(img, colour, tol=10):
    """How many pixels of a picture are (about) a colour: the T-Deck's 16-bit colours lose the last few bits"""
    return int((np.abs(img.astype(np.int16) - np.array(colour, dtype=np.int16)).max(axis=2) <= tol).sum())


def png(img):
    out = io.BytesIO()
    img.save(out, "PNG")
    return out.getvalue()


def linz_box(layer, query):
    """The box in a request, as LINZ's own server takes it: in the units the layer is kept in, latitude or northing
    first. A box in the others isn't refused, there's just nothing in it. A test of (lon, lat), or None where it names
    a column the layer hasn't got (which is refused)."""
    metres = layer in ss.IN_METRES
    query = unquote(query)
    m = re.search(r"cql_filter=bbox\((\w+),([-\d.,]+)\)", query)
    if m and m.group(1) != ("GEOMETRY" if metres else "shape"):
        return None
    a0, b0, a1, b1 = (float(v) for v in (m.group(2) if m else re.search(r"&bbox=([-\d.,]+)", query).group(1)).split(","))

    def inside(lon, lat):
        b, a = ss.CRS[2193][1](lon, lat) if metres else (lon, lat)
        return bool(a0 <= a <= a1 and b0 <= b <= b1)
    return inside


class Pretend(http.server.BaseHTTPRequestHandler):
    """LINZ's topo tiles, LINZ Basemaps' coastal heights, the LINZ Data Service's names and NIWA's image server,
    all of the made-up coast"""
    counts = {}
    lock = threading.Lock()
    names_down = False
    far_top = 13  # the closest zoom it has its 1:250,000 map at

    def log_message(self, *args):
        pass

    def reply(self, status, body=b"", kind="image/png"):
        self.send_response(status)
        self.send_header("Content-Type", kind)
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    def do_GET(self):
        path, _, query = self.path.partition("?")
        p = path.strip("/").split("/")
        with self.lock:
            self.counts[p[0]] = self.counts.get(p[0], 0) + 1
        try:
            if p[0] == "lds":  # /lds/<a-d>/<key>/<layer>/<z>/<x>/<y>.png
                if p[2] != KEY:
                    return self.reply(403)
                own = 15 if int(p[3]) == bm.LAYER_TOPO50 else 13
                if own == 13 and int(p[4]) > self.far_top:
                    return self.reply(404)
                return self.reply(200, png(topo(int(p[4]), int(p[5]), int(p[6].split(".")[0]), own)))
            if p[0] == "elev":  # /elev/<z>/<x>/<y>.png?api=<key>&pipeline=terrain-rgb
                if "api=%s" % BMKEY not in query:
                    return self.reply(400)
                if "pipeline=terrain-rgb" not in query:
                    return self.reply(404)
                return self.reply(200, png(self.heights(int(p[1]), int(p[2]), int(p[3].split(".")[0]))))
            if p[0] == "wfs":  # /wfs/<key>?typeNames=layer-<n>&...
                if p[1] != KEY or self.names_down:
                    return self.reply(403)
                start = int(re.search(r"startIndex=(\d+)", query).group(1))
                layer = int(re.search(r"layer-(\d+)", query).group(1))
                inside = linz_box(layer, query)
                if inside is None:
                    return self.reply(400)
                feats = []
                if start == 0 and layer == ss.LAYER_GAZETTEER:
                    for name, kind, t, u in (("Lee Reef", "Reef", 905, 770), ("Sample Bay", "Bay", 1500, 330),
                                             ("Inner Passage", "Passage", 850, 300), ("Sample Head", "Point", 1080, -90),
                                             ("Bird Island", "Island", 780, 520), ("Shag Cove", "Cove", 400, 60)):
                        lo_, la_ = M.lonlat(float(t), float(u))
                        feats.append({"type": "Feature", "geometry": {"type": "Point", "coordinates": [lo_, la_]},
                                      "properties": {"name": name, "feat_type": kind, "status": "Official Approved",
                                                     "feat_id": len(feats) + 1}})
                elif start == 0 and layer in (ss.LAYER_SOUNDINGS, ss.LAYER_CONTOURS):
                    feats = chart_features()[0 if layer == ss.LAYER_SOUNDINGS else 1]
                elif start == 0 and layer == ss.LAYER_SEA_NAMES:
                    for name, t, u in (("Lee Reef", 905, 770), ("Charted Rocks", 1400, 700), ("Restricted Area", 900, 400)):
                        lo_, la_ = M.lonlat(float(t), float(u))
                        feats.append({"type": "Feature", "geometry": {"type": "Point", "coordinates": [lo_, la_]},
                                      "properties": {"objnam": name}})
                elif start == 0 and layer in ss.IN_METRES:  # the names its topo maps print, at the size they do
                    own = M.series[1 if layer == ss.LAYER_TOPO50_NAMES else 0]
                    for n in own.names:
                        feats.append({"type": "Feature", "geometry": {"type": "Point", "coordinates": [n.lon, n.lat]},
                                      "properties": {"name": n.text, "desc_code": n.code,
                                                     "size": n.size * own.em / (sp.EM if own.own == 15 else 5 * sp.EM)}})
                    lo_, la_ = M.lonlat(300.0, 300.0)  # and one it doesn't, though it's in the list
                    feats.append({"type": "Feature", "geometry": {"type": "Point", "coordinates": [lo_, la_]},
                                  "properties": {"name": "Unprinted Cove", "desc_code": "BAY", "size": 3.5}})
                    for k in range(30):
                        lo_, la_ = M.lonlat(300.0 + 40 * k, -200.0)
                        feats.append({"type": "Feature", "geometry": {"type": "Point", "coordinates": [lo_, la_]},
                                      "properties": {"name": "Hill %d" % k}})
                elif start == 0 and layer in ss.LAYERS_SURVEYS:  # its own list of its depth surveys: two, of the made-up coast
                    for name, res, t0, t1 in (("Made Up Multibeam 5m Depth Model", 5.0, 0.0, 2000.0),
                                              ("Further Out Multibeam 2m Depth Model (2021)", 2.0, 2000.0, 3500.0)):
                        ring = [list(M.lonlat(t, u)) for t, u in ((t0, 0.0), (t1, 0.0), (t1, 1500.0), (t0, 1500.0), (t0, 0.0))]
                        feats.append({"type": "Feature", "geometry": {"type": "MultiPolygon", "coordinates": [[ring]]},
                                      "properties": {"lds_name": name, "surv_title": "A made-up survey of " + name.split()[0],
                                                     "surf_res": res, "surv_start": "20210301", "surv_end": "20210420"}})
                feats = [f for f in feats if any(inside(*v[:2]) for v in ss.vertices(f))]
                return self.reply(200, json.dumps({"type": "FeatureCollection", "features": feats}).encode(),
                                  "application/json")
            if p[0] == "niwa":
                return self.reply(200, Niwa()(self.path), "image/tiff")
            if p[0] in ("hauraki", "gmrt"):  # one big file each, which may be asked for from where an earlier try stopped
                with open(os.path.join(self.files, p[0] + ".tif"), "rb") as f:
                    body = f.read()
                start = int(re.search(r"bytes=(\d+)-", self.headers.get("Range") or "bytes=0-").group(1))
                with self.lock:
                    self.counts[p[0] + " bytes"] = self.counts.get(p[0] + " bytes", 0) + len(body) - start
                return self.reply(206 if start else 200, body[start:], "image/tiff") if start < len(body) else self.reply(416)
            if p[0] == "tides":
                rows = "".join("%d,Mo,%d,2026,04:00,0.5,10:00,2.1,16:00,0.7,22:10,2.0\n" % (d, m) for m in range(1, 13)
                               for d in range(1, 29))
                return self.reply(200, b"Whitianga\n" + rows.encode(), "text/csv") if p[1] == "2026" else self.reply(404)
            if p[0] == "doc":
                r = [M.lonlat(1200.0, 900.0), M.lonlat(1200.0, 1500.0), M.lonlat(1600.0, 1500.0), M.lonlat(1600.0, 900.0)]
                return self.reply(200, json.dumps({"features": [{"attributes": {"Name": "Pretend Marine Reserve"},
                                                                 "geometry": {"rings": [r]}}]}).encode(), "application/json")
            if p[0] == "arc":  # LINZ's map server: /arc/query?...
                rows = []
                for name, kind, t, u in (("Lee Reef", "Reef", 905, 770), ("Sample Hill", "Hill", 900, -400)):
                    lo_, la_ = M.lonlat(float(t), float(u))
                    rows.append({"attributes": {"Name": name, "Feat_Type": kind, "Status": "Official Approved"},
                                 "geometry": {"x": lo_, "y": la_}})
                return self.reply(200, json.dumps({"features": rows}).encode(), "application/json")
        except Exception:
            return self.reply(500)
        self.reply(404)


Pretend.heights = staticmethod(Heights())


def names_in(pack):
    """names.txt, as {name: [(longitude, latitude, kind, rank, first zoom, last zoom), ...]}, and its names in order"""
    out, order = {}, []
    with open(os.path.join(pack, "names.txt"), encoding="utf-8") as f:
        lines = f.read().split("\n")
    assert lines[0] == "# names 1" and lines[-1] == ""
    for line in lines[1:-1]:
        lat_, lon_, kind, rank, z0, z1, name = line.split("\t")
        out.setdefault(name, []).append((float(lon_), float(lat_), kind, int(rank), int(z0), int(z1)))
        order.append(name)
    return out, order


def main():
    work = tempfile.mkdtemp(prefix="sea-test-")
    try:
        run(work)
        online(work)
    finally:
        shutil.rmtree(work, ignore_errors=True)
    print("%d checks, %d failed" % (checks, fails))
    return 1 if fails else 0


def run(work):
    # ---- the map projections, against values worked out with PROJ --------------------------------------------
    lon = np.array([175.705, 175.7767, 176.25])
    lat = np.array([-36.833, -41.2784, -37.28])
    for epsg, want in ((2193, ((1841231.027, 5920238.058), (1832551.31, 5426618.064), (1888149.921, 5869112.443))),
                       (32760, ((384521.7, 5922870.805), (397551.686, 5429615.577), (433512.93, 5873801.996))),
                       (3994, ((6369454.189, -3318138.092), (6375486.682, -3798115.503),
                               (6415307.865, -3365062.834)))):
        x, y = ss.CRS[epsg][1](lon, lat)
        err = max(max(abs(float(x[i]) - w[0]), abs(float(y[i]) - w[1])) for i, w in enumerate(want))
        check(err < 0.002, "EPSG:%d is within 2 mm of PROJ (%.4f m)" % (epsg, err))
    e, n = ss.CRS[2193][1](lon, lat)
    lo, la = ss.tm_inverse(e, n, *NZTM)
    check(float(np.abs(lo - lon).max()) < 1e-8 and float(np.abs(la - lat).max()) < 1e-8, "NZTM there and back")
    fx, fy = ss.quad_px(np.array([174.7767]), np.array([-41.2784]), 0)
    check(abs(float(fx[0]) - 128.0001) < 0.001 and abs(float(fy[0]) - 128.0) < 0.001,
          "the NZTM2000Quad grid's middle is the Beehive, as LINZ says")

    # ---- Terrain-RGB --------------------------------------------------------------------------------------------
    a = np.zeros((256, 256, 4), dtype=np.uint8)
    hgt = np.linspace(3.0, -3.0, 256)[None, :].repeat(256, axis=0)
    v = np.round((hgt + 10000.0) / 0.1).astype(np.int64)
    a[..., 0], a[..., 1], a[..., 2], a[..., 3] = (v >> 16) & 255, (v >> 8) & 255, v & 255, 255
    a[200:, :] = (1, 134, 160, 255)  # no data: exactly 0.0 m
    h = ss.terrain(Image.fromarray(a))
    check(h is not None and abs(float(h[10, 0]) - 3.0) < 0.06 and abs(float(h[10, 255]) + 3.0) < 0.06,
          "heights come out of a Terrain-RGB tile")
    check(bool(np.isnan(h[230, 100])) and bool(np.isnan(h[230, 10])), "LINZ's exactly-0.0 'nothing here' is nothing")
    zero_col = int(np.argmin(np.abs(hgt[0])))
    check(bool(np.isfinite(h[10, zero_col - 1:zero_col + 2]).all()), "but the beach at 0.0 m is kept")
    a[:] = (1, 134, 160, 255)
    check(ss.terrain(Image.fromarray(a)) is None, "an empty height tile is none")
    a[..., 3] = 0
    check(ss.terrain(Image.fromarray(a)) is None, "nor is a transparent one")

    # ---- GeoTIFF depth models -----------------------------------------------------------------------------------
    data = os.path.join(work, "data")
    os.makedirs(data)
    c_lon, c_lat = M.lonlat(900.0, 500.0)
    ue, un = ss.CRS[32760][1](np.array([c_lon]), np.array([c_lat]))
    ue, un = float(ue[0]), float(un[0])
    # a ship's survey, 5 m, as depths (positive down), UTM 60S: the deeper water only, west of t = 1300
    geotiff(os.path.join(data, "made-up-multibeam-5m-depth-model.tif"), 32760, 5.0,
            (ue - 2200, un - 2200, ue + 2200, un + 2200),
            where=lambda lo_, la_, d: (d > 6.0) & (M._tu(lo_, la_)[2] < 1300))
    ne, nn = ss.CRS[2193][1](np.array([c_lon]), np.array([c_lat]))
    ne, nn = float(ne[0]), float(nn[0])
    # an old LiDAR flight, 2.5 m, as heights (negative down), NZTM, zipped as LINZ sends things
    tif = os.path.join(work, "old-lidar-2.5m.tif")
    geotiff(tif, 2193, 2.5, (ne - 600, nn - 600, ne + 600, nn + 600), depths=False)
    with zipfile.ZipFile(os.path.join(data, "lds-old-bathymetric-lidar-25m-GTiff.zip"), "w") as zf:
        zf.write(tif, "old-bathymetric-lidar-2.5m.tif")
        zf.writestr("readme.txt", "not a picture")
    with open(os.path.join(data, "photo.tif"), "wb") as f:
        Image.new("RGB", (8, 8)).save(f, "TIFF")
    with open(os.path.join(data, "broken.tif"), "wb") as f:
        f.write(b"II*\x00 not really")
    rasters = ss.local_rasters(data, os.path.join(work, "unzipped"), say)
    names = [r.name for r in rasters]
    check(names == ["old-bathymetric-lidar-2.5m.tif", "made-up-multibeam-5m-depth-model.tif"],
          "the depth files are found, the zipped one too; the LiDAR's 2.5 m grid before the ship's 5 m, which hides more than "
          "the ship's survey is the better by (%s)" % names)
    check(sum("left out" in s for s in said) == 2, "a photo and a broken file are left out, and said")
    if len(rasters) == 2:
        old, mb = rasters
        check(mb.epsg == 32760 and abs(mb.cell - 5.0) < 1e-6 and mb.quality == sea.Q_SURVEY, "the survey's grid")
        check(old.epsg == 2193 and abs(old.cell - 2.5) < 1e-6, "the LiDAR's grid")
        lon2, lat2 = sea.tile_lonlat(16, *[int(v) // 256 for v in sea.lonlat_to_px(c_lon, c_lat, 16)])
        q = ss.Query(lon2, lat2)
        got = mb.sample(q)
        want = truth(lon2, lat2)
        ok = np.isfinite(got)
        check(mb.sign == 1.0 and ok.sum() > 20000 and float(np.percentile(np.abs(got - want)[ok], 99)) < 0.3,
              "depths out of a depth model (positive down) match the coast")
        got = old.sample(q)
        ok = np.isfinite(got)
        check(old.sign == -1.0 and ok.sum() > 20000 and float(np.percentile(np.abs(got - want)[ok], 99)) < 0.3,
              "and out of a model of heights (negative down)")
        far = ss.Query(lon2 + 1.0, lat2)
        check(mb.sample(far) is None and not mb.near(far) and mb.near(q), "a file has nothing for a tile it doesn't cover")

    # ---- which survey is the map where two cover the same water: the one that is out by less ---------------------
    good = {n_: ss.how_good(n_, 2.0) for n_ in (
        "lds-bay-of-plenty-multibeam-2m-depth-model-2012-GTiff/bay-of-plenty-multibeam-2m-depth-model-2012.tif",
        "coromandel-peninsula-mercury-bay-and-mercury-islands-multibeam-5m-depth-model-2009.tif",
        "great-mercury-island-bathymetric-lidar-25m-depth-model-2013.tif", "whitianga-harbour-multibeam-1m-depth-model-2013.tif",
        "great-barrier-island-aotea-island-multibeam-1m-depth-model-2008.tif", "bay-of-plenty-multibeam-2m-depth-model-2024.tif",
        "somebody's survey.tif", "lds-auckland-marine-disposal-site-multibeam-5m-depth-model-2008-GTiff/x.tif",
        "auckland-explosives-dumping-ground-multibeam-5m-depth-model-2008.tif")}
    check([v for v in good.values()] == [(0.2, 2012), (0.4, 2009), (0.47, 2013), (0.2, 2013), (0.7, 2008), (0.31, 2024), (0.4, 0),
                                         (0.9, 2008), (0.7, 2008)],
          "how far out each of LINZ's surveys may be is known by its name, and its year (%s)" % list(good.values()))
    names_ = ("lds-bay-of-plenty-multibeam-2m-depth-model-2024-GTiff-JPEG/Bay of Plenty Multibeam 2m Depth Model (2024).tif",
              "Coromandel Multibeam 2m Depth Model (2020).tif", "Whitianga Harbour Bathymetric LiDAR 5m Depth Model (2013).tif",
              "Whitianga Harbour Multibeam 1m Depth Model (2013).tif", "M\u014dt\u012bt\u012b Island Bathymetric LiDAR 2.5m Depth Model (2013).tif",
              "Coromandel Peninsula, Mercury Bay and Mercury Islands Multibeam 5m Depth Model (2009).tif",
              "Bay of Plenty Multibeam 2m Depth Model (2012)-2.tif", "Somewhere Else Multibeam 2m Depth Model (2024).tif")
    check([ss.stated(n_) for n_ in names_] == [0.31, 0.51, 0.47, 0.2, 0.47, 0.4, 0.2, None],
          "by the names the LINZ Data Service gives its files too, long vowels and all (%s)" % [ss.stated(n_) for n_ in names_])
    # and for any other, LINZ's own word comes with the file: its description is in the zip, or beside it
    check([ss.said_of(t) for t in ("Vertical accuracy is +/- 0.2m (95%) Horizontal accuracy is +/- 0.7m (95%)",
                                   "<p>Vertical accuracy is +/- 0.70m (95%)</p>", "Horizontal accuracy is +/- 4.3m (95%)",
                                   "Vertical accuracy is unknown. A 5m grid.", "vertical accuracy of 15 mm")]
          == [0.2, 0.7, None, None, None], "what LINZ says of a survey's depths is read out of its description")
    more_ = os.path.join(work, "data2")
    os.makedirs(more_)
    small_box = (ue - 150, un - 150, ue + 150, un + 150)
    one = os.path.join(work, "one.tif")
    geotiff(one, 32760, 2.0, small_box)
    with zipfile.ZipFile(os.path.join(more_, "lds-somewhere-multibeam-2m-depth-model-2019-GTiff.zip"), "w") as zf:
        zf.write(one, "somewhere-multibeam-2m-depth-model-2019.tif")
        zf.writestr("somewhere-multibeam-2m-depth-model-2019.txt", "Somewhere Multibeam 2m Depth Model (2019)\n\nData comprises "
                    "a gridded depth model.\n\nVertical accuracy is +/- 0.25m (95%) Horizontal accuracy is +/- 3.1m (95%) "
                    "Vertical datum is Approximate Lowest Astronomical Tide.\n")
        zf.writestr("somewhere-multibeam-2m-depth-model-2019.xml", "<abstract>Vertical accuracy is +/- 0.25m (95%)</abstract>")
    with zipfile.ZipFile(os.path.join(more_, "lds-two-minds-multibeam-2m-depth-model-2019-GTiff.zip"), "w") as zf:
        zf.write(one, "two-minds-multibeam-2m-depth-model-2019.tif")
        zf.writestr("a.txt", "Vertical accuracy is +/- 0.2m (95%)")
        zf.writestr("b.txt", "Vertical accuracy is +/- 1.5m (95%)")
    shutil.copy(one, os.path.join(more_, "another-multibeam-2m-depth-model-2019.tif"))
    shutil.copy(one, os.path.join(more_, "third-multibeam-2m-depth-model-2019.tif"))
    with open(os.path.join(more_, "third-multibeam-2m-depth-model-2019.txt"), "w") as f:
        f.write("Vertical accuracy is +/- 0.9m (95%) Vertical datum is Mean Sea Level. More of it.")
    shutil.copy(one, os.path.join(more_, "yonder-multibeam-2m-depth-model-2019.tif"))
    with open(os.path.join(more_, "yonder-multibeam-2m-depth-model-2019.txt"), "w") as f:
        f.write("Vertical accuracy is +/- 1.1m (95%)\nVertical datum: NZVD2016\n")
    del said[:]
    by_name = {r.name.split("-")[0]: r for r in ss.local_rasters(more_, os.path.join(work, "unzipped2"), say)}
    check([(k, r.accuracy, r.sure, r.quality) for k, r in by_name.items()] == [
        ("somewhere", 0.25, True, sea.Q_BEST), ("another", 0.3, False, sea.Q_SURVEY), ("two", 0.3, False, sea.Q_SURVEY),
        ("third", 0.9, True, sea.Q_SURVEY), ("yonder", 1.1, True, sea.Q_SURVEY)],
          "it is read from the zip a file came in, or from the note beside it, and the best is first; half-metre lines only "
          "on LINZ's own word (%s)" % [(k, r.accuracy, r.sure, r.quality) for k, r in by_name.items()])
    check(sum("as LINZ says" in t for t in said) == 3 and sum("what is usual" in t for t in said) == 2,
          "and each file's line says whose figure it is")
    check([ss.datum_of(t) for t in ("Vertical datum is Approximate Lowest Astronomical Tide.", "Vertical datum: NZVD2016",
                                    "vertical datum is Mean Sea Level. Other", "nothing of it")] == ["cd", "nzvd", "Mean Sea Level", None]
          and by_name["yonder"].shift == ss.CD_BELOW_NZVD and by_name["somewhere"].shift == 0.0 == by_name["third"].shift
          and sum("NZVD2016: brought to chart datum" in t for t in said) == 1
          and sum('"Mean Sea Level", which isn\'t chart datum' in t for t in said) == 1,
          "what its depths are measured from is read there too: NZVD2016 is brought to chart datum, anything else is said")
    check(ss.Lidar.rank > 0.2 and ss.Lidar.rank < 0.4 and ss.Lidar.quality == sea.Q_SURVEY,
          "the coastal LiDAR comes after the best ships' surveys and before the older ones")
    # Which survey is used where two have a depth: by how far out a depth read off its grid may be. The Coromandel's own:
    # LINZ's accuracy for each, its grid, its year
    mine = {"Whitianga 1 m": (0.2, 1.0, 2013), "Bay of Plenty 2 m": (0.2, 2.0, 2012), "Bay of Plenty 2 m (2024)": (0.31, 2.0, 2024),
            "Great Mercury LiDAR 2.5 m": (0.47, 2.5, 2013), "Coromandel 2 m (2020)": (0.51, 2.0, 2020),
            "Coromandel 5 m (2009)": (0.4, 5.0, 2009), "Whitianga LiDAR 5 m": (0.47, 5.0, 2013),
            "Great Barrier 1 m": (0.7, 1.0, 2008), "Auckland Disposal 5 m": (0.9, 5.0, 2008)}
    order = sorted(mine, key=lambda k: ss.out_by(mine[k][0], mine[k][1]) - mine[k][2] * 1e-5)
    check(order == list(mine), "a finer survey of about the same accuracy comes first: the Coromandel's 2 m of 2020 before its 5 m "
          "of 2009, and neither before the Bay of Plenty's 2 m, good to 0.2 m (%s)" % order)
    check(ss.out_by(0.3, 2.0) < ss.out_by(0.35, 2.0) and ss.out_by(0.3, 2.0) < ss.out_by(0.3, 5.0) and abs(ss.out_by(0.4, 5.0) - 0.6403) < 1e-4,
          "the more accurate of two on the same grid, and the finer of two as accurate")
    geotiff(os.path.join(work, "coarse.tif"), 32760, 5.0, small_box)
    with zipfile.ZipFile(os.path.join(more_, "lds-coarse-multibeam-5m-depth-model-2009-GTiff.zip"), "w") as zf:
        zf.write(os.path.join(work, "coarse.tif"), "Coarse Multibeam 5m Depth Model (2009).tif")
        zf.writestr("coarse.txt", "Vertical accuracy is +/- 0.4m (95%)")
    with zipfile.ZipFile(os.path.join(more_, "lds-fine-multibeam-2m-depth-model-2020-GTiff.zip"), "w") as zf:
        zf.write(one, "Fine Multibeam 2m Depth Model (2020).tif")
        zf.writestr("fine.txt", "Vertical accuracy is +/- 0.51m (95%)")
    del said[:]
    both = [r.name for r in ss.local_rasters(more_, os.path.join(work, "unzipped3"), say) if r.name.startswith(("Coarse", "Fine"))]
    told = [t for t in said if "the first of these that has one is used" in t]
    check(both == ["Fine Multibeam 2m Depth Model (2020).tif", "Coarse Multibeam 5m Depth Model (2009).tif"] and len(told) == 1
          and told[0].index("Fine Multibeam 2m (2020) (2 m)") < told[0].index("Coarse Multibeam 5m (2009) (5 m)")
          and told[0].index("somewhere-multibeam-2m-2019 (2 m)") < told[0].index("Fine Multibeam 2m (2020) (2 m)"),
          "of two files, the 2 m grid good to 0.51 m is used before the 5 m grid good to 0.4 m, and the order is said (%s)" % (told or both))
    # ---- LINZ's newest surveys are good to 0.31 m: a line every half metre. And what isn't depths is said, not passed over ----
    more3 = os.path.join(work, "data3")
    os.makedirs(more3)
    for name_, acc in (("newest", "0.31"), ("nearly", "0.34")):
        with zipfile.ZipFile(os.path.join(more3, "lds-%s-multibeam-2m-depth-model-2024-GTiff-JPEG.zip" % name_), "w") as zf:
            zf.write(one, "%s Multibeam 2m Depth Model (2024).tif" % name_.capitalize())
            zf.writestr("%s.txt" % name_, "Vertical accuracy is +/- %sm (95%%) Horizontal accuracy is +/- 1m (95%%) Vertical datum is "
                        "Approximate Lowest Astronomical Tide." % acc)
    with zipfile.ZipFile(os.path.join(more3, "lds-pictured-multibeam-2m-depth-model-2024-JPEG.zip"), "w") as zf:
        zf.writestr("Pictured Multibeam 2m Depth Model (2024).jpg", b"\xff\xd8\xff\xe0 a picture")
        zf.writestr("Pictured Multibeam 2m Depth Model (2024).jgw", "2\n0\n0\n-2\n0\n0\n")
        zf.writestr("pictured.txt", "Vertical accuracy is +/- 0.31m (95%)")
    with zipfile.ZipFile(os.path.join(more3, "lds-gridded-multibeam-2m-depth-model-2024-AAIGrid.zip"), "w") as zf:
        zf.writestr("in a folder/gridded.asc", "ncols 2\nnrows 2\n")
    with zipfile.ZipFile(os.path.join(more3, "tropo-deck-sea-floor-map.zip"), "w") as zf:  # the builder's own, kept beside them
        zf.writestr("tropo-deck-sea-floor-map/tools/mappack/build_mappack.py", "print('the builder')")
        zf.writestr("tropo-deck-sea-floor-map/README.md", "# Tropo Deck")
    place = TiffImagePlugin.ImageFileDirectory_v2()
    for tag, kind, v in ((33550, 12, (2.0, 2.0, 0.0)), (33922, 12, (0.0, 0.0, 0.0, float(small_box[0]), float(small_box[3]), 0.0)),
                         (34735, 3, (1, 1, 0, 3, 1024, 0, 1, 1, 1025, 0, 1, 1, 3072, 0, 1, 32760))):
        place[tag] = v
        place.tagtype[tag] = kind
    Image.new("L", (150, 150), 128).save(os.path.join(more3, "grey-multibeam-2m-depth-model-2024.tif"), tiffinfo=place)
    Image.new("RGB", (150, 150), (9, 60, 120)).save(os.path.join(more3, "coloured-multibeam-2m-depth-model-2024.tif"), tiffinfo=place)
    try:
        Image.new("L", (160, 160), 128).save(os.path.join(more3, "squeezed-multibeam-2m-depth-model-2024.tif"), tiffinfo=place,
                                             compression="jpeg")
        squeezed = True
    except Exception:
        squeezed = False  # (a Pillow that can't write one)
    del said[:]
    got3 = {r.name.split()[0]: r for r in ss.local_rasters(more3, os.path.join(work, "unzipped4"), say)}
    text3 = "\n".join(said)
    check(sorted(got3) == ["Nearly", "Newest"] and got3["Newest"].accuracy == 0.31 and got3["Newest"].sure and got3["Newest"].year == 2024
          and got3["Newest"].quality == sea.Q_BEST and got3["Nearly"].quality == sea.Q_SURVEY and abs(ss.BEST - 1.0 / 3.0) < 1e-9,
          "a 2 m survey LINZ gives as good to 0.31 m gets a line every half metre, and one at 0.34 m doesn't; a zip called GTiff-JPEG "
          "with a GeoTIFF in it is read like any other (%s)" % {k: (r.accuracy, r.quality) for k, r in got3.items()})
    check("lds-pictured-multibeam-2m-depth-model-2024-JPEG.zip is left out: it has a JPEG picture in it and no GeoTIFF" in text3
          and "AAIGrid.zip is left out: it has an ASCII grid in it and no GeoTIFF" in text3 and "GeoTIFF as the format" in text3
          and "tropo-deck-sea-floor-map.zip" not in text3,
          "a zip with a picture or another kind of grid in it is said to be left out, and why; one that isn't a map is passed over (%s)" % text3)
    check("grey-multibeam-2m-depth-model-2024.tif is left out: it is a picture (greys from 0 to 255), not a grid of depths" in text3
          and "coloured-multibeam-2m-depth-model-2024.tif is left out: it is a picture (3 bands), not a grid of depths" in text3
          and (not squeezed or "squeezed-multibeam-2m-depth-model-2024.tif is left out: it is a picture kept as JPEG" in text3),
          "and so is a picture called a GeoTIFF: grey, coloured or kept as JPEG (%s)" % text3)
    check(ss.not_geotiff(["a/b.TIF", "a/b.jpg"]) is None and ss.not_geotiff(["x.txt", "y.xml"]) is None
          and ss.not_geotiff(["d/", "d/p.JPG"]) == "a JPEG picture" and ss.not_geotiff([]) is None, "by the endings of what is in it")

    # ---- LINZ's own list of its depth surveys: what it has for the map, and which of it is in the folder ---------------
    import types
    keep_shore, sea.SHORE_M = sea.SHORE_M, 50000.0
    try:
        box_ = ss.bounds_of(ss.AREAS, ss.WEST)
        reach, drawn = ss.rough_reach(ss.AREAS, ss.WEST, box_)

        def sq(lon0, lat0, lon1, lat1, turned=False):
            ring = [(lon0, lat0), (lon1, lat0), (lon1, lat1), (lon0, lat1), (lon0, lat0)]
            return [[b_, a_] if turned else [a_, b_] for a_, b_ in ring]

        def at(lon, lat):
            return bool((drawn([sq(lon - 0.006, lat - 0.005, lon + 0.006, lat + 0.005)]) & reach).any())
        check(abs(reach.shape[0] * 0.25 - (box_[3] - box_[1]) * 110.95) < 1.0 and at(176.26, -37.29) and at(176.17, -37.63)
              and at(175.77, -36.43) and at(176.42, -37.63) and not at(175.45, -36.90) and not at(176.26, -37.85)
              and not at(176.85, -36.00),
              "roughly where the map goes: Mayor Island, Tauranga's entrance and Motiti (within 50 km of it), Cuvier; not the "
              "Firth of Thames, west of its line, nor further than 50 km from any of its coast")

        def model(name, title, res, *squares, surface="", holes=(), turned=False, years=("20120101", "20130321"), kind="MultiPolygon"):
            polys = [[sq(*q, turned=turned)] + [sq(*h_, turned=turned) for h_ in (holes if k == 0 else ())] for k, q in enumerate(squares)]
            return {"type": "Feature", "geometry": {"type": kind, "coordinates": polys if kind == "MultiPolygon" else polys[0]},
                    "properties": {"lds_name": name, "surv_title": title, "surf_res": res, "surf_name": surface, "surv_start": years[0],
                                   "surv_end": years[1], "sound_tech": "found by multi-beam"}}
        listed = [
            model("Bay of Plenty Multibeam 2m Depth Model (2012)", "HYD2012/13-04 - Bay of Plenty (HS39)", 2.0, (176.15, -37.40, 176.38, -37.17)),
            # in two pieces, one of them off Whakatane and outside the map; its corners given latitude first, as LINZ gives them
            model("Bay of Plenty Multibeam 2m Depth Model (2024)", "HS79 - Bay of Plenty areas", 2.0, (176.10, -37.75, 176.50, -37.55),
                  (176.90, -37.95, 177.10, -37.85), turned=True, years=("20241105", "20250314")),
            model("Coromandel Multibeam 2m Depth Model (2020)", "HS71 - Coromandel", 2.0, (175.85, -37.05, 176.15, -36.90), kind="Polygon",
                  years=("20201001", "20210301")),
            model("", "HS71 - Coromandel", 1.0, (176.03, -36.99, 176.10, -36.94), surface="HS71_Aldermen_1m", years=("20201001", "20210301")),
            model("", "HS71 - Coromandel", 8.0, (175.85, -37.05, 176.15, -36.90), surface="HS71_All_8m", years=("20201001", "20210301")),
            model("Great Barrier Island (Aotea Island) Multibeam 1m Depth Model (2008)", "", 1.0, (175.45, -36.30, 175.60, -36.10),
                  years=("20080101", "20080601")),
            model("Great Barrier Island (Aotea Island) Multibeam 5m Depth Model (2008)", "", 5.0, (175.45, -36.30, 175.60, -36.10),
                  years=("20080101", "20080601")),
            model("T\u0101maki Strait Multibeam 1m Depth Model (2016)", "HS50", 1.0, (175.00, -36.95, 175.20, -36.80)),
            # three places of one trial, as LINZ's are: Motiti's name with its long vowels left out, as its list has some
            model("M't't' Island Bathymetric LiDAR 2.5m Depth Model (2013)", "MSAP LiDAR Trial", 2.5, (176.38, -37.66, 176.46, -37.60),
                  years=("20130507", "20130510")),
            model("Whitianga Harbour Bathymetric LiDAR 5m Depth Model (2013)", "MSAP LiDAR Trial", 5.0, (175.68, -36.88, 175.78, -36.80),
                  years=("20130511", "20130524")),
            # one far bigger than the map, with no corner in it, and a hole in it over Cuvier
            model("Shipping Lane 1 Multibeam 20m Depth Model (1999)", "HS6/HS15 - Shipping Lane 1", 20.0, (170.0, -40.0, 179.5, -33.0),
                  holes=((175.70, -36.50, 175.85, -36.38),), years=("19991006", "20040908")),
            model("A Sliver Multibeam 2m Depth Model (2019)", "HS99", 2.0, (176.000, -37.200, 176.004, -37.196)),
        ]
        found = ss.linz_surveys(listed, reach, drawn)
        by = {s_["name"] or s_["surface"]: s_ for s_ in found}
        whole = reach.sum() * 0.25 ** 2
        check(found[0]["name"].startswith("Shipping Lane 1") and abs(by["Shipping Lane 1 Multibeam 20m Depth Model (1999)"]["km2"]
                                                                    - (whole - 0.15 * 88.9 * 0.12 * 110.95)) < 12.0
              and "T\u0101maki Strait Multibeam 1m Depth Model (2016)" not in by and "A Sliver Multibeam 2m Depth Model (2019)" not in by
              and 505 < by["Bay of Plenty Multibeam 2m Depth Model (2012)"]["km2"] < 545
              and 770 < by["Bay of Plenty Multibeam 2m Depth Model (2024)"]["km2"] < 825
              and by["Bay of Plenty Multibeam 2m Depth Model (2024)"]["years"] == (2024, 2025)
              and 32 < by["HS71_Aldermen_1m"]["km2"] < 41 and by["HS71_Aldermen_1m"]["cell"] == 1.0,
              "LINZ's list: each model's water inside the map, the most first; one bigger than the map counts, less its hole; one in "
              "the Gulf or with only a sliver in the map doesn't (%s)" % [(s_["name"] or s_["surface"], round(s_["km2"])) for s_ in found])
        mine_ = [types.SimpleNamespace(label=l_, cell=c_) for l_, c_ in (
            ("lds-bay-of-plenty-multibeam-2m-depth-model-2012-GTiff/Bay of Plenty Multibeam 2m Depth Model (2012)-2.tif", 2.0),
            ("lds-coromandel-multibeam-2m-depth-model-2020-GTiff/Coromandel Multibeam 2m Depth Model (2020).tif", 2.0),
            ("lds-coromandel-peninsula-mercury-bay-and-mercury-islands-multibeam-5m-depth-model-2009-GTiff/Coromandel Peninsula, "
             "Mercury Bay and Mercury Islands Multibeam 5m Depth Model (2009).tif", 5.0),
            ("lds-great-barrier-island-aotea-island-multibeam-1m-depth-model-2008-GTiff/Great Barrier Island (Aotea Island) Multibeam "
             "1m Depth Model (2008).tif", 1.0),
            ("sea-data/M\u014dt\u012bt\u012b Island Bathymetric LiDAR 2.5m Depth Model (2013).tif", 2.5),
            ("lds-whitianga-harbour-multibeam-1m-depth-model-2013-GTiff/Whitianga Harbour Multibeam 1m Depth Model (2013).tif", 1.0))]
        del said[:]
        here, there, held = ss.say_surveys(found, mine_, "C:\\sea-data", say)
        text4 = "\n".join(said)
        check([s_["name"] for s_ in here] == ["Bay of Plenty Multibeam 2m Depth Model (2012)", "Coromandel Multibeam 2m Depth Model (2020)",
                                              "Great Barrier Island (Aotea Island) Multibeam 1m Depth Model (2008)",
                                              "M't't' Island Bathymetric LiDAR 2.5m Depth Model (2013)"],
              "which of them are in the folder is told by each file's name: its place, its year and its grid, with or without the "
              "long vowels (%s)" % [s_["name"] for s_ in here])
        check([s_["name"] for s_ in there] == ["Shipping Lane 1 Multibeam 20m Depth Model (1999)", "Bay of Plenty Multibeam 2m Depth Model (2024)",
                                               "Whitianga Harbour Bathymetric LiDAR 5m Depth Model (2013)"],
              "the ones to download are the rest: the Bay of Plenty's of 2024 though the one of 2012 is there, the laser survey of "
              "Whitianga though the ship's is there and another place of the same trial is; not Great Barrier's 5 m grid, with "
              "its 1 m grid in the folder (%s)" % [s_["name"] for s_ in there])
        check([s_["surface"] for s_ in held] == ["HS71_Aldermen_1m"],
              "of what LINZ holds and hasn't put up, only what is finer than anything to be had of the same water (%s)"
              % [s_["surface"] for s_ in held])
        check("has 8 depth models with water in this map" in text4 and "  In your folder:" in text4
              and "NOT in your folder, and free to download (https://data.linz.govt.nz/data/category/hydrographic-maritime/bathymetric-"
                  "surfaces/: find it by its name, Export, GeoTIFF; then put the zip in C:\\sea-data as it comes):" in text4
              and "    Bay of Plenty Multibeam 2m Depth Model (2024): a 2 m grid, surveyed 2024 to 2025, about " in text4
              and "Ask hydro@linz.govt.nz for them by these names (subject: Hydro Bathy Data):" in text4
              and "    HS71 - Coromandel, its model HS71_Aldermen_1m: a 1 m grid, surveyed 2020 to 2021, about " in text4, "and it is all said (%s)" % text4)
        del said[:]
        all_here = ss.say_surveys([s_ for s_ in found if s_ in here], mine_, None, say)
        check(all_here[1] == [] and "Every one LINZ has put up for download is in your folder." in "\n".join(said), "and so is having them all")
        check(ss.own_words("M't't' Island Bathymetric LiDAR 2.5m Depth Model (2013)") == ss.own_words("M\u014dt\u012bt\u012b Island "
              "Bathymetric LiDAR 2.5m Depth Model (2013)") == (2013, frozenset(("mtt", "ldr")))
              and not ss.is_model(mine_[0], "Bay of Plenty Multibeam 2m Depth Model (2024)", 2.0)
              and not ss.is_model(mine_[2], "Coromandel Multibeam 2m Depth Model (2020)", 2.0)
              and not ss.is_model(mine_[5], "Whitianga Harbour Bathymetric LiDAR 5m Depth Model (2013)", 5.0)
              and not ss.is_model(mine_[0], "Bay of Islands Multibeam 2m Depth Model (2012)", 2.0)
              and ss.own_words("Bay of Islands Multibeam 2m Depth Model (2013)") == (2013, frozenset(("by", "slnds", "mltbm")))
              and ss.own_words("Great Barrier Island (Aotea Island) Multibeam 1m Depth Model (2008)")
              == (2008, frozenset(("grt", "brrr", "t", "mltbm")))
              and not ss.is_model(mine_[0], "Multibeam 2m Depth Model (2012)", 2.0),
              "a file isn't taken for another year's survey of the same place, the same place's other kind of survey, or another place's")

        # asking LINZ for them: shapes that touch a box, whichever way round it wants the box
        def asked(answers):
            urls = []

            def ask(url):
                urls.append(unquote(url))
                return answers(urls[-1])
            return ss.Wfs(ask, "k", lambda s_: None), urls
        body = json.dumps({"features": listed[:2]}).encode()
        wfs_, urls = asked(lambda u: (200, body if "&bbox=175." in u else b'{"features": []}', None))
        got_ = wfs_.touching(122710, box_)
        check(len(got_) == 2 and len(urls) == 2 and "&bbox=-3" in urls[0] and "layer-122710" in urls[0],
              "the list is asked for the map's box, latitude first and then the other way round (%s)" % len(urls))
        wfs_, urls = asked(lambda u: (400, b"", None))
        try:
            wfs_.touching(122710, box_)
            why_ = None
        except ss.Nothing:
            why_ = "nothing"
        except ss.NotUsable as e:
            why_ = str(e)
        check(why_ == "HTTP 400" and len(urls) == 5, "and a refusal is told from an empty answer (%s, %d)" % (why_, len(urls)))
        wfs_, urls = asked(lambda u: (200, b'{"features": []}', None))
        try:
            wfs_.touching(122710, box_)
            why_ = None
        except ss.Nothing:
            why_ = "nothing"
        except ss.NotUsable as e:
            why_ = str(e)
        check(why_ == "nothing", "(%s)" % why_)
        # the whole of it, from a list that comes, one that comes from its other layer only, one that doesn't, and one that is odd
        del said[:]
        wfs_, urls = asked(lambda u: (200, json.dumps({"features": listed}).encode(), None) if "&bbox=-3" in u else (200, b'{"features": []}', None))
        out_ = ss.list_surveys(wfs_, ss.AREAS, ss.WEST, mine_, "C:\\sea-data", say)
        check(out_ is not None and [s_["name"] for s_ in out_[1]][1] == "Bay of Plenty Multibeam 2m Depth Model (2024)" and len(urls) == 1,
              "asked once, and said")
        del said[:]
        wfs_, urls = asked(lambda u: (403, b"", None) if "layer-122710" in u else (200, json.dumps({"features": listed}).encode(), None))
        out_ = ss.list_surveys(wfs_, ss.AREAS, ss.WEST, mine_, None, say)
        check(out_ is not None and len(out_[0]) == 4 and "put the zip in the --sea-data folder" in "\n".join(said),
              "its older layer is asked where the newer one is refused")
        del said[:]
        wfs_, urls = asked(lambda u: (403, b"", None))
        check(ss.list_surveys(wfs_, ss.AREAS, ss.WEST, mine_, None, say) is None and len(said) == 1
              and "didn't come (HTTP 403)" in said[0] and "Nothing else depends on it" in said[0], "a list that doesn't come is one line (%s)" % said)
        del said[:]

        def down(u):
            raise OSError("no answer")
        wfs_, urls = asked(down)
        check(ss.list_surveys(wfs_, ss.AREAS, ss.WEST, mine_, None, say) is None and len(urls) == 3 and len(said) == 1
              and "didn't come (OSError)" in said[0], "a LINZ that doesn't answer is asked three times and no more (%d, %s)" % (len(urls), said))
        wfs_, urls = asked(lambda u: (503, b"", None))
        try:
            wfs_.touching(122710, box_)
            why_ = None
        except ss.NotUsable as e:
            why_ = str(e)
        check(why_ == "HTTP 503" and len(urls) == 3, "nor is one that is out of order asked every other way (%s, %d)" % (why_, len(urls)))
        del said[:]
        wfs_, urls = asked(lambda u: (200, json.dumps({"features": [{"geometry": {"type": "MultiPolygon", "coordinates": [[[["a", "b"]]]]},
                                                                      "properties": None}, 7, {"geometry": None}]}).encode(), None))
        odd = ss.list_surveys(wfs_, ss.AREAS, ss.WEST, mine_, None, say)
        check((odd is None and len(said) == 1 and "couldn't be read" in said[0]) or (odd == ([], [], []) and "none came" in said[-1]),
              "and an odd one stops nothing (%s)" % said)
    finally:
        sea.SHORE_M = keep_shore

    step = np.zeros((8, 8), np.float32)
    step[:, 4:] = 10.0
    fx, fy = np.meshgrid(np.linspace(1.0, 6.0, 80), np.linspace(1.0, 6.0, 80))
    between = ss.cubic(step, fx, fy)
    smooth_ = ss.cubic(np.add.outer(np.arange(8.0), np.arange(8.0) ** 2).astype(np.float32), fx, fy)
    check(float(between.min()) >= -1e-4 and float(between.max()) <= 10.0001 and abs(float(smooth_[40, 40]) - (fy[40, 40] + fx[40, 40] ** 2)) < 0.3,
          "between a grid's values the depth is on a smooth curve, and never past the values round it")
    import sea_join
    rng = np.random.default_rng(3)
    noisy = (20.0 + np.add.outer(np.arange(120.0), np.arange(120.0)) * 0.02 + rng.normal(0, 0.3, (120, 120))).astype(np.float32)
    even = sea_join.smooth(noisy, np.ones(noisy.shape, bool), 5, 0.1)
    check(float(np.abs(even - noisy).max()) <= 0.1001 and float(np.abs(np.diff(even, axis=1)).mean()) < float(np.abs(np.diff(noisy, axis=1)).mean()),
          "the depths the lines are drawn through are no more than 0.1 m from the survey's")

    # ---- where two sources meet: the poorer is brought to the better, over the sea floor and by nothing else --------
    class Rule:
        """A made-up source: its depths by a rule of the metres east of a place"""
        lon0, lat0 = 175.8, -36.8

        def __init__(self, name, fine, quality, rule):
            self.name, self.fine, self.quality, self.join, self.rule = name, fine, quality, ss.JOIN[quality], rule

        def near(self, q):
            return True

        def sample(self, q):
            return self.rule((q.lon - self.lon0) * 111320.0 * math.cos(math.radians(self.lat0))).astype(np.float32)

    def ship(e):  # a survey of the water to the west; and of a headland a kilometre east, 30 m high, with no water round it
        return np.where(e < 0.0, 10.0 + 0.002 * e, np.where((e > 1000.0) & (e < 1300.0), -30.0, np.nan))

    def coarse(e):  # a grid of it all, 1.5 m too deep, with 2 m of water where the headland is
        return np.where((e > 1000.0) & (e < 1300.0), 2.0, 11.5 + 0.002 * e)
    joins = sea_join.Joins([Rule("ship", True, sea.Q_SURVEY, ship), Rule("grid", False, sea.Q_GRID, coarse)], ss.Query,
                           156543.03392 / (1 << sea_join.Joins.Z) * math.cos(math.radians(Rule.lat0)))
    east = np.array([[-300.0, 20.0, 200.0, 800.0, 940.0, 1360.0]])
    moved = joins.at(Rule.lon0 + east / (111320.0 * math.cos(math.radians(Rule.lat0))), np.full(east.shape, Rule.lat0))
    moved = np.broadcast_to(moved.get(1, 0.0), east.shape)[0]
    check(set(joins.at(Rule.lon0 + east / 89000.0, np.full(east.shape, Rule.lat0))) == {1},
          "where a survey and a grid meet only the grid is moved")
    check(abs(moved[0] + 1.5) < 0.05 and abs(moved[1] + 1.5) < 0.2 and -1.2 < moved[2] < -0.2 and abs(moved[3]) < 0.02,
          "by all they differ at the join, less with the distance, and not at all past 600 m (%s)" % np.round(moved, 2))
    check(abs(moved[4]) < 0.02 and abs(moved[5]) < 0.02,
          "what the two say of the land moves nothing: the water beside a headland stays as deep as it was (%s)"
          % np.round(moved[4:], 2))
    n_, m_, tot = joins.steps[("ship", "grid")]
    check(abs(m_ / n_ + 1.5) < 0.01, "and how far apart they were is counted over the sea floor alone (%.2f m)" % (m_ / n_))
    # the same to the pixel, where a survey is laid over what is under it
    import types
    lon_, lat_ = sea.tile_lonlat(16, 64700, 40100, sea.PAD)
    cols = np.broadcast_to(np.arange(lon_.shape[1]), lon_.shape)
    rows_ = np.broadcast_to(np.arange(lon_.shape[0])[:, None], lon_.shape)
    cliff = types.SimpleNamespace(quality=sea.Q_SURVEY, sample=lambda q: np.where(
        cols < 100, np.where(rows_ < 150, -30.0, 8.0), np.nan).astype(np.float32))  # a cliff, and below it water of 8 m
    me = types.SimpleNamespace(surveys=[(0, cliff)], joins=types.SimpleNamespace(at=lambda lo, la: {}), EDGE=ss.Coast.EDGE)
    under = np.where((cols < 100) & (rows_ < 150), 2.0, 5.0).astype(np.float32)  # (a grid: the cliff's cells are water in it)
    got, how = ss.Coast.with_surveys(me, lon_, lat_, under, np.full(under.shape, sea.Q_GRID, np.uint8))
    check(abs(float(got[60, 104]) - 5.0) < 0.02 and float(got[60, 50]) == -30.0 and float(got[220, 50]) == 8.0,
          "beside a cliff the water is what it was (%.2f m), and the survey is itself" % got[60, 104])
    check(5.5 < float(got[220, 102]) <= 8.01 and abs(float(got[220, 130]) - 5.0) < 0.05 and how[220, 102] == sea.Q_GRID,
          "beside its water what is under it comes up to it, over a few pixels (%.2f m)" % got[220, 102])
    kept_ = sea.Depths(os.path.join(work, "cm"))
    deep_ = (rng.random((256, 256)) * 3000.0).astype(np.float32)
    kept_.put(16, 1, 2, deep_, np.full((256, 256), sea.Q_SURVEY, np.uint8), np.ones((256, 256), bool))
    kept_.mem.clear()
    check(float(np.abs(kept_.get(16, 1, 2)[0] - deep_).max()) < 0.006, "depths are kept to the centimetre, to 3 km down")

    # ---- NIWA's grid --------------------------------------------------------------------------------------------
    niwa_get = Niwa()
    niwa = ss.NiwaGrid(niwa_get, os.path.join(work, "niwa"), say, box=(175.0, -40.0, 176.0, -39.0))
    lon2, lat2 = sea.tile_lonlat(16, *[int(v) // 256 for v in sea.lonlat_to_px(*M.lonlat(1900.0, 700.0), 16)])
    got = niwa.sample(ss.Query(lon2, lat2))
    want = truth(lon2, lat2)
    check(got is not None and not np.isnan(got).any() and float(np.median(np.abs(got - want))) < 0.2
          and float(np.percentile(np.abs(got - want), 95)) < 1.0, "NIWA's 25 m grid gives the depths, coarsely")
    check(len(niwa_get.urls) == 1 and "rasterFunction" in unquote(niwa_get.urls[0]) and "F32" in niwa_get.urls[0],
          "asked for as plain numbers, not NIWA's colour picture")
    niwa2 = ss.NiwaGrid(Niwa(), os.path.join(work, "niwa"), say, box=(175.0, -40.0, 176.0, -39.0))
    niwa2.sample(ss.Query(lon2, lat2))
    check(not niwa2.get.urls, "a square of the grid is kept on the PC and not asked for twice")
    check(niwa.sample(ss.Query(lon2 + 3.0, lat2)) is None, "nothing outside what the grid covers")
    down = Niwa()
    down.down = True
    niwa3 = ss.NiwaGrid(down, os.path.join(work, "niwa-down"), say, box=(175.0, -40.0, 176.0, -39.0))
    check(niwa3.sample(ss.Query(lon2, lat2)) is None and any("didn't come" in s for s in said),
          "NIWA not answering is said, and the map goes on without it")

    # ---- LINZ's chart soundings and contours, with the depths between them worked out ------------------------------
    sound, conts = chart_features()
    known = ss.chart_points(sound, conts)
    check(len(known) > 1000 and 0 < known[:, 2].min() and known[:, 2].max() < 80, "the chart's depths are read (%d)"
          % len(known))
    by_field = [{"properties": {"DEPTH": 7.5}, "geometry": {"type": "Point", "coordinates": [175.6, -39.2]}}]
    check(ss.chart_points(by_field, []).tolist() == [[175.6, -39.2, 7.5, 1.0]], "a depth given as a field is read too")
    v = np.zeros((40, 40), dtype=np.float32)
    k = np.zeros((40, 40), dtype=bool)
    v[:, 39], k[:, 0], k[:, 39] = 39.0, True, True
    slope = ss.fill_between(v, k)
    check(float(np.abs(slope[20] - np.arange(40)).max()) < 1.0, "between a 0 m and a 39 m line the depths run evenly")

    def dry(lo_, la_):
        return truth(lo_, la_) < -2.0
    chart = ss.Chart(lambda: known, (175.50, -39.26, 175.66, -39.14), dry, say)
    errs = []
    for t, u in ((300, 500), (900, 300), (1900, 700), (2400, 1200), (1200, 1600)):
        lon2, lat2 = sea.tile_lonlat(16, *[int(c) // 256 for c in sea.lonlat_to_px(*M.lonlat(float(t), float(u)), 16)])
        got, want = chart.sample(ss.Query(lon2, lat2)), truth(lon2, lat2)
        ok = np.isfinite(got) & (want > 1.0) & (want < 40.0)
        errs.append(np.abs(got - want)[ok])
    errs = np.concatenate(errs)
    check(len(errs) > 200000 and float(np.median(errs)) < 0.8 and float(np.percentile(errs, 90)) < 4.0,
          "the depths between them follow the coast (median %.2f m, 90%% within %.2f m)"
          % (np.median(errs), np.percentile(errs, 90)))
    flat = np.full((288, 288), 12.0, dtype=np.float32)
    good, everywhere = np.full((288, 288), sea.Q_ESTIMATE, dtype=np.uint8), np.ones((288, 288), dtype=bool)
    blank = np.empty((256, 256, 3), dtype=np.uint8)
    blank[:] = bm.SEA
    n_sea, n_land = (near(sea.draw_tile(blank, flat, good, everywhere, 15, 0, 0, at_sea=lambda wx, wy, k=k: k),
                          sea.SOUNDING_EST) for k in (True, False))
    check(n_sea > 100 and n_land == 0, "no spot depth is printed on land (%d, %d)" % (n_sea, n_land))
    check(chart.quality == sea.Q_ESTIMATE, "and count as an estimate: broken contours, 5 m at the closest")
    # a pinnacle found by one sounding keeps its depth, and a slope's contour isn't drawn in steps
    pin = np.array([M.lonlat(1000.0, 1000.0) + (4.0, 1.0)])
    peak = ss.Chart(lambda: np.concatenate([known, pin]), (175.50, -39.26, 175.66, -39.14), dry, say)
    lo_, la_ = np.array([[pin[0, 0]]]), np.array([[pin[0, 1]]])
    peak.sample(ss.Query(lo_, la_))
    check(float(np.nanmin(peak.grid[ss.grow(np.abs(peak.grid - 4.0) < 1e-3, 0)])) == 4.0
          and float(peak.sample(ss.Query(lo_, la_))[0, 0]) < 14.0, "one shallow sounding in deep water isn't smoothed away")
    lo_, la_ = M.lonlat(780.0, 520.0)  # the middle of Bird Island
    check(bool(np.isnan(chart.sample(ss.Query(np.array([[lo_]]), np.array([[la_]]))))[0, 0]),
          "there is no sea floor in the middle of an island")
    lon2, lat2 = sea.tile_lonlat(13, *[int(c) // 256 for c in sea.lonlat_to_px(*M.lonlat(1000.0, 7000.0), 13)])
    got = chart.sample(ss.Query(lon2, lat2))
    ue_ = M._tu(lon2, lat2)[3]
    check(bool(np.isnan(got[ue_ > 5200]).all()), "nothing is guessed at far from every depth on the chart")

    def nothing():
        raise ss.NotUsable("HTTP 403")
    none = ss.Chart(nothing, (175.50, -39.26, 175.66, -39.14), dry, say)
    check(none.sample(ss.Query(lon2, lat2)) is None and any("chart soundings didn't come (HTTP 403)" in s for s in said),
          "the charts not coming is said, and the map goes on without them")

    # ---- areas closed to fishing ----------------------------------------------------------------------------------
    def ring(t0, u0, t1, u1, way=1):
        r = [M.lonlat(t0, u0), M.lonlat(t0, u1), M.lonlat(t1, u1), M.lonlat(t1, u0)]
        turn = sum(a_[0] * b_[1] - b_[0] * a_[1] for a_, b_ in zip(r, r[1:] + r[:1]))
        return r if (turn < 0) == (way > 0) else r[::-1]

    def poly(name, *rings, **more):
        return {"properties": dict({"Name": name}, **more), "geometry": {"type": "Polygon", "coordinates": list(rings)}}
    got = ss.closed_from_features([
        poly("North High Protection Area", ring(600., 700., 1600., 2600.), ring(900., 900., 1100., 1100., -1)),
        poly("Muddy Seafloor Protection Area", ring(0., 700., 300., 900.)),
        poly("Taiapure", ring(0., 700., 300., 900.)),
        poly("Te Hei", ring(2000., 100., 2300., 400.), Type="Marine Reserve")])
    check([c.name for c in got] == ["North High Protection Area", "Te Hei"],
          "marine reserves and high protection areas, and nothing where fishing is allowed (%s)" % [c.name for c in got])
    check(len(got[0].outer) == 1 and len(got[0].holes) == 1, "an outline and the island in it are told apart")

    def at(c, t, u, z=16):
        wx, wy = (int(v_) for v_ in sea.lonlat_to_px(*M.lonlat(float(t), float(u)), z))
        m_ = sea.closed_masks([c], z, wx // 256, wy // 256)
        return m_ is not None and bool(m_[0][wy % 256, wx % 256])
    check(at(got[0], 700, 800) and at(got[0], 1500, 2500) and not at(got[0], 500, 800) and not at(got[0], 1000, 1000),
          "what's inside is inside, and the island isn't")
    gpx = ("<?xml version='1.0'?><gpx xmlns='http://www.topografix.com/GPX/1/1'><metadata><name>All</name></metadata>"
           + "".join("<%s><name>%s</name>%s%s%s</%s>" % (k_, n_, "<trkseg>" if k_ == "trk" else "", "".join(
               "<%spt lat='%.7f' lon='%.7f'/>" % (k_, p_[1], p_[0]) for p_ in r_), "</trkseg>" if k_ == "trk" else "", k_)
               for k_, n_, r_ in (("trk", "South High Protection Area", ring(2600., 200., 3000., 900.)),
                                  ("rte", "Hei Cathedral Marine Reserve", ring(-900., 200., -600., 500.)),
                                  ("trk", "Bay SPA", ring(0., 0., 9., 9.)))) + "</gpx>").encode()
    from_gpx = ss.closed_from_gpx(gpx)
    check([c.name for c in from_gpx] == ["South High Protection Area", "Hei Cathedral Marine Reserve"],
          "tracks and routes in DOC's GPX are outlines")
    box = (175.50, -39.26, 175.66, -39.14)
    check(len(ss.add_closed(list(got), got + from_gpx, box)) == 4, "an area from two places is one area")
    check(len(ss.add_closed([], got, (170.0, -40.0, 171.0, -39.5))) == 0, "an area on another coast is left out")
    keep_here, ss.CLOSED_HERE = ss.CLOSED_HERE, (("The North", (("north",),)), ("The South", (("south",),)))
    kept = os.path.join(work, "closed.json")

    def doc(north, gpx_ok):
        def ask(url):
            if "/query" in url and north:
                return 200, json.dumps({"features": [{"attributes": {"Name": "North High Protection Area"}, "geometry": {
                    "rings": [ring(600., 700., 1600., 2600.)]}}]}).encode(), None
            if url == ss.DOC_GPX and gpx_ok:
                return 200, gpx, None
            return 403, b"", None
        return ask
    del said[:]
    have, note = ss.get_closed(doc(True, False), lambda s: None, box, None, kept, say)
    check(len(have) == 1 and "WARNING" in note and "The South" in note and any(
        "NOT ON THIS MAP" in s and "The South" in s and "The North" not in s for s in said),
        "a closed area that didn't come is said, loudly, and written in the pack")
    have, note = ss.get_closed(doc(True, True), lambda s: None, box, None, kept, say)
    check(len(have) == 3 and "WARNING" not in note, "what DOC's map server hasn't, its GPX file gives")
    del said[:]
    have, note = ss.get_closed(doc(False, False), lambda s: None, box, None, kept, say)
    check(len(have) == 3 and any("earlier run" in s for s in said), "with DOC not answering, the last run's copy, and said so")
    os.makedirs(os.path.join(work, "gpx"))
    with open(os.path.join(work, "gpx", "doc.gpx"), "wb") as f:
        f.write(gpx)
    have, note = ss.get_closed(doc(True, False), lambda s: None, box, os.path.join(work, "gpx"), kept + "x", say)
    check(len(have) == 3 and "WARNING" not in note, "a GPX file saved by hand does as well")
    ss.CLOSED_HERE = keep_here
    real_names = ("Aldermen Islands / Te Ruamahua (north) High Protection Area", "Slipper Island / Whakahau High Protection "
                  "Area", "Aldermen Islands / Te Ruamahua (south) High Protection Area",
                  "Te Whanganui-o-Hei / Cathedral Cove Extension Marine Reserve", "T\u016bhua (Mayor Island) Marine Reserve")
    check(ss.missing_closed([sea.Closed(n_, [ring(0., 0., 9., 9.)]) for n_ in real_names], ss.CLOSED_HERE) == []
          and len(ss.missing_closed([], ss.CLOSED_HERE)) == 5, "the real areas are known by their real names")

    # ---- sounder logs, and the tide taken off them ------------------------------------------------------------------
    import datetime
    D = datetime.datetime
    check([ss.nz_offset(D(*v)) for v in ((2026, 1, 1), (2026, 4, 4), (2026, 4, 5), (2026, 7, 1), (2026, 9, 26),
                                         (2026, 9, 27), (2026, 12, 23))] == [13, 13, 12, 12, 12, 13, 13],
          "New Zealand's daylight time comes and goes on the right Sundays")
    noon = 1798070400.0  # 2026-12-24 00:00 UTC, 1 pm in New Zealand
    check(all(ss.when(v) == noon for v in ("2026-12-24T00:00:00Z", "2026-12-24 13:00:00", "24/12/2026 13:00",
                                           "2026-12-24T13:00:00+13:00", "1798070400", "1798070400000"))
          and ss.when("lunch") is None, "times as logs write them")
    table = ("Whitianga,36 50 S,175 42 E,,,\n,,,\n24,Th,12,2026,04:00,0.5,10:00,2.1,16:00,0.7,22:10,2.0\n"
             "25,Fr,12,2026,04:50,0.4,10:55,2.2,,,,\n")
    tides = ss.tide_rows(table)
    check(len(tides) == 6 and tides[1] == (noon - 3 * 3600, 2.1), "LINZ's tide table is read, in UTC (%s)" % tides[:2])
    check(abs(ss.tide_at(tides, noon - 3 * 3600) - 2.1) < 1e-6 and abs(ss.tide_at(tides, noon) - 1.4) < 1e-6
          and ss.tide_at(tides, noon + 9e6) is None, "and the tide between high and low follows LINZ's own rule")

    def boat(gap, noise=0.0, t0=noon):
        """Runs along the shore, gap metres apart, a sounding every 5 m and 2 s; what the sounder says at the tide"""
        rows, t = [], t0
        for u in np.arange(600.0, 800.0, gap):
            for k in range(0, 300, 5):
                lo_, la_ = M.lonlat(300.0 + k, float(u))
                rows.append((t, lo_, la_, float(truth(lo_, la_)) + ss.tide_at(tides, t)))
                t += 2.0
        return rows
    rows = boat(40.0)
    iso = lambda t_: D.utcfromtimestamp(t_).strftime("%Y-%m-%dT%H:%M:%SZ") if sys.version_info < (3, 12) else \
        D.fromtimestamp(t_, datetime.timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ")
    logs = os.path.join(work, "logs")
    os.makedirs(logs)
    third = len(rows) // 3
    with open(os.path.join(logs, "garmin.gpx"), "w") as f:
        f.write("<gpx xmlns='http://www.topografix.com/GPX/1/1' xmlns:t='http://garmin'><trk><trkseg>" + "".join(
            "<trkpt lat='%.8f' lon='%.8f'><time>%s</time><extensions><t:TrackPointExtension><t:depth>%.2f</t:depth>"
            "</t:TrackPointExtension></extensions></trkpt>" % (r[2], r[1], iso(r[0]), r[3]) for r in rows[:third])
            + "</trkseg></trk></gpx>")
    with open(os.path.join(logs, "feet.csv"), "w") as f:
        f.write("Exported by something\nLatitude,Longitude,Depth (ft),Time (UTC)\n" + "".join("%.8f,%.8f,%.3f,%s\n" % (
            r[2], r[1], (r[3] if i != 40 else 90.0) / 0.3048, iso(r[0])[:-1].replace("T", " "))
            for i, r in enumerate(rows[third:2 * third])))

    def dm(v, w):
        v = abs(v)
        return "%0*d%09.6f" % (w, int(v), (v - int(v)) * 60)
    with open(os.path.join(logs, "plotter.nmea"), "w") as f:
        for r in rows[2 * third:]:
            c = iso(r[0])
            f.write("$GPRMC,%s.00,A,%s,S,%s,E,4.0,90.0,%s,,,A*00\n$SDDBT,%.1f,f,%.2f,M,%.1f,F*00\n" % (
                c[11:19].replace(":", ""), dm(r[2], 2), dm(r[1], 3), c[8:10] + c[5:7] + c[2:4], r[3] * 3.28, r[3], r[3] / 1.83))
    with open(os.path.join(logs, "Whitianga 2026.csv"), "w") as f:
        f.write(table)
    with open(os.path.join(logs, "bounds.gpx"), "wb") as f:
        f.write(gpx)
    with open(os.path.join(logs, "shopping.csv"), "w") as f:
        f.write("bread,2\nbait,1\n")
    del said[:]
    got_rows = ss.read_logs(logs, say)
    check(len(got_rows) == len(rows) - 1 and sum("left out" in s for s in said) == 1 and any(
        "1 wild ones dropped" in s for s in said), "GPX, CSV in feet and NMEA are read, a wild reading dropped (%s)" % said)
    good, rough = ss.reduce_logs(got_rows, lambda y: tides if y == 2026 else [], 0.0)
    err = np.abs(good[:, 2] - truth(good[:, 0], good[:, 1]))
    check(len(rough) == 0 and float(err.max()) < 0.12, "with the tide off they are the depths of the chart (%.2f m)" % err.max())
    none, rough = ss.reduce_logs(got_rows, lambda y: [], 0.0)
    check(len(none) == 0 and len(rough) == len(got_rows), "with no tide table they count as an estimate")
    s_ = ss.Sounder(good, True)
    lon2, lat2 = sea.tile_lonlat(16, *[int(c) // 256 for c in sea.lonlat_to_px(*M.lonlat(450.0, 700.0), 16)])
    v = s_.sample(ss.Query(lon2, lat2))
    ok = np.isfinite(v)
    t_, u_ = M._tu(lon2, lat2)[2:]
    err = np.abs(v - truth(lon2, lat2))
    between = ok & (t_ > 310) & (t_ < 590) & (u_ > 605) & (u_ < 755)
    check(float(between.sum()) > 0.99 * float(((t_ > 310) & (t_ < 590) & (u_ > 605) & (u_ < 755)).sum())
          and float(np.percentile(err[between], 95)) < 0.6, "runs 40 m apart join up, to %.2f m"
          % np.percentile(err[between], 95))
    check(not bool(ok[(u_ > 840) | (t_ > 640)].any()), "and nothing is claimed away from where the boat went")
    check(s_.quality == sea.Q_SURVEY and ss.Sounder(rough, False).quality == sea.Q_ESTIMATE, "whole-metre contours only "
          "with the tide known")
    check(ss.Sounder(good, True).sample(ss.Query(lon2 + 1.0, lat2)) is None, "nothing for a tile with no soundings")

    # ---- the limits: 5 km from the chosen coast ---------------------------------------------------------------
    check(sea.SHORE_M == 50000.0 and sea.MAX_DEPTH == math.inf and sea.INLAND_M == 1000.0,
          "the map goes 50 km out, however deep, and 1 km inland, unless it's told otherwise")
    sea.SHORE_M = 5000.0
    coast = ss.Coast(topo, [], None, areas=AREAS, west=None, sea_rgb=bm.SEA, say=say)
    coast.limits()

    def within(t, u):
        lo_, la_ = M.lonlat(t, u)
        return bool(coast.within(np.array([lo_]), np.array([la_]))[0])
    check(within(1000.0, 300.0) and within(1000.0, 3000.0) and within(1000.0, 4700.0),
          "the sea out to 5 km from the shore is in the map")
    check(not within(2600.0, 5900.0) and not within(1000.0, 9000.0), "and past 5 km it isn't")
    check(tuple(coast.sea_rgb) == tuple(bm.SEA), "the sea's colour is read off the topo map")
    cut = ss.Coast(topo, [], None, areas=AREAS, west=((175.58, -39.0), (175.58, -39.4)), say=say)
    cut.limits()
    check(bool(cut.within(np.array([175.60]), np.array([-39.21]))[0])
          and not bool(cut.within(np.array([175.56]), np.array([-39.215]))[0]),
          "nothing west of the line that keeps the other coast out")
    lo_, la_ = M.lonlat(1000.0, 800.0)
    check(not bool(cut.within(np.array([lo_]), np.array([la_]), land=True)[1][0])
          and bool(cut.within(np.array([M.LON0]), np.array([M.LAT0]), land=True)[1][0]),
          "the topo map's land and sea are told apart")

    class Failed(Exception):
        pass

    def patchy(z, x, y):
        if (x + y) % 7 == 0:
            raise Failed("no answer")
        return topo(z, x, y)
    try:
        ss.Coast(patchy, [], None, areas=AREAS, west=None, say=say, stop=bm.Halt).limits()
        check(False, "topo tiles that won't come stop the run")
    except bm.Halt as e:
        check("wouldn't come" in str(e) and "again" in str(e), "topo tiles that won't come stop the run, in words")
    try:
        ss.Coast(lambda z, x, y: None, [], None, areas=AREAS, west=None, say=say, stop=bm.Halt).limits()
        check(False, "a topo map with no land stops the run")
    except bm.Halt as e:
        check("no land" in str(e), "a topo map with no land stops the run, in words")

    # ---- the whole map, from all of it (2 km out, to keep this short: 50 m of water is about there) ------
    sea.SHORE_M = 2000.0
    heights = Heights()
    lidar = ss.Lidar(heights, say, workers=4)
    sources = [ss._FileSource(r, say) for r in rasters] + [lidar, niwa]
    points = [M.lonlat(t, u) + (text, "p", 1) for text, t, u in M.names]
    coast = ss.Coast(topo, sources, lambda: (points + [(170.0, -39.0, "Far Away Reef", "p", 1)], ["Nowhere Rock"]),
                     areas=AREAS, west=None, sea_rgb=bm.SEA, say=say, title="Made-up coast", credit="Made up")
    coast.closed = [got_ for got_ in got if "North" in got_.name]
    out = os.path.join(work, "sd", "maps", "sea")
    a = argparse.Namespace(min_zoom=10, max_zoom=16, colors=64, topo_top=15)
    overview = os.path.join(work, "overview.png")
    total, size, lost = sea.build(a, bm, coast, out, os.path.join(work, "depths"), say=say, overview=overview)
    check(total > 100 and lost == 0, "the pack is made (%d tiles)" % total)
    check(all(os.path.isdir(os.path.join(out, str(z))) for z in range(10, 17)), "every zoom from 10 to 16")
    check(os.path.exists(overview), "and the whole map as one picture")
    looks = [t for t in heights.asked if t[0] == ss.Lidar.LOOK]
    fine = {t for t in heights.asked if t[0] == ss.Lidar.Z}
    check(looks and lidar.Z == 16 and len(fine) < 0.5 * (1 << 2 * (lidar.Z - ss.Lidar.LOOK)) * len(set(looks)),
          "LiDAR tiles are only asked for where a first look showed some (%d looks, %d tiles)"
          % (len(set(looks)), len(fine)))
    check(any("Nowhere Rock" in s for s in said), "a local name with no place yet is said")

    errs = {"lidar": [], "files": [], "niwa": []}
    stray = 0
    for x, y in sorted(coast.tiles(16)):
        lon2, lat2 = sea.tile_lonlat(16, x, y)
        dep, qual, inside = coast.sample(lon2, lat2)
        want = truth(lon2, lat2)
        t = M._tu(lon2, lat2)[2]
        ok = np.isfinite(dep) & inside & (want > -2.0) & (want < 40.0)
        if not ok.any():
            continue
        err = np.abs(dep - want)
        shallow = ok & (want < LIDAR_DEEP - 0.5) & (qual == sea.Q_SURVEY)
        deep = ok & (want > LIDAR_DEEP + 0.5)
        ship = deep & (qual == sea.Q_SURVEY)
        coarse = deep & (qual == sea.Q_GRID)
        for key, sel in (("lidar", shallow), ("files", ship), ("niwa", coarse)):
            if sel.any():
                errs[key].append(err[sel])
        stray += int((ship & (t > 1900)).sum())  # past the ship's survey and the old LiDAR flight
    worst = {k: (float(np.percentile(np.concatenate(v), 99)) if v else 99.0) for k, v in errs.items()}
    seen = {k: sum(len(e) for e in v) for k, v in errs.items()}
    check(seen["lidar"] > 10000 and worst["lidar"] < 0.3,
          "the shallows are the LiDAR's, within a foot of the coast (%.2f m)" % worst["lidar"])
    check(seen["files"] > 10000 and worst["files"] < 0.4,
          "the deeper water is the ship's survey where it reaches (%.2f m)" % worst["files"])
    check(seen["niwa"] > 10000 and worst["niwa"] < 2.0,
          "and NIWA's grid everywhere else, marked as a grid (%.2f m)" % worst["niwa"])
    check(stray == 0, "no survey-grade depth where only the coarse grid reaches")
    check(sum(coast.filled.values()) > 0 and len([k for k, v in coast.filled.items() if v]) >= 3,
          "where the depths came from is counted, source by source")
    del said[:]
    coast.report()
    text = "\n".join(said)
    m = re.search(r"(\d+)%  the made-up coast \(surveys (\d+)%, NIWA's grids and others as fine (\d+)%, charts and the "
                  r"ocean grid (\d+)%\)", text)
    check(m and int(m.group(1)) >= 95 and 5 < int(m.group(2)) < 80 and int(m.group(3)) > 10 and int(m.group(4)) == 0,
          "how much of the area's water has depths, and how much is surveyed, is said (%s)" % (m.group(0) if m else text))
    check("Little or nothing" not in text, "and nothing is called thin that isn't")
    bare = ss.Coast(topo, [lidar], None, areas=AREAS, west=None, sea_rgb=bm.SEA, say=say)
    for x, y in bare.tiles(13):
        bare.sample(*sea.tile_lonlat(13, x, y))
    del said[:]
    bare.report()
    check(any("Little or nothing covers the made-up coast" in s for s in said),
          "an area with hardly any depths is pointed out, with where to get some")

    # a tile in surveyed water: whole-metre contours, spot depths, tints; one in coarse water: no 1 m contours
    def packed_at(t, u, z):
        lo_, la_ = M.lonlat(t, u)
        x, y = (int(v) // 256 for v in sea.lonlat_to_px(lo_, la_, z))
        return tile_in(out, z, x, y)
    img = packed_at(600.0, 700.0, 16)
    check(img is not None and lined(img, sea.FINE) > 150 and lined(img, sea.FIFTH, sea.TENTH) > 30,
          "surveyed water is drawn with a contour every metre")
    check(img is not None and near(img, sea.SOUNDING) > 20, "and spot depths")
    # each of those lines is where the sea floor is as deep as it says: within a pixel, and 0.2 m
    x16, y16 = (int(v) // 256 for v in sea.lonlat_to_px(*M.lonlat(600.0, 700.0), 16))
    want = truth(*sea.tile_lonlat(16, x16, y16))
    steep = np.hypot(*np.gradient(want))
    table, n = sea.looks(), len(sea.TINTS)
    full = [sea.packed(c) for k in (sea.FINE, sea.FIFTH, sea.TENTH) for c in table[(k * sea.STEPS) * n:][:n].tolist()]
    px = img.astype(np.int32)
    on = np.isin((px[..., 0] & 0xF8) << 8 | (px[..., 1] & 0xFC) << 3 | px[..., 2] >> 3, full)
    off = (np.abs(want - np.rint(want)) - 1.2 * steep)[on]
    check(on.sum() > 300 and float(np.percentile(off, 98)) < 0.2,
          "a contour in surveyed water is within a pixel and 0.2 m of the depth it stands for (%d pixels, %.2f m)"
          % (on.sum(), float(np.percentile(off, 98)) if on.any() else 9.0))
    img = packed_at(1900.0, 900.0, 16)
    check(img is not None and lined(img, sea.FINE, sea.FIFTH) == 0 and lined(img, sea.PALE, sea.PALE_TENTH) > 20,
          "a grid's water has no metre contours: a paler line every 2 m")
    img = packed_at(1300.0, 2550.0, 16)
    check(img is not None and near(img, sea.CLOSED, 24) > 200, "a closed area's line goes on past the depths")
    img = packed_at(1300.0, 1500.0, 16)
    check(img is not None and near(img, sea.CLOSED, 24) > 100, "and its water is crossed in red")
    img = packed_at(100.0, 700.0, 16)
    check(img is not None and near(img, sea.CLOSED, 24) == 0, "and nothing outside it is")
    img = packed_at(-200.0, 3700.0, 16)
    check(img is None, "past the limits there is no tile: the T-Deck shows the topo map")
    img = packed_at(700.0, 500.0, 13)
    check(img is not None and near(img, (236, 238, 220)) > 20, "the land is the topo map's own, untouched")
    marks = 0
    for _, t, u in M.names:
        wx, wy = (int(v) for v in sea.lonlat_to_px(*M.lonlat(float(t), float(u)), 16))
        img, c_, r_ = tile_in(out, 16, wx // 256, wy // 256), wx % 256, wy % 256
        marks += near(img[max(0, r_ - 9):r_ + 10, max(0, c_ - 9):c_ + 30], (255, 255, 255), 24)
    check(marks == 0, "no name is in the tiles, nor a mark for one: they're written over them")

    # NO FISHING, across a closed area: inside it, on the sea, not where the area's own name goes
    area = coast.closed[0]
    words = sea.closed_labels([area], 16, lambda wx, wy: True)
    mx, my = sea.lonlat_to_px((area.box[0] + area.box[2]) / 2, (area.box[1] + area.box[3]) / 2, 16)
    check(len(words) >= 3 and len(set(words)) == len(words)
          and not any(abs(a_ - mx) < 130 and abs(b_ - my) < 45 for a_, b_ in words),
          "NO FISHING is all over a closed area, but for its middle (%d times)" % len(words))
    check(sea.closed_labels([area, area], 16, lambda wx, wy: True) == words, "and once where two areas lie on each other")
    check(sea.closed_labels([area], 12, lambda wx, wy: True) == [], "and not from far out")
    white = 0
    for a_, b_ in words:
        img = tile_in(out, 16, a_ // 256, b_ // 256)
        if img is not None and 55 < a_ % 256 < 200 and 11 < b_ % 256 < 244:
            part = img[b_ % 256 - 10:b_ % 256 + 11, a_ % 256 - 55:a_ % 256 + 56]
            white = max(white, near(part, (255, 255, 255), 24))
            red = near(part, sea.CLOSED, 40)
    check(white > 150 and red > 60, "it's red with white round it (%d, %d)" % (white, red))

    # what the topo map prints on the sea: no pale rim round it once the sea is dark, and the land left alone
    base = np.empty((256, 256, 3), np.uint8)
    base[:] = bm.SEA
    img = Image.fromarray(base)
    ink = np.asarray(sea.letters("Mercury Bay", 40))
    big = np.zeros((256, 256), np.float32)
    big[100:100 + ink.shape[0], 5:5 + min(240, ink.shape[1])] = ink[:, :240] / 255.0
    base = np.round(base + (np.array((20, 110, 170)) - base) * big[..., None]).astype(np.uint8)
    base[200:230, 40:80] = (200, 224, 180)  # an islet with bush on it
    side = 256 + 2 * sea.PAD
    deep = np.full((side, side), 35.2, np.float32)
    pic = sea.draw_tile(base, deep, np.full((side, side), sea.Q_SURVEY, np.uint8), np.ones((side, side), bool), 15, 7, 9,
                        sea_default=bm.SEA)
    tint = sea.looks()[np.digitize(35.2, sea.TINT_EDGES)].astype(np.int16)
    around = pic[95:105 + ink.shape[0], 2:252].astype(np.int16)
    rim = int(((around - tint).max(axis=2) > 12).sum())
    before = base.copy()
    before[np.abs(base.astype(np.int16) - np.array(bm.SEA)).max(axis=2) <= sea.SEA_TOL] = tint
    pale = int(((before[95:105 + ink.shape[0], 2:252].astype(np.int16) - tint).max(axis=2) > 12).sum())
    check(rim == 0 and pale > 200, "the topo map's lettering has no pale rim on a dark sea (%d pixels; %d if it were left)"
          % (rim, pale))
    check((pic[200:230, 40:80] == (200, 224, 180)).all(), "and what is on land keeps its colours")

    # A tile's sea floor is known by its colours (colours.txt says what each becomes in the dark ones). So nothing of the
    # topo map's is kept in one of them: not a white field (the white round a number isn't the paper's white), nor a
    # stream that happens to be the colour of deep water, nor the average of two colours when they are shared out
    own = {sea.packed(c) for c in sea.own_colours()}
    check(len(own) == len(sea.own_colours()) and sea.packed((255, 255, 255)) not in own,
          "every colour drawn on the sea is its own, and none is the topo map's white")
    base = np.empty((256, 256, 3), np.uint8)
    base[:] = bm.SEA
    base[:128] = (255, 255, 255)  # open country, as LINZ prints it
    every = sea.own_colours()
    for k, c in enumerate(every):  # and on it a mark in each of the sea floor's colours, and one a shade off each
        r_, c_ = 2 + 3 * (k // 40), 4 + 6 * (k % 40)
        base[r_:r_ + 2, c_:c_ + 3] = c
        base[r_:r_ + 2, c_ + 3:c_ + 5] = (min(255, c[0] + 3), max(0, c[1] - 1), min(255, c[2] + 2))
    deep = np.full((side, side), 35.2, np.float32)
    deep[:sea.PAD + 128] = np.nan
    pic = sea.draw_tile(base, deep, np.full((side, side), sea.Q_SURVEY, np.uint8), np.ones((side, side), bool), 15, 7, 9,
                        sea_default=bm.SEA)
    data = sea.encode(pic, 64)
    count = data[0] or 256
    pal = np.frombuffer(data, "<u2", count, 1)
    px = pal[np.frombuffer(zlib.decompress(data[1 + 2 * count:]), np.uint8).reshape(256, 256)]
    land, water = px[:126], px[136:]
    check(not np.isin(land, list(own)).any() and int((land == 0xFFFF).sum()) > 20000,
          "none of the topo map's pixels is kept in a colour of the sea floor's: its white is still white")
    check(np.isin(water, list(own)).mean() > 0.9 and sea.packed(sea.looks()[np.digitize(35.2, sea.TINT_EDGES)]) in water,
          "and the sea floor's own are kept to the last one")
    moved = np.abs(pic[:126].astype(np.int16) - base[:126]).max()
    check(moved <= 12, "a pixel of the topo map that had one is a shade off it, no more (%d of 255)" % moved)

    # closer in than the topo maps go they are magnified smoothly, and the tiles still meet
    class Parent:
        def base(self, z, x, y, rgb, at=None):
            return M.topo(z, x, y, rgb)
    lo_, la_ = M.lonlat(780.0, 520.0)
    x15, y15 = (int(v) // 256 for v in sea.lonlat_to_px(lo_, la_, 15))
    four = [sea.base_tile(Parent(), 16, 2 * x15 + a_, 2 * y15 + b_, 15, bm.SEA).astype(np.int16)
            for b_ in (0, 1) for a_ in (0, 1)]
    whole = np.vstack([np.hstack(four[:2]), np.hstack(four[2:])])
    parent = M.topo(15, x15, y15, bm.SEA).astype(np.int16)
    mean = whole.reshape(256, 2, 256, 2, 3).mean(axis=(1, 3))
    check(np.abs(mean - parent).mean() < 6 and len(np.unique(whole.reshape(-1, 3), axis=0)) > 3 * len(
        np.unique(parent.reshape(-1, 3), axis=0)), "the topo map is magnified smoothly")
    check(np.abs(np.diff(whole, axis=1)).max() <= np.abs(np.diff(parent, axis=1)).max(), "and joins up between tiles")

    # ---- the names ------------------------------------------------------------------------------------------------
    for text_, want_ in (("Never Fail Rock", "Never Fail Rock"), ("Radar Point Pinnacle", "Radar Point|Pinnacle"),
                         ("Great Mercury Island (Ahuahu)", "Great Mercury Island|(Ahuahu)"),
                         ("Kawhitu  or Stanley Island ", "Kawhitu or|Stanley Island"),
                         ("Slipper Island / Whakahau HPA: no fishing", "Slipper Island /|Whakahau HPA:|no fishing"),
                         ("Te Whanganui-o-Hei / Cathedral Cove Marine Reserve: no fishing",
                          "Te Whanganui-o-Hei /|Cathedral Cove Marine|Reserve: no fishing"),
                         ("Whakapapataringataringa", "Whakapapataringataringa"), ("Te Whanganui-o-Hei", "Te Whanganui-o-Hei"),
                         ("", "")):
        check(sea.in_lines(text_) == want_, "%r goes in the lines %r (%r)" % (text_, want_, sea.in_lines(text_)))
    listed = os.path.join(work, "listed")
    os.makedirs(listed)
    n_ = sea.write_names(os.path.join(listed, "names.txt"), [
        (175.8, -36.6, "Third Rock", "p", 2), (175.8, -36.61, "T\u016bhua Reef", "p", 0), (175.81, -36.6, "Second Bay", "w", 1),
        (175.82, -36.6, "The Reserve", "x", 0)],
        [(sp.order(6.8, 1.0), 175.7, -36.7, "W", None, 1, 10, 10, "Big Bay"),
         (sp.order(4.1, 1.0), 175.7, -36.71, "a", ("<", 175.69, -36.711234), 2, 13, 22, "Great Island|(Its Other Name)"),
         (sp.order(4.1, 0.0), 175.7, -36.72, "a", ("v", 175.7, -36.73), 2, 13, 22, "A Small Town Of Many Letters")])
    got_, order = names_in(listed)
    check(n_ == 7 and order == ["The Reserve:|no fishing", "T\u016bhua Reef", "Big Bay", "Second Bay",
                                "Great Island|(Its Other Name)", "A Small Town|Of Many Letters", "Third Rock"],
          "the most important are first (%s)" % order)
    check(got_["T\u016bhua Reef"] == [(175.8, -36.61, "p", 0, 12, 22)] and got_["Third Rock"][0][2:] == ("p", 2, 14, 22)
          and got_["Second Bay"][0][2:] == ("w", 1, 13, 22), "each from its own zoom on in")
    check(got_["Big Bay"] == [(175.7, -36.7, "W", 1, 10, 10)] and got_["Great Island|(Its Other Name)"] == [
        (175.7, -36.71, "a<-36.711234,175.690000", 2, 13, 22)], "and the topo map's own, with where it had each, in its lines")
    check(got_[order[0]][0][2:] == ("x", 0, 11, 22) and not os.path.exists(os.path.join(listed, "names.txt.part")),
          "a closed area says there's no fishing")
    feats = [
        {"properties": {"name": "Lee Reef", "feat_type": "Reef", "status": "Official Approved", "feat_id": 1},
         "geometry": {"type": "Point", "coordinates": [175.80, -36.60]}},
        {"properties": {"name": "Old Lee Reef", "feat_type": "Reef", "status": "Unofficial Replaced", "feat_id": 1},
         "geometry": {"type": "Point", "coordinates": [175.80, -36.60]}},
        {"properties": {"name": "Ahikopua Point", "feat_type": "Point", "status": "Official Assigned", "feat_id": 2},
         "geometry": {"type": "Point", "coordinates": [-36.61, 175.79]}},  # the other way round
        {"properties": {"name": "Coralie Bay", "feat_type": "Bay", "status": "Unofficial Recorded", "feat_id": 3},
         "geometry": {"type": "Point", "coordinates": [175.799, -36.603]}},
        {"properties": {"name": "Mohi Mountain", "feat_type": "Hill", "status": "Official Approved", "feat_id": 4},
         "geometry": {"type": "Point", "coordinates": [175.78, -36.60]}},
        {"properties": {"name": "Never Fail Rock", "feat_type": "Rock", "status": "Official Approved", "feat_id": 5},
         "geometry": {"type": "MultiPoint", "coordinates": [[175.87, -36.66]]}},
    ]
    official = ss.official_names(feats)
    check(sorted(o[0] for o in official) == ["Ahikopua Point", "Coralie Bay", "Lee Reef", "Mohi Mountain",
                                             "Never Fail Rock"], "one name a place, and not a replaced one")
    check(all(o[2] > 170 and o[3] < 0 for o in official), "longitude and latitude are told apart")
    rows = [("Kingfish Pt", None, None, "a", 2, "Ahikopua Point", "great mercury"),
            ("Roger's Spot", -36.622, 175.925, "p", 1, "", ""), ("The Book Case", None, None, "p", 2, "", ""),
            ("Never Fail Rock", None, None, "p", 0, "", "mercury")]
    topo_has = ss.by_place([("Ahikopua Point", 175.791, -36.611), ("Coralie Bay", 175.80, -36.60),
                            ("Never Fail Rock", 175.87, -36.66)])
    pts, unplaced = ss.choose_names(rows, official, topo_has)
    texts = sorted(p[2] for p in pts)
    check(texts == ["Kingfish Pt", "Lee Reef", "Roger's Spot"],
          "the local names, and the official ones the topo map doesn't print (%s)" % texts)
    check(unplaced == ["The Book Case"], "a local name nobody has placed is reported, not guessed")
    kp = next(p for p in pts if p[2] == "Kingfish Pt")
    check(abs(kp[0] - 175.79) < 1e-6 and abs(kp[1] + 36.61) < 1e-6, "a local name takes its place from the official one")
    pts, _ = ss.choose_names(rows, official, None)
    texts = sorted(p[2] for p in pts)
    check(texts == ["Kingfish Pt", "Lee Reef", "Never Fail Rock", "Roger's Spot"],
          "with no list of what the topo map prints, bays and points are left to it (%s)" % texts)
    pts, unplaced = ss.choose_names(rows, None, None)
    check([p[2] for p in pts] == ["Roger's Spot"] and len(unplaced) == 3, "with no Gazetteer, the placed local names")
    # one name, several places: the one in the right part of the coast, or none
    bays = [("Rocky Bay", "Bay", 175.65, -36.80), ("Rocky Bay", "Bay", 175.81, -36.58),
            ("Twin Rock", "Rock", 175.75, -36.60), ("Twin Rock", "Rock", 175.84, -36.64)]
    want = [("Rocky Bay", None, None, "a", 2, "", "great mercury"), ("Twin Rock", None, None, "p", 2, "", "great mercury")]
    pts, unplaced = ss.choose_names(want, bays[:1] + bays[2:], None)
    check(unplaced == ["Rocky Bay", "Twin Rock"], "a name isn't put on another bay of the same name, nor where two fit")
    pts, unplaced = ss.choose_names(want[:1], bays[:2], ss.by_place([("Rocky Bay", 175.65, -36.80)]))
    check([(p[0], p[1]) for p in pts if p[2] == "Rocky Bay"] == [(175.81, -36.58)],
          "the topo map printing one Rocky Bay doesn't keep the other off the map (%s)" % pts)
    def topo_names(*rows):
        return ss.printed_names([{"properties": {"name": n}, "geometry": {"type": "Point", "coordinates": [x, y]}}
                                 for n, x, y in rows])

    def drawn(official, printed):
        return sorted(p[2] for p in ss.choose_names([], official, printed)[0])
    printed = topo_names(("Cuvier Island (Repanga Island)", 175.772, -36.436), ("Mercury Bay", 175.76, -36.80),
                         ("Mayor Island (T\u016bhua)", 176.25, -37.29))
    check(drawn([("Repanga Island (Cuvier Island)", "Island", 175.77, -36.43), ("Tuhua / Mayor Island", "Island", 176.26, -37.29),
                 ("Fairchild Reef", "Reef", 175.79, -36.42)], printed) == ["Fairchild Reef"],
          "a double name the topo map prints the other way round isn't put on again")
    check(drawn([("Mercury Bay", "Bay", 175.83, -36.76)], printed) == [],
          "nor a big bay whose lettering is some way from its middle")
    check(drawn([("Mercury Bay", "Bay", 175.83, -36.76), ("Mercury Bay", "Bay", 175.95, -36.60)], printed)
          == ["Mercury Bay", "Mercury Bay"], "but where two places have a name, one is only left off where it's printed")
    check(drawn([("Rocky Bay (Sandy Bay)", "Bay", 175.70, -36.60), ("Sandy Bay", "Bay", 175.70, -36.68)],
                topo_names(("Sandy Bay", 175.70, -36.68))) == ["Rocky Bay (Sandy Bay)"],
          "and half a double name printed at another place doesn't count")
    # an island's other name is only added where the topo map doesn't have it in its own
    island = [("Kawhitu or Stanley Island", "Island", 175.88, -36.63)]
    row = [("Kawhitu", None, None, "a", 1, "Kawhitu or Stanley Island|Stanley Island", "mercury")]
    pts, _ = ss.choose_names(row, island, topo_names(("Kawhitu or Stanley Island", 175.88, -36.63)))
    check(pts == [], "a name the topo map prints as part of a longer one isn't put on twice (%s)" % pts)
    other = [("Stanley Island", "Island", 175.88, -36.63)]
    pts, _ = ss.choose_names(row, other, topo_names(("Stanley Island", 175.88, -36.63)))
    check([p[2] for p in pts] == ["Kawhitu"], "and one it doesn't print is added (%s)" % pts)
    # LINZ's list of what its map prints: what each is, and how big
    listed_ = ss.map_names([
        {"properties": {"name": " Shoe  Island (Motuhoa)", "size": 4.8, "desc_code": "ISLD"},
         "geometry": {"type": "Point", "coordinates": [175.906, -36.9935]}},
        {"properties": {"name": "No Size", "size": None, "desc_code": "ISLD"}, "geometry": {"type": "Point", "coordinates": [175.9, -37.0]}},
        {"properties": {"name": "No Place", "size": 4.1, "desc_code": "ISLD"}, "geometry": None},
        {"properties": {"name": "Mercury Bay", "size": "6.8", "desc_code": "bay "},
         "geometry": {"type": "Point", "coordinates": [175.75, -36.81]}}])
    check(listed_ == [("Shoe Island (Motuhoa)", 4.8, "ISLD", 175.906, -36.9935), ("Mercury Bay", 6.8, "BAY", 175.75, -36.81)],
          "the topo map's own list of names is read (%s)" % listed_)
    # the charts' names, less those the Gazetteer has: a bay's may be a good way off, a rock's is another rock then
    have = [("Mercury Bay", "Bay", 175.76, -36.79), ("Sunk Rock", "Rock", 175.80, -36.60)]
    got = ss.new_names([("Mercury Bay", "bay", 175.83, -36.75), ("Sunk Rock", "rock", 175.801, -36.601),
                        ("Sunk Rock", "rock", 175.86, -36.65), ("Danger Rocks", "rock", 175.80, -36.60)], have)
    check([(n[0], n[2]) for n in got] == [("Sunk Rock", 175.86), ("Danger Rocks", 175.80)],
          "the charts add only the names the Gazetteer hasn't (%s)" % got)
    got = ss.chart_names([{"properties": {"objnam": n}, "geometry": {"type": "Point", "coordinates": [175.8, -36.6]}}
                          for n in ("Rocky Bay", "Danger Rocks", "Anchoring Area", "Whitehead")])
    check([g[:2] for g in got] == [("Rocky Bay", "bay"), ("Danger Rocks", "rock")],
          "a chart's names say what they are by their last word (%s)" % [g[:2] for g in got])
    check(ss.plain("Te Whanga\u0101 Bay's") == "te whangaa bays", "names are compared without macrons or apostrophes")

    asked = []

    def ask(url):
        asked.append(url)
        if "bbox=-37" in url and "cql" not in url:
            return 400, b"<error/>", None
        start = int(re.search(r"startIndex=(\d+)", url).group(1))
        body = {"features": feats if start == 0 else []}
        return 200, json.dumps(body).encode(), None
    wfs = ss.Wfs(ask, KEY, lambda s: None)
    got = wfs.features(ss.LAYER_GAZETTEER, (175.5, -37.0, 176.0, -36.5))
    check(len(got) == 6 and len(asked) == 2, "the names come by the second way of asking when the first is refused")

    # a layer LINZ keeps in NZTM metres, as the topo map's names are: a box in degrees gets an empty list, not an error
    cuvier = {"type": "Feature", "geometry": {"type": "Point", "coordinates": [175.77, -36.434]},
              "properties": {"name": "Cuvier Island (Repanga Island)"}}
    box, turned, down = (175.72, -36.47, 175.82, -36.40), [False], [False]

    def strict(url):
        asked.append(url)
        if down[0]:
            return 503, b"", None
        layer = int(re.search(r"layer-(\d+)", url).group(1))
        inside = linz_box(layer, url)
        if inside is None:
            return 400, b"<error/>", None
        f = json.loads(json.dumps(cuvier))
        if turned[0]:  # and if it gives its own metres back, whatever it was asked for
            e, n = ss.CRS[2193][1](*f["geometry"]["coordinates"])
            f["geometry"]["coordinates"] = [float(e), float(n)]
        return 200, json.dumps({"features": [f] if layer != ss.LAYER_SEA_NAMES and inside(175.77, -36.434) else []}
                               ).encode(), None
    wfs = ss.Wfs(strict, KEY, lambda s: None)
    del asked[:]
    got = wfs.features(ss.LAYER_TOPO50_NAMES, box)
    n0, e0, n1, e1 = (float(v) for v in re.search(r"&bbox=([-\d.,]+)", asked[0]).group(1).split(","))
    check(len(got) == 1 and len(asked) == 1 and 5.9e6 < n0 < n1 < 6.0e6 and 1.84e6 < e0 < e1 < 1.86e6,
          "the topo map's names are asked for in metres, northing first, and come the first time (%d asked)" % len(asked))
    turned[0] = True
    lo_, la_ = ss.feature_point(wfs.features(ss.LAYER_TOPO50_NAMES, box)[0])
    check(abs(lo_ - 175.77) < 1e-6 and abs(la_ + 36.434) < 1e-6, "and are put in the right place if metres come back")
    turned[0] = False
    was, ss.IN_METRES = ss.IN_METRES, ()
    check(len(wfs.features(ss.LAYER_TOPO50_NAMES, box)) == 1, "a layer kept in other units than it was is still found")
    ss.IN_METRES = was
    del asked[:]
    try:
        wfs.features(ss.LAYER_SEA_NAMES, box)
        check(False, "a layer with nothing there says so")
    except ss.NotUsable as e:
        check(isinstance(e, ss.Nothing) and "nothing in the area" in str(e),
              "a layer with nothing there says so, not the number of the last way of asking (%s)" % e)
    down[0] = True
    del asked[:]
    try:
        wfs.features(ss.LAYER_SEA_NAMES, box)
        check(False, "a server that's down isn't taken for one with nothing there")
    except ss.NotUsable as e:
        check(not isinstance(e, ss.Nothing) and "503" in str(e) and len(asked) == 12,
              "a server that's down isn't taken for one with nothing there (%s, %d asked)" % (e, len(asked)))

    # LINZ's other copy of the names (its ArcGIS server): its own shape, its own field names, more than one page
    pages = []

    def arc(url):
        pages.append(url)
        start = int(re.search(r"resultOffset=(\d+)", url).group(1))
        rows = [{"attributes": {"Name": "Lee Reef", "Feat_Type": "Reef", "Status": "Official Approved", "Feat_ID": 1},
                 "geometry": {"x": 175.80, "y": -36.60}},
                {"attributes": {"Name": "Far Rock", "Feat_Type": "Rock", "Status": "Official Approved", "Feat_ID": 9},
                 "geometry": {"x": 170.0, "y": -40.0}}] if start == 0 else \
               [{"attributes": {"Name": "Coralie Bay", "Feat_Type": "Bay", "Status": "Unofficial Recorded", "Feat_ID": 3},
                 "geometry": {"x": 175.799, "y": -36.603}}]
        return 200, json.dumps({"features": rows, "exceededTransferLimit": start == 0}).encode(), None
    got = ss.official_names(ss.Arc(arc, lambda s: None).features((175.5, -37.0, 176.0, -36.5)))
    check(sorted(g[:2] for g in got) == [("Coralie Bay", "Bay"), ("Lee Reef", "Reef")] and len(pages) == 2,
          "the names also come from LINZ's map server, page by page, whatever it calls its fields (%s)" % got)

    def refuse(url):
        return 403, b"", None
    try:
        ss.Arc(refuse, lambda s: None).features((175.5, -37.0, 176.0, -36.5))
        check(False, "a map server that refuses is said")
    except ss.NotUsable as e:
        check("403" in str(e), "a map server that refuses is said")
    try:
        ss.Wfs(refuse, KEY, lambda s: None).features(ss.LAYER_GAZETTEER, (175.5, -37.0, 176.0, -36.5))
        check(False, "a refused key stops the names")
    except ss.NotUsable as e:
        check("403" in str(e) and KEY not in str(e), "a refusal is said with its number and without the key")
    csv_rows = ss.read_names(os.path.join(HERE, "sea_names.csv"))
    check(len(csv_rows) > 40 and all(r[3] in ("p", "a", "w") for r in csv_rows), "sea_names.csv reads (%d names)"
          % len(csv_rows))
    check({r[0]: r[3] for r in csv_rows}["Landing Bay"] == "w" and {r[0]: r[3] for r in csv_rows}["Repanga"] == "a",
          "and a bay in it is water, an island isn't")
    placed = [r for r in csv_rows if r[1] is not None]
    check(all(r[6] in ss.NAME_AREAS for r in csv_rows), "every name in it says which part of the coast it's on")
    check(all(ss.NAME_AREAS[r[6]][0] <= r[2] <= ss.NAME_AREAS[r[6]][2] and ss.NAME_AREAS[r[6]][1] <= r[1]
              <= ss.NAME_AREAS[r[6]][3] for r in placed), "and those with a position are in that part")
    check(placed and all(-37.6 < r[1] < -36.3 and 175.4 < r[2] < 176.5 for r in placed),
          "and every place in it is on this coast")

    # ---- which area a place counts towards, out to 10 km
    real_coast = ss.Coast(lambda z, x, y: None, [], None, say=say)
    where = [ss.AREAS[int(real_coast.area_of(*v))][0].split(",")[0] for v in (
        (175.75, -36.40), (175.80, -36.52), (175.86, -36.62), (175.78, -36.80), (175.98, -37.10), (176.09, -36.88),
        (176.15, -37.05), (176.18, -37.22), (175.95, -37.38))]
    check(where == ["Cuvier Island", "the Mercury Islands", "the Mercury Islands", "the east Coromandel coast",
                    "the east Coromandel coast", "the Aldermen Islands", "the Aldermen Islands", "Mayor Island (Tuhua)",
                    "the east Coromandel coast"], "the water between two areas counts towards the nearer (%s)" % where)

    # ---- the real area's outlines make sense ------------------------------------------------------------------
    real_coast = ss.Coast(lambda z, x, y: None, [], None, say=say)
    b = real_coast.bounds()
    sea.SHORE_M = 5000.0
    b = real_coast.bounds()
    sea.SHORE_M = 2000.0
    check(175.40 < b[0] < 175.50 and 176.33 < b[2] < 176.40 and -37.42 < b[1] < -37.36 and -36.40 < b[3] < -36.34,
          "the map's outer bounds are the east Coromandel and its islands (%s)" % (b,))

    # ---- the builder's own command ----------------------------------------------------------------------------------
    sd = os.path.join(work, "sd2")
    real_say, bm.say = bm.say, say
    try:
        code = bm.main(["--synthetic", "--sea", "--out", sd])
    finally:
        bm.say = real_say
    info = ""
    try:
        with open(os.path.join(sd, "maps", "sea", "info.txt"), encoding="utf-8") as f:
            info = f.read()
    except OSError:
        pass
    check(code == 0 and "Not for navigation" in info and "zoom 10-16" in info, "--synthetic --sea makes a pack")
    first = info.split("\n")[0]
    check(0 < len(first) <= 24, "its first line fits the T-Deck's Settings (%r)" % first)
    check(tile_in(os.path.join(sd, "maps", "sea"), 15, *[int(v) // 256 for v in sea.lonlat_to_px(M.LON0, M.LAT0, 15)])
          is not None, "with a tile where the firmware's pretend walk starts")
    got_, order = names_in(os.path.join(sd, "maps", "sea"))
    check(len(order) == 11 and set(got_) == {"The Pinnacle", "Lee Reef", "Awash Rock", "Outer Pin", "Sample Bay",
                                             "Sample Head", "Bird Island", "Made-up Marine Reserve:|no fishing"},
          "and its names beside it (%s)" % order)
    own = {n: sorted(v[2][0] + "%d-%d" % v[4:] for v in got_.get(n, ())) for n in ("Sample Bay", "Sample Head", "Bird Island")}
    check(own == {"Sample Bay": ["w10-12", "w13-22"], "Sample Head": ["a10-12", "a13-22"], "Bird Island": ["a10-12", "a13-22"]},
          "its topo map's own at every zoom, for they're off the tiles (%s)" % own)
    # ---- --names-only: the local names on a map that is made already ------------------------------------------------
    pack = os.path.join(sd, "maps", "sea")
    names_txt = os.path.join(pack, "names.txt")

    def lines_now():
        with open(names_txt, encoding="utf-8", newline="") as f:
            return f.read().split("\n")
    tiles_ = {os.path.join(d, f): os.stat(os.path.join(d, f)).st_mtime_ns
              for d, _, files in os.walk(pack) for f in files if f != "names.txt"}
    first_ = lines_now()
    real_say, bm.say = bm.say, say
    try:
        code = bm.main(["--sea", "--names-only", "--out", sd])
        once = lines_now()
        again = bm.main(["--sea", "--names-only", "--out", sd]), lines_now()
        told = " ".join(said[-3:])
        nowhere = bm.main(["--sea", "--names-only", "--out", os.path.join(work, "no such card")])
    finally:
        bm.say = real_say
    check(code == 0 and len(placed) > 50 and sorted(once) == sorted(first_ + [
        sea.name_line(r[1], r[2], r[3], r[4], sea.NAME_ZOOM[r[4]], 22, r[0]) for r in placed]),
          "--names-only puts the %d names with a position on a map that is made already, as a whole run writes them"
          % len(placed))
    check([n for n in names_in(pack)[1] if n in got_] == order and once[0] == "# names 1", "the others stay in their order")
    rows_ = [q for q in (line.split("\t") for line in once[1:-1]) if q[2] in ("x", "p", "w", "a")]
    keys_ = [(-1 if q[2] == "x" else int(q[3]), q[6].replace("|", " ")) for q in rows_]
    check(keys_ == sorted(keys_), "and the new ones are among those of their rank")
    check(len(tiles_) > 3 and all(os.stat(f).st_mtime_ns == t for f, t in tiles_.items()), "its tiles are left alone")
    check(again == (0, once) and "%d of them, 0 new" % len(placed) in told, "a second time changes nothing, and says so (%s)" % told)
    check(nowhere == 1 and "no sea-floor map" in said[-1], "without a map there it says that, and makes nothing")
    a_, off = placed[0], sea.name_line(placed[0][1] + 0.01, placed[0][2], placed[0][3], 2, 14, 22, placed[0][0])
    with open(names_txt, "w", encoding="utf-8", newline="") as f:
        f.write("\n".join([off if line.endswith("\t" + sea.in_lines(a_[0])) else line for line in once]))
    check(off in lines_now() and sea.add_names(names_txt, csv_rows) == (len(placed), 0) and lines_now() == once,
          "a name that was thereabouts already, of another rank, is moved")
    check(not any(KEY in s for s in said), "no key in anything said")
    sea.SHORE_M = 10000.0


def online(work):
    """The command itself, as it runs on the PC: every source asked over the network (a pretend one, here)"""
    try:
        import requests  # noqa: F401
    except ImportError:
        print("requests isn't here: the builder's own run against the pretend servers is passed over")
        return
    server = http.server.ThreadingHTTPServer(("127.0.0.1", 0), Pretend)
    threading.Thread(target=server.serve_forever, daemon=True).start()
    at = "http://127.0.0.1:%d" % server.server_address[1]
    keep = (bm.URL, ss.ELEV_URL, ss.WFS_URL, ss.NIWA_BOP, ss.NIWA_BOP_BOX, ss.AREAS, ss.WEST, bm.say, dict(os.environ))
    keep_arc, ss.GAZETTEER_ARC = ss.GAZETTEER_ARC, at + "/arc"
    keep_doc = (ss.DOC_LAYER, ss.DOC_ITEM, ss.DOC_GPX, ss.CLOSED_HERE)
    keep_tides, ss.TIDES = ss.TIDES, at + "/tides/{year}"
    with open(os.path.join(work, "data", "my log.csv"), "w") as f:
        f.write("lat,lon,depth,time\n" + "".join("%.7f,%.7f,%.1f,2026-12-2%dT0%d:00:00Z\n" % (
            M.lonlat(2000.0 + 4 * k, 900.0)[::-1] + (18.0, k % 8, k % 9)) for k in range(60)))
    ss.DOC_LAYER, ss.DOC_ITEM, ss.DOC_GPX = at + "/doc", at + "/item/%s", at + "/gpx"
    ss.CLOSED_HERE = (("The pretend one", (("pretend",),)),)
    sea.SHORE_M = 2000.0
    bm.URL = at + "/lds/{s}/{key}/{layer}/{z}/{x}/{y}.png"
    ss.ELEV_URL = at + "/elev/{z}/{x}/{y}.png?api={key}&pipeline=terrain-rgb"
    ss.WFS_URL = at + "/wfs/{key}?typeNames=layer-{layer}&count={count}&startIndex={start}{where}"
    ss.NIWA_BOP = at + "/niwa"
    ss.NIWA_BOP_BOX = (175.0, -40.0, 176.0, -39.0)
    # NIWA's other grid, and the ocean grid: a file each, of the made-up coast
    ne, nn = (float(v[0]) for v in ss.CRS[2193][1](np.array([M.LON0 + 0.02]), np.array([M.LAT0])))
    geotiff(os.path.join(work, "hauraki.tif"), 2193, 20.0, (ne - 3000, nn - 3000, ne + 3000, nn + 3000), depths=False)
    geotiff(os.path.join(work, "gmrt.tif"), 2193, 200.0, (ne - 9000, nn - 9000, ne + 9000, nn + 9000), depths=False)
    Pretend.files = work
    keep_big = (ss.HAURAKI, ss.HAURAKI_SIZE, ss.HAURAKI_MD5, ss.HAURAKI_BOX, ss.GMRT)
    with open(os.path.join(work, "hauraki.tif"), "rb") as f:
        ss.HAURAKI_SIZE, ss.HAURAKI_MD5 = os.path.getsize(f.name), hashlib.md5(f.read()).hexdigest()
    ss.HAURAKI, ss.GMRT, ss.HAURAKI_BOX = at + "/hauraki", at + "/gmrt?north=%.4f&west=%.4f&east=%.4f&south=%.4f", (175.5, -39.3, 175.56, -39.1)
    ss.AREAS, ss.WEST = AREAS, None
    keep_fonts, sp.FONTS = sp.FONTS, {"upright": (sea._font,)}  # the pretend LINZ prints in Pillow's own lettering
    bm.say = say
    os.environ["LINZ_LDS_KEY"] = KEY
    os.environ["LINZ_BASEMAPS_KEY"] = "https://basemaps.linz.govt.nz/v1/tiles/aerial/3857/1/1/1.webp?api=" + BMKEY
    sd, cache = os.path.join(work, "sd3"), os.path.join(work, "cache")
    plain = ["--sea", "--out", sd, "--cache", cache, "--sea-data", os.path.join(work, "data"), "--rate", "400"]
    args = plain + ["--shore-km", "2.5"]  # (the made-up coast's sea has no end: 50 km of it would take all day)
    small = args + ["--min-zoom", "12", "--max-zoom", "13"]
    try:
        del said[:]
        code = bm.main(args)
        text = "\n".join(said)
        pack = os.path.join(sd, "maps", "sea")
        check(code == 0, "the real command runs from the pretend servers (%s)" % (said[-1] if said else ""))
        check(all(os.path.isdir(os.path.join(pack, str(z))) for z in range(10, 18)), "and packs every zoom, 17 too")
        n16, n17 = (sum(struct.unpack_from("<I", open(os.path.join(pack, str(z), f), "rb").read(32), 28)[0]
                        for f in os.listdir(os.path.join(pack, str(z)))) for z in (16, 17))
        check(0 < n17 < 3.2 * n16, "zoom 17 has tiles only where a survey is (%d, and %d at zoom 16)" % (n17, n16))
        check(os.path.exists(os.path.join(pack, "colours.txt")) and not os.path.exists(os.path.join(cache, "sea", "work")),
              "its other colours are beside the tiles, and the depths worked out on the way are cleared up")
        check("coastal LiDAR" in text and "NIWA" in text and "made-up-multibeam" in text and "Where the depths" in text,
              "it says where the depths came from")
        listing = text[text.find("LINZ's own list of its depth surveys"):]
        check("LINZ's own list of its depth surveys has 2 depth models with water in this map:" in text
              and listing.find("  In your folder:") < listing.find("    Made Up Multibeam 5m Depth Model: a 5 m grid, surveyed 2021, about ")
              < listing.find("  NOT in your folder, and free to download") < listing.find("    Further Out Multibeam 2m Depth Model (2021): a 2 m grid")
              and text.find("Depth files in") < text.find("LINZ's own list of its depth surveys"),
              "and, from LINZ's own list of its surveys, which of them it has and which it could have (%s)" % listing[:700])
        check(os.path.isdir(os.path.join(cache, "sea", "elevation-coastal", "16"))
              and os.path.exists(os.path.join(cache, "sea", ss.HAURAKI_FILE))
              and os.path.isdir(os.path.join(cache, "sea", "niwa-bop25"))
              and os.path.exists(os.path.join(cache, "sea", "overview.png")), "what it downloaded is kept on the PC")
        # The land: the first kilometre in from the sea is the topo map, whether the tile has any sea floor in it or not (a
        # laser survey has the land's heights, and no depth there: such a tile was left to the topo pack's own, and the
        # line a kilometre in was drawn in some tiles and not in the next); further in it is one plain colour
        plain_land = sea.packed(sea.LAND)

        def land_at(t, u, z):  # (the tile's colours there, as it keeps them; how many colours the tile has), or None
            wx, wy = (int(v) for v in sea.lonlat_to_px(*M.lonlat(float(t), float(u)), z))
            img = tile_in(pack, z, wx // 256, wy // 256)
            if img is None:
                return None
            code = (img[..., 0].astype(np.int32) & 0xF8) << 8 | (img[..., 1].astype(np.int32) & 0xFC) << 3 | img[..., 2] >> 3
            return int(code[wy % 256, wx % 256]), len(np.unique(code))
        far_in = [land_at(1000.0, -3000.0, z) for z in (12, 14, 16)]
        check(all(v is not None and v[0] == plain_land for v in far_in) and far_in[1][1] == far_in[2][1] == 1,
              "3 km inland the map is one plain colour at every zoom, and its tiles nothing else (%s)" % far_in)
        by_shore = [land_at(1000.0, -500.0, z) for z in (14, 15, 16)]
        check(all(v is not None and v[0] != plain_land and v[1] > 8 for v in by_shore),
              "500 m inland it is the topo map, in a tile with no sea in it too (%s)" % by_shore)
        kept_, cut_ = [land_at(1000.0, -650.0, z) for z in (13, 16)], [land_at(1000.0, -1400.0, z) for z in (13, 16)]
        check(all(v is not None and v[0] != plain_land for v in kept_) and all(v is not None and v[0] == plain_land for v in cut_),
              "and the line between them is a kilometre in, the same in every tile (%s, %s)" % (kept_, cut_))
        check(land_at(1000.0, -500.0, 17) is None, "closer in than that, where no survey is, the zoom before is all there is")
        # a river runs up through that land, which the topo map has and no survey: nothing can be drawn in it, and its
        # banks are the map's all the same, cut a kilometre in like the rest
        up_river = [land_at(RIVER[0] + 150.0, -500.0, z) for z in (15, 16)]
        its_water = land_at(RIVER[0], -500.0, 16)
        check(all(v is not None and v[0] != plain_land and v[1] > 8 for v in up_river)
              and its_water is not None and its_water[0] == sea.packed(bm.SEA),
              "the banks of a river that has no depths are the topo map too, and its water the topo map's (%s, %s)"
              % (up_river, its_water))
        far_up = [land_at(RIVER[0] + 150.0, -1450.0, z) for z in (14, 16)]
        check(all(v is not None and v[0] == plain_land for v in far_up), "and past the kilometre they are cut (%s)" % far_up)
        m = re.search(r"Names: (\d+) on the map", text)
        check(m and int(m.group(1)) == 4, "the Gazetteer's and the chart's sea names the topo map doesn't print are on it (%s)"
              % (m.group(0) if m else "nothing said"))
        img = tile_in(pack, 16, *[int(v) // 256 for v in sea.lonlat_to_px(*M.lonlat(1400.0, 1200.0), 16)])
        check(img is not None and near(img, sea.CLOSED, 24) > 100 and "Pretend Marine Reserve" in text
              and "WARNING" not in text, "DOC's closed areas are on it")
        with open(os.path.join(pack, "info.txt"), encoding="utf-8") as f:
            check("closed to fishing: DOC" in f.read(), "and in its info.txt, with the date")
        got_, order = names_in(pack)
        lo_, la_ = M.lonlat(905.0, 770.0)
        reef = got_.get("Lee Reef", [()])[0]
        check(len(reef) == 6 and abs(reef[0] - lo_) < 1e-5 and abs(reef[1] - la_) < 1e-5 and reef[2:] == ("p", 1, 13, 22),
              "Lee Reef is in its names, at its place (%s)" % (reef,))
        check(got_.get("Inner Passage", [("",) * 6])[0][2] == "w" and "Restricted Area" not in got_, "a passage as water")
        check(sorted((v[2][:2],) + v[3:] for v in got_.get("Sample Bay", [])) == [("wo", 2, 10, 12), ("wo", 2, 13, 22)]
              and "Hill 3" not in got_,
              "the topo map's bay is off its tiles, and there at every zoom (%s)" % got_.get("Sample Bay"))
        check([v[2:] for v in got_.get("Unprinted Cove", [])] == [("W", 2, 10, 10), ("W", 2, 11, 11), ("W", 2, 13, 13)],
              "one that isn't found on it is there where print is too small to read (%s)" % got_.get("Unprinted Cove"))
        check(all(v in text for v in ("printed on the 1:250,000 map", "printed on the 1:50,000 map", "3 found and taken off; 1 weren't")),
              "and that is said")
        check(order[0] == "Pretend Marine Reserve:|no fishing", "and the closed area first of all (%s)" % order[0])
        check(KEY not in text and BMKEY not in text, "neither key is in anything said")
        first = dict(Pretend.counts)
        check(first.get("elev", 0) > 100 and first.get("lds", 0) > 60 and first.get("niwa", 0) >= 1
              and first.get("wfs", 0) >= 2, "all four servers were asked (%s)" % first)
        del said[:]
        code = bm.main(args)
        again = {k: Pretend.counts.get(k, 0) - first.get(k, 0) for k in first}
        check(code == 0 and again["elev"] <= 1 and again["lds"] <= 1 and again["niwa"] == 0,
              "a second run asks for no tile it has (%s)" % again)

        check("60 soundings brought to chart datum with Whitianga's tides" in text and "%  your own sounder logs" in text,
              "a sounder log in the folder is brought to chart datum and used")

        # LINZ's 1:250,000 tiles stopping at zoom 12: the map is made from those, its land and all
        at12 = [int(v) // 256 for v in sea.lonlat_to_px(*M.lonlat(1500.0, -600.0), 12)]
        was = tile_in(pack, 12, *at12)
        shutil.rmtree(os.path.join(cache, str(bm.LAYER_TOPO250), "13"))
        Pretend.far_top = 12
        del said[:]
        code = bm.main(small)
        now = tile_in(pack, 12, *at12)
        check(code == 0 and any("LINZ doesn't have its 1:250,000 map at zoom 13: zoom 12's is used" in s for s in said),
              "a LINZ without its 1:250,000 map at zoom 13 is noticed (%s)" % [s for s in said if "1:250,000" in s])
        check(was is not None and now is not None and near(was, bm.SEA, 14) < 40000 and abs(near(was, bm.SEA, 14) - near(
            now, bm.SEA, 14)) < 4000, "and the land is on zoom 12 as before (%s)" % (
                None if now is None else (near(was, bm.SEA, 14), near(now, bm.SEA, 14)),))
        Pretend.far_top = 13
        shutil.rmtree(os.path.join(cache, str(bm.LAYER_TOPO250), "13"))

        # --check: every server tried, nothing drawn
        shutil.rmtree(os.path.join(sd, "maps", "sea"))
        del said[:]
        code = bm.main(args + ["--check"])
        text = "\n".join(said)
        check("OK    LINZ topo maps" in text and "OK    LINZ coastal LiDAR" in text and "OK    Closed areas" in text
              and "OK    Tide tables" in text, "--check says what works (%s)" % text)
        check(code == 3 and "NO    LINZ chart soundings" in text and "little or nothing round Cuvier" in text,
              "and what doesn't, and what that costs (the pretend LINZ has nothing at Cuvier)")
        check("OK    NZ Gazetteer names: 6 on" in text and "OK    Topo map's own names: 34 on" in text
              and "OK    Names on the 1:250,000 map: 34 on" in text
              and "OK    Chart names: 2 on" in text, "the names are counted for the whole coast, not only round Cuvier (%s)" % text)
        check(not os.listdir(os.path.join(sd, "maps", "sea")) and KEY not in text and BMKEY not in text,
              "and draws nothing, and shows no key")

        # --shore-km and --max-depth: the map stops where they say, deeper or shallower, and a narrower run clears up
        def colour_at(t, u, z=13):
            wx, wy = (int(v) for v in sea.lonlat_to_px(*M.lonlat(float(t), float(u)), z))
            img = tile_in(pack, z, wx // 256, wy // 256)
            return None if img is None else tuple(int(v) for v in img[wy % 256, wx % 256])

        def bare(t, u, z=13):  # nothing drawn there: the topo map's plain sea
            c = colour_at(t, u, z)
            return c is None or max(abs(p - q) for p, q in zip(c, bm.SEA)) <= 8
        us = np.arange(300.0, 2550.0, 10.0)
        d = np.array([float(truth(*M.lonlat(2600.0, float(u)))) for u in us])
        at25, at48, at55 = (float(us[np.argmin(np.abs(d - v))]) for v in (25.0, 48.0, 55.0))
        wide = small + ["--shore-km", "2.7", "--max-depth", "50"]
        code = bm.main(wide)
        check(code == 0 and not bare(2600.0, at25) and not bare(2600.0, at48) and bare(2600.0, at55),
              "to 50 m: %.0f m of water is drawn, %.0f m isn't" % tuple(truth(*M.lonlat(2600.0, v)) for v in (at48, at55)))
        stale, theirs = os.path.join(pack, "13", "9999_9999.tdp"), os.path.join(pack, "13", "notes.txt")
        for name in (stale, theirs):
            with open(name, "w") as f:
                f.write("x")
        del said[:]
        code = bm.main(small + ["--shore-km", "1.5", "--max-depth", "15"])
        with open(os.path.join(pack, "info.txt"), encoding="utf-8") as f:
            info = f.read()
        check(code == 0 and bare(2600.0, at25) and not bare(600.0, 200.0) and "1.5 km from the shore or 15 m of water" in info,
              "with --max-depth 15 the map stops at 15 m, and says so")
        check(any("out to 1.5 km from the shore or 15 m" in s for s in said)
              and any("Deeper than 15 m is left off" in s for s in said), "and that the rest is left off")
        check(not os.path.exists(stale) and os.path.exists(theirs), "a wider run's leftover file goes, nobody else's does")
        code = bm.main(wide + ["--max-depth", "80"])
        check(code == 0 and not bare(2600.0, at55), "with --max-depth 80 the deeper water is drawn too")
        sea.SHORE_M, sea.MAX_DEPTH = 2000.0, 50.0
        code = bm.main(small + ["--shore-km", "500"])
        check(code == 1 and any("from 1 to 100" in s for s in said), "a limit that makes no sense is refused in words")
        del said[:]
        os.environ["LINZ_BASEMAPS_KEY"] = ""  # (and no LiDAR: there'd be 100 km of shore of it)
        code = bm.main(plain + ["--min-zoom", "12", "--max-zoom", "12"])
        os.environ["LINZ_BASEMAPS_KEY"] = BMKEY
        check(code == 0 and any("out to 50 km from the shore, however deep" in s for s in said) and not bare(2600.0, at55, 12),
              "and with neither the map goes 50 km out, however deep")

        # DOC not answering at all, and no earlier copy: the last thing before the depths is the warning
        os.remove(os.path.join(cache, "sea", "closed.json"))
        layer, ss.DOC_LAYER = ss.DOC_LAYER, at + "/nothing-here"
        del said[:]
        code = bm.main(small)
        end = [i for i, s in enumerate(said) if s.startswith("WARNING: areas closed to fishing are missing")]
        with open(os.path.join(pack, "info.txt"), encoding="utf-8") as f:
            check(code == 0 and end and end[0] > len(said) // 2 and "WARNING" in f.read(),
                  "a missing closed area is said again at the end, and in info.txt")
        ss.DOC_LAYER = layer

        # the names not coming from the LINZ Data Service: LINZ's map server is asked; and neither is no reason to stop
        Pretend.names_down = True
        del said[:]
        code = bm.main(small)
        check(code == 0 and any("Gazetteer has 2 names" in s for s in said) and Pretend.counts.get("arc", 0) >= 1,
              "the names come from LINZ's map server when the Data Service refuses them")
        ss.GAZETTEER_ARC = at + "/nothing-here"
        del said[:]
        code = bm.main(small)
        check(code == 0 and any("names didn't come" in s for s in said), "without the Gazetteer the map is still made")
        ss.GAZETTEER_ARC = at + "/arc"
        Pretend.names_down = False

        # NIWA's grid not reaching this far (as at Cuvier): the charts fill in, and are kept
        box, ss.NIWA_BOP_BOX = ss.NIWA_BOP_BOX, (170.0, -41.0, 171.0, -40.0)
        for name in os.listdir(os.path.join(cache, "sea")):  # (every run has the charts' rocks: they are on the PC by now)
            if name.startswith("charts-"):
                os.remove(os.path.join(cache, "sea", name))
        for again in (0, 1):
            del said[:]
            code = bm.main(small)
            text = "\n".join(said)
            check(code == 0 and "%  LINZ chart soundings" in text, "where nothing finer covers, the charts fill in")
            check(("Asking LINZ for the charts" in text) == (not again), "and they are only asked for once")
        m = re.search(r"(\d+)%  the made-up coast", text)
        check(m and int(m.group(1)) >= 70, "they cover what the chart does (%s)" % (m.group(0) if m else text))
        ss.NIWA_BOP_BOX = box

        # a Basemaps key that's refused is said plainly, and nothing is written over
        os.environ["LINZ_BASEMAPS_KEY"] = "wrong"
        shutil.rmtree(os.path.join(cache, "sea", "elevation-coastal"))
        del said[:]
        code = bm.main(small)
        check(code == 1 and any("Basemaps refused the key" in s for s in said), "a refused Basemaps key stops it, in words")
        # and with no Basemaps key at all the LiDAR is left out
        os.environ["LINZ_BASEMAPS_KEY"] = ""
        del said[:]
        code = bm.main(small)
        check(code == 0 and any("LiDAR is left out" in s for s in said), "with no Basemaps key the map is made without LiDAR")
    finally:
        (bm.URL, ss.ELEV_URL, ss.WFS_URL, ss.NIWA_BOP, ss.NIWA_BOP_BOX, ss.AREAS, ss.WEST, bm.say, env) = keep
        ss.GAZETTEER_ARC = keep_arc
        sp.FONTS = keep_fonts
        ss.TIDES = keep_tides
        ss.DOC_LAYER, ss.DOC_ITEM, ss.DOC_GPX, ss.CLOSED_HERE = keep_doc
        ss.HAURAKI, ss.HAURAKI_SIZE, ss.HAURAKI_MD5, ss.HAURAKI_BOX, ss.GMRT = keep_big
        os.environ.clear()
        os.environ.update(env)
        sea.SHORE_M, sea.MAX_DEPTH = 50000.0, math.inf
        server.shutdown()


if __name__ == "__main__":
    sys.exit(main())
