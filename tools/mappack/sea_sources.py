#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 The Tropo Deck Authors
"""Where the sea-floor map's depths, shore and names come from (build_mappack.py --sea; sea.py draws them).

The depths, the finest first, each filling only what the ones before it left empty, and brought to them where they
meet (sea_join.py):

  * depth files of your own (--sea-data: a folder of GeoTIFFs, or the zips LINZ sends them in). LINZ's depth
    models on the LINZ Data Service are free, and so is anything LINZ sends you from its archive;
  * sounder logs of your own in the same folder (GPX, CSV or NMEA), brought to chart datum with LINZ's tide
    tables for Whitianga, close beside where the boat went;
  * LINZ's coastal LiDAR, 1 m (3D Coastal Mapping, 2024-26), as height tiles from LINZ Basemaps;
  * NIWA's Hauraki Gulf grid, 20 m (Mackay 2025, on Zenodo): the Coromandel's north and east as far as Cuvier Island;
  * NIWA's Bay of Plenty grid, 25 m (Lamarche et al. 2018), from NIWA's image server: south of 36 46 S;
  * LINZ's chart soundings and depth contours (the LINZ Data Service), with the depths between them worked out
    from them: an estimate, and what there is round the outer Mercury Islands;
  * the ocean grid of the Global Multi-Resolution Topography (GMRT), a value every kilometre or so, set to the charts'
    soundings: the open sea beyond all of those.

A rock or a shoal on LINZ's charts that a grid runs over is put back in it.

The shore is the topo map's own: the map goes SHORE_M out from the land the areas below pick out (the topo
tiles say what is land). The names are the NZ Gazetteer's (LINZ) that the topo map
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
import hashlib
import io
import json
import math
import os
import re
import struct
import unicodedata
import time
import zipfile
import zlib
from xml.etree import ElementTree
from concurrent.futures import ThreadPoolExecutor
from urllib.parse import quote

import numpy as np
from PIL import Image, ImageDraw

import sea
import sea_join
import sea_print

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
# Nothing west of this line (north to south): along Great Barrier Island, over to Cape Colville, and down the peninsula. The
# Hauraki Gulf and the Firth of Thames, on the other side of it, are another map
WEST = ((175.41, -35.50), (175.41, -36.20), (175.335, -36.40), (175.335, -36.47), (175.45, -36.60), (175.52, -36.80),
        (175.60, -36.80), (175.60, -38.20))

CD_BELOW_NZVD = 1.26  # metres: chart datum under NZVD2016 on this coast (mean sea level is about 1.14 m above
#                       chart datum at Whitianga and Tauranga, and 0.12 m under NZVD2016)
ELEV_URL = ("https://basemaps.linz.govt.nz/v1/tiles/elevation-coastal/NZTM2000Quad/{z}/{x}/{y}.png"
            "?api={key}&pipeline=terrain-rgb")
NIWA_BOP = "https://gis.niwa.co.nz/raster/rest/services/Bay_of_Plenty_25m_DTM/ImageServer"
NIWA_BOP_BOX = (175.62, -38.10, 178.28, -36.77)  # what that grid covers (lon0, lat0, lon1, lat1)
# NIWA's Hauraki Gulf BathyTopo Digital Elevation Model (K. Mackay 2025, CC BY 4.0): one file, 223 MB, and its MD5
HAURAKI = "https://zenodo.org/api/records/15887269/files/Hauraki_topobathy_DEM.tif/content"
HAURAKI_PAGE = "https://zenodo.org/records/15887269"
HAURAKI_FILE = "Hauraki_topobathy_DEM.tif"
HAURAKI_SIZE, HAURAKI_MD5 = 222.9e6, "5c582a02eea1102c012b6edf08024cb4"
HAURAKI_BOX = (174.34, -37.31, 175.83, -35.67)
# The Global Multi-Resolution Topography synthesis (Ryan et al. 2009, CC BY 4.0): asked for the map's box at once
GMRT = ("https://www.gmrt.org/services/GridServer?north=%.4f&west=%.4f&east=%.4f&south=%.4f&layer=topo&format=geotiff"
        "&mresolution=200")
WFS_URL = ("https://data.linz.govt.nz/services;key={key}/wfs?service=WFS&version=2.0.0&request=GetFeature"
           "&typeNames=layer-{layer}&outputFormat=json&srsName=EPSG:4326&count={count}&startIndex={start}{where}")
LAYER_GAZETTEER = 51681  # NZ Place Names (NZGB)
# The same names as LINZ also publishes them, with no key: asked when the LINZ Data Service won't give them
GAZETTEER_ARC = ("https://services.arcgis.com/xdsHIIxuCWByZiCB/ArcGIS/rest/services/LINZ_NZ_Place_Names/"
                 "FeatureServer/0")
LAYER_SOUNDINGS = 50866  # Sounding points (Hydro, 1:22k - 1:90k): the 1:45,000 electronic charts, Cuvier's among them
LAYER_CONTOURS = 50554  # Depth contour polyline (Hydro, 1:22k - 1:90k)
LAYER_FAR_SOUNDINGS = 50506  # the same of the smaller charts (1:90k - 1:350k), which go further out
LAYER_FAR_CONTOURS = 50448
# Rocks, wrecks and obstructions under the water, of the charts of harbours, of the coast close to and of the coast
LAYERS_ROCKS = (50755, 50626, 50513, 50763, 50633, 50518, 50709, 50586, 50478)
LAYER_SEA_NAMES = 50604  # Sea area/named water area points (Hydro, 1:22k - 1:90k): the names printed on the chart
# NZ Bathymetric Surface Model Index: the outline of every depth model LINZ itself holds, with the name of the one to
# download where it has put it up (lds_name) and the survey it is of. The first is the one it keeps up to date (Sept 2026);
# its layers' own pages still point at the second
LAYERS_SURVEYS = (122710, 95574)
SURVEYS_PAGE = "https://data.linz.govt.nz/data/category/hydrographic-maritime/bathymetric-surfaces/"
SURVEYS_ASK = "hydro@linz.govt.nz"
LAYER_TOPO50_NAMES = 50280  # NZ Geographic Names (Topo, 1:50k): what the topo map prints,
LAYER_TOPO250_NAMES = 50164  # and the 1:250,000 one, the map when it's zoomed well out
# the layers LINZ keeps in NZTM (the topo maps'); its charts and Gazetteer are in degrees
IN_METRES = (LAYER_TOPO50_NAMES, LAYER_TOPO250_NAMES)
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
# The Bay of Plenty Regional Council's, where nothing may be taken either (since 11 August 2021). The first one's corners are
# as LINZ gave them to mariners (Notices to Mariners, 17 September 2021); the other two's aren't known here, so what they
# are round has a sign on it and no line
MOTITI = "Motiti Protection Area"
CLOSED_MORE = ((MOTITI + " / Otaiti (Astrolabe Reef)", (
    (176.41650, -37.52417), (176.44200, -37.52683), (176.42550, -37.58150), (176.36183, -37.60067), (176.35000, -37.59133),
    (176.34600, -37.58017))),)
CLOSED_SIGNS = ((MOTITI + " / Motuhaku Island (Schooner Rocks)", 176.52656, -37.60798),
                (MOTITI + " / Motunau Island (Plate Island)", 176.56019, -37.66229))
# How far out a survey's depths may be, 19 times in 20 (metres), as LINZ says of each: where two cover the same water the
# better one is the map, whichever is finer. By words in the file's name; then what is usual of its kind and its year
STATED = ((("bay-of-plenty", "multibeam", "2012"), 0.2), (("bay-of-plenty", "multibeam", "2024"), 0.31),
          (("whitianga-harbour", "multibeam"), 0.2), (("whitianga-harbour", "lidar"), 0.47),
          (("mercury", "multibeam", "2009"), 0.4), (("coromandel", "multibeam", "2020"), 0.51),
          (("great-barrier", "multibeam", "2008"), 0.7), (("motiti", "lidar"), 0.47), (("great-mercury", "lidar"), 0.47),
          (("auckland", "disposal", "2008"), 0.9), (("explosives", "dumping", "2008"), 0.7))
USUAL = {"multibeam": 0.3, "old multibeam": 0.4, "lidar": 0.5, "coastal lidar": 0.35, "sounder": 0.5}
# Which of two surveys is used where both have a depth: the one whose depths, read off its grid, are likely to be nearer
# the truth. That is its own error and what its grid can't show: half a cell from a measured depth, on ground that slopes
# 1 in 5, the depth is a tenth of the cell's width off. So a 2 m grid good to 0.5 m comes before a 5 m grid good to 0.4 m,
# and a 2 m grid good to 0.2 m before them both
GRID_HIDES = 0.1


def out_by(accuracy, cell):
    """How far out a depth read off a survey's grid may be, in metres: what the survey may be out by, and what a grid of
    cells that size can't show"""
    return math.hypot(accuracy, GRID_HIDES * cell)


def slug(name):
    """A file's name as the LINZ Data Service writes one: small letters and figures with hyphens between, no long vowels"""
    bare = "".join(c for c in unicodedata.normalize("NFD", name) if not unicodedata.combining(c))
    return re.sub(r"[^a-z0-9]+", "-", bare.lower())


def stated(name):
    """How far out LINZ says a survey's depths may be, for the ones known here by their names; None for any other"""
    low = slug(name)
    for words, metres in STATED:
        if all(w in low for w in words):
            return metres
    return None


def said_of(text):
    """The same out of the words that come with a file: the LINZ Data Service puts a layer's description in the zip beside
    it ("Vertical accuracy is +/- 0.2m (95%)"). None where they don't say"""
    m = re.search(r"vertical\s+accuracy\s*(?:is|of|was|=|:)?\s*(?:approximately|approx\.?|about|better\s+than|within)?\s*"
                  r"(?:\+\s*/?\s*-|\u00b1|&#177;|&#xb1;|&plusmn;)?\s*(\d+(?:\.\d+)?)\s*m(?![a-z])", text, re.I)
    if not m:
        return None
    metres = float(m.group(1))
    return metres if 0.02 <= metres <= 30.0 else None


def datum_of(text):
    """What the same words say a file's depths are measured from: "cd" (chart datum, or the lowest astronomical tide LINZ's
    depth models have, which is the same to a hand's width), "nzvd" (NZVD2016, as the land's heights are), another datum as
    they name it, or None where they don't say"""
    m = re.search(r"vertical\s+datum\s*(?:is|:|=)?\s*([^.\n<;]{3,60})", text, re.I)
    if not m:
        return None
    name = " ".join(m.group(1).split())
    low = name.lower()
    if "lowest astronomical" in low or "chart datum" in low or re.search(r"\b(lat|cd)\b", low):
        return "cd"
    if "nzvd" in low or "new zealand vertical datum" in low:
        return "nzvd"
    return name


def how_good(name, cell):
    """(how far out a depth file's depths may be, the year of its survey or 0), from its name"""
    low = slug(name)
    years = [int(y) for y in re.findall(r"(?<!\d)(19[5-9]\d|20[0-4]\d)(?!\d)", low)]
    year = max(years) if years else 0
    metres = stated(name)
    if metres is not None:
        return metres, year
    if "lidar" in low:
        return USUAL["lidar"], year
    return USUAL["multibeam" if year >= 2013 else "old multibeam"], year


# A line every half metre is for a survey that may be out by no more than a third of a metre (the lines are then one and a
# half times its error apart), on a grid of 2.5 m or finer. LINZ gives its ships' surveys of the last few years as 0.3 or
# 0.31 m (Hawke's Bay 2022, the Bay of Plenty 2024), and its older ones here as 0.4 m and more
BEST, BEST_CELL = 1.0 / 3.0, 2.5
SURVEY_CELL = 10.0  # metres: a grid this fine or finer counts as a survey (whole contours, tenths in the shallows),
GRID_CELL = 30.0  # one up to this as a grid (a contour every 2 m), and a coarser one as an estimate (broken contours)
# How a source is brought to a better one where they meet (sea_join.spread()): over how many metres a usual difference dies
# out, over how many the rest of a bigger one does, and how many metres of depth is usual
JOIN = {sea.Q_BEST: (120.0, 60.0, 1.0), sea.Q_SURVEY: (120.0, 60.0, 1.0), sea.Q_GRID: (600.0, 120.0, 2.5), sea.Q_ESTIMATE: (1500.0, 300.0, 8.0),
        sea.Q_ROUGH: (1900.0, 600.0, 15.0)}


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
SLOW = (2193, 32760, 32759)  # the ones that take a long sum for each place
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


def cubic(grid, fx, fy):
    """The same, along a smooth curve through the values (Catmull and Rom's): the contours of a coarse grid come out round,
    and it still has every value it was given. Where any of the sixteen values round a place is missing, as bilinear()"""
    h, w = grid.shape
    x0 = np.floor(fx).astype(np.int64)
    y0 = np.floor(fy).astype(np.int64)
    inner = (x0 >= 1) & (x0 < w - 2) & (y0 >= 1) & (y0 < h - 2)
    if not inner.any():
        return bilinear(grid, fx, fy)

    def weights(t):
        t2, t3 = t * t, t * t * t
        return (0.5 * (2 * t2 - t3 - t), 0.5 * (3 * t3 - 5 * t2 + 2), 0.5 * (4 * t2 - 3 * t3 + t), 0.5 * (t3 - t2))
    wx, wy = weights((fx - x0).astype(np.float32)), weights((fy - y0).astype(np.float32))
    xs, ys = np.clip(x0, 1, max(1, w - 3)), np.clip(y0, 1, max(1, h - 3))
    out = np.zeros(fx.shape, dtype=np.float32)
    for j in range(4):
        row = np.zeros(fx.shape, dtype=np.float32)
        for i in range(4):
            row += grid[ys + j - 1, xs + i - 1] * wx[i]
        out += row * wy[j]
    # never shallower or deeper than the four values round the place: a curve through a step would go past it
    four = [grid[ys + j, xs + i] for j in (0, 1) for i in (0, 1)]
    with np.errstate(invalid="ignore"):
        out = np.clip(out, np.minimum.reduce(four), np.maximum.reduce(four))
    ok = inner & np.isfinite(out)
    return out if ok.all() else np.where(ok, out, bilinear(grid, fx, fy))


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
            self._xy[epsg] = self._quick(epsg) if epsg in SLOW else CRS[epsg][1](self.lon, self.lat)
        return self._xy[epsg]

    def _quick(self, epsg):
        """The same of a grid of places (a tile's), for the projections that take long: worked out at every few of them, no
        more than 500 m apart, and in a straight line between, which is within a centimetre"""
        lon, lat = self.lon, self.lat
        h, w = lon.shape if lon.ndim == 2 else (0, 0)
        if h < 24 or w < 24 or not ((lon[0] == lon[-1]).all() and (lat[:, 0] == lat[:, -1]).all()):
            return CRS[epsg][1](lon, lat)
        wide = max(abs(float(lon[0, -1] - lon[0, 0])) * 88000.0 / (w - 1), abs(float(lat[-1, 0] - lat[0, 0])) * 111000.0 / (h - 1))
        step = int(min(16.0, 500.0 / max(wide, 1e-6)))
        if step < 4:
            return CRS[epsg][1](lon, lat)

        def some(n):
            at = np.unique(np.append(np.arange(0, n, step), n - 1))
            k = np.clip(np.searchsorted(at, np.arange(n), side="right") - 1, 0, len(at) - 2)
            t = (np.arange(n) - at[k]) / (at[k + 1] - at[k]).astype(np.float64)
            a = np.zeros((n, len(at)))
            a[np.arange(n), k], a[np.arange(n), k + 1] = 1.0 - t, t
            return at, a
        (ix, ax), (iy, ay) = some(w), some(h)
        x, y = CRS[epsg][1](*np.meshgrid(lon[0, ix], lat[iy, 0]))
        return ay @ x @ ax.T, ay @ y @ ax.T

    @classmethod
    def round(cls, z, x, y, metres):
        """The box of a tile and what is within some metres of it"""
        n = float(1 << z)
        lat1, lat0 = (math.degrees(math.atan(math.sinh(math.pi * (1 - 2 * v / n)))) for v in (y, y + 1))
        d = metres / 110950.0
        e = d / math.cos(math.radians(lat0))
        return cls(*np.meshgrid(np.array([x / n * 360.0 - 180.0 - e, (x + 1) / n * 360.0 - 180.0 + e]),
                                np.array([lat1 + d, lat0 - d])))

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


class Tiff:
    """A TIFF picture's numbers, a strip or a tile of it at a time as they are wanted: a depth model can be a good deal bigger
    than the computer's memory. Pillow would read all of it."""
    TYPES = {1: "B", 3: "H", 4: "I", 6: "b", 8: "h", 9: "i", 11: "f", 12: "d", 16: "Q", 17: "q", 18: "Q"}
    KEEP = 600 << 20  # bytes of the latest blocks of every file that are kept
    kept = collections.OrderedDict()
    size_kept = 0

    def __init__(self, path):
        self.path = path
        with open(path, "rb") as f:
            head = f.read(16)
            if head[:2] not in (b"II", b"MM"):
                raise NotUsable("it isn't a TIFF picture")
            self.end = "<" if head[:2] == b"II" else ">"
            magic, = struct.unpack_from(self.end + "H", head, 2)
            if magic == 42:
                at, = struct.unpack_from(self.end + "I", head, 4)
                self.big = False
            elif magic == 43:
                at, = struct.unpack_from(self.end + "Q", head, 8)
                self.big = True
            else:
                raise NotUsable("it isn't a TIFF picture")
            self.tags = self._tags(f, at)
        t = self.tags
        self.width, self.height = int(t[256][0]), int(t[257][0])
        bits, self.bands = int(t.get(258, (1,))[0]), int(t.get(277, (1,))[0])
        kind = {1: "u", 2: "i", 3: "f"}.get(int(t.get(339, (1,))[0]))
        if bits not in (8, 16, 32, 64) or kind is None or (kind == "f" and bits < 32):
            raise NotUsable("its numbers are of a kind this doesn't read (%d bits)" % bits)
        self.dtype = np.dtype("%s%s%d" % (self.end, kind, bits // 8))
        self.packed, self.predictor = int(t.get(259, (1,))[0]), int(t.get(317, (1,))[0])
        if self.packed not in (1, 5, 8, 32773, 32946, 50000):
            raise NotUsable("it is a picture kept as JPEG, not a grid of depths: export the layer from LINZ again as GeoTIFF"
                            if self.packed in (6, 7) else
                            "it is compressed in a way this doesn't read: export it again as an ordinary GeoTIFF")
        if 322 in t:
            self.bw, self.bh = int(t[322][0]), int(t[323][0])
            self.at, self.long = t[324], t[325]
        else:
            self.bw, self.bh = self.width, min(self.height, int(t.get(278, (self.height,))[0]))
            self.at, self.long = t[273], t.get(279)
            if self.long is None:
                self.long = (self.bw * self.bh * self.dtype.itemsize * self.bands,)
        if self.packed == 1 and 322 not in t and self.bh > 1024 and (self.bh >= self.height or self.bh % 512 == 0):
            # great strips, as they are (a whole depth model in one, often): read as strips of 512 rows, which are where
            # they'd be if it had been written so
            row = self.bw * self.dtype.itemsize * self.bands
            at, long = [], []
            for a0, top in zip(self.at, range(0, self.height, self.bh)):
                rows = min(self.bh, self.height - top)
                at += [a0 + r * row for r in range(0, rows, 512)]
                long += [min(512, rows - r) * row for r in range(0, rows, 512)]
            self.bh, self.at, self.long = 512, at, long
        self.nx, self.ny = -(-self.width // self.bw), -(-self.height // self.bh)
        if len(self.at) < self.nx * self.ny or len(self.long) < self.nx * self.ny:
            raise NotUsable("it isn't whole")
        self.tiled = 322 in t

    def _tags(self, f, at):
        """The first picture's tags: number -> its values"""
        out = {}
        f.seek(at)
        if self.big:
            n, = struct.unpack(self.end + "Q", f.read(8))
            raw, one, fits = f.read(20 * min(n, 500)), 20, 8
        else:
            n, = struct.unpack(self.end + "H", f.read(2))
            raw, one, fits = f.read(12 * n), 12, 4
        for i in range(len(raw) // one):
            tag, kind = struct.unpack_from(self.end + "HH", raw, i * one)
            count, = struct.unpack_from(self.end + ("Q" if self.big else "I"), raw, i * one + 4)
            size = {1: 1, 2: 1, 3: 2, 4: 4, 5: 8, 6: 1, 7: 1, 8: 2, 9: 4, 10: 8, 11: 4, 12: 8, 16: 8, 17: 8, 18: 8}.get(kind, 0)
            if not size or not count:
                continue
            data = raw[i * one + one - fits:(i + 1) * one]
            if size * count > fits:
                f.seek(struct.unpack(self.end + ("Q" if self.big else "I"), data)[0])
                data = f.read(size * count)
            if kind == 2:
                out[tag] = data[:count].split(b"\0")[0].decode("latin-1")
            elif kind in self.TYPES:
                out[tag] = struct.unpack(self.end + "%d%s" % (count, self.TYPES[kind]), data[:size * count])
        return out

    def _unpack(self, data, rows, across):
        """The bytes of a block, whatever they were packed with"""
        if self.packed == 1:
            return data
        if self.packed in (8, 32946):
            return zlib.decompressobj().decompress(data)
        # The rest are left to the library in Pillow, as a little picture of bytes of their own
        tags = [(256, 4, across), (257, 4, rows), (258, 3, 8), (259, 3, self.packed), (262, 3, 1), (273, 4, 8 + 2 + 10 * 12 + 4),
                (277, 3, 1), (278, 4, rows), (279, 4, len(data)), (339, 3, 1)]
        head = struct.pack(self.end + "2sHIH", b"II" if self.end == "<" else b"MM", 42, 8, len(tags))
        for tag, kind, v in tags:
            head += struct.pack(self.end + "HHI", tag, kind, 1) + (
                struct.pack(self.end + "HH", v, 0) if kind == 3 else struct.pack(self.end + "I", v))
        with Image.open(io.BytesIO(head + b"\0\0\0\0" + data)) as im:
            return np.asarray(im).tobytes()

    def block(self, k):
        """One strip or tile, as numbers (rows x columns, the first band of them)"""
        key = (self.path, k)
        if key in Tiff.kept:
            Tiff.kept.move_to_end(key)
            return Tiff.kept[key]
        j, i = divmod(k, self.nx)
        rows = self.bh if self.tiled else min(self.bh, self.height - j * self.bh)
        size = self.dtype.itemsize
        across = self.bw * self.bands * size
        if not self.long[k]:  # one with nothing in it isn't in the file
            a = None
        else:
            with open(self.path, "rb") as f:
                f.seek(self.at[k])
                data = f.read(self.long[k])
            data = self._unpack(data, rows, across)
            if len(data) < rows * across:
                raise ValueError("a block is cut short")
            if self.predictor == 3:  # floating point: each row's first bytes together, then its second ones, each less the last
                b = np.frombuffer(data, np.uint8, rows * across).reshape(rows, -1, self.bands)
                b = np.cumsum(b, axis=1, dtype=np.uint8).reshape(rows, size, self.bw * self.bands)
                a = np.ascontiguousarray(b.transpose(0, 2, 1)).view(">f%d" % size)[..., 0].reshape(rows, self.bw, self.bands)
            else:
                a = np.frombuffer(data, self.dtype, rows * self.bw * self.bands).reshape(rows, self.bw, self.bands)
                if self.predictor == 2:
                    whole = a.view(self.dtype.str.replace("f", "u")) if self.dtype.kind == "f" else a
                    a = np.cumsum(whole, axis=1, dtype=whole.dtype.newbyteorder("=")).view(self.dtype.newbyteorder("="))
            a = a[..., 0].astype(np.float32)
        Tiff.kept[key] = a
        Tiff.size_kept += 0 if a is None else a.nbytes
        while Tiff.size_kept > self.KEEP and len(Tiff.kept) > 1:
            old = Tiff.kept.popitem(last=False)[1]
            Tiff.size_kept -= 0 if old is None else old.nbytes
        return a


class Raster:
    """A GeoTIFF of depths or heights. Opened for its size and place only; its numbers are read when a tile first
    needs them, and only those round it. said: how far out LINZ says its depths may be, where the file came with that;
    datum: "nzvd" where it came with word that it is in NZVD2016 (its name can say so too)"""

    def __init__(self, path, said=None, datum=None):
        self.path = path
        self.name = os.path.basename(path)
        try:
            self.tiff = Tiff(path)
        except NotUsable:
            raise
        except Exception as e:
            raise NotUsable("it isn't a TIFF picture that can be read (%s)" % type(e).__name__)
        tags = self.tiff.tags
        self.size = (self.tiff.width, self.tiff.height)
        if self.tiff.bands > 1:
            raise NotUsable("it is a picture (%d bands), not a grid of depths: export the layer from LINZ again as GeoTIFF"
                            % self.tiff.bands)
        if self.tiff.dtype.kind == "u" and self.tiff.dtype.itemsize == 1:
            raise NotUsable("it is a picture (greys from 0 to 255), not a grid of depths: export the layer from LINZ again "
                            "as GeoTIFF")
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
        low = self.name.lower()
        label = os.path.join(os.path.basename(os.path.dirname(path)), self.name)
        self.label = label
        self.accuracy, self.year = how_good(label, self.cell)
        if said is None:
            said = stated(label)
        self.sure = said is not None  # it is LINZ's own figure, not what is usual for a survey of its kind and year
        if self.sure:
            self.accuracy = said
        self.quality = sea.Q_SURVEY if self.cell <= SURVEY_CELL else sea.Q_GRID if self.cell <= GRID_CELL else \
            sea.Q_ESTIMATE
        if self.cell <= BEST_CELL and self.accuracy <= BEST and self.sure:
            self.quality = sea.Q_BEST  # good enough for a line every half metre: on LINZ's word only, not on a guess
        # a survey by how far out a depth read off it may be (out_by()), then the newer; a grid by how fine
        self.rank = out_by(self.accuracy, self.cell) - self.year * 1e-5 if self.quality >= sea.Q_SURVEY else self.cell
        self.shift = CD_BELOW_NZVD if "nzvd" in low or datum == "nzvd" else 0.0
        self.box = (self.x0, self.y0 - self.size[1] * self.dy, self.x0 + self.size[0] * self.dx, self.y0)
        self.sign = None
        self.some = {}  # of the blocks that have been read: where in each there is anything, by squares of SQUARE cells

    SQUARE = 32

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

    def _block(self, k):
        """A block of its numbers, NaN where there are none; None for one with nothing in it"""
        if self.some.get(k, True) is None:
            return None
        try:
            a = self.tiff.block(k)
        except Exception as e:
            raise NotUsable("its numbers can't be read (%s)" % type(e).__name__)
        if k not in self.some:
            if a is not None:
                bad = ~np.isfinite(a) | (a > 15000.0) | (a < -15000.0)
                if self.nodata is not None:
                    bad |= a == np.float32(self.nodata)
                if bad.all():
                    a = None
                else:
                    n = self.SQUARE
                    good = np.zeros((-(-a.shape[0] // n) * n, -(-a.shape[1] // n) * n), dtype=bool)
                    good[:a.shape[0], :a.shape[1]] = ~bad
                    self.some[k] = good.reshape(good.shape[0] // n, n, good.shape[1] // n, n).any(axis=(1, 3))
            if a is None:
                self.some[k] = None
        return a

    def load(self):
        """Read enough of it to know what its numbers are. heights (the sea floor below zero) or depths (the sea floor above
        zero)? A grid of depths has next to nothing below zero: only what dries"""
        if self.sign is not None:
            return
        n = self.tiff.nx * self.tiff.ny
        below = known = read = 0
        # its blocks from here and there in it, until there is enough to go by
        step = next(s for s in range(max(1, int(n * 0.618)), n + 1) if math.gcd(s, n) == 1) if n > 1 else 1
        for i in range(n):
            a = self._block(i * step % n)
            if a is None:
                continue
            part = a[::4, ::4]
            part = part[np.isfinite(part) & (np.abs(part) <= 15000.0)]
            if self.nodata is not None:
                part = part[part != np.float32(self.nodata)]
            below, known, read = below + int((part < 0).sum()), known + part.size, read + 1
            if read >= 40 and known >= 20000:
                break
        if not known:
            raise NotUsable("it is empty")
        self.sign = -1.0 if below > 0.02 * known else 1.0

    def apart(self, q):
        """Is a tile clear of the whole file?"""
        c = q.corners(self.epsg)
        return c[2] < self.box[0] or c[0] > self.box[2] or c[3] < self.box[1] or c[1] > self.box[3]

    def _blocks(self, x0, y0, x1, y1):
        """The blocks with any of some cells in them: (which, its left, its top)"""
        t = self.tiff
        for j in range(max(0, y0 // t.bh), min(t.ny, (y1 - 1) // t.bh + 1)):
            for i in range(max(0, x0 // t.bw), min(t.nx, (x1 - 1) // t.bw + 1)):
                yield j * t.nx + i, i * t.bw, j * t.bh

    def near(self, q):
        """Has it anything for a tile?"""
        if self.apart(q):
            return False
        c, n = q.corners(self.epsg), self.SQUARE
        x0, x1 = (int(math.floor((v - self.x0) / self.dx)) for v in (c[0], c[2]))
        y0, y1 = (int(math.floor((self.y0 - v) / self.dy)) for v in (c[3], c[1]))
        for k, left, top in self._blocks(x0, y0, x1 + 1, y1 + 1):
            if k not in self.some:
                self._block(k)
            has = self.some[k]
            if has is not None and has[max(0, y0 - top) // n:max(0, y1 - top) // n + 1,
                                       max(0, x0 - left) // n:max(0, x1 - left) // n + 1].any():
                return True
        return False

    def window(self, x0, y0, w, h):
        """Some of its cells, NaN where there is nothing; None when there is nothing in any"""
        out = None
        for k, left, top in self._blocks(x0, y0, x0 + w, y0 + h):
            a = self._block(k)
            if a is None:
                continue
            ax, ay = max(x0, left), max(y0, top)
            bx, by = min(x0 + w, left + a.shape[1], self.size[0]), min(y0 + h, top + a.shape[0], self.size[1])
            if ax >= bx or ay >= by:
                continue
            if out is None:
                out = np.full((h, w), np.nan, dtype=np.float32)
            out[ay - y0:by - y0, ax - x0:bx - x0] = a[ay - top:by - top, ax - left:bx - left]
        if out is not None:
            with np.errstate(invalid="ignore"):
                bad = np.abs(out) > 15000.0
                if self.nodata is not None:
                    bad |= out == np.float32(self.nodata)
            out[bad] = np.nan
        return out

    def sample(self, q):
        """Depths (metres below chart datum) at a tile's places, or None when it has nothing there"""
        if self.apart(q):
            return None
        self.load()
        x, y = q.xy(self.epsg)
        fx, fy = (x - self.x0) / self.dx - 0.5, (self.y0 - y) / self.dy - 0.5
        x0, y0 = max(-3, int(math.floor(fx.min())) - 2), max(-3, int(math.floor(fy.min())) - 2)
        x1, y1 = min(self.size[0] + 3, int(math.floor(fx.max())) + 4), min(self.size[1] + 3, int(math.floor(fy.max())) + 4)
        grid = self.window(x0, y0, x1 - x0, y1 - y0) if x1 > x0 and y1 > y0 else None
        if grid is None:
            return None
        v = (bilinear if self.quality >= sea.Q_SURVEY else cubic)(grid, fx - x0, fy - y0)
        return v * self.sign - self.shift


def _words(read, names):
    """What the notes among some files say of a survey: (how far out its depths may be, said_of(); what they are measured
    from, datum_of()), each None if no note says, or they don't agree. read(name) gives a file's bytes"""
    metres, datums = set(), set()
    for name in names:
        if not name.lower().endswith((".txt", ".xml", ".htm", ".html", ".md")):
            continue
        try:
            text = read(name)[:400000].decode("utf-8", "replace")
        except (OSError, KeyError, RuntimeError, zipfile.BadZipFile):
            continue
        metres.add(said_of(text))
        datums.add(datum_of(text))
    metres.discard(None)
    datums.discard(None)
    return (metres.pop() if len(metres) == 1 else None, datums.pop() if len(datums) == 1 else None)


def short(name):
    """A depth file's name as it is said in a list: without its ending, and without the words every one of LINZ's has"""
    name = os.path.splitext(name)[0]
    for words in (" Depth Model", " depth model", "-depth-model"):
        name = name.replace(words, "")
    return name


# What a zip of a map that isn't a GeoTIFF has in it, by its files' endings
NOT_GEOTIFF = ((".jpg", "a JPEG picture"), (".jpeg", "a JPEG picture"), (".jp2", "a JPEG 2000 picture"), (".png", "a PNG picture"),
               (".asc", "an ASCII grid"), (".kea", "a KEA grid"), (".img", "an ERDAS grid"), (".xyz", "a list of points"),
               (".bag", "a BAG surface"), (".ecw", "an ECW picture"))


def not_geotiff(names):
    """What a zip holds in place of a GeoTIFF ("a JPEG picture"), from its files' names; None if it has a GeoTIFF, or isn't
    a map at all (the zip of this builder, say, kept in the same folder)"""
    low = [n.lower() for n in names if not n.endswith("/")]
    if any(n.endswith((".tif", ".tiff")) for n in low):
        return None
    for ending, what in NOT_GEOTIFF:
        if any(n.endswith(ending) for n in low):
            return what
    return None


def local_rasters(folder, unzip_to, say):
    """The depth files in a folder (and in its zips, opened beside the downloaded tiles): Rasters, finest first. LINZ's
    own word on how good each is comes with it, in the zip or in a file of the same name beside it"""
    paths = []
    said = {}  # a file's path -> how far out LINZ says it may be

    def beside(path):  # a note of a loose file's own: the same name, another ending
        stem = os.path.splitext(path)[0]

        def read(name):
            with open(name, "rb") as f:
                return f.read(400000)
        return _words(read, [stem + e for e in (".txt", ".xml") if os.path.isfile(stem + e)])
    for root, _, files in os.walk(folder):
        for f in sorted(files):
            full = os.path.join(root, f)
            if f.lower().endswith((".tif", ".tiff")):
                paths.append(full)
                said[full] = beside(full)
            elif f.lower().endswith(".zip"):
                try:
                    with zipfile.ZipFile(full) as z:
                        small = [m.filename for m in z.infolist() if m.file_size < 4000000]
                        other = not_geotiff([m.filename for m in z.infolist()])
                        if other:
                            say("  %s is left out: it has %s in it and no GeoTIFF. Export the layer from LINZ again, with "
                                "GeoTIFF as the format." % (f, other))
                        for m in z.infolist():
                            base = os.path.basename(m.filename)
                            if not base.lower().endswith((".tif", ".tiff")):
                                continue
                            # the notes in its own folder of the zip (several layers can be exported as one), or the zip's
                            own = [n for n in small if os.path.dirname(n) == os.path.dirname(m.filename)]
                            words = _words(z.read, own)
                            if words == (None, None):
                                words = _words(z.read, small)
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
                            said[to] = words
                except (OSError, zipfile.BadZipFile) as e:
                    say("  %s can't be opened (%s): left out" % (f, type(e).__name__))
    out = []
    for p in paths:
        metres, datum = said.get(p) or (None, None)
        try:
            r = Raster(p, metres, datum)
        except NotUsable as e:
            say("  %s is left out: %s" % (os.path.basename(p), e))
            continue
        out.append(r)
        say("  %s: a %.4g m grid in %s, %d x %d; its depths good to %.2g m (%s)" % (
            r.name, r.cell, CRS[r.epsg][0], r.size[0], r.size[1], r.accuracy,
            "as LINZ says" if r.sure else "what is usual for one like it: LINZ's own figure isn't known here"))
        if datum == "nzvd":
            say("    its note says it is in NZVD2016: brought to chart datum, %.2f m under that" % CD_BELOW_NZVD)
        elif datum not in (None, "cd"):
            say("    its note says its depths are from \"%s\", which isn't chart datum: they are used as they are, and "
                "may be out by the difference" % datum)
    out.sort(key=lambda r: (r.rank, r.name))
    surveys = [r for r in out if r.quality >= sea.Q_SURVEY]
    if len(surveys) > 1:
        say("  Where more than one of them has a depth, the first of these that has one is used (the nearest the truth, "
            "by its accuracy and how fine its grid is): " + "; ".join("%s (%.4g m)" % (short(r.name), r.cell) for r in surveys))
    return out


class _FileSource:
    """A depth file as a source. One that turns out not to be readable is left out from then on, and said to be"""

    def __init__(self, raster, say):
        self.raster = raster
        self.say = say
        self.name = "%s (%.4g m)" % (raster.name, raster.cell)
        self.rank = raster.rank
        self.quality = raster.quality
        self.join = JOIN[self.quality]
        self.fine = self.quality >= sea.Q_SURVEY
        self.bad = False

    def _try(self, what, q, nothing):
        if self.bad:
            return nothing
        try:
            return what(q)
        except NotUsable as e:
            self.say("  %s is left out: %s" % (self.raster.name, e))
            self.bad = True
            return nothing

    def sample(self, q):
        return self._try(self.raster.sample, q, None)

    def near(self, q):
        return self._try(self.raster.near, q, False)


# ---- LINZ's coastal LiDAR, from LINZ Basemaps ---------------------------------------------------------------------
def terrain(img, reach=4):
    """The heights in a Terrain-RGB tile (metres, NaN where there are none). Where LINZ has no data the tile says
    exactly 0.0 m, which is also what the beach says where it crosses that height: those are kept only where
    higher and lower ground both lie within reach pixels (10 m)."""
    a = np.asarray(img.convert("RGBA")).astype(np.int32)
    v = (a[..., 0] << 16) | (a[..., 1] << 8) | a[..., 2]
    h = (v * 0.1 - 10000.0).astype(np.float32)
    zero = (v == 100000) & (a[..., 3] == 255)
    ok = (a[..., 3] == 255) & ~zero
    if not ok.any():
        return None
    beach = zero & grow(ok & (h > 0.0), reach) & grow(ok & (h < 0.0), reach) if zero.any() else zero
    h[beach] = 0.05
    h[~(ok | beach)] = np.nan
    return h


class Lidar:
    """LINZ's coastal LiDAR, a 1 m grid in NZVD2016, asked for as NZTM2000Quad tiles of 0.6 m pixels: every value of
    it. fetch(z, x, y) gives a tile's picture, or None for none."""
    name = "LINZ coastal LiDAR, 1 m (2024-26)"
    rank = out_by(USUAL["coastal lidar"], 1.0) - 0.02025  # (2025's)
    quality = sea.Q_SURVEY
    join = JOIN[sea.Q_SURVEY]
    fine = True
    Z = 16  # 0.6 m a pixel: LINZ's tiles take the nearest value of its 1 m grid, and at this zoom none of them is left out
    ZS = (16, 15, 14)  # (if LINZ doesn't have that zoom: the next ones)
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
        if not self._there(sorted(self.have)[len(self.have) // 2]):  # LINZ hasn't this zoom: the one before it
            lower = [z for z in self.ZS if z < self.Z]
            if lower:
                self.say("  LINZ doesn't send it at zoom %d: asking at zoom %d" % (self.Z, lower[0]))
                self.Z, self.have = lower[0], set()
                return self.plan(boxes)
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

    def _there(self, t):
        """Does a tile that should have LiDAR in it come with any, at this zoom?"""
        try:
            img = self.fetch(self.Z, *t)
            return img is not None and terrain(img, 4 << max(0, self.Z - 14)) is not None
        except Exception as e:
            if type(e).__name__ in ("Halt", "Stopped", "FetchLimit", "KeyboardInterrupt"):
                raise
            return False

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
            h = None if img is None else terrain(img, 4 << max(0, self.Z - 14))
        except Exception as e:
            if type(e).__name__ in ("Halt", "Stopped", "FetchLimit"):
                raise
            h = None
        self.mem[key] = h
        if len(self.mem) > 600:
            self.mem.popitem(last=False)
        return h

    def near(self, q):
        """Is there any LiDAR for a tile?"""
        if not self.have:
            return False
        e0, n0, e1, n1 = q.corners(2193)
        m = QUAD_M0 / (1 << self.Z) * 256.0
        return any((x, y) in self.have for y in range(int((QUAD_N0 - n1) // m), int((QUAD_N0 - n0) // m) + 1)
                   for x in range(int((e0 - QUAD_E0) // m), int((e1 - QUAD_E0) // m) + 1))

    def sample(self, q):
        if not self.near(q):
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
    quality = sea.Q_GRID
    join = JOIN[sea.Q_GRID]
    fine = False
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
        if grid is None and data != b"none":
            data = self.get(self.url(i, j))
            grid = self._read(data)
            if grid is None and self.empty:  # it answered, and has nothing there: not asked again
                data = b"none"
            if grid is not None or data == b"none":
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
        self.empty = False  # what came was a grid, with no depth in it
        if not data or data == b"none":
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
        self.empty = not np.isfinite(a).any()
        return None if self.empty else a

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
                v = np.where(mine, -cubic(grid, fx, fy), np.nan)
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
        self.rank = out_by(USUAL["sounder"], 3.0) if exact else 30.0  # (as a survey with a depth every 3 m)
        self.quality = sea.Q_SURVEY if exact else sea.Q_ESTIMATE
        self.join = JOIN[self.quality]
        self.fine = True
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

    def near(self, q):
        """Did the boat go anywhere near a tile?"""
        n = float(1 << self.Z)
        x0, x1 = ((v + 180.0) / 360.0 * n for v in (q.box[0], q.box[2]))
        y0, y1 = ((1.0 - math.asinh(math.tan(math.radians(v))) / math.pi) / 2.0 * n for v in (q.box[3], q.box[1]))
        return any((x, y) in self.at for y in range(int(y0 - 0.2), int(y1 + 0.2) + 1)
                   for x in range(int(x0 - 0.2), int(x1 + 0.2) + 1))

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
    join = JOIN[sea.Q_ESTIMATE]
    fine = False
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
        if fx.max() < 0 or fy.max() < 0 or fx.min() > self.grid.shape[1] or fy.min() > self.grid.shape[0]:
            return None
        return cubic(self.grid, fx, fy)


class Offshore:
    """The open sea, beyond the grids and the close charts: an ocean grid, moved up or down to agree with every sounding and
    contour the charts have, less and less with the distance from one. ocean: a source of that grid's depths, or None (then
    there is only what lies between soundings no more than REACH apart); get() gives chart_points() of every chart, or raises
    NotUsable"""
    name = "GMRT ocean grid, set to LINZ's chart soundings"
    rank = 400.0
    quality = sea.Q_ROUGH
    join = None  # nothing is coarser
    fine = False
    Z = 10  # 122 m a cell
    REACH = 6000.0  # metres

    def __init__(self, ocean, get, box, land, say):
        self.ocean = ocean
        self.get = get
        self.box = box
        self.land = land
        self.say = say
        self.grid = None
        self.tried = False

    def build(self):
        self.tried = True
        ax, ay = sea.lonlat_to_px(self.box[0], self.box[3], self.Z)
        bx, by = sea.lonlat_to_px(self.box[2], self.box[1], self.Z)
        x0, y0, w, h = int(ax), int(ay), int(bx) - int(ax) + 1, int(by) - int(ay) + 1
        n = 256.0 * (1 << self.Z)
        lon = (np.arange(w) + x0 + 0.5) / n * 360.0 - 180.0
        lat = np.degrees(np.arctan(np.sinh(np.pi * (1.0 - 2.0 * (np.arange(h) + y0 + 0.5) / n))))
        lon, lat = np.meshgrid(lon, lat)
        base = None if self.ocean is None else self.ocean.sample(Query(lon, lat))
        if base is not None and not np.isfinite(base).any():
            base = None
        try:
            pts = self.get()
        except NotUsable:
            pts = np.zeros((0, 4))
        px = ((pts[:, 0] + 180.0) / 360.0 * n).astype(np.int64) - x0
        py = ((1.0 - np.arcsinh(np.tan(np.radians(pts[:, 1]))) / math.pi) / 2.0 * n).astype(np.int64) - y0
        ok = (px >= 0) & (px < w) & (py >= 0) & (py < h)
        total, count = np.zeros((h, w)), np.zeros((h, w))
        np.add.at(total, (py[ok], px[ok]), pts[ok, 2])
        np.add.at(count, (py[ok], px[ok]), 1.0)
        known = count > 0
        value = (total / np.maximum(count, 1.0)).astype(np.float32)
        if base is not None:
            known &= np.isfinite(base)
            value = np.where(known, value - np.nan_to_num(base), 0.0).astype(np.float32)
        if known.sum() < 20 and base is None:
            self.say("  Neither the ocean grid nor the charts' soundings came: the open sea is left empty this time. Run it "
                     "again later.")
            return
        if known.any():
            cell = 156543.03392 / (1 << self.Z) * math.cos(math.radians((self.box[1] + self.box[3]) / 2))
            r = max(1, int(self.REACH / cell / 4))
            between = sea_join.tent(fill_between(value, known), 1)
            near = np.clip(sea_join.tent(spread(known, self.REACH / cell * 0.75).astype(np.float32), r) * 1.02, 0.0, 1.0)
            self.grid = (np.where(near > 0.5, between, np.nan) if base is None else base + between * near).astype(np.float32)
        else:
            self.grid = base.astype(np.float32)
        self.origin = (x0, y0)

    def sample(self, q):
        if not self.tried:
            self.build()
        return None if self.grid is None else Chart.sample(self, q)


class Shoals:
    """What the charts have standing up from the sea floor: rocks, wrecks and shallow soundings that a grid runs over. Each is
    put back in it as a cone, one in SLOPE steep. points: (longitude, latitude, depth); ground(lon, lat): the depths without
    them"""
    SLOPE = 5.0
    ROUND = 60.0  # metres: a chart's soundings aren't placed closer than this, so a slope that near may be what it is on
    LEAST = 1.5  # metres: one that stands up less than this (and a twentieth of the depth) isn't worth it
    WIDEST = 300.0

    def __init__(self, points, ground):
        self.at = collections.defaultdict(list)  # by tiles of zoom 13: (longitude, latitude, depth, how far it reaches)
        self.count = 0
        p = np.asarray(points, dtype=np.float64).reshape(-1, 3)
        if not len(p):
            return
        k = 1.0 / (111320.0 * np.cos(np.radians(p[:, 1])))
        least = here = None
        for dx, dy in ((0, 0), (1, 0), (-1, 0), (0, 1), (0, -1), (0.7, 0.7), (0.7, -0.7), (-0.7, 0.7), (-0.7, -0.7)):
            d = ground(p[:, 0:1] + (dx * self.ROUND * k)[:, None], p[:, 1:2] + dy * self.ROUND / 110950.0)[0][:, 0]
            here = d if here is None else here
            least = d if least is None else np.fmin(least, d)
        with np.errstate(invalid="ignore"):
            up = here - p[:, 2]
            stands = np.isfinite(here) & (least - p[:, 2] > self.LEAST + 0.05 * np.abs(p[:, 2]))
        for lon, lat, d, u in np.column_stack([p, up])[stands].tolist():
            r = min(self.WIDEST, u * self.SLOPE)
            x, y = sea.lonlat_to_px(lon, lat, 13)
            m = r / (156543.03392 / (1 << 13) * math.cos(math.radians(lat)))
            for ty in range(int((y - m) // 256), int((y + m) // 256) + 1):
                for tx in range(int((x - m) // 256), int((x + m) // 256) + 1):
                    self.at[(tx, ty)].append((lon, lat, d, r))
            self.count += 1

    def lift(self, lon, lat, dep, qual):
        """Put them in some depths (in place). How high each stands is the chart's; its shape isn't known, so what it changes
        is an estimate"""
        if not self.at:
            return
        x0, y0 = sea.lonlat_to_px(float(lon.min()), float(lat.max()), 13)
        x1, y1 = sea.lonlat_to_px(float(lon.max()), float(lat.min()), 13)
        some = {s for ty in range(int(y0) >> 8, (int(y1) >> 8) + 1) for tx in range(int(x0) >> 8, (int(x1) >> 8) + 1)
                for s in self.at.get((tx, ty), ())}
        for slon, slat, d, r in some:
            c = math.cos(math.radians(slat)) * 111320.0
            if slon + r / c < lon.min() or slon - r / c > lon.max() or slat + r / 110950.0 < lat.min() or \
                    slat - r / 110950.0 > lat.max():
                continue
            far = np.hypot((lon - slon) * c, (lat - slat) * 110950.0)
            with np.errstate(invalid="ignore"):
                cone = np.where(far < r, d + far / self.SLOPE, np.inf)
                up = cone < dep
                np.copyto(dep, np.where(up, cone, dep).astype(dep.dtype))
                np.copyto(qual, np.where(up & (qual > sea.Q_ESTIMATE), sea.Q_ESTIMATE, qual).astype(qual.dtype))


def rock_points(features):
    """The rocks, wrecks and obstructions among a chart's features: [(longitude, latitude, the depth over it or None)]. Those
    that stay dry, or cover and uncover, are left to the topo map, which has them"""
    out = []
    for f in features:
        p = {k.lower(): v for k, v in (f.get("properties") or {}).items()}
        xy = feature_point(f)
        try:
            level = int(float(p.get("watlev") or 3))
        except (TypeError, ValueError):
            level = 3
        try:
            over = float(p["valsou"])
        except (KeyError, TypeError, ValueError):
            over = None
        if xy is None or level in (1, 2, 4) or (over is not None and not -1.0 < over < 2000.0):
            continue
        if over is not None and over < 0.05:
            over = None
        out.append((xy[0], xy[1], over))
    return out


def apart(points, metres):
    """Points without those within some metres of one before them"""
    seen, out = {}, []
    step = metres / 110950.0
    for p in points:
        k = math.cos(math.radians(p[1]))
        i, j = int(p[0] * k / step), int(p[1] / step)
        if any(math.hypot((p[0] - a) * k, p[1] - b) < step for di in (-1, 0, 1) for dj in (-1, 0, 1)
               for a, b in seen.get((i + di, j + dj), ())):
            continue
        seen.setdefault((i, j), []).append((p[0], p[1]))
        out.append(p)
    return out


def fetch_big(requests, url, path, size, md5, say, nap, agent):
    """A big file, kept with the tiles: a part at a time, going on from where an earlier try stopped. Raises NotUsable when it
    won't come. nap(0): raises when the run is to stop."""
    part = path + ".part"
    why = "no answer"
    for attempt in range(8):
        have = os.path.getsize(part) if os.path.exists(part) else 0
        ask = {"User-Agent": agent}
        if have:
            ask["Range"] = "bytes=%d-" % have
        wait = 5.0 * (attempt + 1)
        try:
            with requests.get(url, headers=ask, stream=True, timeout=(15, 90)) as r:
                if r.status_code == 200:
                    have = 0  # all of it again
                elif r.status_code == 429:
                    wait = min(300.0, float(r.headers.get("Retry-After") or 60))
                if r.status_code in (200, 206):
                    told = have
                    with open(part, "ab" if have else "wb") as f:
                        for chunk in r.iter_content(1 << 20):
                            nap(0)
                            f.write(chunk)
                            have += len(chunk)
                            if have - told >= 25e6:
                                told = have
                                say("  %.0f of %.0f MB" % (have / 1e6, size / 1e6))
                elif r.status_code != 416:  # (416: all of it is here already)
                    why = "HTTP %d" % r.status_code
                    if r.status_code in (401, 403, 404, 410):
                        break
                    nap(wait)
                    continue
        except OSError as e:  # what requests raises is one too
            why = type(e).__name__
            nap(wait)
            continue
        h = hashlib.md5()
        with open(part, "rb") as f:
            for chunk in iter(lambda: f.read(1 << 22), b""):
                h.update(chunk)
        if md5 is None or h.hexdigest() == md5:
            os.replace(part, path)
            return path
        why = "it came damaged, or cut short"
        if have >= size * 0.999 or attempt > 3:
            os.remove(part)
        nap(wait)
    raise NotUsable(why)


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

# NZ Gazetteer feature types that are worth a name on a sea-floor map: (letters in the type, a point, water or
# another area as in sea.write_names(), rank)
KINDS = (("reef", "p", 1), ("pinnacle", "p", 1), ("shoal", "p", 1), ("bank", "p", 1), ("rock", "p", 1),
         ("stack", "p", 2), ("ledge", "p", 1), ("seamount", "p", 1), ("knoll", "p", 1), ("islet", "p", 2),
         ("passage", "w", 2), ("channel", "w", 2), ("strait", "w", 2), ("bay", "w", 2), ("bight", "w", 2),
         ("cove", "w", 2), ("inlet", "w", 2), ("harbour", "w", 2), ("anchorage", "w", 2), ("beach", "a", 2),
         ("point", "a", 2), ("cape", "a", 2), ("head", "a", 2), ("cave", "p", 2), ("arch", "p", 2),
         ("island", "a", 2))
SEA_ONLY = ("reef", "pinnacle", "shoal", "bank", "ledge", "seamount", "knoll", "passage", "channel")
TOWNS = ("town", "city", "suburb", "village", "locality")  # the topo map's to name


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


def map_names(features):
    """A topo map's own list of names as sea_print wants it: each with the place it belongs to, the size it is printed in
    and LINZ's letters for what it is"""
    out = []
    for f in features:
        p, xy = f.get("properties") or {}, feature_point(f)
        try:
            size = float(p.get("size") or 0)
        except (TypeError, ValueError):
            size = 0.0
        name = " ".join(str(p.get("name") or "").split())
        if name and xy and size > 0:
            out.append(sea_print.Name(name, size, str(p.get("desc_code") or "").strip().upper(), *xy))
    return out


def is_there(places, key, lon, lat, far=SAME):
    """Is there a place of this name about here?"""
    return any(abs(x - lon) < far and abs(y - lat) < far for x, y in places.get(key, ()))


def choose_names(rows, official, printed):
    """What the map names, as (lon, lat, text, kind, rank), and the local names with no place yet.
    rows: sea_names.csv; official: the Gazetteer's and the charts' (None: they couldn't be asked); printed: the
    names the topo map already prints, as by_place() makes them (None: not known)."""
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

    def touching(self, layer, box):
        """Every feature of a layer kept in degrees that LINZ says touches (lon0, lat0, lon1, lat1): outlines, which can
        be a good deal bigger than the box, so none is dropped here for having no corner in it. Raises as features()"""
        lon0, lat0, lon1, lat1 = box
        d = ["%.5f" % v for v in (lat0, lon0, lat1, lon1)]
        ways = ["&bbox=" + ",".join(d), "&bbox=" + ",".join(d[k] for k in (1, 0, 3, 2))]
        ways += ["&cql_filter=" + quote("bbox(%s,%s)" % (column, ",".join(d))) for column in ("geom", "shape", "GEOMETRY")]
        nothing = False
        for where in ways:
            try:
                got = self._pages(layer, where)
            except NotUsable as e:
                if str(e) != "HTTP 400":  # refused, or no answer: another way of asking would get the same, and take as long
                    raise
                continue  # (which is only what a way of asking it doesn't know gets)
            if got:
                return got
            nothing = True
        raise Nothing("nothing in the area came") if nothing else NotUsable("HTTP 400")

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
def bounds_of(areas, west):
    """(lon0, lat0, lon1, lat1) of everything a map of these areas could reach"""
    pts = [p for _, poly in areas for p in poly]
    pad_lat = (sea.SHORE_M + 1500.0) / 110950.0
    lat0, lat1 = min(p[1] for p in pts) - pad_lat, max(p[1] for p in pts) + pad_lat
    pad_lon = (sea.SHORE_M + 1500.0) / (111320.0 * math.cos(math.radians((lat0 + lat1) / 2)))
    lon0 = min(p[0] for p in pts) - pad_lon
    if west:
        lon0 = max(lon0, min(p[0] for p in west) - 0.02)
    return lon0, lat0, max(p[0] for p in pts) + pad_lon, lat1


# ---- LINZ's own list of its depth surveys: which of them the map has, and which it could have ------------------
REACH_CELL = 250.0  # metres: how finely the map's reach and a survey's outline are compared
FEW_KM2 = 1.0  # a survey with less than this inside the map isn't worth a line
# A file is told to be one of LINZ's depth models by the words that are the model's own: its place and its kind of survey.
# These are the words every name has, and the ones for a kind of place, which count only in a name with no other ("Bay of
# Islands")
EVERY_NAME = frozenset("depth model models bathymetric the and of".split())
ANY_PLACE = frozenset("island islands harbour bay strait sound inlet passage".split())
ANY_KIND = frozenset("multibeam lidar".split())


def rough_reach(areas, west, box, cell=REACH_CELL):
    """Roughly where a map goes, without reading its shore: everything within SHORE_M of the areas' outlines (the land
    is inside them, so this is a little generous) and east of the west line. (a mask of cells of that many metres, the
    north first; a function that draws rings of (lon, lat) on a mask like it, less the holes given)"""
    lon0, lat0, lon1, lat1 = box
    kx = 111320.0 * math.cos(math.radians((lat0 + lat1) / 2)) / cell
    ky = 110950.0 / cell
    w, h = max(1, int(math.ceil((lon1 - lon0) * kx))), max(1, int(math.ceil((lat1 - lat0) * ky)))

    def drawn(rings, holes=()):
        img = Image.new("1", (w, h), 0)
        pen = ImageDraw.Draw(img)
        for fill, some in ((1, rings), (0, holes)):
            for ring in some:
                if len(ring) >= 3:
                    pen.polygon([((lon - lon0) * kx, (lat1 - lat) * ky) for lon, lat in ring], fill=fill)
        return np.asarray(img, dtype=bool)
    inside = spread(np.logical_or.reduce([drawn([poly]) for _, poly in areas]), sea.SHORE_M / cell)
    if west:
        inside &= drawn([list(west) + [(179.9, west[-1][1]), (179.9, west[0][1])]])
    return inside, drawn


def polygons(f):
    """A GeoJSON feature's polygons: [(its outline, [its holes])], each a list of (lon, lat)"""
    g = f.get("geometry") or {}
    c = g.get("coordinates") or []
    out = []
    for poly in (c if g.get("type") == "MultiPolygon" else [c] if g.get("type") == "Polygon" else []):
        rings = [[p[:2] for p in vertices({"geometry": {"coordinates": ring}})] for ring in poly or ()]
        if rings and len(rings[0]) >= 3:
            out.append((rings[0], [r for r in rings[1:] if len(r) >= 3]))
    return out


def own_words(name):
    """(the year in a depth model's name or 0, the words that are its own). The words are brought down to their consonants:
    LINZ's list leaves the long vowels out of some names ("M't't' Island" for Motiti Island), and a file's name has them"""
    name = re.sub(r"(?<=[^\W\d_])['?\u2019\u02bb\ufffd]+", "", name or "")
    words = plain(name).split()
    years = [int(w) for w in words if re.fullmatch(r"19[5-9]\d|20[0-4]\d", w)]
    own = set(w for w in words if w not in EVERY_NAME and not re.fullmatch(r"\d+m?|m", w))
    place = own - ANY_PLACE - ANY_KIND or own - ANY_KIND
    return (years[-1] if years else 0), frozenset(re.sub(r"[aeiou]", "", w) or w for w in place | (own & ANY_KIND))


def is_model(raster, name, cell):
    """Is this depth file the model LINZ's list calls that, on a grid of that many metres?"""
    year, own = own_words(name)
    if not own - set(re.sub(r"[aeiou]", "", w) for w in ANY_KIND):
        return False  # a name with no place in it is nobody's
    low = plain(raster.label.replace("-", " ").replace("_", " "))
    has = set(re.sub(r"[aeiou]", "", w) or w for w in low.split())
    years = set(int(y) for y in re.findall(r"(?<!\d)(19[5-9]\d|20[0-4]\d)(?!\d)", low))
    if year and years and year not in years:
        return False
    if cell and abs(raster.cell - cell) > 0.26 * cell:
        return False
    return own <= has


def linz_surveys(features, inside, drawn, cell=REACH_CELL):
    """LINZ's depth models with water in the map, out of its list's features: [{name: the one to download ("" if it
    isn't put up), title: its survey, surface: LINZ's own name for the model, cell: metres, years: (first, last), km2:
    how much of it is in the map, mask: where}], the most first. A model in several pieces is one."""
    got = {}
    for f in features:
        p = {str(k).lower(): v for k, v in (f.get("properties") or {}).items()}

        def word(key):
            return " ".join(str(p.get(key) or "").split())
        try:
            res = float(p.get("surf_res") or 0.0)
        except (TypeError, ValueError):
            res = 0.0
        mask = np.zeros(inside.shape, dtype=bool)
        for ring, holes in polygons(f):
            mask |= drawn([ring], holes)
        mask &= inside
        if not mask.any():
            continue
        name, title, surface = word("lds_name"), word("surv_title"), word("surf_name")
        years = tuple(int(str(p.get(k))[:4]) if re.match(r"(19|20)\d\d", str(p.get(k) or "")) else 0
                      for k in ("surv_start", "surv_end"))
        key = plain(name) if name else (plain(title), plain(surface), res)
        one = got.setdefault(key, {"name": name, "title": title, "surface": surface, "cell": res, "years": years,
                                   "mask": np.zeros(inside.shape, dtype=bool)})
        one["mask"] |= mask
    for one in got.values():
        one["km2"] = float(one["mask"].sum()) * (cell / 1000.0) ** 2
    return sorted((s for s in got.values() if s["km2"] >= FEW_KM2), key=lambda s: (-s["km2"], s["name"], s["title"]))


def say_surveys(surveys, rasters, folder, say):
    """Say which of LINZ's depth models with water in the map are in the folder, which could be downloaded, and which LINZ
    holds without having put them up. Returns (in the folder, to download, to ask for)"""
    def line(s, name):
        when = "" if not s["years"][0] else ", surveyed %d" % s["years"][0] if s["years"][1] in (0, s["years"][0]) \
            else ", surveyed %d to %d" % s["years"]
        return "    %s: %s%s, about %s km2 of it in this map" % (
            name, "a %g m grid" % s["cell"] if s["cell"] else "a grid", when, "{:,.0f}".format(s["km2"]))

    def same(a, b):  # two models of one survey: LINZ's list says so, or their names do but for the grid
        return a is b or bool(a["title"] and a["title"] == b["title"]) or bool(
            a["name"] and b["name"] and own_words(a["name"]) == own_words(b["name"]))

    def under(a, b, most):  # is that much of a's water in the map b's too?
        return float((a["mask"] & b["mask"]).sum()) >= most * float(a["mask"].sum())
    here, there, held = [], [], []
    for s in surveys:
        if not s["name"]:
            held.append(s)
        elif any(is_model(r, s["name"], s["cell"]) for r in rasters):
            here.append(s)
        else:
            there.append(s)
    # a coarser model of a survey adds nothing where a finer one of it, in the folder or to be downloaded, has the same water
    there = [s for s in there if not any(o is not s and same(o, s) and o["cell"] and s["cell"] and o["cell"] < s["cell"]
                                         and under(s, o, 0.9) for o in here + there)]
    # of the ones not put up: only what is finer than anything that can be had of the same water, and the finest of those
    had = here + there
    keep = []
    for s in held:
        if any(o["cell"] and (not s["cell"] or o["cell"] <= s["cell"]) and under(s, o, 0.5) for o in had):
            continue
        if any(o is not s and same(o, s) and o["cell"] and s["cell"] and o["cell"] < s["cell"] and under(s, o, 0.9) for o in held):
            continue
        keep.append(s)
    held = sorted(keep, key=lambda s: (s["cell"] or 1e9, -s["km2"]))
    say("LINZ's own list of its depth surveys has %s with water in this map:" % sea_plural(len(here) + len(there) + len(held),
                                                                                         "depth model"))
    if here:
        say("  In your folder:")
        for s in here:
            say(line(s, s["name"]))
    if there:
        say("  NOT in your folder, and free to download (%s: find it by its name, Export, GeoTIFF; then put the zip in %s "
            "as it comes):" % (SURVEYS_PAGE, folder or "the --sea-data folder"))
        for s in there:
            say(line(s, s["name"]))
    elif here:
        say("  Every one LINZ has put up for download is in your folder.")
    if held:
        say("  Held by LINZ and not put up for download, and finer than anything above has of the same water. Ask %s for "
            "them by these names (subject: Hydro Bathy Data):" % SURVEYS_ASK)
        for s in held[:20]:
            say(line(s, "%s%s" % (s["title"] or "a survey", ", its model %s" % s["surface"] if s["surface"] else "")))
        if len(held) > 20:
            say("    and %d more, coarser" % (len(held) - 20))
    if not (here or there or held):
        say("  none came. If there are depth files of LINZ's in your folder, its list hasn't answered as it should: say so "
            "when you ask about this. Nothing else depends on it.")
    return here, there, held


def list_surveys(wfs, areas, west, rasters, folder, say):
    """Ask LINZ's list of its depth surveys what it has for this map, and say it. It is only told: nothing depends on it,
    and a list that doesn't come is one line"""
    try:
        box = bounds_of(areas, west)
        feats, why = None, None
        for layer in LAYERS_SURVEYS:
            try:
                feats = wfs.touching(layer, box)
                break
            except Nothing:
                feats = []
                break
            except NotUsable as e:
                why = e
                if not str(e).startswith("HTTP 4"):
                    break  # LINZ isn't answering: its other layer wouldn't either
        if feats is None:
            say("LINZ's own list of its depth surveys didn't come (%s): it would say whether it has any for this map that "
                "aren't in your folder. Nothing else depends on it." % why)
            return None
        inside, drawn = rough_reach(areas, west, box)
        return say_surveys(linz_surveys(feats, inside, drawn), rasters, folder, say)
    except (KeyboardInterrupt, SystemExit):
        raise
    except Exception as e:  # whatever is odd about the list, the map doesn't wait on it
        say("LINZ's own list of its depth surveys couldn't be read (%s). Nothing else depends on it." % type(e).__name__)
        return None


def sea_plural(n, one):
    return "%d %s%s" % (n, one, "" if n == 1 else "s")


def biggest(mask):
    """The largest piece of a mask that hangs together (side by side, or one above the other), as a mask"""
    h, w = mask.shape
    edge = np.zeros((h, w + 2), dtype=np.int8)
    edge[:, 1:-1] = mask
    edge = np.diff(edge, axis=1)
    row, first = np.nonzero(edge == 1)  # the runs of each row
    last = np.nonzero(edge == -1)[1]
    n = len(row)
    if not n:
        return np.zeros_like(mask)
    width = w + 2
    start, stop = row * width + first, row * width + last
    # the runs of the next row that a run touches: from the first that ends past its start to the last that begins before its end
    lo = np.searchsorted(stop, (row + 1) * width + first, side="right")
    hi = np.searchsorted(start, (row + 1) * width + last, side="left")
    many = np.maximum(hi - lo, 0)
    a = np.repeat(np.arange(n), many)
    b = np.repeat(lo, many) + (np.arange(int(many.sum())) - np.repeat(np.cumsum(many) - many, many))
    up = list(range(n))

    def top(i):
        while up[i] != i:
            up[i] = up[up[i]]
            i = up[i]
        return i
    for i, j in zip(a.tolist(), b.tolist()):
        i, j = top(i), top(j)
        if i != j:
            up[max(i, j)] = min(i, j)
    of = np.array([top(i) for i in range(n)])
    size = np.bincount(of, weights=(last - first).astype(np.float64), minlength=n)
    keep = of == int(size.argmax())
    out = np.zeros((h, w + 2), dtype=np.int8)
    np.add.at(out, (row[keep], first[keep]), 1)
    np.add.at(out, (row[keep], last[keep]), -1)
    return np.cumsum(out, axis=1, dtype=np.int8)[:, :w].astype(bool)


def how_far(mask, most):
    """How many cells each is from the nearest of the mask's, up to most (further: most + 1)"""
    h, w = mask.shape
    col = np.arange(w, dtype=np.float32)[None, :]
    left = np.maximum.accumulate(np.where(mask, col, -1e6), axis=1)
    right = np.minimum.accumulate(np.where(mask, col, 1e6)[:, ::-1], axis=1)[:, ::-1]
    side = np.minimum(np.minimum(col - left, right - col), most + 1.0).astype(np.float32) ** 2
    out = side.copy()
    for dy in range(1, int(most) + 1):
        np.minimum(out[dy:], side[:-dy] + dy * dy, out=out[dy:])
        np.minimum(out[:-dy], side[dy:] + dy * dy, out=out[:-dy])
    return np.minimum(np.sqrt(out), most + 1.0)


class Coast(sea_print.Printed):
    """The sea floor of a coast. topo(z, x, y) gives a topo tile's picture (RGBA) or None where the topo map has
    none; sources are tried finest first; names() gives (points, unplaced). series: the topo maps that go under it
    (sea_print.Series, the one furthest out first); without them topo's own tile goes under at every zoom."""
    every = False
    MASK_Z = 13  # the zoom the topo map is read at to tell land from sea (15 m a pixel),
    WATER_Z = 12  # the one what is sea is kept at (31 m),
    SHORE_Z = 11  # how far inland a place is (61 m),
    LIMIT_Z = 10  # and the map's limits (122 m a pixel)
    TILE_Z = 16  # and the zoom whose tiles are known to have sea in them, or not
    LOOK_IN = 2600.0  # metres: how far inland it is worked out how far inland a place is

    closed = ()  # the areas closed to fishing (sea.Closed)
    signs = ()  # and those with only a name: (name, longitude, latitude)
    closed_note = ""  # what info.txt says of them
    hazards = None  # a function that gives (soundings: (lon, lat, depth), rocks: (lon, lat, depth or None)) off the charts

    def __init__(self, topo, sources, names=None, areas=AREAS, west=WEST, sea_rgb=(206, 228, 242), say=print,
                 title="Coromandel", credit="", stop=RuntimeError, series=None):
        self.stop = stop  # what to raise to end the run with a sentence for the user (the builder's Halt)
        self.topo = topo
        self.sources = sorted(sources, key=lambda s: s.rank)
        self.names = names
        self.named = None  # name_points(), once they've been asked for
        self.areas = areas
        self.west = west
        self.sea_rgb = sea_rgb
        self.say = say
        self.title = title
        self.credit = credit
        self.inside = None  # the map's limits: a picture at LIMIT_Z, 1 within SHORE_M of the chosen coast, soft at the edge
        self.origin = None  # its top left corner, in tiles at SHORE_Z
        self.land = None  # what is land, at SHORE_Z
        self.joins = None  # the sources brought to each other where they meet, once they're all there
        self.shoals = None
        self.rocks = ()  # the charts' rocks: (longitude, latitude, the depth over it or None)
        self.filled = collections.Counter()
        self.water = collections.Counter()  # for each area: its water within the limits, in cells,
        self.good = collections.Counter()  # and (area, quality): how much of it has depths that good
        self.counted = set()
        self.series = tuple(series or (sea_print.Series(topo, z, (z,), sea_print.EM, ()) for z in range(5, 20)))
        self.grids = {}
        self._start()

    # -- the limits
    def bounds(self):
        """(lon0, lat0, lon1, lat1) of everything the map could reach"""
        return bounds_of(self.areas, self.west)

    def _shore(self, z, tx0, ty0, nx, ny):
        """Read the topo map's tiles (nx x ny of them from tx0, ty0): what is land, a row of tiles at a time"""
        missing = []

        def tile(t):
            try:
                img = self.topo(z, *t)
            except Exception as e:
                if type(e).__name__ != "Failed":  # the builder's "this tile wouldn't come"
                    raise
                missing.append(t)
                return None
            if img is None:
                return None
            rgba = img.convert("RGBA")
            return np.asarray(rgba.resize((256, 256)) if rgba.size != (256, 256) else rgba)

        def blues(t):
            """How often each blue is in a tile: the commonest is the sea's, as the topo map really has it"""
            try:
                a = tile(t)
            except Exception as e:  # Halt and Stopped as well: they are raised again in the main thread
                return e
            if a is None:
                return None
            a = a[::4, ::4]
            a = a[(a[..., 3] > 127) & (a[..., 2].astype(np.int16) >= a[..., 0].astype(np.int16) + 10)]
            return collections.Counter(map(tuple, (a[:, :3] >> 1 << 1).tolist()))
        seen = collections.Counter()
        tiles = [(tx0 + i, ty0 + j) for j in range(ny) for i in range(nx)]
        with ThreadPoolExecutor(max_workers=max(1, self.workers)) as pool:
            for n, got in enumerate(pool.map(blues, tiles)):
                if isinstance(got, Exception):
                    raise got
                if got:
                    seen.update(got)
                if n and n % 1000 == 0:
                    self.say("  %d / %d" % (n, len(tiles)))
        if missing:
            raise self.stop("%s of the topo map wouldn't come, and the shore can't be read without them. Run the "
                            "same command again: it only asks for what's missing." % sea_plural(len(missing), "tile"))
        if seen:
            top = np.array(seen.most_common(1)[0][0], dtype=np.int16)
            if np.abs(top - np.array(self.sea_rgb, dtype=np.int16)).max() <= 40:
                self.sea_rgb = tuple(int(v) for v in top)
        want = np.array(self.sea_rgb, dtype=np.int16)

        def row(j):
            """(what isn't sea, what isn't sea nor the map grid) in a row of tiles; once more, from the PC now"""
            land = np.zeros((256, nx * 256), dtype=bool)
            busy = np.zeros((256, nx * 256), dtype=bool)
            for i in range(nx if 0 <= j < ny else 0):
                a = tile((tx0 + i, ty0 + j))
                if a is None:
                    continue
                m = (np.abs(a[..., :3].astype(np.int16) - want).max(axis=2) > sea.SEA_TOL) & (a[..., 3] >= 128)
                land[:, i * 256:i * 256 + 256] = m
                if m.any() and not m.all():
                    m = m & (np.minimum(*self.grid(z, tx0 + i, ty0 + j)) > 2.0)
                busy[:, i * 256:i * 256 + 256] = m
            return land, busy
        past = np.ones((1, nx * 256), dtype=bool)  # (off the edge of it all nothing is known: that isn't sea)
        above, (here, busy) = past, row(0)
        for j in range(ny):
            below = row(j + 1)
            # names and symbols printed on the sea are a pixel or two wide: land is at least three
            sea_ = ~np.concatenate([above[-1:], here, below[0][:1] if j + 1 < ny else past])
            sea_ = sea_[:-2] | sea_[1:-1] | sea_[2:]
            wide = sea_.copy()
            wide[:, 1:] |= sea_[:, :-1]
            wide[:, :-1] |= sea_[:, 1:]
            yield j, here & ~wide, busy
            above, (here, busy) = here, below

    def limits(self):
        """Work out where the map goes: the land the areas pick out, and everything within SHORE_M of it; what is sea, and how
        far from it each place on the mainland is"""
        if self.inside is not None:
            return
        z = self.MASK_Z
        lon0, lat0, lon1, lat1 = self.bounds()
        ax, ay = sea.lonlat_to_px(lon0, lat1, z)
        bx, by = sea.lonlat_to_px(lon1, lat0, z)
        out = (1 << (z - self.LIMIT_Z)) - 1
        tx0, ty0 = (int(ax) // 256) & ~out, (int(ay) // 256) & ~out  # whole tiles of the coarsest zoom
        tx1, ty1 = (int(bx) // 256) | out, (int(by) // 256) | out
        nx, ny = tx1 - tx0 + 1, ty1 - ty0 + 1
        self.origin = (tx0 >> (z - self.SHORE_Z), ty0 >> (z - self.SHORE_Z))
        self.say("Reading the shore from the topo map (%s at zoom %d)" % (sea_plural(nx * ny, "tile"), z))
        half = np.zeros((ny * 128, nx * 128), dtype=bool)  # land at WATER_Z
        some = np.zeros((ny * 32, nx * 32), dtype=bool)  # any land at all in a cell of LIMIT_Z's
        self.busy = np.zeros((ny * 4, nx * 4), dtype=bool)  # zoom 15's tiles with anything but sea on the topo map
        for j, solid, busy in self._shore(z, tx0, ty0, nx, ny):
            # (a cell with any sea in it is sea: a channel a pixel wide still leads to the harbour behind it)
            half[j * 128:j * 128 + 128] = solid.reshape(128, 2, nx * 128, 2).all(axis=(1, 3))
            some[j * 32:j * 32 + 32] = solid.reshape(32, 8, nx * 32, 8).any(axis=(1, 3))
            self.busy[j * 4:j * 4 + 4] = busy.reshape(4, 64, nx * 4, 64).any(axis=(1, 3))
        mid_lat = (lat0 + lat1) / 2

        def metres(zoom):
            return 156543.03392 / (1 << zoom) * math.cos(math.radians(mid_lat))

        def drawn(polys):
            """Outlines filled in, at LIMIT_Z"""
            img = Image.new("1", (some.shape[1], some.shape[0]), 0)
            for poly in polys:
                x0, y0 = tx0 * 256 >> (z - self.LIMIT_Z), ty0 * 256 >> (z - self.LIMIT_Z)
                ImageDraw.Draw(img).polygon([(x - x0, y - y0) for x, y in (
                    sea.lonlat_to_px(lon, lat, self.LIMIT_Z) for lon, lat in poly)], fill=1)
            return np.asarray(img, dtype=bool)
        coast = some & np.logical_or.reduce([drawn([poly]) for _, poly in self.areas])
        if not coast.any():
            raise self.stop("The topo map shows no land in the map's area, so there is no shore to work from. Is "
                            "the topo map's sea a new colour? Say what it printed when you ask about this.")
        inside = spread(coast, sea.SHORE_M / metres(self.LIMIT_Z))
        if self.west:
            inside &= drawn([list(self.west) + [(179.9, self.west[-1][1]), (179.9, self.west[0][1])]])
        # the sea is the water that hangs together, a lake or a river being its own; the mainland, all the rest of the biggest
        # piece of what isn't sea, its lakes and rivers too
        water = biggest(~half)
        main = biggest(~water)
        broad = grow(~grow(~water, 2), 2) & water  # not a river: water at least 150 m across
        h, w = half.shape
        # (and the map's own: the shore of the sea on the far side of the land, which isn't on it, is cut like the rest)
        broad &= np.repeat(np.repeat(inside, 4, axis=0), 4, axis=1)
        cell = metres(self.SHORE_Z)
        far = how_far(broad.reshape(h // 2, 2, w // 2, 2).any(axis=(1, 3)), int(self.LOOK_IN / cell)) * cell
        self.inland = np.where(main.reshape(h // 2, 2, w // 2, 2).sum(axis=(1, 3)) > 1, far, 0.0).astype(np.float32)
        self.land = half.reshape(h // 2, 2, w // 2, 2).sum(axis=(1, 3)) > 2
        self.water_at = grow(water, 1)  # and its shore
        self.inside = sea_join.box(inside.astype(np.float32), 1).astype(np.float32)
        self.water_tiles = water.reshape(h // 16, 16, w // 16, 16).any(axis=(1, 3))
        k = 1 << (self.TILE_Z - self.LIMIT_Z)
        self.inside_tiles = (self.inside > 0.4).reshape(h // 4 // (256 // k), 256 // k, w // 4 // (256 // k), 256 // k).any(axis=(1, 3))

    def _cells(self, lon, lat, z):
        """Places as cells of what is kept at a zoom (floats; a cell's middle is at .5)"""
        n = 256.0 * (1 << z)
        x = (lon + 180.0) / 360.0 * n - (self.origin[0] * 256 << z >> self.SHORE_Z)
        y = (1.0 - np.arcsinh(np.tan(np.radians(lat))) / math.pi) / 2.0 * n - (self.origin[1] * 256 << z >> self.SHORE_Z)
        return x, y

    def within(self, lon, lat, land=False, soft=False):
        """Are these places within the map's limits, on the sea or its shore? (arrays) With land: (within, on the topo map's
        land). soft: how much (more than a half: they are)"""
        self.limits()
        x, y = self._cells(lon, lat, self.LIMIT_Z)
        ins = np.nan_to_num(bilinear(self.inside, x - 0.5, y - 0.5), nan=0.0)
        x, y = self._cells(lon, lat, self.WATER_Z)
        h, w = self.water_at.shape
        i, j = np.floor(x).astype(np.int64), np.floor(y).astype(np.int64)
        ok = (i >= 0) & (i < w) & (j >= 0) & (j < h)
        i, j = np.clip(i, 0, w - 1), np.clip(j, 0, h - 1)
        ins = np.where(ok & self.water_at[j, i], ins, 0.0)
        if soft:
            return ins
        if land:
            return ins > 0.5, ok & self.land[j >> 1, i >> 1]
        return ins > 0.5

    def area_of(self, lon, lat):
        """Which area a place belongs to: the nearest (of two as near, an island before the mainland). Its number; of arrays
        too"""
        best, which = None, None
        for k in range(len(self.areas) - 1, -1, -1):
            lons, lats = [p[0] for p in self.areas[k][1]], [p[1] for p in self.areas[k][1]]
            dx = np.maximum(np.maximum(min(lons) - lon, lon - max(lons)), 0.0) * np.cos(np.radians(lat))
            dy = np.maximum(np.maximum(min(lats) - lat, lat - max(lats)), 0.0)
            d = np.hypot(dx, dy)
            if best is None:
                best, which = d, np.full(np.shape(d), k, dtype=np.int16)
            else:
                which = np.where(d < best, k, which)
                best = np.minimum(d, best)
        return which

    def _tiles(self, mask, z):
        """The tiles at a zoom with any of a mask of zoom TILE_Z's in them"""
        k = self.TILE_Z - z
        if k > 0:
            h, w = mask.shape
            mask = mask.reshape(h >> k, 1 << k, w >> k, 1 << k).any(axis=(1, 3))
        elif k < 0:
            mask = np.repeat(np.repeat(mask, 1 << -k, axis=0), 1 << -k, axis=1)
        x0, y0 = self.origin[0] << z >> self.SHORE_Z, self.origin[1] << z >> self.SHORE_Z
        return {(x0 + int(i), y0 + int(j)) for j, i in zip(*np.nonzero(mask))}

    def tiles(self, z):
        """The tiles at zoom z with any of the map's sea in them"""
        self.limits()
        if not self.LIMIT_Z <= z <= 19:
            raise ValueError("the sea floor's zooms are from %d to 19" % self.LIMIT_Z)
        return self._tiles(self.water_tiles & self.inside_tiles, z)

    def plan(self, z, tiles):
        """Before the first depth is asked for: the LiDAR for the map's tiles is fetched now, several tiles at once"""
        boxes = []
        n = float(1 << z)
        for x, y in sorted(tiles):
            lat1 = math.degrees(math.atan(math.sinh(math.pi * (1 - 2 * y / n))))
            lat0 = math.degrees(math.atan(math.sinh(math.pi * (1 - 2 * (y + 1) / n))))
            boxes.append((x / n * 360.0 - 180.0, lat0, (x + 1) / n * 360.0 - 180.0, lat1))
        for s in self.sources:
            if hasattr(s, "plan"):
                s.plan(boxes)

    # -- the land
    def _inland(self, z, x, y):
        """How far inland the pixels of a tile are (metres), or None when none of it is far enough to go"""
        self.limits()
        s = 256.0 * 2.0 ** (self.SHORE_Z - z)  # cells to a tile
        x0, y0 = (x - (self.origin[0] << z >> self.SHORE_Z)) * s, (y - (self.origin[1] << z >> self.SHORE_Z)) * s
        i0, i1, j0, j1 = int(x0) - 1, int(x0 + s) + 2, int(y0) - 1, int(y0 + s) + 2
        part = self.inland[max(0, j0):max(0, j1), max(0, i0):max(0, i1)]
        if not part.size or part.max() <= sea.INLAND_M:
            return None
        n = 65
        at = np.arange(n) * 4.0 / 256.0 * s - 0.5
        nodes = bilinear(self.inland, *np.meshgrid(x0 + at, y0 + at))
        i = (np.arange(256) + 0.5) / 4.0
        a = np.zeros((256, n), dtype=np.float32)
        k = i.astype(np.int64)
        a[np.arange(256), k], a[np.arange(256), k + 1] = 1.0 - (i - k), i - k
        return a @ np.nan_to_num(nodes, nan=0.0) @ a.T

    def cut(self, z, x, y):
        """Which of a tile's pixels are mainland further in than INLAND_M; None for none"""
        far = self._inland(z, x, y)
        if far is None or far.max() <= sea.INLAND_M:
            return None
        return far > sea.INLAND_M

    def cover(self, z):
        """The tiles with land in them, as far as the map's sea goes to every side: (those with some of it kept: the islands,
        and the mainland's shore; those that are mainland and further in, all of them)"""
        self.limits()
        ins = np.nonzero(self.inside_tiles)
        box = (slice(ins[0].min(), ins[0].max() + 1), slice(ins[1].min(), ins[1].max() + 1))
        h, w = self.inland.shape
        k = h // self.inside_tiles.shape[0]
        far = self.inland.copy()  # the least of each cell and those round it
        for a in ((slice(1, None), slice(None)), (slice(None, -1), slice(None)), (slice(None), slice(1, None)),
                  (slice(None), slice(None, -1))):
            b = tuple(slice(None, -1) if v == slice(1, None) else slice(1, None) if v == slice(None, -1) else v for v in a)
            np.minimum(far[a], self.inland[b], out=far[a])
        gone = far.reshape(h // k, k, w // k, k).min(axis=(1, 3)) > sea.INLAND_M + 90.0
        land = self.land.reshape(h // k, k, w // k, k).any(axis=(1, 3))
        inside = np.zeros(gone.shape, dtype=bool)
        inside[box] = True
        # an island off the far side of the land isn't the map's; the mainland's far shore is, as far as the land goes
        ours = self.inside_tiles | (self.inland > 0).reshape(h // k, k, w // k, k).any(axis=(1, 3))
        kept = self._tiles(inside & ours & (land & ~gone), z)
        # a tile further out goes only if all of it does
        whole = self._tiles(inside & gone, z) - self._tiles(~gone, z)
        return kept - whole, whole

    def nothing(self, s, x, y):
        """Is one of a series' own tiles nothing but sea and the map grid's lines? Then it isn't asked for"""
        if s.em > 60 or s.own < 13 or self.inside is None:
            return False
        k = 15 - s.own
        x0, y0 = self.origin[0] << s.own >> self.SHORE_Z, self.origin[1] << s.own >> self.SHORE_Z
        i, j = x - x0, y - y0
        if k >= 0:
            part = self.busy[max(0, j << k):max(0, (j + 1) << k), max(0, i << k):max(0, (i + 1) << k)]
        else:
            part = self.busy[max(0, j >> -k):max(0, (j >> -k) + 1), max(0, i >> -k):max(0, (i >> -k) + 1)]
        return bool(part.size) and not part.any()

    def gone(self, s, x, y):
        """Is all of one of a series' own tiles mainland that isn't kept?"""
        if self.inside is None:
            return False
        c = 256.0 * 2.0 ** (self.SHORE_Z - s.own)
        i, j = (x - (self.origin[0] << s.own >> self.SHORE_Z)) * c, (y - (self.origin[1] << s.own >> self.SHORE_Z)) * c
        part = self.inland[max(0, int(j) - 1):max(0, int(j + c) + 2), max(0, int(i) - 1):max(0, int(i + c) + 2)]
        return bool(part.size) and float(part.min()) > sea.INLAND_M + 90.0

    def grid(self, z, x, y):
        """How far each pixel of a tile is from the topo map's grid lines, a kilometre apart (ten at the 1:250,000 map's
        zooms): from the upright ones and from the level ones, in pixels"""
        key = (z, x, y)
        if key in self.grids:
            return self.grids[key]
        every = 1000.0 if z >= 13 else 10000.0
        n = 256.0 * (1 << z)
        i = np.arange(17) * 16.0
        lon = (x * 256 + i) / n * 360.0 - 180.0
        lat = np.degrees(np.arctan(np.sinh(np.pi * (1.0 - 2.0 * (y * 256 + i) / n))))
        e, nn = tm_forward(*np.meshgrid(lon, lat), *NZTM)
        at = (np.arange(256) + 0.5) / 16.0
        k = at.astype(np.int64)
        a = np.zeros((256, 17))
        a[np.arange(256), k], a[np.arange(256), k + 1] = 1.0 - (at - k), at - k
        px = every / (156543.03392 / (1 << z) * math.cos(math.radians(float(lat[8]))))
        out = []
        for v in (e, nn):
            v = a @ (v / every) @ a.T
            out.append((np.abs(v - np.rint(v)) * px).astype(np.float32))
        if len(self.grids) > 64:
            self.grids.clear()
        self.grids[key] = tuple(out)
        return self.grids[key]

    # -- the depths
    def _ready(self):
        """Once every source is there: how they are joined, and what stands up out of them"""
        if self.joins is not None:
            return
        self.limits()
        self.surveys = [(k, s) for k, s in enumerate(self.sources) if s.quality >= sea.Q_SURVEY]
        self.grounds = [(k, s) for k, s in enumerate(self.sources) if s.quality < sea.Q_SURVEY]
        self.joins = sea_join.Joins(self.sources, Query, 156543.03392 / (1 << sea_join.Joins.Z) * math.cos(math.radians(
            (self.bounds()[1] + self.bounds()[3]) / 2)), keep=100)
        self.joins.tell = self._tally
        if self.hazards is not None:
            soundings, rocks = self.hazards()
            points = np.array(list(soundings) + [r for r in rocks if r[2] is not None], dtype=np.float64).reshape(-1, 3)
            points = points[self.within(points[:, 0], points[:, 1])]
            self.rocks = [r for r in rocks if self.on_map(r[0], r[1])]
            self.shoals = Shoals(points, self.ground)
            self.say("Off LINZ's charts: %s and wrecks marked; %s that a grid ran over put back in it" % (
                sea_plural(len(self.rocks), "rock"), sea_plural(self.shoals.count, "shoal")))

    def _tally(self, cx, cy, owner, have):
        """Count what the depths of a piece of the map come from, once (every fourth cell of it)"""
        if (cx, cy) in self.counted:
            return
        self.counted.add((cx, cy))
        side = sea_join.Joins.SIDE
        n = 256.0 * (1 << sea_join.Joins.Z)
        i = np.arange(2, side, 4)
        lon = (cx * side + i + 0.5) / n * 360.0 - 180.0
        lat = np.degrees(np.arctan(np.sinh(np.pi * (1.0 - 2.0 * (cy * side + i + 0.5) / n))))
        lon, lat = np.meshgrid(lon, lat)
        ins, land = self.within(lon, lat, land=True)
        wet = ins & ~land
        if not wet.any():
            return
        area = self.area_of(lon, lat)[wet]
        for k, v in zip(*np.unique(area, return_counts=True)):
            self.water[int(k)] += int(v)
        if owner is None:
            return
        known = have[2::4, 2::4][wet] >= 0.5
        own = owner[2::4, 2::4][wet]
        for k in np.unique(own[known]):
            s = self.sources[int(k)]
            self.filled[s.name] += int((known & (own == k)).sum())
            for a, v in zip(*np.unique(area[known & (own == k)], return_counts=True)):
                self.good[(int(a), s.quality)] += int(v)

    def surveyed(self, z, x, y):
        """Has a tile a survey in it, or so close that it would show in what is drawn of it?"""
        self._ready()
        lat = math.degrees(math.atan(math.sinh(math.pi * (1 - 2 * (y + 0.5) / (1 << z)))))
        q = Query.round(z, x, y, (sea.PAD + 24) * 156543.03392 / (1 << z) * math.cos(math.radians(lat)))
        return any(s.near(q) for _, s in self.surveys)

    def ground(self, lon, lat):
        """(depths in metres below chart datum, how good) at some places, from everything that isn't a survey"""
        self._ready()
        dep = np.full(lon.shape, np.nan, dtype=np.float32)
        qual = np.zeros(lon.shape, dtype=np.uint8)
        q = Query(lon, lat)
        add = self.joins.at(lon, lat)
        for k, s in self.grounds:
            need = ~np.isfinite(dep)
            if not need.any():
                break
            v = s.sample(q)
            if v is None:
                continue
            if k in add:
                v = v + add[k]
            take = need & np.isfinite(v)
            dep[take] = v[take]
            qual[take] = s.quality
        if self.shoals is not None:
            self.shoals.lift(lon, lat, dep, qual)
        return dep, qual

    EDGE = 10  # pixels: how far from a survey's edge what is beside it is brought to it, to the pixel

    def with_surveys(self, lon, lat, dep, qual):
        """The same, with the surveys: each over what it is less good than, which is brought to it round its edges. Every
        depth a survey has is used. Where it has them close together they are the map as they are; a few on their own (a
        LiDAR's last ones, where the water gets too deep for it) pull what is under them to themselves, and that stays what
        it was called"""
        q = Query(lon, lat)
        add = None
        for k, s in reversed(self.surveys):
            v = s.sample(q)
            if v is None:
                continue
            known = np.isfinite(v)
            if not known.any():
                continue
            if add is None:
                add = self.joins.at(lon, lat)
            if k in add:
                v = v + add[k]
            if known.all():
                dep, qual = v.astype(np.float32), np.full(dep.shape, s.quality, dtype=np.uint8)
                continue
            share = sea_join.tent(known.astype(np.float32), 3)
            under = np.isfinite(dep)
            with np.errstate(invalid="ignore"):  # (the sea floor of both: what they say of the land moves nothing)
                both = known & under & (v > -sea_join.ABOVE) & (dep > -sea_join.ABOVE)
            beside = dep
            if both.any():
                beside = dep + sea_join.spread(np.where(both, np.nan_to_num(v) - np.nan_to_num(dep), 0.0),
                                               both.astype(np.float32), self.EDGE, self.EDGE, 1e9)
            close = known & ((share >= 0.3) | ~under)
            dep = np.where(close, v, beside).astype(np.float32)
            qual = np.where(np.isfinite(dep) & (close | (share >= 0.5)), s.quality, qual).astype(np.uint8)
        return dep, qual

    def sample(self, lon, lat):
        """(depths in metres below chart datum, how good, within the limits) at a tile's places"""
        inside = self.within(lon, lat)
        if not inside.any():
            return np.full(lon.shape, np.nan, dtype=np.float32), np.zeros(lon.shape, dtype=np.uint8), inside
        dep, qual = self.with_surveys(lon, lat, *self.ground(lon, lat))
        return dep, qual, inside

    # -- the names
    def tilt(self, lon, lat):
        """How far the topo maps' lettering, which runs along their grid, is turned from a tile's rows here"""
        e, n = tm_forward(np.array([lon]), np.array([lat]), *NZTM)
        lons, lats = tm_inverse(np.array([e[0] - 500.0, e[0] + 500.0]), np.array([n[0], n[0]]), *NZTM)
        (ax, ay), (bx, by) = (sea.lonlat_to_px(float(lo), float(la), 15) for lo, la in zip(lons, lats))
        return math.degrees(math.atan2(ay - by, bx - ax))

    def how_far_in(self, lon, lat):
        """How far inland a place on the mainland is (metres; 0: it's on an island, or at sea)"""
        self.limits()
        x, y = self._cells(np.array([lon]), np.array([lat]), self.SHORE_Z)
        i, j = int(math.floor(x[0])), int(math.floor(y[0]))
        h, w = self.inland.shape
        return float(self.inland[j, i]) if 0 <= i < w and 0 <= j < h else 0.0

    def on_map(self, lon, lat):
        """Is a place within the sea floor's limits, and not on land that isn't kept?"""
        self.limits()
        x, y = self._cells(np.array([lon]), np.array([lat]), self.LIMIT_Z)
        return float(np.nan_to_num(bilinear(self.inside, x - 0.5, y - 0.5))[0]) > 0.5 and \
            self.how_far_in(lon, lat) <= sea.INLAND_M

    def kept(self, lon, lat, reach):
        """Is a place on land that is kept, or no further than reach (metres) from it?"""
        return self.how_far_in(lon, lat) <= sea.INLAND_M + min(reach, self.LOOK_IN - sea.INLAND_M - 100.0)

    def name_points(self):
        if self.names is None:
            return []
        if self.named is not None:  # they were asked for already
            return self.named
        points, unplaced = self.names()
        self.limits()
        keep = self.named = []
        for p in points:
            if self.on_map(p[0], p[1]):
                keep.append(p)
        n = len(keep)
        for c in self.closed:
            keep.append(((c.box[0] + c.box[2]) / 2, (c.box[1] + c.box[3]) / 2, short_name(c.name), "x", 0))
        for name, lon, lat in self.signs:
            if self.on_map(lon, lat):
                keep.append((lon, lat, name, "x", 0))
        self.say("Names: %d on the map%s" % (n, "" if not unplaced else (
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
                self.say("  %4.1f%%  %s%s" % (100.0 * n / total, s.name, {
                    sea.Q_BEST: "  (a line every half metre)", sea.Q_SURVEY: "  (a line every metre)",
                    sea.Q_GRID: "  (a line every 2 m)"}.get(s.quality, "  (coarse: broken lines)")))
        self.say("How much of each area's water, out to %g km, has depths:" % (sea.SHORE_M / 1000))
        thin = []
        for k, (name, _) in enumerate(self.areas):
            w = self.water.get(k, 0)
            if not w:
                continue
            good = {q: 100.0 * self.good.get((k, q), 0) / w for q in (sea.Q_ROUGH, sea.Q_ESTIMATE, sea.Q_GRID, sea.Q_SURVEY)}
            good[sea.Q_SURVEY] += 100.0 * self.good.get((k, sea.Q_BEST), 0) / w
            self.say("  %3.0f%%  %s (surveys %.0f%%, NIWA's grids and others as fine %.0f%%, charts and the ocean grid %.0f%%)" % (
                sum(good.values()), name, good[sea.Q_SURVEY], good[sea.Q_GRID], good[sea.Q_ESTIMATE] + good[sea.Q_ROUGH]))
            if sum(good.values()) < 60.0:
                thin.append(name)
        steps = [(k, v) for k, v in sorted(self.joins.steps.items()) if v[0] >= 200] if self.joins else []
        if steps:
            self.say("How far apart two of them were where they met (the second was brought to the first there):")
            for (a, b), (n, t, t2) in steps:
                self.say("  %s / %s: %+.1f m, give or take %.1f" % (a, b, t / n, math.sqrt(max(0.0, t2 / n - (t / n) ** 2))))
        if thin:
            self.say("Little or nothing covers %s. docs/maps.md (Build the sea floor) lists the free depth files to "
                     "put in the --sea-data folder." % " or ".join(thin))
        if math.isfinite(sea.MAX_DEPTH):
            self.say("Deeper than %g m is left off the map (--max-depth)." % sea.MAX_DEPTH)
        self.say("--shore-km changes how far out it goes, and --max-depth stops it at a depth.")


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

    # The two topo maps, each at the zoom nearest its own size: 13 for the 1:250,000 one, 15 for the 1:50,000
    zooms = range(a.min_zoom, a.max_zoom + 1)
    far = sea_print.Series(lambda z, x, y: src.tile(bm.LAYER_TOPO250, z, x, y)[0], 13,
                           tuple(z for z in zooms if z < a.topo50_from), 5 * sea_print.EM, (10, 11))
    close = sea_print.Series(lambda z, x, y: src.tile(bm.LAYER_TOPO50, z, x, y)[0], min(15, a.topo_top),
                             tuple(z for z in zooms if z >= a.topo50_from), sea_print.EM, (13,))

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
    hauraki = None  # NIWA's Hauraki Gulf grid, where a copy of it is
    if a.sea_data:
        if not os.path.isdir(a.sea_data):
            raise bm.Halt("--sea-data %s isn't a folder" % a.sea_data)
        say("Depth files in %s:" % a.sea_data)
        rasters = local_rasters(a.sea_data, os.path.join(a.cache, "sea", "unzipped"), say)
        if not rasters:
            say("  no depth models that can be used (GeoTIFFs, or zips of them)")
        for r in rasters:
            if "hauraki" in r.name.lower() and r.quality < sea.Q_SURVEY:
                hauraki = r
        logs = read_logs(a.sea_data, say)
        if logs:
            good, rough = reduce_logs(logs, tides, a.sounder_offset)
            say("  sounder logs: %d soundings brought to chart datum with Whitianga's tides%s" % (
                len(good), "" if not len(rough) else "; for %d the tide isn't known (no time, or no table for that "
                "year), so they count as an estimate" % len(rough)))
            sources += [Sounder(p, exact) for p, exact in ((good, True), (rough, False)) if len(p)]
    else:
        rasters = []
    list_surveys(Wfs(src.ask, lds, net.nap), AREAS, WEST, rasters, a.sea_data, say)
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

    def hauraki_file():
        """NIWA's Hauraki Gulf grid, fetched once and kept: a Raster"""
        path = os.path.join(a.cache, "sea", HAURAKI_FILE)
        if not os.path.exists(path):
            say("NIWA's Hauraki Gulf grid, which has the Coromandel's north and Cuvier Island: %.0f MB to get, once"
                % (HAURAKI_SIZE / 1e6))
            fetch_big(src.requests, HAURAKI, path, HAURAKI_SIZE, HAURAKI_MD5, say, net.nap, "tropo-deck-mappack/" + bm.VERSION)
        return Raster(path)
    if hauraki is None and not a.check:
        try:
            hauraki = hauraki_file()
            hauraki.name = "NIWA Hauraki Gulf grid, 20 m (2025)"
            rasters.append(hauraki)
        except NotUsable as e:
            say("  It didn't come (%s): Cuvier Island and the north are drawn from the charts this time, more roughly. Run it "
                "again later; or get %s from %s yourself, and put it in the --sea-data folder." % (e, HAURAKI_FILE, HAURAKI_PAGE))

    def ocean(box):
        """The ocean grid for the map's box, fetched once and kept: a Raster, or None"""
        path = os.path.join(a.cache, "sea", "gmrt-%s.tif" % "_".join("%.2f" % v for v in box))
        try:
            if not os.path.exists(path):
                say("Asking GMRT for its grid of the open sea")
                fetch_big(src.requests, GMRT % (box[3], box[0], box[2], box[1]), path, 0, None, say, net.nap,
                          "tropo-deck-mappack/" + bm.VERSION)
            r = Raster(path)
            r.quality, r.sign = sea.Q_ROUGH, None
            r.load()
            return r
        except NotUsable as e:
            say("  It didn't come (%s): beyond the grids there is only what lies between the charts' soundings this time. Run "
                "it again later." % e)
            try:
                os.remove(path)
            except OSError:
                pass
            return None

    def features(layers, box, what):
        """Some of the charts' layers: (layer -> its features, the last reason one didn't come)"""
        wfs = Wfs(src.ask, lds, net.nap)
        got, why = {}, None
        for layer in layers:
            try:
                got[layer] = wfs.features(layer, box)
            except Nothing:
                got[layer] = []
            except NotUsable as e:
                why = e
        return got, why

    kept = {}

    def charts():
        """What the charts have, kept on the PC once it has all come: (the close charts' soundings and contours, as
        chart_points() has them; those of the smaller ones, further out; the rocks)"""
        if kept:
            return kept["close"], kept["far"], kept["rocks"]
        box = coast.bounds()
        path = os.path.join(a.cache, "sea", "charts-%s.npz" % "_".join("%.3f" % v for v in box))
        try:
            with np.load(path) as f:
                kept.update((k, f[k]) for k in ("close", "far", "rocks"))
            return kept["close"], kept["far"], kept["rocks"]
        except Exception:
            kept.clear()
        say("Asking LINZ for the charts' soundings, depth contours and rocks")
        got, why = features((LAYER_SOUNDINGS, LAYER_CONTOURS, LAYER_FAR_SOUNDINGS, LAYER_FAR_CONTOURS) + LAYERS_ROCKS, box,
                            "charts")
        if why is not None:
            say("  not all of it came (%s): the next run asks again" % why)
        rocks = [r[:2] + (float("nan") if r[2] is None else r[2],) for layer in LAYERS_ROCKS
                 for r in rock_points(got.get(layer, ()))]
        kept["close"] = chart_points(got.get(LAYER_SOUNDINGS, ()), got.get(LAYER_CONTOURS, ()))
        kept["far"] = chart_points(got.get(LAYER_FAR_SOUNDINGS, ()), got.get(LAYER_FAR_CONTOURS, ()), 0.001)
        kept["rocks"] = np.array(apart(rocks, 40.0), dtype=np.float64).reshape(-1, 3)  # (a rock is on each chart of it)
        if why is None and len(kept["close"]):
            with open(path + ".tmp", "wb") as f:
                np.savez_compressed(f, **kept)
            os.replace(path + ".tmp", path)
        kept["why"] = why
        return kept["close"], kept["far"], kept["rocks"]

    def chart():
        close_, _, _ = charts()
        if not len(close_):
            raise kept.get("why") or NotUsable("nothing in the area")
        return close_

    def all_charts():
        close_, far_, _ = charts()
        return np.concatenate([close_, far_])

    def hazards():
        """The soundings, and the rocks, for Coast"""
        close_, far_, rocks = charts()
        sure = np.concatenate([close_[close_[:, 3] > 0], far_[far_[:, 3] > 0]])[:, :3]
        return [tuple(p) for p in sure.tolist()], [(x, y, None if d != d else d) for x, y, d in rocks.tolist()]

    coast = Coast(topo, sources, None, areas=AREAS, west=WEST, sea_rgb=bm.SEA, say=say, stop=bm.Halt,
                  credit="Depths: LINZ (CC BY 4.0); NIWA (Lamarche et al. 2018; Mackay 2025, CC BY 4.0); GMRT (Ryan et al. "
                         "2009, CC BY 4.0). Names: NZ Gazetteer (LINZ) and local knowledge.",
                  series=[s for s in (far, close) if s.zooms])
    coast.workers = a.workers
    coast.sources += [_FileSource(r, say) for r in rasters]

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
                close.names = map_names(feats) if printed is not None else None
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
        try:
            far.names = map_names(wfs.features(LAYER_TOPO250_NAMES, box))
        except NotUsable as e:
            say("The 1:250,000 map's own list of names didn't come (%s): zoomed well out, its names stay as LINZ printed "
                "them." % e)
        return choose_names(rows, official, printed)
    coast.names = names

    def on_land(lon, lat):
        return coast.within(lon, lat, land=True)[1]
    # The charts are only wanted where no grid goes: north of the Bay of Plenty one and east of the Hauraki one, and a little
    # over the edges of both; all over, when the Hauraki one didn't come
    lon0, lat0, lon1, lat1 = coast.bounds()
    chart_box = (max(lon0, HAURAKI_BOX[2] - 0.04) if hauraki is not None else lon0, max(lat0, NIWA_BOP_BOX[3] - 0.04), lon1, lat1)
    if chart_box[0] >= lon1 or chart_box[1] >= lat1 or lat1 < NIWA_BOP_BOX[1] or lon1 < NIWA_BOP_BOX[0]:
        chart_box = (lon0, lat0, lon1, lat1)  # another coast: the charts are all it has
    coast.sources.append(Chart(chart, chart_box, on_land, say))
    if not a.check:
        coast.sources.append(Offshore(ocean(coast.bounds()), all_charts, coast.bounds(), on_land, say))
        coast.hazards = hazards
    coast.sources.sort(key=lambda s: s.rank)
    coast.closed, coast.closed_note = get_closed(src.ask, net.nap, coast.bounds(), a.sea_data,
                                                 os.path.join(a.cache, "sea", "closed.json"), say)
    add_closed(coast.closed, [sea.Closed(name, [ring]) for name, ring in CLOSED_MORE], coast.bounds())
    coast.signs = CLOSED_SIGNS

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

        def topo_names(layer, few):
            f = wfs.features(layer, coast.bounds())
            if len(f) < few or not map_names(f):
                raise NotUsable("only %d came%s" % (len(f), "" if map_names(f) else ", without the size each is printed in"))
            return "%d on this coast" % len(f)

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

        def chart_rocks():
            f = [r for layer in LAYERS_ROCKS[1:3] for r in rock_points(wfs.features(layer, coast.bounds()))]
            return "%d on this coast, %d with a depth" % (len(f), sum(r[2] is not None for r in f))

        def niwa():
            v = NiwaGrid(get, os.path.join(a.cache, "sea", "niwa-bop25"), lambda s: None, NIWA_BOP_BOX,
                         NIWA_BOP).sample(Query(*np.meshgrid(np.linspace(176.02, 176.14, 40), np.linspace(-37.0, -36.9, 40))))
            if v is None or not np.isfinite(v).any():
                raise NotUsable("no depths came")
            return "depths round the Aldermen, to %.0f m" % np.nanmax(v)

        def small(url, least):
            """The first of a big file, from a server that isn't LINZ's"""
            with src.requests.get(url, headers={"User-Agent": "tropo-deck-mappack/" + bm.VERSION, "Range": "bytes=0-1023"},
                                  stream=True, timeout=(15, 90)) as r:
                if r.status_code not in (200, 206):
                    raise NotUsable("HTTP %d" % r.status_code)
                got = next(r.iter_content(1024), b"")
            if got[:2] not in (b"II", b"MM"):
                raise NotUsable("what came wasn't a TIFF picture")
            return "it's there"

        def hauraki_there():
            if hauraki is not None or os.path.exists(os.path.join(a.cache, "sea", HAURAKI_FILE)):
                return "on this computer already"
            return small(HAURAKI, 1024) + ", %.0f MB to get" % (HAURAKI_SIZE / 1e6)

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
        test("LINZ chart rocks", "no crosses on the charts' rocks", chart_rocks)
        test("NIWA's Bay of Plenty grid", "gaps round the Aldermen and Mayor Island", niwa)
        test("NIWA's Hauraki Gulf grid", "a much rougher Cuvier", hauraki_there)
        test("The ocean grid (GMRT)", "gaps in the open sea", lambda: small(GMRT % (-36.4, 176.0, 176.1, -36.5), 1024))
        test("NZ Gazetteer names", "it asks LINZ's other server", gazetteer)
        soft = "its names stay as LINZ printed them, soft or too small to read"
        test("Topo map's own names", soft, lambda: topo_names(LAYER_TOPO50_NAMES, FEW_NAMES))
        test("Names on the 1:250,000 map", soft, lambda: topo_names(LAYER_TOPO250_NAMES, 1))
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
