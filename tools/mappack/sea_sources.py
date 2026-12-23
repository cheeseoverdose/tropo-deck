#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 The Tropo Deck Authors
"""Where the sea-floor map's depths, shore and names come from (build_mappack.py --sea; sea.py draws them).

The depths, the finest grid first, each filling only what the ones before it left empty:

  * depth files of your own (--sea-data: a folder of GeoTIFFs, or the zips LINZ sends them in). LINZ's depth
    models on the LINZ Data Service are free, and so is anything LINZ sends you from its archive;
  * sounder logs of your own in the same folder (GPX, CSV or NMEA), brought to chart datum with LINZ's tide
    tables for Whitianga, close beside where the boat went;
  * LINZ's coastal LiDAR, 1 m (3D Coastal Mapping, 2024-26), as height tiles from LINZ Basemaps;
  * NIWA's Bay of Plenty grid, 25 m (Lamarche et al. 2018), from NIWA's image server: a coarse grid, so its
    contours are drawn broken and no closer than 5 m;
  * LINZ's chart soundings and depth contours (the LINZ Data Service), with the depths between them worked out
    from them: an estimate too, and the only free source round Cuvier Island and the outer Mercury Islands.

The shore is the topo map's own: the map goes SHORE_M out from the land the areas below pick out (the topo
tiles say what is land), and stops at MAX_DEPTH. The names are the NZ Gazetteer's (LINZ) that the topo map
doesn't already print, and the local ones in sea_names.csv.

The areas closed to fishing (marine reserves, and the high protection areas of 2025) are the Department of
Conservation's, asked for afresh on every run.

Everything is turned into metres below chart datum (about the lowest tide). LINZ's ship surveys already are;
the LiDAR is in NZVD2016, CD_BELOW_NZVD lower. Not for navigation.
"""
import collections
import csv
import datetime
import getpass
import io
import json
import math
import os
import re
import unicodedata
import time
import zipfile
from xml.etree import ElementTree
from concurrent.futures import ThreadPoolExecutor
from urllib.parse import quote

import numpy as np
from PIL import Image, ImageDraw

import sea

# ---- What the map covers ---------------------------------------------------------------------------------------
# The land inside each outline (lon, lat) is "the coast": the map goes SHORE_M out to sea from it
AREAS = (
    ("the east Coromandel coast, Kennedy Bay to Whiritoa",
     ((175.52, -36.63), (175.95, -36.63), (176.02, -37.33), (175.60, -37.33), (175.60, -36.80), (175.52, -36.80))),
    ("the Mercury Islands", ((175.70, -36.68), (175.97, -36.68), (175.97, -36.55), (175.70, -36.55))),
    ("Cuvier Island", ((175.74, -36.455), (175.80, -36.455), (175.80, -36.415), (175.74, -36.415))),
    ("the Aldermen Islands", ((176.03, -37.00), (176.12, -37.00), (176.12, -36.93), (176.03, -36.93))),
    ("Mayor Island (Tuhua)", ((176.21, -37.33), (176.30, -37.33), (176.30, -37.24), (176.21, -37.24))),
)
# Nothing west of this line (north to south): the Firth of Thames side of the peninsula is another map
WEST = ((175.52, -36.20), (175.52, -36.80), (175.60, -36.80), (175.60, -37.60))

CD_BELOW_NZVD = 1.26  # metres: chart datum under NZVD2016 on this coast (mean sea level is about 1.14 m above
#                       chart datum at Whitianga and Tauranga, and 0.12 m under NZVD2016)
ELEV_URL = ("https://basemaps.linz.govt.nz/v1/tiles/elevation-coastal/NZTM2000Quad/{z}/{x}/{y}.png"
            "?api={key}&pipeline=terrain-rgb")
NIWA_BOP = "https://gis.niwa.co.nz/raster/rest/services/Bay_of_Plenty_25m_DTM/ImageServer"
NIWA_BOP_BOX = (175.62, -38.10, 178.28, -36.77)  # what that grid covers (lon0, lat0, lon1, lat1)
WFS_URL = ("https://data.linz.govt.nz/services;key={key}/wfs?service=WFS&version=2.0.0&request=GetFeature"
           "&typeNames=layer-{layer}&outputFormat=json&srsName=EPSG:4326&count={count}&startIndex={start}{where}")
LAYER_GAZETTEER = 51681  # NZ Place Names (NZGB)
# The same names as LINZ also publishes them, with no key: asked when the LINZ Data Service won't give them
GAZETTEER_ARC = ("https://services.arcgis.com/xdsHIIxuCWByZiCB/ArcGIS/rest/services/LINZ_NZ_Place_Names/"
                 "FeatureServer/0")
LAYER_SOUNDINGS = 50866  # Sounding points (Hydro, 1:22k - 1:90k): the 1:45,000 electronic charts, Cuvier's among them
LAYER_CONTOURS = 50554  # Depth contour polyline (Hydro, 1:22k - 1:90k)
LAYER_SEA_NAMES = 50604  # Sea area/named water area points (Hydro, 1:22k - 1:90k): the names printed on the chart
LAYER_TOPO50_NAMES = 50280  # NZ Geographic Names (Topo, 1:50k): what the topo map prints
IN_METRES = (LAYER_TOPO50_NAMES,)  # layers LINZ keeps in NZTM (the topo map's); its charts and Gazetteer are in degrees
# The Department of Conservation's marine reserves and high protection areas: its map server, the open-data items
# that say where its other layers are, and the one GPX file it gives boaties for the whole Hauraki Gulf
DOC_LAYER = "https://services1.arcgis.com/3JjYDyG3oajxU6HO/arcgis/rest/services/DOC_Marine_Reserves/FeatureServer/0"
TIDES = "https://static.charts.linz.govt.nz/tide-tables/maj-ports/csv/Whitianga%20{year}.csv"
MEAN_SEA = 1.14  # metres: mean sea level above chart datum, for a log whose tide can't be worked out
DOC_ITEM = "https://www.arcgis.com/sharing/rest/content/items/%s?f=json"
DOC_ITEMS = ("8c8b619c000f449dadb69d2103424bd1", "4b0a74880f554ce1a8e1fa46a3bbd3ce")
DOC_GPX = ("https://www.doc.govt.nz/globalassets/documents/conservation/marine-and-coastal/marine-protected-areas/"
           "hauraki-gulf/gpx-files/hauraki-gulf-marine-protected-areas-overview-gps-file.gpx")
# The ones known to be on this coast (Dec 2026), and words that tell each by its name: one that doesn't come is said,
# because a map without it looks like open water
CLOSED_HERE = (
    ("Aldermen Islands / Te Ruamahua (north) High Protection Area", (("aldermen", "north"),)),
    ("Aldermen Islands / Te Ruamahua (south) High Protection Area", (("aldermen", "south"),)),
    ("Slipper Island / Whakahau High Protection Area", (("slipper",),)),
    ("Te Whanganui-o-Hei / Cathedral Cove Marine Reserve", (("cathedral",), ("whanganui", "hei"))),
    ("Tuhua (Mayor Island) Marine Reserve", (("tuhua",), ("mayor",))),
)
SURVEY_CELL = 10.0  # metres: a grid this fine or finer counts as a survey (whole contours, tenths in the shallows)

Image.MAX_IMAGE_PIXELS = None  # a depth model is a big picture, and it's the user's own file


# ---- Map projections: only the few that New Zealand's depth files come in -------------------------------------
GRS80 = (6378137.0, 1.0 / 298.257222101)
WGS84 = (6378137.0, 1.0 / 298.257223563)


def _tm(ell):
    a, f = ell
    n = f / (2.0 - f)
    big = a / (1.0 + n) * (1.0 + n * n / 4.0 + n ** 4 / 64.0)
    al = (n / 2.0 - 2.0 * n * n / 3.0 + 5.0 * n ** 3 / 16.0, 13.0 * n * n / 48.0 - 3.0 * n ** 3 / 5.0,
          61.0 * n ** 3 / 240.0)
    be = (n / 2.0 - 2.0 * n * n / 3.0 + 37.0 * n ** 3 / 96.0, n * n / 48.0 + n ** 3 / 15.0, 17.0 * n ** 3 / 480.0)
    return n, big, al, be


def tm_forward(lon, lat, lon0, k0, fe, fn, ell=GRS80):
    """Transverse Mercator (Krueger's series): easting and northing of longitudes and latitudes (arrays)"""
    n, big, al, _ = _tm(ell)
    phi = np.radians(np.asarray(lat, dtype=np.float64))
    lam = np.radians(np.asarray(lon, dtype=np.float64) - lon0)
    s = np.sin(phi)
    c = 2.0 * math.sqrt(n) / (1.0 + n)
    t = np.sinh(np.arctanh(s) - c * np.arctanh(c * s))
    xi = np.arctan2(t, np.cos(lam))
    eta = np.arctanh(np.sin(lam) / np.sqrt(1.0 + t * t))
    e, nn = eta.copy(), xi.copy()
    for j, aj in enumerate(al, 1):
        nn += aj * np.sin(2 * j * xi) * np.cosh(2 * j * eta)
        e += aj * np.cos(2 * j * xi) * np.sinh(2 * j * eta)
    return fe + k0 * big * e, fn + k0 * big * nn


def tm_inverse(e, nn, lon0, k0, fe, fn, ell=GRS80):
    """And back: longitude and latitude of eastings and northings"""
    n, big, _, be = _tm(ell)
    xi = (np.asarray(nn, dtype=np.float64) - fn) / (k0 * big)
    eta = (np.asarray(e, dtype=np.float64) - fe) / (k0 * big)
    xi1, eta1 = xi.copy(), eta.copy()
    for j, bj in enumerate(be, 1):
        xi1 -= bj * np.sin(2 * j * xi) * np.cosh(2 * j * eta)
        eta1 -= bj * np.cos(2 * j * xi) * np.sinh(2 * j * eta)
    chi = np.arcsin(np.sin(xi1) / np.cosh(eta1))
    phi = (chi + (2.0 * n - 2.0 * n * n / 3.0 - 2.0 * n ** 3) * np.sin(2 * chi)
           + (7.0 * n * n / 3.0 - 8.0 * n ** 3 / 5.0) * np.sin(4 * chi) + 56.0 * n ** 3 / 15.0 * np.sin(6 * chi))
    return lon0 + np.degrees(np.arctan2(np.sinh(eta1), np.cos(xi1))), np.degrees(phi)


def mercator_forward(lon, lat, lat_ts, lon0, ell=WGS84):
    """Mercator with a standard parallel (NIWA's grids: -41, 100 E)"""
    a, f = ell
    e2 = f * (2.0 - f)
    e = math.sqrt(e2)
    ts = math.radians(lat_ts)
    k0 = math.cos(ts) / math.sqrt(1.0 - e2 * math.sin(ts) ** 2)
    s = np.sin(np.radians(np.asarray(lat, dtype=np.float64)))
    return (a * k0 * np.radians(np.asarray(lon, dtype=np.float64) - lon0),
            a * k0 * (np.arctanh(s) - e * np.arctanh(e * s)))


NZTM = (173.0, 0.9996, 1600000.0, 10000000.0)  # NZTM2000's middle meridian, scale, false easting and northing
# EPSG code -> how to get its coordinates from longitude and latitude. NZGD2000 and WGS84 are the same here.
CRS = {
    2193: ("NZTM2000", lambda lon, lat: tm_forward(lon, lat, *NZTM)),
    32760: ("UTM zone 60S", lambda lon, lat: tm_forward(lon, lat, 177.0, 0.9996, 500000.0, 10000000.0, WGS84)),
    32759: ("UTM zone 59S", lambda lon, lat: tm_forward(lon, lat, 171.0, 0.9996, 500000.0, 10000000.0, WGS84)),
    3994: ("Mercator 41", lambda lon, lat: mercator_forward(lon, lat, -41.0, 100.0)),
    3857: ("Web Mercator", lambda lon, lat: (
        6378137.0 * np.radians(np.asarray(lon, dtype=np.float64)),
        6378137.0 * np.arctanh(np.sin(np.radians(np.asarray(lat, dtype=np.float64)))))),
    4326: ("longitude and latitude", lambda lon, lat: (np.asarray(lon, dtype=np.float64),
                                                       np.asarray(lat, dtype=np.float64))),
}
CRS[4167] = CRS[4326]  # NZGD2000
CITED = ((2193, ("new zealand transverse mercator", "nztm")), (32760, ("utm zone 60s", "utm_zone_60s")),
         (32759, ("utm zone 59s", "utm_zone_59s")), (3994, ("mercator 41", "mercator_41")))

# LINZ's NZTM2000Quad tile grid: a 256-pixel tile at zoom 0, its top left corner and its pixel in metres
QUAD_N0, QUAD_E0 = 10438190.1652, -3260586.7284
QUAD_M0 = 139770566.007179 * 0.00028


def quad_px(lon, lat, z):
    """World pixels in the NZTM2000Quad grid at a zoom (floats; pixel centres are at .5)"""
    e, n = CRS[2193][1](lon, lat)
    m = QUAD_M0 / (1 << z)
    return (e - QUAD_E0) / m, (QUAD_N0 - n) / m


def bilinear(grid, fx, fy):
    """The grid's values at fractional places (fx across, fy down, whole numbers at the cells' middles). A cell
    with no value (NaN) takes no part; NaN where there's too little round a place to go on."""
    h, w = grid.shape
    x0 = np.floor(fx).astype(np.int64)
    y0 = np.floor(fy).astype(np.int64)
    wx = (fx - x0).astype(np.float32)
    wy = (fy - y0).astype(np.float32)
    total = np.zeros(fx.shape, dtype=np.float32)
    weight = np.zeros(fx.shape, dtype=np.float32)
    for dy, dx, wt in ((0, 0, (1 - wx) * (1 - wy)), (0, 1, wx * (1 - wy)), (1, 0, (1 - wx) * wy), (1, 1, wx * wy)):
        xi, yi = x0 + dx, y0 + dy
        ok = (xi >= 0) & (xi < w) & (yi >= 0) & (yi < h)
        v = grid[np.clip(yi, 0, h - 1), np.clip(xi, 0, w - 1)]
        ok &= np.isfinite(v)
        total += np.where(ok, v * wt, 0.0).astype(np.float32)
        weight += np.where(ok, wt, 0.0).astype(np.float32)
    with np.errstate(invalid="ignore", divide="ignore"):
        return np.where(weight > 0.3, total / np.maximum(weight, 1e-6), np.nan).astype(np.float32)


def grow(mask, r):
    """A mask with every pixel's neighbours out to r added (a square: fine for a few pixels)"""
    out = mask.copy()
    h, w = mask.shape
    for _ in range(r):
        was = out.copy()
        for dy in (-1, 0, 1):
            for dx in (-1, 0, 1):
                if dy or dx:
                    out[max(0, dy):h + min(0, dy), max(0, dx):w + min(0, dx)] |= \
                        was[max(0, -dy):h + min(0, -dy), max(0, -dx):w + min(0, -dx)]
    return out


def spread(mask, radius):
    """Every pixel within radius of a set one (a true circle, by convolution: it takes seconds, not hours)"""
    r = int(math.ceil(radius))
    h, w = mask.shape
    big = np.zeros((h + 2 * r + 2, w + 2 * r + 2), dtype=np.float32)
    big[r + 1:r + 1 + h, r + 1:r + 1 + w] = mask
    yy, xx = np.ogrid[:big.shape[0], :big.shape[1]]
    yy = np.minimum(yy, big.shape[0] - yy)
    xx = np.minimum(xx, big.shape[1] - xx)
    disc = (yy * yy + xx * xx <= radius * radius).astype(np.float32)
    got = np.fft.irfft2(np.fft.rfft2(big) * np.fft.rfft2(disc), s=big.shape)
    return got[r + 1:r + 1 + h, r + 1:r + 1 + w] > 0.5


def plain(text):
    """A name as it is compared: no capitals, macrons, apostrophes or double spaces"""
    t = unicodedata.normalize("NFD", text or "")
    t = "".join(c for c in t if not unicodedata.combining(c)).lower()
    return re.sub(r"\s+", " ", re.sub(r"[^a-z0-9 ]+", " ", t.replace("'", "").replace("\u2019", ""))).strip()


class Query:
    """One tile's worth of places (longitudes and latitudes), with their coordinates in each projection worked
    out once however many depth files want them"""

    def __init__(self, lon, lat):
        self.lon, self.lat = lon, lat
        self.box = (float(lon.min()), float(lat.min()), float(lon.max()), float(lat.max()))
        self._xy = {}
        self._corners = {}

    def xy(self, epsg):
        if epsg not in self._xy:
            self._xy[epsg] = CRS[epsg][1](self.lon, self.lat)
        return self._xy[epsg]

    def corners(self, epsg):
        """The tile's outline in a projection: (x0, y0, x1, y1), cheaply (its corners and middle)"""
        if epsg not in self._corners:
            b = self.box
            lon = np.array([b[0], b[2], b[0], b[2], (b[0] + b[2]) / 2])
            lat = np.array([b[1], b[1], b[3], b[3], (b[1] + b[3]) / 2])
            x, y = CRS[epsg][1](lon, lat)
            self._corners[epsg] = (float(x.min()), float(y.min()), float(x.max()), float(y.max()))
        return self._corners[epsg]


# ---- Depth files of the user's own: GeoTIFFs -----------------------------------------------------------------------
class NotUsable(Exception):
    """A file that can't be used, and why (said to the user; the run carries on without it)"""


class Nothing(NotUsable):
    """A server that answered, and has nothing there"""


class Raster:
    """A GeoTIFF of depths or heights. Opened for its size and place only; its numbers are read when a tile first
    needs them."""

    def __init__(self, path):
        self.path = path
        self.name = os.path.basename(path)
        try:
            with Image.open(path) as im:
                tags = dict(im.tag_v2) if hasattr(im, "tag_v2") else {}
                self.size = im.size
        except Exception as e:
            raise NotUsable("it isn't a TIFF picture that can be read (%s). If its numbers are 64-bit, export it "
                            "again as 32-bit floating point" % type(e).__name__)
        scale, tie, matrix = tags.get(33550), tags.get(33922), tags.get(34264)
        if scale and tie and len(tie) >= 6:
            self.dx, self.dy = float(scale[0]), float(scale[1])
            self.x0 = float(tie[3]) - float(tie[0]) * self.dx
            self.y0 = float(tie[4]) + float(tie[1]) * self.dy
        elif matrix and len(matrix) >= 8 and not matrix[1] and not matrix[4]:
            self.dx, self.dy = float(matrix[0]), -float(matrix[5])
            self.x0, self.y0 = float(matrix[3]), float(matrix[7])
        else:
            raise NotUsable("it doesn't say where it is (no GeoTIFF position: export it as a GeoTIFF)")
        if self.dx <= 0 or self.dy <= 0:
            raise NotUsable("its grid is turned or upside down")
        keys = self._geokeys(tags)
        if keys.get(1025) == 2:  # the numbers are at the grid's crossings, not the cells' middles
            self.x0 -= self.dx / 2
            self.y0 += self.dy / 2
        self.epsg = self._epsg(keys, tags)
        try:
            self.nodata = float(str(tags.get(42113, "")).strip("\x00 ").split()[0])
        except (ValueError, IndexError):
            self.nodata = None
        geographic = self.epsg in (4326, 4167)
        self.cell = self.dx * (111320.0 * 0.8 if geographic else 1.0)  # metres, near enough (longitude at 37 S)
        self.quality = sea.Q_SURVEY if self.cell <= SURVEY_CELL else sea.Q_ESTIMATE
        low = self.name.lower()
        # an early LiDAR flight is noisier than a ship's survey of the same water: it comes after one
        self.rank = self.cell + (4.0 if "lidar" in low and self.cell >= 2.0 else 0.0)
        self.shift = CD_BELOW_NZVD if "nzvd" in low else 0.0
        self.box = (self.x0, self.y0 - self.size[1] * self.dy, self.x0 + self.size[0] * self.dx, self.y0)
        self.data = None
        self.sign = None
        self.used = 0

    @staticmethod
    def _geokeys(tags):
        d = tags.get(34735) or ()
        keys = {}
        for i in range(4, len(d) - 3, 4):
            if d[i + 1] == 0:
                keys[d[i]] = d[i + 3]
        return keys

    def _epsg(self, keys, tags):
        code = keys.get(3072) if keys.get(1024, 1) != 2 else keys.get(2048)
        if code is None:
            code = keys.get(3072) or keys.get(2048)
        if code in CRS:
            return code
        cited = str(tags.get(34737, "")).lower()
        for epsg, words in CITED:
            if any(w in cited for w in words):
                return epsg
        if code in (None, 32767):
            raise NotUsable("it doesn't say which map projection it is in: export it in NZTM (EPSG:2193)")
        raise NotUsable("it is in a map projection this doesn't know (EPSG:%s): export it in NZTM (EPSG:2193)"
                        % code)

    def bytes(self):
        return self.size[0] * self.size[1] * 4

    def load(self):
        try:
            with Image.open(self.path) as im:
                a = np.asarray(im)
        except Exception as e:
            raise NotUsable("its numbers can't be read (%s)" % type(e).__name__)
        if a.ndim != 2:
            raise NotUsable("it is a picture (%d bands), not a grid of depths" % (a.shape[2] if a.ndim == 3 else 0))
        a = a.astype(np.float32)
        for top in range(0, a.shape[0], 1024):  # a strip at a time: a depth model can be a very big picture
            part = a[top:top + 1024]
            bad = ~np.isfinite(part) | (part > 15000.0) | (part < -15000.0)
            if self.nodata is not None:
                bad |= part == np.float32(self.nodata)
            part[bad] = np.nan
        some = a[::8, ::8]
        some = some[np.isfinite(some)]
        if not len(some):
            raise NotUsable("it is empty")
        # heights (the sea floor below zero) or depths (the sea floor above zero)? A grid of depths has next to
        # nothing below zero: only what dries
        self.sign = -1.0 if float((some < 0).mean()) > 0.02 else 1.0
        self.data = a

    def sample(self, q):
        """Depths (metres below chart datum) at a tile's places, or None when it has nothing there"""
        c = q.corners(self.epsg)
        if c[2] < self.box[0] or c[0] > self.box[2] or c[3] < self.box[1] or c[1] > self.box[3]:
            return None
        if self.data is None:
            self.load()
        x, y = q.xy(self.epsg)
        v = bilinear(self.data, (x - self.x0) / self.dx - 0.5, (self.y0 - y) / self.dy - 0.5)
        return v * self.sign - self.shift


def local_rasters(folder, unzip_to, say):
    """The depth files in a folder (and in its zips, opened beside the downloaded tiles): Rasters, finest first"""
    paths = []
    for root, _, files in os.walk(folder):
        for f in sorted(files):
            full = os.path.join(root, f)
            if f.lower().endswith((".tif", ".tiff")):
                paths.append(full)
            elif f.lower().endswith(".zip"):
                try:
                    with zipfile.ZipFile(full) as z:
                        for m in z.infolist():
                            base = os.path.basename(m.filename)
                            if not base.lower().endswith((".tif", ".tiff")):
                                continue
                            to = os.path.join(unzip_to, os.path.splitext(f)[0], base)
                            if not os.path.exists(to) or os.path.getsize(to) != m.file_size:
                                os.makedirs(os.path.dirname(to), exist_ok=True)
                                with z.open(m) as src, open(to + ".tmp", "wb") as dst:
                                    while True:
                                        chunk = src.read(1 << 20)
                                        if not chunk:
                                            break
                                        dst.write(chunk)
                                os.replace(to + ".tmp", to)
                            paths.append(to)
                except (OSError, zipfile.BadZipFile) as e:
                    say("  %s can't be opened (%s): left out" % (f, type(e).__name__))
    out = []
    for p in paths:
        try:
            r = Raster(p)
        except NotUsable as e:
            say("  %s is left out: %s" % (os.path.basename(p), e))
            continue
        out.append(r)
        say("  %s: a %.4g m grid in %s, %d x %d" % (r.name, r.cell, CRS[r.epsg][0], r.size[0], r.size[1]))
    return sorted(out, key=lambda r: (r.rank, r.name))


class Files:
    """The user's depth files as one source, no more of them in memory at once than fits"""
    ROOM = 1500 << 20  # bytes

    def __init__(self, rasters, say):
        self.rasters = rasters
        self.say = say
        self.loaded = []

    def sample(self, raster, q):
        try:
            if raster.data is None:
                c = q.corners(raster.epsg)
                b = raster.box
                if c[2] < b[0] or c[0] > b[2] or c[3] < b[1] or c[1] > b[3]:
                    return None
                while self.loaded and sum(r.bytes() for r in self.loaded) + raster.bytes() > self.ROOM:
                    self.loaded.pop(0).data = None
                raster.load()
                self.loaded.append(raster)
            return raster.sample(q)
        except NotUsable as e:
            self.say("  %s is left out: %s" % (raster.name, e))
            raster.box = (1.0, 1.0, 0.0, 0.0)  # nothing is in it from now on
            return None


# ---- LINZ's coastal LiDAR, from LINZ Basemaps ---------------------------------------------------------------------
def terrain(img):
    """The heights in a Terrain-RGB tile (metres, NaN where there are none). Where LINZ has no data the tile says
    exactly 0.0 m, which is also what the beach says where it crosses that height: those are kept only where
    higher and lower ground both lie within four pixels (10 m)."""
    a = np.asarray(img.convert("RGBA")).astype(np.int32)
    v = (a[..., 0] << 16) | (a[..., 1] << 8) | a[..., 2]
    h = (v * 0.1 - 10000.0).astype(np.float32)
    zero = (v == 100000) & (a[..., 3] == 255)
    ok = (a[..., 3] == 255) & ~zero
    if not ok.any():
        return None
    beach = zero & grow(ok & (h > 0.0), 4) & grow(ok & (h < 0.0), 4)
    h[beach] = 0.05
    h[~(ok | beach)] = np.nan
    return h


class Lidar:
    """LINZ's coastal LiDAR, a 1 m grid in NZVD2016, asked for as NZTM2000Quad tiles of 2.4 m pixels: as fine as
    the T-Deck's closest zoom shows. fetch(z, x, y) gives a tile's picture, or None for none."""
    name = "LINZ coastal LiDAR, 1 m (2024-26)"
    rank = 1.0
    quality = sea.Q_SURVEY
    Z = 14  # 2.39 m a pixel
    LOOK = 10  # the zoom looked at first, to see where there is any LiDAR at all: 38 m a pixel

    def __init__(self, fetch, say, workers=8):
        self.fetch = fetch
        self.say = say
        self.workers = workers
        self.have = set()  # the tiles at Z with LiDAR in them
        self.lost = 0
        self.mem = collections.OrderedDict()
        self.used = 0

    def plan(self, boxes):
        """Find which tiles have LiDAR for the map's tiles (their lon/lat boxes) and get them all, several at a
        time. Returns how many."""
        want = set()
        for lon0, lat0, lon1, lat1 in boxes:
            fx, fy = quad_px(np.array([lon0, lon1, lon0, lon1]), np.array([lat0, lat0, lat1, lat1]), self.Z)
            for ty in range(int(fy.min()) >> 8, (int(fy.max()) >> 8) + 1):
                for tx in range(int(fx.min()) >> 8, (int(fx.max()) >> 8) + 1):
                    want.add((tx, ty))
        k = self.Z - self.LOOK
        side = 256 >> k
        looks = sorted({(x >> k, y >> k) for x, y in want})
        self.say("LINZ's coastal LiDAR: looking where there is any (%s)" % sea_plural(len(looks), "tile"))
        for lx, ly, img in self._all(self.LOOK, looks):
            h = None if img is None else terrain(img)
            if h is None:
                continue
            there = grow(np.isfinite(h), 1).reshape(1 << k, side, 1 << k, side).any(axis=(1, 3))
            for j, i in zip(*np.nonzero(there)):
                self.have.add(((lx << k) + int(i), (ly << k) + int(j)))
        self.have &= want
        if not self.have:
            self.say("  none in this area")
            return 0
        self.say("  %s of it to get (kept on this computer afterwards)" % sea_plural(len(self.have), "tile"))
        done = 0
        for _ in self._all(self.Z, sorted(self.have)):
            done += 1
            if done % 250 == 0:
                self.say("  %d / %d" % (done, len(self.have)))
        if self.lost:
            self.say("  %s of LiDAR wouldn't come: those squares are filled from the coarser depths this time. "
                     "Run it again to get them." % sea_plural(self.lost, "tile"))
        return len(self.have)

    def _all(self, z, tiles):
        """Fetch many tiles at once: yields (x, y, picture or None)"""
        def one(t):
            try:
                return t[0], t[1], self.fetch(z, t[0], t[1]), None
            except Exception as e:  # Halt and Stopped as well: they are raised again below, in the main thread
                return t[0], t[1], None, e
        stopped = None
        with ThreadPoolExecutor(max_workers=self.workers) as pool:
            for x, y, img, err in pool.map(one, tiles):
                if err is not None:
                    kind = type(err).__name__
                    if kind in ("Halt", "FetchLimit"):
                        raise err  # the reason everything is stopping
                    if kind in ("Stopped", "KeyboardInterrupt"):
                        stopped = stopped or err  # stopped by another tile's trouble: its reason is still to come
                        continue
                    self.lost += 1
                    self.have.discard((x, y))
                if stopped is None:
                    yield x, y, img
        if stopped is not None:
            raise stopped

    def tile(self, x, y):
        key = (x, y)
        if key in self.mem:
            self.mem.move_to_end(key)
            return self.mem[key]
        try:
            img = self.fetch(self.Z, x, y)
            h = None if img is None else terrain(img)
        except Exception as e:
            if type(e).__name__ in ("Halt", "Stopped", "FetchLimit"):
                raise
            h = None
        self.mem[key] = h
        if len(self.mem) > 64:
            self.mem.popitem(last=False)
        return h

    def sample(self, q):
        if not self.have:
            return None
        e, n = q.xy(2193)
        m = QUAD_M0 / (1 << self.Z)
        fx, fy = (e - QUAD_E0) / m - 0.5, (QUAD_N0 - n) / m - 0.5
        tx0, tx1 = int(math.floor(fx.min())) >> 8, (int(math.floor(fx.max())) + 1) >> 8
        ty0, ty1 = int(math.floor(fy.min())) >> 8, (int(math.floor(fy.max())) + 1) >> 8
        tiles = [(tx, ty) for ty in range(ty0, ty1 + 1) for tx in range(tx0, tx1 + 1) if (tx, ty) in self.have]
        if not tiles:
            return None
        grid = np.full(((ty1 - ty0 + 1) * 256, (tx1 - tx0 + 1) * 256), np.nan, dtype=np.float32)
        any_data = False
        for tx, ty in tiles:
            h = self.tile(tx, ty)
            if h is not None:
                grid[(ty - ty0) * 256:(ty - ty0 + 1) * 256, (tx - tx0) * 256:(tx - tx0 + 1) * 256] = h
                any_data = True
        if not any_data:
            return None
        return -bilinear(grid, fx - tx0 * 256, fy - ty0 * 256) - CD_BELOW_NZVD


# ---- NIWA's Bay of Plenty grid, from NIWA's image server ----------------------------------------------------------
class NiwaGrid:
    """NIWA's 25 m Bay of Plenty bathymetry (Lamarche et al. 2018; heights, the sea floor below zero), asked for
    in quarter-degree squares of longitude and latitude. get(url) gives the bytes of a TIFF, or None."""
    name = "NIWA Bay of Plenty grid, 25 m (2018)"
    rank = 25.0
    quality = sea.Q_ESTIMATE
    STEP = 0.00025  # degrees a pixel: about 22 m east-west and 28 m north-south here
    SIDE = 0.25  # degrees a square
    EDGE = 2  # pixels of its neighbours round each square

    def __init__(self, get, folder, say, box=NIWA_BOP_BOX, base=NIWA_BOP):
        self.get = get
        self.folder = folder
        self.say = say
        self.box = box
        self.base = base
        self.mem = {}
        self.used = 0
        self.told = False

    def url(self, i, j):
        e = self.EDGE * self.STEP
        lon0, lat0 = i * self.SIDE - e, j * self.SIDE - e
        lon1, lat1 = (i + 1) * self.SIDE + e, (j + 1) * self.SIDE + e
        n = int(round(self.SIDE / self.STEP)) + 2 * self.EDGE
        return ("%s/exportImage?bbox=%.6f,%.6f,%.6f,%.6f&bboxSR=4326&imageSR=4326&size=%d,%d&format=tiff"
                "&pixelType=F32&interpolation=RSP_BilinearInterpolation&renderingRule=%s&f=image"
                % (self.base, lon0, lat0, lon1, lat1, n, n, quote('{"rasterFunction":"None"}')))

    def square(self, i, j):
        key = (i, j)
        if key in self.mem:
            return self.mem[key]
        path = os.path.join(self.folder, "%d_%d.tif" % (i, j))
        data = None
        try:
            with open(path, "rb") as f:
                data = f.read()
        except OSError:
            pass
        grid = self._read(data)
        if grid is None:
            data = self.get(self.url(i, j))
            grid = self._read(data)
            if grid is not None:
                try:
                    os.makedirs(self.folder, exist_ok=True)
                    with open(path + ".tmp", "wb") as f:
                        f.write(data)
                    os.replace(path + ".tmp", path)
                except OSError:
                    pass
            elif not self.told:
                self.told = True
                self.say("  NIWA's Bay of Plenty grid didn't come: where nothing finer covers, the map stays empty "
                         "this time. Run it again later.")
        self.mem[key] = grid
        return grid

    def _read(self, data):
        if not data:
            return None
        try:
            a = np.asarray(Image.open(io.BytesIO(data)))
        except Exception:
            return None
        n = int(round(self.SIDE / self.STEP)) + 2 * self.EDGE
        if a.shape != (n, n):
            return None
        a = a.astype(np.float32)
        a[~np.isfinite(a) | (np.abs(a) > 15000.0)] = np.nan
        return a if np.isfinite(a).any() else None

    def sample(self, q):
        b, box = q.box, self.box
        if b[2] < box[0] or b[0] > box[2] or b[3] < box[1] or b[1] > box[3]:
            return None
        out = None
        for j in range(int(math.floor(b[1] / self.SIDE)), int(math.floor(b[3] / self.SIDE)) + 1):
            for i in range(int(math.floor(b[0] / self.SIDE)), int(math.floor(b[2] / self.SIDE)) + 1):
                grid = self.square(i, j)
                if grid is None:
                    continue
                fx = (q.lon - i * self.SIDE) / self.STEP + self.EDGE - 0.5
                fy = ((j + 1) * self.SIDE - q.lat) / self.STEP + self.EDGE - 0.5
                mine = (q.lon >= i * self.SIDE) & (q.lon < (i + 1) * self.SIDE) & \
                       (q.lat >= j * self.SIDE) & (q.lat < (j + 1) * self.SIDE)
                v = np.where(mine, -bilinear(grid, fx, fy), np.nan)
                out = v if out is None else np.where(np.isfinite(out), out, v)
        return out


# ---- Sounder logs of the user's own ---------------------------------------------------------------------------------
UTC0 = datetime.datetime(1970, 1, 1)


def nz_offset(local):
    """Hours ahead of UTC of a New Zealand clock time: 13 from the last Sunday in September to the first in April"""
    def sunday(year, month, last):
        d = datetime.date(year, month, 30 if last else 7)
        return d - datetime.timedelta(days=(d.weekday() + 1) % 7)
    d = local.date()
    return 12 if sunday(d.year, 4, False) <= d < sunday(d.year, 9, True) else 13


def when(text):
    """Seconds since 1970 (UTC) of a time as logs write it, or None. With no zone given it's a New Zealand clock's."""
    t = str(text or "").strip()
    if re.match(r"^\d{9,10}(\.\d+)?$", t):
        return float(t)
    if re.match(r"^\d{12,13}$", t):
        return float(t) / 1000.0
    m = re.match(r"^(\d{4})[-/](\d\d?)[-/](\d\d?)[T ]+(\d\d?):(\d\d)(?::(\d\d)(?:\.\d+)?)?\s*(Z|UTC|[+-]\d\d:?\d\d)?$", t)
    day_first = None if m else re.match(
        r"^(\d\d?)[-/](\d\d?)[-/](\d{4})[T ]+(\d\d?):(\d\d)(?::(\d\d)(?:\.\d+)?)?\s*(Z|UTC|[+-]\d\d:?\d\d)?$", t)
    m = m or day_first
    if not m:
        return None
    g = m.groups()
    y, mo, d = (g[2], g[1], g[0]) if day_first else g[:3]
    try:
        at = datetime.datetime(int(y), int(mo), int(d), int(g[3]), int(g[4]), int(g[5] or 0))
    except ValueError:
        return None
    zone = g[6]
    if zone in ("Z", "UTC"):
        hours = 0.0
    elif zone:
        hours = (1 if zone[0] == "+" else -1) * (int(zone[1:3]) + int(zone[-2:]) / 60.0)
    else:
        hours = nz_offset(at)
    return (at - UTC0).total_seconds() - hours * 3600.0


def log_gpx(data):
    try:
        root = ElementTree.fromstring(data)
    except (ElementTree.ParseError, ValueError):
        raise NotUsable("it isn't a whole GPX file")
    out = []
    for p in root.iter():
        if p.tag.rsplit("}", 1)[-1] not in ("trkpt", "wpt"):
            continue
        t = d = None
        for e in p.iter():
            name = e.tag.rsplit("}", 1)[-1].lower()
            if name == "time":
                t = when(e.text)
            elif name in ("depth", "waterdepth"):
                d = e.text
        try:
            out.append((t, float(p.get("lon")), float(p.get("lat")), float(d)))
        except (TypeError, ValueError):
            continue
    return out


def log_csv(text):
    rows = list(csv.reader(io.StringIO(text), delimiter=";" if text[:2000].count(";") > text[:2000].count(",") else
                           ("\t" if "\t" in text[:200] else ",")))
    for at, head in enumerate(rows[:20]):
        names = [re.sub(r"[^a-z0-9]", "", h.lower()) for h in head]

        def col(*starts):
            return next((i for s in starts for i, n in enumerate(names) if n.startswith(s)), None)
        la, lo, de = col("lat"), col("lon", "lng"), col("depth", "waterdepth", "sonardepth")
        if None not in (la, lo, de):
            break
    else:
        raise NotUsable("it has no columns called latitude, longitude and depth")
    ti, da = col("timestamp", "datetime", "time", "utc"), col("date")
    scale = 0.3048 if re.search(r"(ft|feet)$", names[de]) else 1.0
    utc = ti is not None and "utc" in names[ti]
    out = []
    for r in rows[at + 1:]:
        try:
            t = r[ti] if ti is not None else ""
            if da is not None and da != ti and ":" in t and len(t) < 16:
                t = r[da].strip() + " " + t
            s = when(t + (" UTC" if utc and ":" in t and not re.search(r"(Z|[+-]\d\d:?\d\d)$", t) else ""))
            out.append((s, float(r[lo]), float(r[la]), float(r[de]) * scale))
        except (ValueError, IndexError):
            continue
    return out


def log_nmea(text):
    out, lon, lat, day, t = [], None, None, None, None

    def deg(v, half):
        x = float(v)
        x = int(x / 100) + (x % 100) / 60.0
        return -x if half in ("S", "W") else x
    for line in text.splitlines():
        m = re.search(r"\$..(RMC|GGA|DPT|DBT),([^*]*)", line)
        if not m:
            continue
        f = m.group(2).split(",")
        try:
            if m.group(1) == "RMC" and f[1] == "A":
                lat, lon = deg(f[2], f[3]), deg(f[4], f[5])
                t = (datetime.datetime.strptime(f[8] + f[0][:6], "%d%m%y%H%M%S") - UTC0).total_seconds()
                day = t - t % 86400
            elif m.group(1) == "GGA" and f[5] not in ("", "0"):
                lat, lon = deg(f[1], f[2]), deg(f[3], f[4])
                if day is not None:
                    s = day + int(f[0][:2]) * 3600 + int(f[0][2:4]) * 60 + int(f[0][4:6])
                    t = s if t is None or s > t - 43200 else s + 86400
            elif m.group(1) == "DPT" and lon is not None:
                out.append((t, lon, lat, float(f[0]) + max(0.0, float(f[1] or 0) if len(f) > 1 else 0.0)))
            elif m.group(1) == "DBT" and lon is not None:
                out.append((t, lon, lat, float(f[2])))
        except (ValueError, IndexError):
            continue
    return out


def despike(rows):
    """A log without the sounder's odd wild readings: far from what came just before and just after"""
    d = np.array([r[3] for r in rows])
    keep = (d > 0.3) & (d < 300.0)
    rows, d = [r for r, k in zip(rows, keep) if k], d[keep]
    if len(d) < 7:
        return rows
    e = np.pad(d, 3, mode="edge")
    mid = np.median(np.stack([e[k:len(e) - 6 + k] for k in range(7)]), axis=0)
    ok = np.abs(d - mid) <= np.maximum(3.0, 0.3 * mid)
    return [r for r, k in zip(rows, ok) if k]


def read_logs(folder, say):
    """Every sounder log in a folder: rows of (seconds UTC or None, lon, lat, metres under the surface)"""
    out = []
    for root, _, files in os.walk(folder):
        for f in sorted(files):
            low = f.lower()
            if not low.endswith((".gpx", ".csv", ".nmea", ".log", ".txt")):
                continue
            try:
                with open(os.path.join(root, f), "rb") as g:
                    data = g.read()
                text = data.decode("utf-8-sig", "replace")
                if low.endswith(".gpx"):
                    rows = log_gpx(data)
                    if not rows:
                        continue  # a GPX with no depths: DOC's boundaries, or only a track
                elif low.endswith(".csv"):
                    if tide_rows(text):
                        continue  # a tide table
                    rows = log_csv(text)
                else:
                    rows = log_nmea(text)
                    if not rows:
                        continue
            except (OSError, NotUsable) as e:
                say("  %s is left out: %s" % (f, e))
                continue
            n = len(rows)
            rows = despike(rows)
            say("  %s: %d soundings%s%s" % (f, len(rows), "" if n == len(rows) else " (%d wild ones dropped)"
                                            % (n - len(rows)), "" if any(r[0] is not None for r in rows) else
                                            ", with no times"))
            out += rows
    return out


def tide_rows(text):
    """LINZ's tide table (CSV): [(seconds UTC, metres above chart datum)] of the high and low waters. A row is the
    day, the weekday, the month, the year, then a time and a height for each tide, by a New Zealand clock."""
    out = []
    for r in csv.reader(io.StringIO(text)):
        try:
            d, mo, y = int(r[0]), int(r[2]), int(r[3])
            if not 2000 <= y <= 2100:
                continue
            for k in range(4, len(r) - 1, 2):
                if not r[k].strip():
                    continue
                h, m = r[k].strip().split(":")[:2]
                at = datetime.datetime(y, mo, d, int(h), int(m))
                out.append(((at - UTC0).total_seconds() - nz_offset(at) * 3600.0, float(r[k + 1])))
        except (ValueError, IndexError):
            continue
    out.sort()
    return out if len(out) >= 2 else []


def tide_at(table, t):
    """The height of the tide at a time, along the cosine between the high and low either side (LINZ's own rule);
    None outside the table"""
    lo, hi = 0, len(table) - 1
    if not table or t < table[0][0] or t > table[-1][0]:
        return None
    while hi - lo > 1:
        mid = (lo + hi) // 2
        if table[mid][0] <= t:
            lo = mid
        else:
            hi = mid
    (t1, h1), (t2, h2) = table[lo], table[hi]
    if t2 - t1 > 10 * 3600:
        return None  # a tide missing from the table
    a = math.pi * ((t - t1) / max(1.0, t2 - t1) + 1.0)
    return h1 + (h2 - h1) * (math.cos(a) + 1.0) / 2.0


def reduce_logs(rows, tides, offset):
    """Soundings brought to chart datum: (those whose tide is known, those where mean sea level had to do), each an
    array of (lon, lat, depth)"""
    good, rough, tables = [], [], {}
    for t, lon, lat, d in rows:
        h = None
        if t is not None:
            year = (UTC0 + datetime.timedelta(seconds=t + 13 * 3600)).year
            if year not in tables:
                tables[year] = tides(year)
            h = tide_at(tables[year], t)
        (rough if h is None else good).append((lon, lat, d + offset - (MEAN_SEA if h is None else h)))
    return [np.array(v, dtype=np.float64).reshape(-1, 3) for v in (good, rough)]


class Sounder:
    """Soundings along a boat's track, with the sea floor filled in REACH either side of it and no further: runs
    closer together than twice that join up"""
    Z = 15  # the grid: 3.8 m a cell
    REACH = 25.0  # metres
    M = 32  # cells of its neighbours that a tile of the grid is worked out with

    def __init__(self, points, exact):
        self.name = "your own sounder logs" + ("" if exact else ", tide not known")
        self.rank = 8.0 if exact else 30.0
        self.quality = sea.Q_SURVEY if exact else sea.Q_ESTIMATE
        n = 256.0 * (1 << self.Z)
        px = ((points[:, 0] + 180.0) / 360.0 * n).astype(np.int64)
        py = ((1.0 - np.arcsinh(np.tan(np.radians(points[:, 1]))) / math.pi) / 2.0 * n).astype(np.int64)
        self.at = collections.defaultdict(list)
        for x, y, d in zip(px.tolist(), py.tolist(), points[:, 2].tolist()):
            self.at[(x >> 8, y >> 8)].append((x, y, d))
        self.mem = collections.OrderedDict()

    def tile(self, tx, ty):
        if (tx, ty) in self.mem:
            self.mem.move_to_end((tx, ty))
            return self.mem[(tx, ty)]
        side = 256 + 2 * self.M
        x0, y0 = tx * 256 - self.M, ty * 256 - self.M
        s, n = np.zeros((side, side), dtype=np.float64), np.zeros((side, side), dtype=np.float64)
        pts = [p for dy in (-1, 0, 1) for dx in (-1, 0, 1) for p in self.at.get((tx + dx, ty + dy), ())
               if 0 <= p[0] - x0 < side and 0 <= p[1] - y0 < side]
        got = None
        if pts:
            a = np.array(pts)
            i, j = (a[:, 1] - y0).astype(np.int64), (a[:, 0] - x0).astype(np.int64)
            np.add.at(s, (i, j), a[:, 2])
            np.add.at(n, (i, j), 1.0)
            known = n > 0
            grid = fill_between((s / np.maximum(n, 1.0)).astype(np.float32), known)
            lat = math.degrees(math.atan(math.sinh(math.pi * (1.0 - 2.0 * (ty + 0.5) / (1 << self.Z)))))
            metres = 156543.03392 / (1 << self.Z) * math.cos(math.radians(lat))
            grid[~spread(known, self.REACH / metres)] = np.nan
            got = grid[self.M:-self.M, self.M:-self.M]
        self.mem[(tx, ty)] = got
        if len(self.mem) > 64:
            self.mem.popitem(last=False)
        return got

    def sample(self, q):
        n = 256.0 * (1 << self.Z)
        fx = (q.lon + 180.0) / 360.0 * n - 0.5
        fy = (1.0 - np.arcsinh(np.tan(np.radians(q.lat))) / math.pi) / 2.0 * n - 0.5
        tx0, tx1 = int(fx.min()) >> 8, (int(fx.max()) + 1) >> 8
        ty0, ty1 = int(fy.min()) >> 8, (int(fy.max()) + 1) >> 8
        near = [(tx, ty) for ty in range(ty0, ty1 + 1) for tx in range(tx0, tx1 + 1)
                if any((tx + dx, ty + dy) in self.at for dy in (-1, 0, 1) for dx in (-1, 0, 1))]
        if not near:
            return None
        grid = np.full(((ty1 - ty0 + 1) * 256, (tx1 - tx0 + 1) * 256), np.nan, dtype=np.float32)
        for tx, ty in near:
            g = self.tile(tx, ty)
            if g is not None:
                grid[(ty - ty0) * 256:(ty - ty0 + 1) * 256, (tx - tx0) * 256:(tx - tx0 + 1) * 256] = g
        return bilinear(grid, fx - tx0 * 256, fy - ty0 * 256)


# ---- LINZ's chart soundings and contours, and the depths between them ---------------------------------------------
def lonlat(a, b):
    """(longitude, latitude) of a pair of coordinates, whichever of the two comes first; from NZTM metres too"""
    if abs(a) > 1000.0 and abs(b) > 1000.0:
        lon, lat = tm_inverse(min(a, b), max(a, b), *NZTM)  # all over New Zealand the northing is the bigger
        return float(lon), float(lat)
    return (a, b) if abs(a) > 90.0 else (b, a)  # here the longitude is the one past 90


def vertices(f):
    """Every (longitude, latitude, height or None) of a GeoJSON feature, whatever its shape"""
    out = []

    def walk(c):
        if isinstance(c, (list, tuple)) and c:
            if isinstance(c[0], (list, tuple)):
                for part in c:
                    walk(part)
            elif len(c) >= 2:
                try:
                    a, b = float(c[0]), float(c[1])
                    z = float(c[2]) if len(c) > 2 and c[2] is not None else None
                except (TypeError, ValueError):
                    return
                out.append(lonlat(a, b) + (z,))
    walk((f.get("geometry") or {}).get("coordinates"))
    return out


def lines(f):
    """The lines of a GeoJSON feature, each a list of its vertices"""
    g = f.get("geometry") or {}
    c = g.get("coordinates") or []
    parts = c if g.get("type") in ("MultiLineString", "Polygon") else [c]
    return [vertices({"geometry": {"coordinates": p}}) for p in parts]


def chart_points(soundings, contours, step=0.00015):
    """The chart as one list of known depths: an array of (lon, lat, metres below chart datum, 1 for a sounding or
    0 for a point put along a contour). step: degrees between those."""
    out = []
    for f in soundings:
        p = {k.lower(): v for k, v in (f.get("properties") or {}).items()}
        given = next((p[k] for k in ("depth", "valsou", "sounding", "value") if p.get(k) is not None), None)
        for lon, lat, z in vertices(f):
            try:
                out.append((lon, lat, float(given if given is not None else z), 1.0))
            except (TypeError, ValueError):
                pass
    for f in contours:
        p = {k.lower(): v for k, v in (f.get("properties") or {}).items()}
        try:
            d = float(p["valdco"])
        except (KeyError, TypeError, ValueError):
            continue
        for line in lines(f):
            for (x0, y0, _), (x1, y1, _) in zip(line, line[1:]):
                n = max(1, int(math.hypot(x1 - x0, y1 - y0) / step))
                out += [(x0 + (x1 - x0) * i / n, y0 + (y1 - y0) * i / n, d, 0.0) for i in range(n)]
            if line:
                out.append((line[-1][0], line[-1][1], d, 0.0))
    a = np.array(out, dtype=np.float64).reshape(-1, 4)
    return a[np.isfinite(a).all(axis=1) & (np.abs(a[:, 2]) < 12000.0)]


def fill_between(value, known):
    """A grid with every cell filled from the known ones: a smooth surface through them (each unknown cell the mean
    of its neighbours, solved from the coarsest scale down)"""
    levels = [(np.where(known, value, 0.0).astype(np.float32), known.astype(np.float32))]
    while max(levels[-1][0].shape) > 4:
        v, w = levels[-1]
        h, k = v.shape[0] + v.shape[0] % 2, v.shape[1] + v.shape[1] % 2
        v = np.pad(v * w, ((0, h - v.shape[0]), (0, k - v.shape[1])))
        w = np.pad(w, ((0, h - w.shape[0]), (0, k - w.shape[1])))
        s = v.reshape(h // 2, 2, k // 2, 2).sum(axis=(1, 3))
        n = w.reshape(h // 2, 2, k // 2, 2).sum(axis=(1, 3))
        levels.append((s / np.maximum(n, 1e-6), (n > 0).astype(np.float32)))
    v, w = levels.pop()
    out = np.where(w > 0, v, (v * w).sum() / max(float(w.sum()), 1.0)).astype(np.float32)
    while levels:
        v, w = levels.pop()
        up = np.repeat(np.repeat(out, 2, axis=0), 2, axis=1)[:v.shape[0], :v.shape[1]]
        fixed = w > 0
        out = np.where(fixed, v, up)
        for _ in range(24):
            e = np.pad(out, 1, mode="edge")
            out = np.where(fixed, v, (e[:-2, 1:-1] + e[2:, 1:-1] + e[1:-1, :-2] + e[1:-1, 2:]) * 0.25)
    return out


class Chart:
    """The chart's soundings and contours with a surface drawn through them. get() gives chart_points() (or raises
    NotUsable); land(lon, lat) says which places are land: the shore counts as chart datum, so an island isn't
    drawn through. Nothing further than REACH from a depth on the chart is guessed at."""
    name = "LINZ chart soundings and contours, interpolated"
    rank = 40.0
    quality = sea.Q_ESTIMATE
    Z = 12  # the grid: 31 m a cell
    REACH = 2000.0  # metres

    def __init__(self, get, box, land, say):
        self.get = get
        self.box = box
        self.land = land
        self.say = say
        self.grid = None
        self.tried = False

    def build(self):
        self.tried = True
        try:
            pts = self.get()
            if len(pts) < 20:
                raise NotUsable("next to nothing in the area")
        except NotUsable as e:
            self.say("  LINZ's chart soundings didn't come (%s): where nothing else covers, the map stays empty this "
                     "time. Run it again later." % e)
            return
        ax, ay = sea.lonlat_to_px(self.box[0], self.box[3], self.Z)
        bx, by = sea.lonlat_to_px(self.box[2], self.box[1], self.Z)
        x0, y0 = int(ax), int(ay)
        w, h = (int(bx) - x0) // 8 * 8 + 8, (int(by) - y0) // 8 * 8 + 8
        n = 256.0 * (1 << self.Z)
        px = ((pts[:, 0] + 180.0) / 360.0 * n).astype(np.int64) - x0
        py = ((1.0 - np.arcsinh(np.tan(np.radians(pts[:, 1]))) / math.pi) / 2.0 * n).astype(np.int64) - y0
        ok = (px >= 0) & (px < w) & (py >= 0) & (py < h)
        value = np.full((h, w), np.inf, dtype=np.float32)
        np.minimum.at(value, (py[ok], px[ok]), pts[ok, 2].astype(np.float32))  # the shallowest in a cell
        known = np.isfinite(value)
        lon = (np.arange(w) + x0 + 0.5) / n * 360.0 - 180.0
        lat = np.degrees(np.arctan(np.sinh(np.pi * (1.0 - 2.0 * (np.arange(h) + y0 + 0.5) / n))))
        land = np.concatenate([self.land(*np.meshgrid(lon, lat[k:k + 256])) for k in range(0, h, 256)])
        shore = land & ~known
        value[shore] = 0.0
        grid = fill_between(value, known | shore)
        for _ in range(3):  # a contour is only known to the cell: smoothed, or it's drawn in steps
            for ax_ in (0, 1):
                e = np.pad(grid, [(1, 1) if ax_ == k else (0, 0) for k in (0, 1)], mode="edge")
                a, b = (e[:-2], e[2:]) if ax_ == 0 else (e[:, :-2], e[:, 2:])
                grid = grid * 0.5 + (a + b) * 0.25
        # but a sounding that's shallower than what's round it (a rock, a pinnacle) stays as shallow as it is
        s = np.full((h, w), np.inf, dtype=np.float32)
        sure = ok & (pts[:, 3] > 0)
        np.minimum.at(s, (py[sure], px[sure]), pts[sure, 2].astype(np.float32))
        grid = np.minimum(grid, s)
        grid[~grow(~land, 1)] = np.nan  # well inland there's no sea floor
        metres = 156543.03392 / (1 << self.Z) * math.cos(math.radians((self.box[1] + self.box[3]) / 2)) * 8
        near = spread(known.reshape(h // 8, 8, w // 8, 8).any(axis=(1, 3)), self.REACH / metres)
        grid[~np.repeat(np.repeat(near, 8, axis=0), 8, axis=1)] = np.nan
        self.grid, self.origin = grid, (x0, y0)
        self.say("LINZ's charts: %d depths in the area, from soundings and along contours" % int(ok.sum()))

    def sample(self, q):
        if not self.tried:
            self.build()
        if self.grid is None:
            return None
        n = 256.0 * (1 << self.Z)
        fx = (q.lon + 180.0) / 360.0 * n - self.origin[0] - 0.5
        fy = (1.0 - np.arcsinh(np.tan(np.radians(q.lat))) / math.pi) / 2.0 * n - self.origin[1] - 0.5
        return bilinear(self.grid, fx, fy)


# ---- The names --------------------------------------------------------------------------------------------------
# Where a local name with no place of its own may be looked for: "Rocky Bay" is a common name, and the one meant
# is the one on that island (lon0, lat0, lon1, lat1)
NAME_AREAS = {
    "cuvier": (175.70, -36.48, 175.84, -36.39),
    "great mercury": (175.70, -36.67, 175.87, -36.54),
    "mercury": (175.66, -36.70, 176.02, -36.50),
    "mercury bay": (175.62, -36.95, 175.98, -36.66),
    "tairua": (175.75, -37.42, 176.03, -36.90),
    "aldermen": (175.98, -37.03, 176.16, -36.90),
    "mayor": (176.17, -37.36, 176.34, -37.21),
}
SAME = 0.03  # degrees: two places of one name further apart than this (about 3 km) are two places
WIDE = 0.12  # but where only one place has the name, its lettering on the topo map may be this far off (a big bay's)
FEW_NAMES = 20  # fewer than this from the topo map's own list, and the list isn't believed
FAR = 40  # how many of the topo map's own names are written over it when it's zoomed right out

# NZ Gazetteer feature types that are worth a name on a sea-floor map: (letters in the type, a point, water or
# another area as in sea.write_names(), rank)
KINDS = (("reef", "p", 1), ("pinnacle", "p", 1), ("shoal", "p", 1), ("bank", "p", 1), ("rock", "p", 1),
         ("stack", "p", 2), ("ledge", "p", 1), ("seamount", "p", 1), ("knoll", "p", 1), ("islet", "p", 2),
         ("passage", "w", 2), ("channel", "w", 2), ("strait", "w", 2), ("bay", "w", 2), ("bight", "w", 2),
         ("cove", "w", 2), ("inlet", "w", 2), ("harbour", "w", 2), ("anchorage", "w", 2), ("beach", "a", 2),
         ("point", "a", 2), ("cape", "a", 2), ("head", "a", 2), ("cave", "p", 2), ("arch", "p", 2),
         ("island", "a", 2))
SEA_ONLY = ("reef", "pinnacle", "shoal", "bank", "ledge", "seamount", "knoll", "passage", "channel")
TOWNS = ("town", "city", "suburb", "village", "locality")  # named on the topo map, too small to read from far out


def read_names(path):
    """sea_names.csv: (name, lat or None, lon or None, kind, rank, at, area)"""
    rows = []
    with open(path, newline="", encoding="utf-8") as f:
        for r in csv.reader(line for line in f if line.strip() and not line.lstrip().startswith("#")):
            r = [c.strip() for c in r] + [""] * 8
            if r[0].lower() == "name":
                continue
            try:
                lat, lon = (float(r[1]), float(r[2])) if r[1] and r[2] else (None, None)
                rank = int(r[4]) if r[4] else 2
            except ValueError:
                continue
            kind = r[3] if r[3] in ("p", "a", "w") else "p"
            if kind == "a" and any(k == "w" and plain(r[0]).endswith(word) for word, k, _ in KINDS):
                kind = "w"  # a bay
            rows.append((r[0], lat, lon, kind, rank, r[5], r[6].lower()))
    return rows


def official_names(features):
    """The NZ Gazetteer's features as (name, type, lon, lat), one for each place: the official name where a
    place has several, and none that has been replaced"""
    best = {}
    for f in features:
        # the field names as any of LINZ's services spells them: feat_type, Feat_Type, feattype
        p = {re.sub(r"[^a-z0-9]", "", k.lower()): v for k, v in (f.get("properties") or {}).items()}
        name = str(p.get("name") or "").strip()
        status = str(p.get("status") or "").lower()
        if not name or "replaced" in status or "discontinued" in status or "withdrawn" in status:
            continue
        xy = feature_point(f)
        if xy is None:
            continue
        key = p.get("featid") or (plain(name), round(xy[0], 3), round(xy[1], 3))
        score = 0 if "official" in status and "unofficial" not in status else 1
        if key not in best or score < best[key][0]:
            best[key] = (score, name, str(p.get("feattype") or "").strip(), xy[0], xy[1])
    return [v[1:] for v in best.values()]


def feature_point(f):
    """(lon, lat) of a GeoJSON feature: a point, or the first corner of anything else"""
    c = (f.get("geometry") or {}).get("coordinates")
    while isinstance(c, (list, tuple)) and c and isinstance(c[0], (list, tuple)):
        c = c[0]
    if not isinstance(c, (list, tuple)) or len(c) < 2:
        return None
    try:
        return lonlat(float(c[0]), float(c[1]))
    except (TypeError, ValueError):
        return None


def chart_names(features):
    """The names printed on LINZ's charts as official_names() gives them: what sort of place each is, is taken
    from the name itself (the last word that says)"""
    out = []
    for f in features:
        p = {k.lower(): v for k, v in (f.get("properties") or {}).items()}
        name = str(p.get("objnam") or p.get("nobjnm") or "").strip()
        xy = feature_point(f)
        words = [w[:-1] if w.endswith("s") else w for w in plain(name).split()]
        kind = next((w for w in reversed(words) if any(w == k[0] for k in KINDS)), None)
        if kind and xy:
            out.append((name, kind, xy[0], xy[1]))
    return out


def by_place(names):
    """{plain name: its places} from (name, lon, lat)"""
    out = {}
    for name, lon, lat in names:
        out.setdefault(plain(name), []).append((lon, lat))
    return out


def forms(name):
    """The ways a place's name may be written: all of it, and each half of a double name, which one list has as
    "Repanga Island (Cuvier Island)" and another the other way round"""
    return {plain(p) for p in [name] + re.split(r"[/()\[\]]", name)} - {""}


def printed_names(features):
    """The topo map's own list as by_place() makes it, under every form of each name"""
    out = {}
    for f in features:
        xy = feature_point(f)
        if xy:
            for key in forms(str((f.get("properties") or {}).get("name") or "")):
                out.setdefault(key, []).append(xy)
    return out


def new_names(names, have):
    """Those of the charts' names that the Gazetteer (have) hasn't. On a chart a big bay's name may be a good way off."""
    places = by_place((name, lon, lat) for name, kind, lon, lat in have)
    water = {word for word, k, _ in KINDS if k == "w"}
    return [n for n in names if not is_there(places, plain(n[0]), n[2], n[3], WIDE if n[1] in water else SAME)]


def far_names(on_map, features):
    """The topo map's own names that are written over it as well, at the zooms where its print is too small to read:
    (lon, lat, text, kind, rank, zoom), the biggest in print first, and the first third of them of a higher rank. Zoom
    10 is its 1:250,000 maps at a sixth of their size: only the FAR biggest have room there, and no rocks. Zoom 13 is
    its 1:50,000 ones at a quarter. on_map: from choose_names(); features: the topo map's names as LINZ lists them,
    with the size each is printed in"""
    sizes = {}
    for f in features:
        p = f.get("properties") or {}
        try:
            size = float(p.get("size") or 0)
        except (TypeError, ValueError):
            size = 0.0
        for k in forms(str(p.get("name") or "")):
            sizes[k] = max(size, sizes.get(k, 0.0))
    order = ("town", "city", "island", "harbour", "bay")  # where the sizes don't say
    rows = sorted(set(on_map), key=lambda r: (-max(sizes.get(k, 0.0) for k in forms(r[2])),
                                              order.index(r[4]) if r[4] in order else len(order), r[2]))
    return [r[:4] + (1 if i < len(some) / 3 else 2, z)
            for z, some in ((10, [r for r in rows if r[3] != "p"][:FAR]), (13, rows)) for i, r in enumerate(some)]


def is_there(places, key, lon, lat, far=SAME):
    """Is there a place of this name about here?"""
    return any(abs(x - lon) < far and abs(y - lat) < far for x, y in places.get(key, ()))


def choose_names(rows, official, printed, on_map=None):
    """What the map names, as (lon, lat, text, kind, rank), and the local names with no place yet.
    rows: sea_names.csv; official: the Gazetteer's and the charts' (None: they couldn't be asked); printed: the
    names the topo map already prints, as by_place() makes them (None: not known). on_map: a list that gets the names
    left to the topo map, of the sea, the shore and the towns: (lon, lat, text, kind, what sort of place)."""
    where = by_place((name, lon, lat) for name, kind, lon, lat in official or ())
    points, unplaced, shown = [], [], {}

    def prints(name, lon, lat):
        """Does the topo map print this name here, alone or in a longer one ("Kawhitu or Stanley Island")?"""
        words = " %s " % plain(name)
        return any(words in " %s " % k and is_there(printed, k, lon, lat) for k in printed)
    for name, lat, lon, kind, rank, at, area in rows:
        if lat is None:
            box = NAME_AREAS.get(area, (-180.0, -90.0, 180.0, 90.0))
            for under in map(plain, (at or name).split("|")):
                hits = [p for p in where.get(under, ()) if box[0] <= p[0] <= box[2] and box[1] <= p[1] <= box[3]]
                if hits and all(is_there({under: hits[:1]}, under, *p) for p in hits):
                    break  # one place (however many times it's listed), in the right part of the coast
            else:
                unplaced.append(name)
                continue
            lon, lat = hits[0]
            on_topo = printed is not None and is_there(printed, under, lon, lat)
            if printed is None or on_topo:
                shown.setdefault(under, []).append((lon, lat))  # the topo map has it: only a local name is added
            if on_topo and prints(name, lon, lat):
                continue
        points.append((lon, lat, name, kind, rank))
        shown.setdefault(plain(name), []).append((lon, lat))
    local = by_place((p[2], p[0], p[1]) for p in points)
    every = {}
    for name, ftype, lon, lat in official or ():
        for k in forms(name):
            every.setdefault(k, []).append((lon, lat))
    for name, ftype, lon, lat in official or ():
        key = plain(name)
        kind = next((k for k in KINDS + tuple((t, "a", 2) for t in TOWNS) if k[0] in ftype.lower()), None)
        on_topo = printed is not None and any(
            is_there(printed, k, lon, lat, WIDE if all(is_there({k: [(lon, lat)]}, k, *p) for p in every[k]) else SAME)
            for k in forms(name))
        if on_topo and on_map is not None and kind and not any(is_there(local, k, lon, lat) for k in forms(name)):
            on_map.append((lon, lat, name, kind[1], kind[0]))
        if on_topo or any(is_there(shown, k, lon, lat) for k in forms(name)):
            continue
        if kind is None or kind[0] in TOWNS or (printed is None and kind[0] not in SEA_ONLY):
            continue  # not a sea name; or one the topo map most likely prints, when that can't be checked
        shown.setdefault(key, []).append((lon, lat))
        points.append((lon, lat, name, kind[1], kind[2]))
    return points, unplaced


class Wfs:
    """The LINZ Data Service's features in a box, as GeoJSON. ask(url) -> (status, body, retry-after)"""

    def __init__(self, ask, key, nap):
        self.ask = ask
        self.key = key
        self.nap = nap

    def features(self, layer, box):
        """Every feature of a layer in (lon0, lat0, lon1, lat1). Raises NotUsable with the reason (Nothing: LINZ
        answered, and has nothing there)."""
        nothing, why = False, None
        for wheres in self._wheres(layer, box):
            for where in wheres:
                try:
                    got = self._pages(layer, where)
                except NotUsable as e:
                    if why in (None, "HTTP 400"):  # which is only what a way of asking it doesn't know gets
                        why = str(e)
                    continue
                inside = [f for f in got if self._in(f, box)]
                if inside:
                    return inside
                nothing = True
            if not nothing:
                break  # it isn't the box's units that it minds
        raise Nothing("nothing in the area came") if nothing else NotUsable(why)

    @staticmethod
    def _wheres(layer, box):
        """The ways of asking for a box. LINZ wants it in the units the layer is kept in, latitude or northing first,
        and answers a box in the other units with an empty list. So those go first, and then the others."""
        lon0, lat0, lon1, lat1 = box
        e, n = CRS[2193][1](np.array([lon0, lon1, lon0, lon1]), np.array([lat0, lat0, lat1, lat1]))
        e0, n0, e1, n1 = (int(v) for v in (e.min() - 1, n.min() - 1, e.max() + 1, n.max() + 1))

        def cql(column, *corners):
            return "&cql_filter=" + quote("bbox(%s,%s)" % (column, ",".join(corners)))
        d = ["%.5f" % v for v in (lat0, lon0, lat1, lon1)]
        m = ["%d" % v for v in (n0, e0, n1, e1)]
        turned = (1, 0, 3, 2)
        degrees = ("&bbox=" + ",".join(d), cql("shape", *d), "&bbox=" + ",".join(d[k] for k in turned), cql("GEOMETRY", *d))
        metres = ("&bbox=" + ",".join(m), cql("GEOMETRY", *m), "&bbox=" + ",".join(m[k] for k in turned),
                  cql("GEOMETRY", *(m[k] for k in turned)))
        return (metres, degrees) if layer in IN_METRES else (degrees, metres)

    @staticmethod
    def _in(f, box):
        return any(box[0] <= p[0] <= box[2] and box[1] <= p[1] <= box[3] for p in vertices(f))

    def _pages(self, layer, where):
        out, start, count = [], 0, 5000
        while True:
            url = WFS_URL.format(key=self.key, layer=layer, count=count, start=start, where=where)
            body = None
            why = "no answer"
            for attempt in range(3):
                try:
                    status, data, _ = self.ask(url)
                except Exception as e:
                    why = type(e).__name__
                else:
                    if status == 200:
                        body = data
                        break
                    why = "HTTP %d" % status
                    if status in (400, 401, 403, 404):
                        break
                self.nap(2.0 * (attempt + 1))
            if body is None:
                raise NotUsable(why)
            try:
                feats = json.loads(body.decode("utf-8")).get("features")
            except (ValueError, AttributeError):
                raise NotUsable("what came wasn't a list of features")
            if not isinstance(feats, list):
                raise NotUsable("what came wasn't a list of features")
            out += feats
            if len(feats) < count or len(out) > 200000:
                return out
            start += count


class Arc:
    """The features of one of LINZ's ArcGIS layers in a box, in the same shape as the Wfs gives them"""

    def __init__(self, ask, nap, layer=None):
        self.ask = ask
        self.nap = nap
        self.layer = layer or GAZETTEER_ARC

    def features(self, box):
        out, start, count = [], 0, 1000
        while True:
            url = ("%s/query?where=%s&geometry=%.5f,%.5f,%.5f,%.5f&geometryType=esriGeometryEnvelope&inSR=4326"
                   "&spatialRel=esriSpatialRelIntersects&outFields=*&outSR=4326&f=json&resultOffset=%d"
                   "&resultRecordCount=%d" % ((self.layer, quote("1=1")) + tuple(box) + (start, count)))
            body, why = None, "no answer"
            for attempt in range(3):
                try:
                    status, data, _ = self.ask(url)
                except Exception as e:
                    why = type(e).__name__
                else:
                    if status == 200:
                        body = data
                        break
                    why = "HTTP %d" % status
                self.nap(2.0 * (attempt + 1))
            if body is None:
                raise NotUsable(why)
            try:
                page = json.loads(body.decode("utf-8"))
                feats = page.get("features")
            except (ValueError, AttributeError):
                raise NotUsable("what came wasn't a list of features")
            if not isinstance(feats, list):
                raise NotUsable("what came wasn't a list of features")
            for f in feats:
                g = f.get("geometry") or {}
                shape = {"type": "Polygon", "coordinates": g["rings"]} if g.get("rings") else \
                    {"type": "Point", "coordinates": [g.get("x"), g.get("y")]}
                out.append({"properties": f.get("attributes") or {}, "geometry": shape})
            if not feats or not page.get("exceededTransferLimit") or len(out) > 200000:
                break
            start += len(feats)
        inside = [f for f in out if f["geometry"]["type"] == "Polygon" or Wfs._in(f, box)]
        if not inside:
            raise NotUsable("nothing in the area came")
        return inside


# ---- Areas closed to fishing: marine reserves and high protection areas ----------------------------------------------
def no_take(name):
    """Is a place of this name closed to fishing? (A seafloor protection area isn't: only to trawls and dredges)"""
    n = plain(name)
    return "marine reserve" in n or "high protection" in n or " hpa" in " " + n


def short_name(name):
    return re.sub(r"\s+", " ", re.sub(r"(?i)high protection area", "HPA", name)).strip()


def closed_from_features(features):
    """The closed areas among a map server's polygons"""
    out = []
    for f in features:
        p = {k.lower(): v for k, v in (f.get("properties") or {}).items()}
        name, kind = str(p.get("name") or "").strip(), str(p.get("type") or p.get("section") or "")
        if not no_take(name) and not no_take(kind) or "seafloor" in plain(name):
            continue
        outer, holes = [], []
        for ring in (f.get("geometry") or {}).get("coordinates") or ():
            r = [v[:2] for v in vertices({"geometry": {"coordinates": ring}})]
            if len(r) < 3:
                continue
            turn = sum(a[0] * b[1] - b[0] * a[1] for a, b in zip(r, r[1:] + r[:1]))
            (outer if turn < 0 else holes).append(r)  # a map server's outlines go clockwise, its holes the other way
        if not outer:
            outer, holes = holes, []
        if outer:
            out.append(sea.Closed(name or kind, outer, holes))
    return out


def closed_from_gpx(data):
    """The closed areas in a GPX file: each track or route is an outline"""
    try:
        root = ElementTree.fromstring(data)
    except (ElementTree.ParseError, ValueError):
        raise NotUsable("what came wasn't a GPX file")
    tag = lambda e: e.tag.rsplit("}", 1)[-1]
    out = []
    for t in root:
        if tag(t) not in ("trk", "rte"):
            continue
        name = " ".join(e.text.strip() for e in t if tag(e) in ("name", "desc", "cmt", "type") and e.text)
        parts = [s for s in t if tag(s) == "trkseg"] if tag(t) == "trk" else [t]
        rings = []
        for s in parts:
            try:
                r = [(float(p.get("lon")), float(p.get("lat"))) for p in s if tag(p) in ("trkpt", "rtept")]
            except (TypeError, ValueError):
                continue
            if len(r) >= 3:
                rings.append(r)
        title = next((e.text.strip() for e in t if tag(e) == "name" and e.text), name)
        if rings and no_take(name) and "seafloor" not in plain(name):
            out.append(sea.Closed(title, rings))
    return out


def add_closed(have, more, box):
    """Add the areas that touch the box and aren't there already (by name, or by covering the same water)"""
    for c in more:
        b = c.box
        if b[2] < box[0] or b[0] > box[2] or b[3] < box[1] or b[1] > box[3]:
            continue
        if any(plain(short_name(c.name)) == plain(short_name(h.name))
               or max(abs(p - q) for p, q in zip(b, h.box)) < 0.003 for h in have):
            continue
        have.append(c)
    return have


def missing_closed(have, expected):
    names = [plain(c.name) for c in have]
    return [label for label, ways in expected
            if not any(all(w in n for w in words) for n in names for words in ways)]


def get_closed(ask, nap, box, folder, keep, say):
    """The areas closed to fishing: from DOC's map server, then (for any it didn't have) its other layers, its GPX
    file, GPX files in the user's own folder, and last the ones an earlier run kept. Returns (areas, note)."""
    have, trouble = [], []

    def layers():
        yield DOC_LAYER
        for item in DOC_ITEMS:
            try:
                status, body, _ = ask(DOC_ITEM % item)
                url = json.loads(body.decode("utf-8")).get("url") if status == 200 else None
            except Exception:
                continue
            if url and url.startswith("https://"):
                yield url if re.search(r"/\d+$", url) else url.rstrip("/") + "/0"
    for layer in layers():
        try:
            add_closed(have, closed_from_features(Arc(ask, nap, layer).features(box)), box)
        except NotUsable as e:
            trouble.append(str(e))
        if not missing_closed(have, CLOSED_HERE):
            break
    if missing_closed(have, CLOSED_HERE):
        try:
            status, body, _ = ask(DOC_GPX)
            if status != 200:
                raise NotUsable("HTTP %d" % status)
            add_closed(have, closed_from_gpx(body), box)
        except NotUsable as e:
            trouble.append(str(e))
        except Exception as e:
            trouble.append(type(e).__name__)
    for root, _, files in os.walk(folder) if folder else ():
        for f in sorted(files):
            if f.lower().endswith(".gpx"):
                try:
                    with open(os.path.join(root, f), "rb") as g:
                        add_closed(have, closed_from_gpx(g.read()), box)
                except (OSError, NotUsable) as e:
                    say("  %s can't be used: %s" % (f, e))
    fresh = time.strftime("%Y-%m-%d")
    if missing_closed(have, CLOSED_HERE):
        try:
            with open(keep, encoding="utf-8") as f:
                old = json.load(f)
            n = len(have)
            add_closed(have, [sea.Closed(*c) for c in old["areas"]], box)
            if len(have) > n:
                say("%s closed to fishing came from an earlier run's copy (%s): DOC didn't send %s this time."
                    % (sea_plural(len(have) - n, "area"), old["date"], "it" if len(have) - n == 1 else "them"))
        except (OSError, ValueError, KeyError, TypeError):
            pass
    else:
        try:
            with open(keep + ".tmp", "w", encoding="utf-8") as f:
                json.dump({"date": fresh, "areas": [[c.name, c.outer, c.holes] for c in have]}, f)
            os.replace(keep + ".tmp", keep)
        except OSError:
            pass
    lost = missing_closed(have, CLOSED_HERE)
    if have:
        say("Closed to fishing (DOC), drawn in red: %s" % "; ".join(sorted(c.name for c in have)))
    if lost:
        say("WARNING: NOT ON THIS MAP, though fishing is banned there: %s. DOC's boundaries didn't come%s. Run it "
            "again later, or save DOC's GPX file (docs/maps.md) in the --sea-data folder."
            % ("; ".join(lost), " (%s)" % trouble[-1] if trouble else ""))
        return have, "WARNING: areas closed to fishing are missing: " + "; ".join(lost)
    return have, "Areas closed to fishing: DOC, as at %s. Check doc.govt.nz for the rules" % fresh


# ---- The whole coast: what sea.build() draws from -----------------------------------------------------------------
def sea_plural(n, one):
    return "%d %s%s" % (n, one, "" if n == 1 else "s")


class Coast:
    """The sea floor of a coast. topo(z, x, y) gives a topo tile's picture (RGBA) or None where the topo map has
    none; sources are tried finest first; names() gives (points, unplaced)."""
    every = False
    MASK_Z = 13  # the zoom the topo map is read at to tell land from sea (15 m a pixel)
    SHORE_Z = 11  # and the zoom the map's limits are kept at (49 m a pixel)

    closed = ()  # the areas closed to fishing (sea.Closed)
    closed_note = ""  # what info.txt says of them

    def __init__(self, topo, sources, names=None, areas=AREAS, west=WEST, sea_rgb=(206, 228, 242), say=print,
                 title="Coromandel", credit="", stop=RuntimeError):
        self.stop = stop  # what to raise to end the run with a sentence for the user (the builder's Halt)
        self.topo = topo
        self.sources = sorted(sources, key=lambda s: s.rank)
        self.names = names
        self.named = None  # name_points(), once they've been asked for
        self.on_topo = []  # printed_points(), before those outside the map's limits are left off
        self.areas = areas
        self.west = west
        self.sea_rgb = sea_rgb
        self.say = say
        self.title = title
        self.credit = credit
        self.inside = None  # the map's limits: a picture at SHORE_Z, True within SHORE_M of the chosen coast
        self.origin = None  # its top left corner, in tiles at SHORE_Z
        self.land = None  # the same picture's land
        self.filled = collections.Counter()
        self.water = collections.Counter()  # for each area: its water within the limits, in pixels,
        self.known = collections.Counter()  # how much of that has a depth,
        self.surveyed = collections.Counter()  # how much a surveyed one,
        self.deep = collections.Counter()  # and how much is deeper than the map goes
        self.bases = collections.OrderedDict()

    # -- the limits
    def bounds(self):
        """(lon0, lat0, lon1, lat1) of everything the map could reach"""
        pts = [p for _, poly in self.areas for p in poly]
        pad_lat = (sea.SHORE_M + 1500.0) / 110950.0
        lat0, lat1 = min(p[1] for p in pts) - pad_lat, max(p[1] for p in pts) + pad_lat
        pad_lon = (sea.SHORE_M + 1500.0) / (111320.0 * math.cos(math.radians((lat0 + lat1) / 2)))
        return min(p[0] for p in pts) - pad_lon, lat0, max(p[0] for p in pts) + pad_lon, lat1

    def limits(self):
        """Work out where the map goes: the land the areas pick out, and everything within SHORE_M of it"""
        if self.inside is not None:
            return
        z = self.MASK_Z
        lon0, lat0, lon1, lat1 = self.bounds()
        ax, ay = sea.lonlat_to_px(lon0, lat1, z)
        bx, by = sea.lonlat_to_px(lon1, lat0, z)
        tx0, ty0 = (int(ax) // 256) & ~3, (int(ay) // 256) & ~3  # a corner the coarser zoom shares
        tx1, ty1 = (int(bx) // 256) | 3, (int(by) // 256) | 3
        nx, ny = tx1 - tx0 + 1, ty1 - ty0 + 1
        self.say("Reading the shore from the topo map (%s at zoom %d)" % (sea_plural(nx * ny, "tile"), z))
        land = np.zeros((ny * 256, nx * 256), dtype=bool)
        seen = collections.Counter()
        missing = 0

        def tile(tx, ty):
            try:
                img = self.topo(z, tx, ty)
            except Exception as e:
                if type(e).__name__ != "Failed":  # the builder's "this tile wouldn't come"
                    raise
                return False
            if img is None:
                return None
            rgba = img.convert("RGBA")
            return np.asarray(rgba.resize((256, 256)) if rgba.size != (256, 256) else rgba)
        # once through for the sea's colour as the topo map really has it, once more (from the PC now) for the land
        for ty in range(ty0, ty1 + 1):
            for tx in range(tx0, tx1 + 1):
                a = tile(tx, ty)
                if a is False:
                    missing += 1
                if a is None or a is False:
                    continue
                blue = a[::4, ::4]
                blue = blue[(blue[..., 3] > 127) & (blue[..., 2].astype(np.int16) >= blue[..., 0].astype(np.int16) + 10)]
                seen.update(map(tuple, (blue[:, :3] >> 1 << 1).tolist()))
        if missing:
            raise self.stop("%s of the topo map wouldn't come, and the shore can't be read without them. Run the "
                            "same command again: it only asks for what's missing." % sea_plural(missing, "tile"))
        if seen:
            top = np.array(seen.most_common(1)[0][0], dtype=np.int16)
            if np.abs(top - np.array(self.sea_rgb, dtype=np.int16)).max() <= 40:
                self.sea_rgb = tuple(int(v) for v in top)
        want = np.array(self.sea_rgb, dtype=np.int16)
        for ty in range(ty0, ty1 + 1):
            for tx in range(tx0, tx1 + 1):
                a = tile(tx, ty)
                if a is None or a is False:
                    continue
                wet = (np.abs(a[..., :3].astype(np.int16) - want).max(axis=2) <= sea.SEA_TOL) | (a[..., 3] < 128)
                land[(ty - ty0) * 256:(ty - ty0 + 1) * 256, (tx - tx0) * 256:(tx - tx0 + 1) * 256] = ~wet
        # names and symbols printed on the sea are a pixel or two wide: land is at least three
        solid = ~grow(~land, 1)
        pick = Image.new("1", (nx * 256, ny * 256), 0)
        draw = ImageDraw.Draw(pick)

        def px(poly):
            out = []
            for lon, lat in poly:
                x, y = sea.lonlat_to_px(lon, lat, z)
                out.append((x - tx0 * 256, y - ty0 * 256))
            return out
        for _, poly in self.areas:
            draw.polygon(px(poly), fill=1)
        coast = solid & np.asarray(pick, dtype=bool)
        k = z - self.SHORE_Z
        f = 1 << k
        small = coast.reshape(ny * 256 // f, f, nx * 256 // f, f).any(axis=(1, 3))
        mid_lat = (lat0 + lat1) / 2
        metres = 156543.03392 / (1 << self.SHORE_Z) * math.cos(math.radians(mid_lat))
        inside = spread(small, sea.SHORE_M / metres)
        if self.west:
            east = Image.new("1", (small.shape[1], small.shape[0]), 0)
            line = [(x / f, y / f) for x, y in px(self.west)]
            ImageDraw.Draw(east).polygon(line + [(small.shape[1] + 9, line[-1][1]), (small.shape[1] + 9, line[0][1])],
                                         fill=1)
            inside &= np.asarray(east, dtype=bool)
        self.inside = inside
        self.land = solid.reshape(ny * 256 // f, f, nx * 256 // f, f).mean(axis=(1, 3)) > 0.5
        self.origin = (tx0 >> k, ty0 >> k)
        if not small.any():
            raise self.stop("The topo map shows no land in the map's area, so there is no shore to work from. Is "
                            "the topo map's sea a new colour? Say what it printed when you ask about this.")

    def within(self, lon, lat, land=False):
        """Are these places within the map's limits? (arrays) With land: (within, on the topo map's land)"""
        self.limits()
        n = 256.0 * (1 << self.SHORE_Z)
        x = ((lon + 180.0) / 360.0 * n).astype(np.int64) - self.origin[0] * 256
        la = np.radians(lat)
        y = ((1.0 - np.arcsinh(np.tan(la)) / math.pi) / 2.0 * n).astype(np.int64) - self.origin[1] * 256
        h, w = self.inside.shape
        ok = (x >= 0) & (x < w) & (y >= 0) & (y < h)
        x, y = np.clip(x, 0, w - 1), np.clip(y, 0, h - 1)
        if land:
            return ok & self.inside[y, x], ok & self.land[y, x]
        return ok & self.inside[y, x]

    def area_of(self, lon, lat):
        """Which area a place belongs to: the nearest (of two as near, an island before the mainland). Its name."""
        best = None
        for name, poly in reversed(self.areas):
            lons, lats = [p[0] for p in poly], [p[1] for p in poly]
            dx = max(min(lons) - lon, 0.0, lon - max(lons)) * math.cos(math.radians(lat))
            dy = max(min(lats) - lat, 0.0, lat - max(lats))
            if best is None or math.hypot(dx, dy) < best[0]:
                best = (math.hypot(dx, dy), name)
        return best[1]

    def tiles(self, z):
        """The tiles at zoom z that the limits touch; the LiDAR for them is fetched now, several tiles at once"""
        self.limits()
        k = z - self.SHORE_Z
        if k < 0 or k > 8:
            raise ValueError("the sea floor's closest zoom is from %d to %d" % (self.SHORE_Z, self.SHORE_Z + 8))
        side = 256 >> k
        h, w = self.inside.shape
        any_in = self.inside.reshape(h // side, side, w // side, side).any(axis=(1, 3))
        out = [((self.origin[0] << k) + int(i), (self.origin[1] << k) + int(j)) for j, i in zip(*np.nonzero(any_in))]
        boxes = []
        n = float(1 << z)
        for x, y in out:
            lat1 = math.degrees(math.atan(math.sinh(math.pi * (1 - 2 * y / n))))
            lat0 = math.degrees(math.atan(math.sinh(math.pi * (1 - 2 * (y + 1) / n))))
            boxes.append((x / n * 360.0 - 180.0, lat0, (x + 1) / n * 360.0 - 180.0, lat1))
        for s in self.sources:
            if hasattr(s, "plan"):
                s.plan(boxes)
        return out

    # -- the depths
    def sample(self, lon, lat):
        """(depths in metres below chart datum, how good, within the limits) at a tile's places"""
        inside, land = self.within(lon, lat, land=True)
        dep = np.full(lon.shape, np.nan, dtype=np.float32)
        qual = np.zeros(lon.shape, dtype=np.uint8)
        if not inside.any():
            return dep, qual, inside
        area = self.area_of(float(lon.mean()), float(lat.mean()))
        q = Query(lon, lat)
        for s in self.sources:
            need = inside & ~np.isfinite(dep)
            if not need.any():
                break
            v = s.sample(q)
            if v is None:
                continue
            take = need & np.isfinite(v)
            if take.any():
                dep[take] = v[take]
                qual[take] = s.quality
                self.filled[s.name] += int((take & (v <= sea.MAX_DEPTH) & (v > -sea.DRIES)).sum())
        water = inside & ~land
        self.water[area] += int(water.sum())
        self.known[area] += int((water & np.isfinite(dep)).sum())
        self.surveyed[area] += int((water & (qual >= sea.Q_SURVEY)).sum())
        with np.errstate(invalid="ignore"):
            self.deep[area] += int((water & (dep > sea.MAX_DEPTH)).sum())
        return dep, qual, inside

    # -- the topo map underneath
    def base(self, z, x, y, sea_rgb):
        key = (z, x, y)
        if key in self.bases:  # a tile is wanted again by each of the four tiles drawn over it a zoom closer
            self.bases.move_to_end(key)
            return self.bases[key]
        img = self.topo(z, x, y)
        got = None
        if img is not None:
            rgba = img.convert("RGBA")
            if rgba.size != (256, 256):
                rgba = rgba.resize((256, 256))
            bg = Image.new("RGBA", rgba.size, tuple(sea_rgb) + (255,))
            got = np.asarray(Image.alpha_composite(bg, rgba).convert("RGB")).copy()
        self.bases[key] = got
        if len(self.bases) > 48:
            self.bases.popitem(last=False)
        return got

    # -- the names
    def printed_points(self):
        """The topo map's own names to write over it as well, where its print is too small (after name_points())"""
        return [p for p in self.on_topo if bool(self.within(np.array([p[0]]), np.array([p[1]]))[0])]

    def name_points(self):
        if self.names is None:
            return []
        if self.named is not None:  # they were asked for already
            return self.named
        points, unplaced = self.names()
        self.limits()
        keep = self.named = []
        for p in points:
            if bool(self.within(np.array([p[0]]), np.array([p[1]]))[0]):
                keep.append(p)
        for c in self.closed:
            keep.append(((c.box[0] + c.box[2]) / 2, (c.box[1] + c.box[3]) / 2, short_name(c.name), "x", 0))
        self.say("Names: %d on the map%s" % (len(keep) - len(self.closed), "" if not unplaced else (
            "; %d local ones have no place yet (sea_names.csv): %s" % (len(unplaced), ", ".join(unplaced[:60])))))
        return keep

    def report(self):
        """Where the depths came from, said at the end; and first, again, any closed area that's missing"""
        if self.closed_note.startswith("WARNING"):
            self.say(self.closed_note + " (doc.govt.nz has the boundaries)")
        total = sum(self.filled.values())
        if not total:
            self.say("No depths were found for this area: nothing to draw. Check the keys and --sea-data.")
            return
        self.say("Where the depths came from:")
        for s in self.sources:
            n = self.filled.get(s.name, 0)
            if n:
                self.say("  %4.1f%%  %s%s" % (100.0 * n / total, s.name,
                                             "" if s.quality >= sea.Q_SURVEY else "  (coarse: broken contours)"))
        self.say("How much of each area's water, out to %g km, has depths:" % (sea.SHORE_M / 1000))
        thin = []
        for name, _ in self.areas:
            w = self.water.get(name, 0)
            if not w:
                continue
            known, good = 100.0 * self.known.get(name, 0) / w, 100.0 * self.surveyed.get(name, 0) / w
            self.say("  %3.0f%%  %s (%.0f%% surveyed; %.0f%% is deeper than %g m and left off)"
                     % (known, name, good, 100.0 * self.deep.get(name, 0) / w, sea.MAX_DEPTH))
            if known < 60.0:
                thin.append(name)
        if thin:
            self.say("Little or nothing covers %s. docs/maps.md (Build the sea floor) lists the free depth files to "
                     "put in the --sea-data folder." % " or ".join(thin))
        self.say("--shore-km and --max-depth change how far out and how deep it goes.")


def real(a, bm, net):
    """The real coast: the keys are asked for (never kept, never shown), and each source is set up"""
    say = bm.say
    lds = (os.environ.get("LINZ_LDS_KEY") or getpass.getpass("LINZ Data Service API key (not saved): ")).strip()
    if not lds:
        raise bm.Halt("A LINZ Data Service key is needed (data.linz.govt.nz, your name, API Keys)")
    bmk = os.environ.get("LINZ_BASEMAPS_KEY")
    if bmk is None:
        bmk = getpass.getpass("LINZ Basemaps API key for the coastal LiDAR, or a tile link with it in (not saved; "
                              "just Enter leaves the LiDAR out): ")
    m = re.search(r"[?&]api=([^&\s]+)", bmk or "")
    bmk = m.group(1) if m else (bmk or "").strip()
    try:
        os.makedirs(os.path.join(a.cache, "sea"), exist_ok=True)
    except OSError as e:
        raise bm.Halt("Can't make the folder %s: %s" % (a.cache, e.strerror or e))
    say("Downloaded tiles are kept in %s (%s)." % (a.cache, bm.free_text(a.cache)))
    src = bm.Source(lds, a.cache, net, False, 0)

    def topo(z, x, y):
        layer = bm.LAYER_TOPO50 if z >= a.topo50_from else bm.LAYER_TOPO250
        return src.tile(layer, z, x, y)[0]

    def tides(year):
        """LINZ's tide table for Whitianga: one saved in the --sea-data folder, one kept from before, or LINZ's"""
        path = os.path.join(a.cache, "sea", "whitianga-%d.csv" % year)
        places = [path]
        for root, _, files in os.walk(a.sea_data) if a.sea_data else ():
            places += [os.path.join(root, f) for f in files if f.lower().endswith(".csv") and str(year) in f]
        for p in places:
            try:
                with open(p, encoding="utf-8-sig", errors="replace") as f:
                    t = tide_rows(f.read())
                if t:
                    return t
            except OSError:
                pass
        try:
            status, body, _ = src.ask(TIDES.format(year=year))
        except Exception:
            status, body = 0, b""
        t = tide_rows(body.decode("utf-8-sig", "replace")) if status == 200 else []
        if t:
            with open(path, "wb") as f:
                f.write(body)
        else:
            say("  LINZ's tide table for Whitianga, %d, didn't come (%s)" % (year, "HTTP %d" % status if status
                                                                             else "no answer"))
        return t

    sources = []
    heights = None
    if a.sea_data:
        if not os.path.isdir(a.sea_data):
            raise bm.Halt("--sea-data %s isn't a folder" % a.sea_data)
        say("Depth files in %s:" % a.sea_data)
        rasters = local_rasters(a.sea_data, os.path.join(a.cache, "sea", "unzipped"), say)
        if not rasters:
            say("  no depth models that can be used (GeoTIFFs, or zips of them)")
        files = Files(rasters, say)
        for r in rasters:
            sources.append(_FileSource(files, r))
        logs = read_logs(a.sea_data, say)
        if logs:
            good, rough = reduce_logs(logs, tides, a.sounder_offset)
            say("  sounder logs: %d soundings brought to chart datum with Whitianga's tides%s" % (
                len(good), "" if not len(rough) else "; for %d the tide isn't known (no time, or no table for that "
                "year), so they count as an estimate" % len(rough)))
            sources += [Sounder(p, exact) for p, exact in ((good, True), (rough, False)) if len(p)]
    if bmk:
        net2 = bm.Net(a.rate or 12.0)  # Basemaps allows 1,000 tiles a minute
        net2.stop = net.stop  # one Ctrl+C stops both,
        net2.halt = net.halt  # and whatever stops one stops the other, with the reason where it's looked for

        class Heights(bm.Source):
            """LINZ Basemaps' coastal elevation, as the aerial photos are asked for (the same key and limits)"""

            def where(self, layer, z, x, y, host=None):
                return (ELEV_URL.format(z=z, x=x, y=y, key=self.key),
                        os.path.join(self.cache, "sea", "elevation-coastal", str(z), str(x), "%d.png" % y))

            def ready(self, layer, z):
                if self.probe:
                    return
                with self.once:
                    if self.probe:
                        return
                    fx, fy = quad_px(np.array([175.705]), np.array([-36.833]), z)  # Whitianga
                    x, y = int(fx[0]) >> 8, int(fy[0]) >> 8
                    why = "no answer"
                    for attempt in range(4):
                        self.net.turn(probe=True)
                        try:
                            status, body, after = self.ask(self.where(layer, z, x, y)[0])
                        except Exception as e:
                            why = bm.brief(e)
                        else:
                            if status == 200 and bm.decode(body) is not None:
                                self.probe = (layer, z, x, y)
                                return
                            if status == 429:
                                self.net.slow(self.busy_wait(after), self.busy_hint(layer))
                                continue
                            if self.no_key(layer, status):
                                raise self.net.halt(bm.Halt(self.key_msg(layer, status)))
                            why = "HTTP %d" % status if status != 200 else "what came wasn't a tile"
                        self.net.nap(2)
                    raise self.net.halt(bm.Halt(
                        "LINZ Basemaps didn't send a test tile of the coastal heights (%s). Check the internet "
                        "connection and the key, then run it again." % why))

        heights = Heights(bmk, a.cache, net2, False, 0)
        sources.append(Lidar(lambda z, x, y: heights.tile(bm.AERIAL, z, x, y)[0], say, a.workers))
    else:
        say("No Basemaps key: LINZ's coastal LiDAR is left out.")

    def get(url):
        for attempt in range(3):
            net.turn()
            try:
                status, body, _ = src.ask(url)
            except Exception:
                status, body = 0, None
            if status == 200 and body:
                return body
            net.nap(3.0 * (attempt + 1))
        return None
    sources.append(NiwaGrid(get, os.path.join(a.cache, "sea", "niwa-bop25"), say, NIWA_BOP_BOX, NIWA_BOP))

    def chart():
        """The chart's depths, kept on the PC once they've come"""
        box = coast.bounds()
        path = os.path.join(a.cache, "sea", "chart-%s.npz" % "_".join("%.3f" % v for v in box))
        try:
            with np.load(path) as f:
                return f["points"]
        except Exception:
            pass
        wfs = Wfs(src.ask, lds, net.nap)
        say("Asking LINZ for the charts' soundings and depth contours")
        got, why = {}, None
        for layer in (LAYER_SOUNDINGS, LAYER_CONTOURS):
            try:
                got[layer] = wfs.features(layer, box)
            except NotUsable as e:
                why = e
        if not got:
            raise why
        pts = chart_points(got.get(LAYER_SOUNDINGS, ()), got.get(LAYER_CONTOURS, ()))
        if why is None and len(pts):
            with open(path + ".tmp", "wb") as f:
                np.savez_compressed(f, points=pts)
            os.replace(path + ".tmp", path)
        return pts

    coast = Coast(topo, sources, None, areas=AREAS, west=WEST, sea_rgb=bm.SEA, say=say, stop=bm.Halt,
                  credit="Depths: LINZ (CC BY 4.0) and NIWA (Lamarche et al. 2018). Names: NZ Gazetteer (LINZ) "
                         "and local knowledge.")

    def names():
        rows = read_names(os.path.join(os.path.dirname(os.path.abspath(__file__)), "sea_names.csv"))
        wfs = Wfs(src.ask, lds, net.nap)
        box = coast.bounds()
        official = printed = None
        try:
            official = official_names(wfs.features(LAYER_GAZETTEER, box))
        except NotUsable as e:
            # LINZ's other copy of the same names, which needs no key
            try:
                official = official_names(Arc(src.ask, net.nap, GAZETTEER_ARC).features(box))
            except NotUsable as e2:
                say("The NZ Gazetteer's names didn't come (from the LINZ Data Service: %s; from LINZ's map server: "
                    "%s): the map gets the local names only this time." % (e, e2))
        if official is not None:
            typed = sum(1 for o in official if any(k[0] in o[1].lower() for k in KINDS))
            say("The NZ Gazetteer has %d names in the area, %d of them of the sea and shore." % (len(official), typed))
            try:
                feats = wfs.features(LAYER_TOPO50_NAMES, box)
                printed = printed_names(feats) if len(feats) >= FEW_NAMES else None
            except NotUsable:
                printed = None
            if printed is None:
                say("The topo map's own list of names didn't come: rocks, bays and points are left to the topo map, "
                    "reefs and banks are named.")
            else:
                say("The topo map prints %d names here: the sea floor adds the ones it doesn't." % len(feats))
        try:  # and the names on the charts, which have some the Gazetteer hasn't
            extra = chart_names(wfs.features(LAYER_SEA_NAMES, box))
            say("LINZ's charts have %d names of sea places in the area." % len(extra))
            official = (official or []) + new_names(extra, official or [])
        except NotUsable:
            pass  # the Gazetteer has nearly all of them
        on_map = []
        got = choose_names(rows, official, printed, on_map)
        coast.on_topo = far_names(on_map, feats) if printed is not None else []
        return got
    coast.names = names
    coast.sources.append(Chart(chart, coast.bounds(), lambda lon, lat: coast.within(lon, lat, land=True)[1], say))
    coast.sources.sort(key=lambda s: s.rank)
    coast.closed, coast.closed_note = get_closed(src.ask, net.nap, coast.bounds(), a.sea_data,
                                                 os.path.join(a.cache, "sea", "closed.json"), say)

    def check():
        """--check: one small thing from each server. Says what works, and what the map would be without the rest."""
        box = (175.72, -36.47, 175.82, -36.40)  # Cuvier Island
        wfs = Wfs(src.ask, lds, lambda s: None)
        bad = []

        def test(what, without, get):
            try:
                say("  OK    %s: %s" % (what, get()))
            except (NotUsable, bm.Halt, bm.Failed) as e:
                bad.append(what)
                say("  NO    %s: %s. Without it: %s" % (what, str(e).strip().rstrip("."), without))
            except (KeyboardInterrupt, bm.Stopped):
                raise
            except Exception as e:
                bad.append(what)
                say("  NO    %s: %s. Without it: %s" % (what, type(e).__name__, without))

        def tile(get, z, x, y):
            img = get(z, x, y)
            if img is None:
                raise NotUsable("an empty tile")
            return "a tile came"

        def gazetteer():
            return "%d on this coast" % len(official_names(wfs.features(LAYER_GAZETTEER, coast.bounds())))

        def topo_names():
            n = len(wfs.features(LAYER_TOPO50_NAMES, coast.bounds()))
            if n < FEW_NAMES:
                raise NotUsable("only %d came" % n)
            return "%d on this coast" % n

        def sea_names():
            try:
                n = len(chart_names(wfs.features(LAYER_SEA_NAMES, coast.bounds())))
            except Nothing:
                n = 0  # it has a few hundred for the whole country
            return "%s on this coast" % (n or "none")

        def depths(layer, sounding):
            f = wfs.features(layer, box)
            p = chart_points(f, ()) if sounding else chart_points((), f)
            if not len(p):
                raise NotUsable("%d came, but no depth could be read from them (fields: %s; shape: %s)" % (
                    len(f), ", ".join(sorted(f[0].get("properties") or {})), (f[0].get("geometry") or {}).get("type")))
            return "%d round Cuvier, %.1f to %.1f m" % (len(f), p[:, 2].min(), p[:, 2].max())

        def niwa():
            v = NiwaGrid(get, os.path.join(a.cache, "sea", "niwa-bop25"), lambda s: None, NIWA_BOP_BOX,
                         NIWA_BOP).sample(Query(*np.meshgrid(np.linspace(176.02, 176.14, 40), np.linspace(-37.0, -36.9, 40))))
            if v is None or not np.isfinite(v).any():
                raise NotUsable("no depths came")
            return "depths round the Aldermen, to %.0f m" % np.nanmax(v)

        def closed():
            if coast.closed_note.startswith("WARNING"):
                raise NotUsable(coast.closed_note[9:])
            return "all %d of this coast's" % len(CLOSED_HERE)

        def tide():
            t = tides(datetime.date.today().year)
            if not t:
                raise NotUsable("no table came")
            return "Whitianga, %d tides this year" % len(t)
        say("Trying the keys and every server:")
        cx, cy = (int(v) // 256 for v in sea.lonlat_to_px(175.77, -36.44, 14))
        test("LINZ topo maps", "no map at all", lambda: tile(topo, 14, cx, cy))
        if heights is not None:
            hx, hy = (int(v[0]) >> 8 for v in quad_px(np.array([175.705]), np.array([-36.833]), Lidar.LOOK))
            test("LINZ coastal LiDAR", "no 1 m depths along the shore",
                 lambda: tile(lambda z, x, y: heights.tile(bm.AERIAL, z, x, y)[0], Lidar.LOOK, hx, hy))
        test("LINZ chart soundings", "little or nothing round Cuvier", lambda: depths(LAYER_SOUNDINGS, True))
        test("LINZ chart contours", "a rougher Cuvier", lambda: depths(LAYER_CONTOURS, False))
        test("NIWA's grid", "gaps round the Aldermen and Mayor Island", niwa)
        test("NZ Gazetteer names", "it asks LINZ's other server", gazetteer)
        test("Topo map's own names", "rocks, bays and points left to the topo map", topo_names)
        test("Chart names", "a few names fewer", sea_names)
        test("Closed areas (DOC)", "a map that looks open where it isn't", closed)
        test("Tide tables", "sounder logs count as estimates", tide)
        say("Everything answered. To make the map, run it again without --check." if not bad else
            "%d of these didn't answer: %s. Nothing was drawn. %s" % (
                len(bad), ", ".join(bad), "The map can't be made until the topo maps come." if "LINZ topo maps" in bad else
                "The map can be made without them, as said beside each: run it again without --check."))
        return 0 if not bad else 3
    coast.check = check
    return coast


class _FileSource:
    """One of the user's depth files, as a source"""

    def __init__(self, files, raster):
        self.files = files
        self.raster = raster
        self.name = "%s (%.4g m)" % (raster.name, raster.cell)
        self.rank = raster.rank - 0.5 if raster.cell <= 1.5 else raster.rank
        self.quality = raster.quality

    def sample(self, q):
        return self.files.sample(self.raster, q)
