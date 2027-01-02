#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 The Kerchunk Deck Authors
# Copyright (c) 2026 The Tropo Deck Authors
"""Build the T-Deck's map packs: New Zealand's North and South Islands, or one of them.

The topo maps (the default): LINZ's Topo250 (zoomed out) and Topo50 (zoomed in) from the LINZ Data Service, packed
in 64-colour tiles. The aerial photos (--aerial): LINZ Basemaps' aerial imagery, packed as JPEG tiles. Either keeps
only the islands you ask for (--islands: both, the default, north or south; Stewart Island comes with the South
Island) and writes them where the T-Deck reads them, one file per block of 64 x 64 tiles as each block is done:

    <out>/maps/topo/<z>/<x//64>_<y//64>.tdp     and  <out>/maps/topo/info.txt
    <out>/maps/aerial/<z>/<x//64>_<y//64>.tdp   and  <out>/maps/aerial/info.txt

Point --out at the microSD card (FAT32 or exFAT), or at a folder you copy to the card. Run it on your PC or the Pi:

    pip install requests pillow
    python3 build_mappack.py --out E:\\            (Windows, the card in E:; topo)
    python3 build_mappack.py --aerial --out E:\\   (the aerial photos)
    python3 build_mappack.py --tab --out E:\\      (the aerial photos for Tropo Tab's own card)
    python3 build_mappack.py --out /media/sd      (Linux / Pi)

The topo maps need a LINZ Data Service API key (data.linz.govt.nz), from LINZ_LDS_KEY or asked for. The aerial
photos need a LINZ Basemaps key (basemaps.linz.govt.nz: a standard key lasts 90 days), from LINZ_BASEMAPS_KEY or
asked for; a pasted Basemaps tile link works too. Keys are never written to any file, or shown.

It can be stopped (Ctrl+C) and run again whenever you like. Downloaded tiles are kept in --cache and never asked
for twice, and the blocks already finished on the card are passed over, so it carries on where it stopped. Several
tiles are on their way at once, never more than --rate asked for a second. A LINZ server that doesn't answer is
left alone for a while and the others carry on; if nothing answers (the internet is down), it waits and carries on
when it's back. A tile that won't come is tried again at the end of its block, and after that by the next run:
the last lines say if any are missing. A write the card doesn't take is tried again; a card that goes on refusing
doesn't stop the download, and the next run writes what's missing from the tiles on the PC. --verify also reads
back every finished block on the card and makes a damaged one again.

Each zoom looks only under the tiles that had map at the zoom before, so sea with no map is passed over; where
Topo50 takes over from Topo250 (zoom 13) every tile of the outline is looked at, so an island or a rock in the
ocean that the zoomed-out map leaves out is found. The aerial photos keep to where the finished topo map has
something, so build the topo maps first: LINZ's imagery covers the sea around the islands too, most of the tiles
inside their outlines, and the topo map's tiles are the land, the coast, the islands, and the rocks, reefs and
whatever else Topo50 marks in the water (--with-sea takes the whole outline). That topo map is the one in --out, or
else the topo tiles kept on this computer: so a card can have the photos alone, as Tropo Tab's own card does (--tab:
the North Island's photos, as the T-Deck has them, and closer ones only in the cities and within 5 km of them). A
standard Basemaps key allows 1,000,000 tiles a month, so the aerial runs stop once LINZ has been asked 950,000
times in the calendar month (--max-fetch; the count is kept beside the tiles, over every run): run it again the
next month and it carries on. A zoom is made in a folder named <zoom>.part and gets its name when it's all there,
so the T-Deck only ever finds whole zooms, and enlarges the closest one meanwhile. LINZ data is CC BY 4.0: the
T-Deck's map shows "LINZ CC BY 4.0".

--synthetic makes a small fake pack (no download) for testing the firmware and the format.
"""
import argparse
import calendar
import errno
import getpass
import hashlib
import io
import math
import os
import queue
import random
import re
import shutil
import signal
import struct
import sys
import threading
import time
import zlib
from concurrent.futures import ThreadPoolExecutor

try:
    from PIL import Image, ImageChops, ImageDraw, ImageFilter
except ImportError:
    sys.exit("This needs Pillow: python -m pip install pillow")

VERSION = "10"
WIDE = "Topo50 looked for over the whole outline"  # in a topo pack's info.txt: islands and rocks in the ocean too
RECIPE = "kd2"  # how tiles are packed, in every block's mark: a new one makes every block on every card again
TOPO_RECIPE = "blue"  # ... and that of the topo maps alone
WATER_COLORS, PRINT_COLORS = 12, 8  # of a topo tile's colors, those that water has to itself, and words
LAYER_TOPO50 = 50767
LAYER_TOPO250 = 50798
HOSTS = "abcd"  # the LINZ Data Service's tile servers, tiles-a to tiles-d: any of them has any tile
URL = "https://tiles-{s}.data-cdn.linz.govt.nz/services;key={key}/tiles/v4/layer={layer}/EPSG:3857/{z}/{x}/{y}.png"
AERIAL = "aerial"
BASEMAPS_URL = "https://basemaps.linz.govt.nz/v1/tiles/aerial/3857/{z}/{x}/{y}.{fmt}?api={key}"
NAMES_URL = "https://github.com/cheeseoverdose/tropo-deck/releases/latest/download/names.tnm"  # (tools/names)
SEA = (206, 228, 242)
PAPER = (255, 255, 250)
AERIAL_SEA = (36, 60, 84)  # where a photo tile has no imagery (the T-Deck's aerial sea, scr_map.c)
FMT_PALETTE, FMT_JPEG = 0, 1  # the tiles' format, in each file's header (main/tiles.c)
BLOCK = 64
HDR = 32  # a block file's header, then its index (BLOCK * BLOCK entries), then its tiles
INDEX = BLOCK * BLOCK * 8
NOSIG = bytes(8)  # in the header of a block that isn't finished (a tile wouldn't come), or an older builder's
BBOX = None  # (lon0, lat0, lon1, lat1): only this part (--bbox)

# How LINZ is asked
TIMEOUT = (10, 20)  # seconds: to connect, and for the tile to start coming
IDLE = 30  # seconds a connection may sit unused: after that it's dropped and made afresh (it may have died quietly)
TRIES = 5  # for one tile, before it's left for the end of its block
BACKOFF = (1.0, 2.0, 4.0, 8.0)  # seconds between one tile's tries (about: each is stretched or shrunk a little)
AGAIN = (15, 60, 180)  # seconds before each go at the tiles a block is still missing
HOST_REST = 60.0  # seconds a server that didn't answer is left alone (doubling to ten minutes if it goes on)
OUTAGE = 6  # this many answers missing in a row, any tiles: is LINZ there at all?
OUTAGE_WAITS = (15, 30, 60, 120, 300)  # seconds between looks while it isn't (the last one repeats)
REFUSALS = 5  # this many "not with this key" in a row: stop
BUSY_LIMIT = 900  # seconds of nothing but "too many requests": stop
BUSY_WAIT = (5, 300)  # seconds to wait when told "too many requests": at least, at most (LINZ may say how long)
CARD_WAITS = (2, 5, 10, 20)  # seconds between tries at writing a block the card didn't take
CARD_LOOK = 600  # seconds between tries of a card that has stopped taking writes, while the download goes on
NAME_WAITS = (0.2, 0.5, 1.0, 2.0, 5.0)  # seconds between tries at giving a finished zoom's folder its name
PROBE = (175.28, -37.79)  # Hamilton: every map has a tile here, so one that won't come means LINZ or the key
MASK_ZOOM = 13  # the aerial photos keep to the topo map's tiles at this zoom (3.8 km squares) and the zooms before

# The North Island and its islands, generously; the line through Cook Strait is the South Island's edge too
NORTH_ISLAND = [
    (172.3, -34.0), (179.2, -34.0), (179.2, -42.0), (175.0, -42.0), (174.75, -41.45), (174.45, -41.25),
    (174.3, -40.75), (174.2, -40.2), (172.0, -40.0), (172.0, -34.0),
]
# The South Island, Stewart Island and their islands, generously: Cook Strait's line, then down the east coast
# (Kaikoura, Banks Peninsula, Otago), round Stewart Island and up the west coast past Fiordland to Farewell Spit
SOUTH_ISLAND = [
    (172.0, -40.0), (174.2, -40.2), (174.3, -40.75), (174.45, -41.25), (174.75, -41.45), (175.0, -42.0),
    (174.6, -42.4), (173.8, -43.4), (173.6, -44.0), (171.6, -45.5), (171.2, -46.0), (169.9, -46.8), (168.6, -47.5),
    (167.2, -47.5), (166.1, -46.4), (166.1, -45.2), (167.6, -43.9), (169.8, -42.6), (170.7, -41.8), (171.4, -40.8),
]
ISLANDS = {
    "both": ([NORTH_ISLAND, SOUTH_ISLAND], "Both islands"),
    "north": ([NORTH_ISLAND], "North Island"),
    "south": ([SOUTH_ISLAND], "South Island"),
}
AREA = ISLANDS["both"][0]  # the outlines a tile has to touch (--islands)

# Tropo Tab's own card (--tab) has the photos closer than the T-Deck's, but only in the cities and within 5 km of them:
# the next zoom of all of an island would be half a million more, and each after it four times that. The cities are Stats
# NZ's urban areas of 30,000 people or more (Urban Rural 2026, the major and the large ones; CC BY 4.0), and Cambridge,
# Huntly and Ngaruawahia; here with the 5 km already round them (and never more than half a kilometre over, as the lines
# are simplified): lon lat lon lat ...
EVERYWHERE_TO = 15
TAB_TO = 17
NEAR_CITIES = (
    # Whangarei
    "174.394 -35.816 174.378 -35.822 174.356 -35.823 174.335 -35.818 174.319 -35.809 174.294 -35.809 174.272 "
    "-35.802 174.252 -35.800 174.229 -35.791 174.210 -35.771 174.202 -35.745 174.206 -35.722 174.197 -35.700 "
    "174.200 -35.678 174.212 -35.661 174.234 -35.648 174.250 -35.620 174.273 -35.606 174.295 -35.602 174.317 "
    "-35.605 174.336 -35.615 174.351 -35.631 174.372 -35.641 174.389 -35.660 174.397 -35.680 174.399 -35.695 "
    "174.414 -35.705 174.422 -35.717 174.435 -35.742 174.435 -35.760 174.423 -35.791",
    # Auckland, Hibiscus Coast
    "174.517 -36.823 174.536 -36.775 174.559 -36.748 174.585 -36.732 174.601 -36.728 174.618 -36.728 174.618 "
    "-36.703 174.624 -36.690 174.637 -36.677 174.614 -36.660 174.598 -36.652 174.587 -36.642 174.576 -36.617 "
    "174.575 -36.599 174.584 -36.578 174.596 -36.567 174.612 -36.558 174.631 -36.538 174.662 -36.522 174.689 "
    "-36.517 174.713 -36.521 174.733 -36.530 174.746 -36.544 174.753 -36.563 174.822 -36.546 174.850 -36.547 "
    "174.870 -36.554 174.887 -36.567 174.895 -36.584 174.899 -36.603 174.893 -36.627 174.885 -36.643 174.865 "
    "-36.659 174.814 -36.674 174.820 -36.695 174.814 -36.717 174.815 -36.724 174.834 -36.768 174.861 -36.797 "
    "174.889 -36.801 174.911 -36.801 174.934 -36.808 174.950 -36.820 174.962 -36.842 174.991 -36.861 175.003 "
    "-36.873 175.011 -36.892 175.013 -36.910 175.009 -36.928 175.000 -36.940 175.019 -36.959 175.027 -36.981 "
    "175.025 -36.995 175.016 -37.010 175.029 -37.018 175.039 -37.029 175.049 -37.059 175.048 -37.077 175.038 "
    "-37.095 175.010 -37.115 175.001 -37.130 174.974 -37.155 174.953 -37.164 174.924 -37.165 174.908 -37.160 "
    "174.894 -37.152 174.876 -37.129 174.853 -37.112 174.844 -37.097 174.816 -37.084 174.801 -37.064 174.792 "
    "-37.062 174.776 -37.065 174.755 -37.065 174.729 -37.055 174.697 -37.026 174.685 -37.003 174.667 -37.017 "
    "174.645 -37.025 174.622 -37.026 174.600 -37.019 174.573 -36.999 174.560 -36.978 174.558 -36.959 174.567 "
    "-36.931 174.551 -36.913 174.528 -36.897 174.514 -36.879 174.512 -36.861 174.518 -36.843",
    # Hamilton, Huntly, Ngaruawahia
    "175.232 -37.879 175.207 -37.879 175.190 -37.876 175.175 -37.869 175.163 -37.859 175.153 -37.838 175.152 "
    "-37.811 175.157 -37.796 175.130 -37.761 175.126 -37.740 175.108 -37.735 175.091 -37.724 175.068 -37.687 "
    "175.069 -37.668 175.079 -37.640 175.088 -37.628 175.106 -37.614 175.092 -37.602 175.084 -37.585 175.084 "
    "-37.567 175.077 -37.556 175.074 -37.543 175.080 -37.519 175.094 -37.499 175.113 -37.488 175.126 -37.477 "
    "175.140 -37.470 175.163 -37.465 175.191 -37.469 175.211 -37.479 175.229 -37.504 175.243 -37.536 175.245 "
    "-37.550 175.241 -37.566 175.223 -37.589 175.216 -37.607 175.203 -37.620 175.221 -37.642 175.227 -37.654 "
    "175.250 -37.664 175.271 -37.663 175.300 -37.671 175.331 -37.689 175.363 -37.729 175.381 -37.745 175.403 "
    "-37.785 175.402 -37.803 175.389 -37.824 175.384 -37.843 175.373 -37.857 175.343 -37.884 175.323 -37.891 "
    "175.305 -37.893 175.278 -37.887 175.257 -37.872",
    # Tauranga
    "176.040 -37.809 176.019 -37.789 176.011 -37.766 176.017 -37.733 176.036 -37.709 176.033 -37.692 176.038 "
    "-37.673 176.048 -37.658 176.078 -37.630 176.096 -37.619 176.110 -37.614 176.118 -37.602 176.134 -37.589 "
    "176.160 -37.579 176.184 -37.579 176.203 -37.585 176.228 -37.601 176.248 -37.619 176.282 -37.641 176.317 "
    "-37.656 176.374 -37.676 176.444 -37.707 176.462 -37.719 176.473 -37.740 176.472 -37.758 176.461 -37.779 "
    "176.444 -37.791 176.423 -37.797 176.398 -37.799 176.352 -37.792 176.330 -37.785 176.307 -37.771 176.273 "
    "-37.771 176.255 -37.768 176.233 -37.785 176.192 -37.802 176.167 -37.806 176.147 -37.822 176.123 -37.829 "
    "176.096 -37.831 176.079 -37.828",
    # Cambridge
    "175.390 -37.834 175.418 -37.814 175.446 -37.808 175.471 -37.811 175.494 -37.822 175.512 -37.824 175.536 "
    "-37.837 175.548 -37.854 175.560 -37.903 175.555 -37.919 175.537 -37.948 175.523 -37.962 175.508 -37.969 "
    "175.485 -37.973 175.438 -37.964 175.397 -37.942 175.370 -37.920 175.360 -37.903 175.359 -37.885 175.365 "
    "-37.871 175.380 -37.855",
    # Rotorua
    "176.133 -38.128 176.137 -38.113 176.146 -38.100 176.201 -38.065 176.223 -38.058 176.244 -38.056 176.262 "
    "-38.059 176.278 -38.066 176.299 -38.055 176.321 -38.052 176.354 -38.059 176.377 -38.072 176.388 -38.088 "
    "176.396 -38.123 176.392 -38.145 176.384 -38.157 176.373 -38.167 176.359 -38.174 176.351 -38.188 176.339 "
    "-38.198 176.318 -38.207 176.291 -38.208 176.262 -38.221 176.240 -38.224 176.213 -38.219 176.152 -38.187 "
    "176.136 -38.162",
    # Gisborne
    "177.896 -38.653 177.905 -38.628 177.924 -38.611 177.972 -38.592 177.998 -38.588 178.019 -38.588 178.050 "
    "-38.595 178.076 -38.609 178.103 -38.611 178.139 -38.624 178.159 -38.642 178.165 -38.655 178.166 -38.668 "
    "178.155 -38.692 178.144 -38.702 178.129 -38.709 178.125 -38.725 178.112 -38.741 178.087 -38.753 178.064 "
    "-38.754 178.032 -38.749 178.016 -38.743 178.003 -38.734 177.993 -38.721 177.949 -38.715 177.923 -38.703 "
    "177.905 -38.685",
    # New Plymouth
    "173.967 -39.041 173.979 -39.026 173.999 -39.014 174.028 -39.007 174.060 -39.007 174.105 -38.979 174.127 "
    "-38.972 174.144 -38.959 174.168 -38.950 174.197 -38.951 174.218 -38.959 174.241 -38.978 174.251 -39.000 "
    "174.251 -39.018 174.237 -39.061 174.219 -39.079 174.193 -39.088 174.191 -39.109 174.179 -39.125 174.147 "
    "-39.144 174.112 -39.151 174.095 -39.161 174.076 -39.166 174.039 -39.167 174.016 -39.161 173.999 -39.148 "
    "173.988 -39.126 173.970 -39.117 173.958 -39.107 173.950 -39.094 173.948 -39.075",
    # Hastings, Napier
    "176.705 -39.618 176.706 -39.604 176.715 -39.588 176.733 -39.570 176.752 -39.560 176.752 -39.544 176.760 "
    "-39.527 176.752 -39.509 176.754 -39.486 176.765 -39.467 176.773 -39.426 176.793 -39.396 176.801 -39.370 "
    "176.821 -39.353 176.855 -39.343 176.879 -39.342 176.901 -39.348 176.926 -39.362 176.940 -39.376 176.946 "
    "-39.398 176.938 -39.425 176.959 -39.433 176.974 -39.447 176.981 -39.459 176.985 -39.475 176.980 -39.508 "
    "176.982 -39.541 176.987 -39.559 176.985 -39.572 176.979 -39.585 176.968 -39.596 176.953 -39.604 176.932 "
    "-39.608 176.937 -39.622 176.936 -39.636 176.922 -39.674 176.907 -39.690 176.887 -39.700 176.853 -39.707 "
    "176.824 -39.705 176.782 -39.684 176.760 -39.676 176.728 -39.656 176.714 -39.641",
    # Whanganui
    "175.012 -39.848 175.037 -39.851 175.059 -39.845 175.082 -39.843 175.108 -39.846 175.134 -39.860 175.151 "
    "-39.884 175.152 -39.920 175.146 -39.938 175.137 -39.949 175.114 -39.990 175.102 -40.000 175.080 -40.007 "
    "175.057 -40.008 175.004 -40.001 174.957 -39.991 174.934 -39.976 174.909 -39.948 174.901 -39.935 174.899 "
    "-39.921 174.902 -39.908 174.918 -39.888 174.936 -39.879 174.954 -39.875 174.966 -39.863 174.985 -39.853",
    # Palmerston North
    "175.500 -40.353 175.509 -40.337 175.529 -40.319 175.538 -40.296 175.576 -40.264 175.612 -40.247 175.629 "
    "-40.244 175.653 -40.246 175.668 -40.253 175.687 -40.270 175.712 -40.282 175.735 -40.311 175.738 -40.334 "
    "175.728 -40.352 175.735 -40.383 175.728 -40.419 175.711 -40.437 175.676 -40.452 175.659 -40.455 175.643 "
    "-40.454 175.622 -40.464 175.605 -40.468 175.575 -40.465 175.536 -40.444 175.509 -40.417 175.503 -40.399",
    # Lower Hutt, Porirua, Upper Hutt, Wellington
    "174.652 -41.276 174.663 -41.254 174.676 -41.244 174.694 -41.237 174.702 -41.223 174.729 -41.205 174.735 "
    "-41.195 174.740 -41.181 174.724 -41.166 174.717 -41.149 174.717 -41.136 174.723 -41.123 174.755 -41.083 "
    "174.778 -41.069 174.780 -41.049 174.795 -41.023 174.829 -40.996 174.845 -40.988 174.879 -40.981 174.907 "
    "-40.982 174.930 -40.988 174.943 -40.996 174.955 -41.008 174.961 -41.025 174.958 -41.053 174.950 -41.069 "
    "174.971 -41.087 174.981 -41.073 174.995 -41.064 175.017 -41.056 175.047 -41.056 175.055 -41.043 175.067 "
    "-41.032 175.082 -41.025 175.104 -41.020 175.126 -41.021 175.181 -41.034 175.211 -41.049 175.225 -41.063 "
    "175.230 -41.076 175.231 -41.089 175.226 -41.103 175.212 -41.120 175.185 -41.139 175.169 -41.145 175.148 "
    "-41.148 175.127 -41.165 175.111 -41.173 175.102 -41.183 175.093 -41.202 175.077 -41.215 175.062 -41.222 "
    "175.038 -41.227 175.027 -41.235 175.031 -41.287 175.027 -41.300 175.014 -41.315 174.989 -41.328 174.949 "
    "-41.335 174.935 -41.350 174.920 -41.357 174.902 -41.362 174.885 -41.362 174.851 -41.386 174.828 -41.391 "
    "174.767 -41.396 174.733 -41.394 174.712 -41.386 174.699 -41.376 174.680 -41.350 174.674 -41.330 174.657 "
    "-41.305",
    # Nelson
    "173.145 -41.291 173.150 -41.278 173.165 -41.264 173.182 -41.255 173.200 -41.241 173.220 -41.234 173.240 "
    "-41.218 173.262 -41.210 173.272 -41.196 173.285 -41.186 173.306 -41.178 173.338 -41.177 173.366 -41.187 "
    "173.382 -41.200 173.399 -41.229 173.402 -41.247 173.396 -41.267 173.384 -41.283 173.371 -41.292 173.366 "
    "-41.315 173.344 -41.348 173.316 -41.370 173.248 -41.392 173.221 -41.394 173.197 -41.390 173.182 -41.383 "
    "173.152 -41.361 173.142 -41.349 173.137 -41.336",
    # Christchurch
    "172.474 -43.443 172.490 -43.435 172.523 -43.425 172.540 -43.409 172.561 -43.401 172.595 -43.393 172.643 "
    "-43.388 172.662 -43.389 172.679 -43.394 172.723 -43.426 172.765 -43.442 172.780 -43.457 172.809 -43.529 "
    "172.829 -43.543 172.840 -43.560 172.844 -43.581 172.834 -43.609 172.813 -43.625 172.785 -43.633 172.735 "
    "-43.631 172.706 -43.635 172.683 -43.631 172.661 -43.660 172.646 -43.669 172.629 -43.674 172.604 -43.675 "
    "172.577 -43.668 172.556 -43.667 172.538 -43.662 172.523 -43.653 172.471 -43.606 172.438 -43.605 172.412 "
    "-43.593 172.367 -43.534 172.361 -43.520 172.360 -43.506 172.369 -43.480 172.387 -43.461 172.404 -43.453 "
    "172.422 -43.450 172.442 -43.450 172.462 -43.454",
    # Dunedin
    "170.313 -45.913 170.312 -45.895 170.324 -45.874 170.347 -45.859 170.394 -45.842 170.405 -45.825 170.418 "
    "-45.814 170.452 -45.795 170.470 -45.789 170.496 -45.786 170.532 -45.789 170.564 -45.765 170.587 -45.756 "
    "170.619 -45.754 170.645 -45.757 170.663 -45.763 170.683 -45.776 170.693 -45.792 170.717 -45.809 170.728 "
    "-45.824 170.732 -45.838 170.730 -45.851 170.711 -45.875 170.691 -45.886 170.665 -45.893 170.650 -45.907 "
    "170.620 -45.919 170.600 -45.941 170.572 -45.953 170.544 -45.957 170.523 -45.957 170.442 -45.979 170.378 "
    "-45.979 170.354 -45.972 170.334 -45.958 170.326 -45.946 170.323 -45.927",
    # Invercargill
    "168.185 -46.435 168.178 -46.417 168.178 -46.404 168.183 -46.391 168.193 -46.379 168.208 -46.370 168.226 "
    "-46.364 168.264 -46.362 168.271 -46.347 168.287 -46.333 168.304 -46.326 168.341 -46.318 168.393 -46.319 "
    "168.411 -46.324 168.427 -46.332 168.439 -46.343 168.446 -46.359 168.458 -46.371 168.478 -46.408 168.482 "
    "-46.422 168.480 -46.435 168.472 -46.448 168.449 -46.464 168.433 -46.483 168.400 -46.500 168.362 -46.506 "
    "168.329 -46.503 168.272 -46.508 168.236 -46.500 168.219 -46.491 168.206 -46.479 168.199 -46.463 168.198 "
    "-46.448",
)
# And one zoom closer still, about half a metre a pixel, in and round Hamilton only (with all of the ground in it that
# Tropo Tab's 3D map has by laser). That close in all of those places would be ten thousand megabytes; this is 650
CLOSEST = (
    "175.238 -37.878 175.207 -37.879 175.185 -37.874 175.167 -37.863 175.158 -37.851 175.153 -37.838 175.152 "
    "-37.811 175.157 -37.796 175.132 -37.765 175.126 -37.752 175.128 -37.729 175.136 -37.716 175.149 -37.706 "
    "175.160 -37.677 175.179 -37.660 175.200 -37.653 175.229 -37.655 175.250 -37.664 175.266 -37.663 175.281 "
    "-37.665 175.305 -37.673 175.327 -37.686 175.332 -37.690 175.340 -37.690 175.340 -37.698 175.347 -37.711 "
    "175.363 -37.729 175.381 -37.745 175.403 -37.785 175.402 -37.803 175.389 -37.824 175.384 -37.843 175.373 "
    "-37.857 175.343 -37.884 175.323 -37.891 175.299 -37.892 175.273 -37.884 175.257 -37.872",
)


def _outlines(texts):
    """[(the box round it, the outline)] of those"""
    rings = [list(zip(*[iter([float(v) for v in t.split()])] * 2)) for t in texts]
    return [((min(p[0] for p in r), min(p[1] for p in r), max(p[0] for p in r), max(p[1] for p in r)), r) for r in rings]


NEAR_CITIES, CLOSEST = _outlines(NEAR_CITIES), _outlines(CLOSEST)

_lines = queue.Queue()
_talk = threading.Lock()
_printer = None


def _print_lines():
    while True:
        text = _lines.get()
        try:
            print(text, flush=True)
        except Exception:
            pass
        finally:
            _lines.task_done()


def say(text=""):
    """A line for the person watching. The lines are printed by a thread of their own, so a window that has stopped
    taking them (Windows: a click in it selects text, and holds the program's output until a key is pressed) doesn't
    hold up the download: they appear when it lets go."""
    global _printer
    with _talk:
        if _printer is None:
            _printer = threading.Thread(target=_print_lines, daemon=True)
            _printer.start()
    _lines.put(text)


def plural(n, one):
    return "%d %s%s" % (n, one, "" if n == 1 else "s")


class Halt(Exception):
    """The run can't go on; the message says why, in plain words"""


class FetchLimit(Halt):
    """--max-fetch reached"""


class Failed(Exception):
    """One tile wouldn't come"""


class Stopped(Exception):
    """The run is stopping (Ctrl+C, or a Halt in another thread)"""


class CardError(Exception):
    """A block couldn't be written where the map goes; the message is what the computer said"""

    def __init__(self, why, full=False):
        Exception.__init__(self, why)
        self.full = full


def lonlat_to_tile(lon, lat, z):
    n = 2 ** z
    x = (lon + 180.0) / 360.0 * n
    la = math.radians(lat)
    y = (1.0 - math.log(math.tan(la) + 1.0 / math.cos(la)) / math.pi) / 2.0 * n
    return x, y


def tile_center(x, y, z):
    n = 2 ** z
    lon = (x + 0.5) / n * 360.0 - 180.0
    lat = math.degrees(math.atan(math.sinh(math.pi * (1 - 2 * (y + 0.5) / n))))
    return lon, lat


def in_poly(lon, lat, poly):
    inside = False
    j = len(poly) - 1
    for i in range(len(poly)):
        xi, yi = poly[i]
        xj, yj = poly[j]
        if (yi > lat) != (yj > lat) and lon < (xj - xi) * (lat - yi) / (yj - yi) + xi:
            inside = not inside
        j = i
    return inside


def tile_touches_area(x, y, z):
    # the middle or any corner inside the area
    n = 2 ** z
    if BBOX:
        lon0 = x / n * 360.0 - 180.0
        lon1 = (x + 1) / n * 360.0 - 180.0
        lat0 = math.degrees(math.atan(math.sinh(math.pi * (1 - 2 * (y + 1) / n))))
        lat1 = math.degrees(math.atan(math.sinh(math.pi * (1 - 2 * y / n))))
        if lon1 < BBOX[0] or lon0 > BBOX[2] or lat1 < BBOX[1] or lat0 > BBOX[3]:
            return False
    pts = [tile_center(x, y, z)]
    for dx in (0, 1):
        for dy in (0, 1):
            lon = (x + dx) / n * 360.0 - 180.0
            lat = math.degrees(math.atan(math.sinh(math.pi * (1 - 2 * (y + dy) / n))))
            pts.append((lon, lat))
    return any(in_poly(lo, la, poly) for lo, la in pts for poly in AREA)


def tab_wants(x, y, z, near_to=TAB_TO):
    """Is this one of the tiles for Tropo Tab's card? To EVERYWHERE_TO each is; at the zooms after it, up to near_to,
    those that touch a city or the 5 km round it (the middle of the tile, a corner or the middle of a side in there),
    and past that those of CLOSEST"""
    if z <= EVERYWHERE_TO:
        return True
    n = 2 ** z
    lons = [(x + i / 2) / n * 360.0 - 180.0 for i in range(3)]
    lats = [math.degrees(math.atan(math.sinh(math.pi * (1 - 2 * (y + i / 2) / n)))) for i in range(3)]
    for (lon0, lat0, lon1, lat1), ring in NEAR_CITIES if z <= near_to else CLOSEST:
        if (lons[2] >= lon0 and lons[0] <= lon1 and lats[0] >= lat0 and lats[2] <= lat1
                and any(in_poly(lo, la, ring) for lo in lons for la in lats)):
            return True
    return False


def start_tiles(z):
    lons = [p[0] for poly in AREA for p in poly]
    lats = [p[1] for poly in AREA for p in poly]
    x0, y0 = lonlat_to_tile(min(lons), max(lats), z)
    x1, y1 = lonlat_to_tile(max(lons), min(lats), z)
    for y in range(int(y0), int(y1) + 1):
        for x in range(int(x0), int(x1) + 1):
            if tile_touches_area(x, y, z):
                yield x, y


_MEDIANCUT = getattr(getattr(Image, "Quantize", Image), "MEDIANCUT")  # older Pillows keep these on Image itself
_NODITHER = getattr(getattr(Image, "Dither", Image), "NONE")


def _table(f):
    return [max(0, min(255, int(f(v)))) for v in range(256)]


_BLUE, _BESIDE, _GREEN = (_table(lambda v, n=n: 255 * (v > n)) for n in (14, 18, 5))
_DARK, _LESS, _MORE = _table(lambda v: 255 * (v < 185)), _table(lambda v: v * 0.45), _table(lambda v: v * 1.35)
_BLACK, _GREY, _SUNK = _table(lambda v: 255 * (v < 125)), _table(lambda v: 255 * (v < 45)), _table(lambda v: 255 * (v > 35))


def water_and_print(rgb):
    """(the picture, its streams in a blue that can't be taken for anything else; where water is; where print is)

    Topo50 draws a stream over the hill's shade, and there it comes out a dark green: nearly as red as it is blue, but
    bluer and darker than what is round it, and greener than print. Blue that is light, the sea's and a lake's, stays."""
    red, green, blue = rgb.split()
    light = rgb.convert("L")
    round_it = ImageFilter.BoxBlur(6)
    sunk = ImageChops.subtract(light.filter(round_it), light)
    bluer = ImageChops.subtract(blue, red, 1, 128)  # (128: as blue as red)
    beside = ImageChops.darker(ImageChops.subtract(bluer, bluer.filter(round_it)).point(_BESIDE), sunk.point(_GREEN))
    wet = ImageChops.lighter(ImageChops.subtract(blue, red).point(_BLUE),
                             ImageChops.darker(beside, ImageChops.subtract(green, red).point(_GREEN)))
    most, least = (f(f(red, green), blue) for f in (ImageChops.lighter, ImageChops.darker))
    inked = ImageChops.darker(ImageChops.darker(light.point(_BLACK), ImageChops.subtract(most, least).point(_GREY)),
                              ImageChops.darker(sunk.point(_SUNK), ImageChops.invert(wet)))
    ink = ImageChops.darker(wet, light.point(_DARK))
    return Image.merge("RGB", (Image.composite(red.point(_LESS), red, ink), green,
                               Image.composite(ImageChops.lighter(blue, green).point(_MORE), blue, ink))), wet, inked


def few_colors(rgb, colors):
    """The picture in no more than so many colors: [r, g, b, r, ...], how many, and which of them each dot is."""
    # A list of colors is made for the most dots. Streams and words are so few in a hillside's greens and browns that
    # neither blue nor black is among them: a stream came out as dark as a contour line, and words on a steep slope as
    # pale as its shade. So each has a part of the list to itself.
    rgb, wet, inked = water_and_print(rgb)
    pal, n, dots = [], 0, None
    left = Image.new("L", rgb.size, 255)  # what has no color yet
    for where, most, other in ((wet, WATER_COLORS, SEA), (inked, PRINT_COLORS, (0, 0, 0)), (left, 0, PAPER)):
        if not most:
            most = colors - n
        elif colors < 4 * most or not where.getextrema()[1]:
            continue
        where = where.copy()
        q = Image.composite(rgb, Image.new("RGB", rgb.size, other), where).quantize(colors=most, method=_MEDIANCUT, dither=_NODITHER)
        used = q.getextrema()[1] + 1  # the highest palette index in use
        these = Image.frombytes("L", rgb.size, q.tobytes()).point(_table(lambda v: v + n))
        dots = Image.composite(these, dots, where) if dots else these
        pal += q.getpalette()[: 3 * used]
        n += used
        left.paste(0, (0, 0), where)
    return pal, n, dots.tobytes()


def encode_tile(img, colors):
    """A tile as the T-Deck reads it: palette count, RGB565 palette, zlib of the 256x256 palette indices."""
    rgba = img.convert("RGBA")
    bg = Image.new("RGBA", rgba.size, SEA + (255,))
    rgb = Image.alpha_composite(bg, rgba).convert("RGB")
    if rgb.size != (256, 256):
        rgb = rgb.resize((256, 256))
    pal, used, dots = few_colors(rgb, colors)
    out = bytearray([used & 0xFF])
    for i in range(used):
        r, g, b = pal[3 * i: 3 * i + 3]
        out += struct.pack("<H", ((r & 0xF8) << 8) | ((g & 0xFC) << 3) | (b >> 3))
    out += zlib.compress(dots, 9)
    return bytes(out)


def encode_jpeg(img, quality):
    """A photo tile as the T-Deck reads it: a baseline JPEG, 256 x 256, the dark sea where there's no imagery."""
    rgba = img.convert("RGBA")
    bg = Image.new("RGBA", rgba.size, AERIAL_SEA + (255,))
    rgb = Image.alpha_composite(bg, rgba).convert("RGB")
    if rgb.size != (256, 256):
        rgb = rgb.resize((256, 256))
    out = io.BytesIO()
    rgb.save(out, "JPEG", quality=quality, optimize=True, progressive=False, subsampling="4:2:0")
    return out.getvalue()


def is_empty(img):
    rgba = img.convert("RGBA")
    lo, hi = rgba.getextrema()[3]
    if hi == 0:
        return True  # all transparent: no map here
    ex = rgba.convert("RGB").getextrema()
    return all(a == b for a, b in ex)  # one flat colour


def decode(data):
    """The picture in a tile's bytes, or None when they aren't a whole picture (cut short, or not a picture)"""
    try:
        img = Image.open(io.BytesIO(data))
        img.load()
        return img.convert("RGBA")
    except Exception:
        return None


def brief(e):
    """What went wrong with a request, in a few words. Never the error's own text: the address in it has the key."""
    name = type(e).__name__
    if "Timeout" in name:
        return "timed out"
    if "SSL" in name:
        return "no secure connection"
    if "ChunkedEncoding" in name or "ContentDecoding" in name:
        return "the connection dropped"
    if "Connection" in name or "Proxy" in name:
        return "no connection"
    return name


def how_long(seconds):
    m = int(seconds / 60 + 0.5)
    if m < 1:
        return "under a minute"
    if m < 60:
        return "%d min" % m
    return "%d h %02d min" % (m // 60, m % 60)


class Net:
    """What the download threads share: the pace, the pauses, and which of LINZ's servers are answering"""

    def __init__(self, rate):
        self.rate = float(rate)
        self.lock = threading.Lock()
        self.stop = threading.Event()
        self.gate = threading.Event()  # shut while LINZ isn't answering at all
        self.gate.set()
        self.reason = None  # the Halt that stopped the run
        self.next = 0.0  # when the next tile may be asked for (time.monotonic)
        self.hold = 0.0  # nobody asks before this: LINZ said to slow down
        self.fails = 0  # answers that didn't come, in a row, whatever the tile
        self.refusals = 0  # "not with this key", in a row
        self.busy_since = None  # the first "too many requests" since a tile last came
        self.rest = {}  # server -> left alone until
        self.strikes = {}  # server -> times in a row it has been left alone
        self.checking = False
        self.alive = None  # does a tile known to be there still come? (the Source's)
        self.asked = 0  # requests sent to LINZ
        self.again = 0  # of those, a tile's second and later ones

    def halt(self, why):
        """Stop everything; returns the reason to raise (the first one given, if several threads have one)"""
        with self.lock:
            if self.reason is None:
                self.reason = why
            why = self.reason
        self.stop.set()
        self.gate.set()
        return why

    def nap(self, seconds):
        """Wait, in short steps: a stop ends it at once, and on Windows Ctrl+C is only noticed between steps"""
        end = time.monotonic() + max(0.0, seconds)
        while True:
            left = end - time.monotonic()
            if self.stop.wait(max(0.0, min(0.5, left))):
                raise Stopped()
            if left <= 0.5:
                return

    def turn(self, again=False, probe=False):
        """Wait for this thread's turn to ask LINZ for something"""
        while not probe and not self.gate.wait(0.5):
            if self.stop.is_set():
                raise Stopped()
        with self.lock:
            now = time.monotonic()
            at = max(self.next, self.hold, now)
            self.next = at + 1.0 / self.rate
            self.asked += 1
            if again:
                self.again += 1
        self.nap(at - now)

    def pick(self, i):
        """A tile server for this try: the i-th, or the next one that isn't being left alone"""
        now = time.monotonic()
        with self.lock:
            for k in range(len(HOSTS)):
                h = HOSTS[(i + k) % len(HOSTS)]
                if self.rest.get(h, 0.0) <= now:
                    return h
        return HOSTS[i % len(HOSTS)]

    def ok(self, host=None):
        """A tile came"""
        with self.lock:
            self.fails = 0
            self.refusals = 0
            self.busy_since = None
            if host:
                self.rest.pop(host, None)
                self.strikes.pop(host, None)

    def trouble(self, host, what):
        """A tile didn't come (no answer, a broken one, or LINZ's own trouble)"""
        note = None
        check = False
        with self.lock:
            self.fails += 1
            now = time.monotonic()
            if host and self.rest.get(host, 0.0) <= now:
                k = self.strikes.get(host, 0)
                self.strikes[host] = k + 1
                rest = min(600.0, HOST_REST * 2 ** k)
                self.rest[host] = now + rest
                note = "  LINZ's server tiles-%s: %s. Leaving it alone for %s; the others carry on" % (
                    host, what, how_long(rest) if rest >= 60 else "%d s" % rest)
            if self.fails >= OUTAGE and not self.checking and self.alive:
                self.checking = check = True
        if note:
            say(note)
        if check:
            self.outage()

    def outage(self):
        """Many answers missing in a row: is LINZ (or the internet) gone? If a tile known to be there doesn't come
        either, hold every thread until it does."""
        try:
            self.gate.clear()
            if self.alive():
                return
            k = 0
            while True:
                wait_s = OUTAGE_WAITS[min(k, len(OUTAGE_WAITS) - 1)]
                say("  No answer from LINZ: it, or the internet here, is down. Looking again in %s "
                    "(nothing is lost; Ctrl+C stops)" % (how_long(wait_s) if wait_s >= 60 else "%d s" % wait_s))
                self.nap(wait_s)
                if self.alive():
                    say("  LINZ is answering again: carrying on")
                    return
                k += 1
        finally:
            with self.lock:
                self.fails = 0
                self.checking = False
            self.gate.set()

    def slow(self, seconds, hint):
        """LINZ said "too many requests": everyone waits, then asks a little slower"""
        now = time.monotonic()
        with self.lock:
            if self.busy_since is None:
                self.busy_since = now
            too_long = now - self.busy_since > BUSY_LIMIT
            first = self.hold <= now
            if first and not too_long:
                self.hold = now + seconds
                self.rate = max(1.0, self.rate * 0.75)
            rate = self.rate
        if too_long:
            raise self.halt(Halt("LINZ has answered \"too many requests\" and nothing else for %d minutes. %s"
                                 % (BUSY_LIMIT // 60, hint)))
        if first:
            say("  LINZ asked to slow down: waiting %d s, then asking for no more than %.1f tiles a second"
                % (seconds, rate))

    def refused(self, msg):
        """LINZ answered "not with this key". Once could be a slip; several tiles in a row isn't."""
        with self.lock:
            self.refusals += 1
            many = self.refusals >= REFUSALS
        if many:
            raise self.halt(Halt(msg))


class Month:
    """How many times LINZ Basemaps has been asked this calendar month from this computer. It's kept beside the
    tiles, so the month's allowance (--max-fetch) holds over every run in the month, not each one by itself. A new
    month begins when it has both by this computer's clock and in UTC: LINZ doesn't say which its months go by."""

    def __init__(self, cache, fmt):
        self.path = os.path.join(cache, "basemaps-asked.txt")
        self.tiles = os.path.join(cache, "aerial-" + fmt)
        self.lock = threading.Lock()
        self.key = None  # the month, "2026-12", once the count has been read
        self.before = 0  # asked this month before this run
        self.saved = 0  # this run's requests when the count was last written

    @staticmethod
    def now():
        return min(time.strftime("%Y-%m"), time.strftime("%Y-%m", time.gmtime()))

    def load(self):
        key = self.now()
        before = None
        try:
            with open(self.path) as f:
                k, n = f.read().split()[:2]
            before = int(n) if k == key else 0
        except (OSError, ValueError):
            pass
        if before is None:  # no count yet (an earlier version fetched them): every tile kept this month was asked for
            if os.path.isdir(self.tiles):
                say("  Counting the aerial tiles fetched this month (once)...")
            before = self.kept_since(key)
            if before:
                say("  %d aerial tiles on this computer were fetched this month: they count towards the month's "
                    "allowance" % before)
        self.key, self.before = key, before

    def kept_since(self, key):
        """The aerial tiles kept since the month began (by whichever clock it began first)"""
        y, m = (int(v) for v in key.split("-"))
        start = min(time.mktime((y, m, 1, 0, 0, 0, 0, 0, -1)), calendar.timegm((y, m, 1, 0, 0, 0)))
        n = 0
        todo = [self.tiles]
        while todo:
            try:
                with os.scandir(todo.pop()) as entries:
                    for e in entries:
                        if e.is_dir(follow_symlinks=False):
                            todo.append(e.path)
                        elif not e.name.endswith(".tmp") and e.stat().st_mtime >= start:
                            n += 1
            except OSError:
                pass
        return n

    def total(self, asked):
        """Asked this month, counting this run's requests so far"""
        with self.lock:
            if self.key is None:
                self.load()
            key = self.now()
            if key != self.key:  # a new month began while this ran
                self.key, self.before = key, -asked
            return self.before + asked

    def save(self, asked):
        with self.lock:
            if self.key is None:  # nothing was asked for
                return
            self.saved = asked
            tmp = "%s.%d.tmp" % (self.path, os.getpid())
            try:
                with open(tmp, "w") as f:
                    f.write("%s %d\n" % (self.key, self.before + asked))
                os.replace(tmp, self.path)
            except OSError:
                pass  # the count is a courtesy to LINZ; the tiles don't depend on it


class Source:
    """Where the tiles come from: the PC (kept from earlier), LINZ, or made up (--synthetic)"""

    def __init__(self, key, cache, net, synthetic, limit=0, aerial_fmt="webp", month=None):
        self.key = key
        self.cache = cache
        self.net = net
        self.synthetic = synthetic
        self.limit = limit  # the most requests to LINZ (0: no limit); tiles from the PC don't count
        self.month = month  # the aerial photos: the limit is for the calendar month; without it, for this run
        self.aerial_fmt = aerial_fmt
        self.local = threading.local()
        self.once = threading.Lock()
        self.probe = None  # (layer, z, x, y) of a tile that came: tells "LINZ is gone" from "this tile won't come"
        self.dirs = set()
        self.unkept = 0
        self.requests = None
        if not synthetic:
            try:
                import requests
            except ImportError:
                raise Halt("This needs requests: python -m pip install requests")
            self.requests = requests
            net.alive = self.alive

    def where(self, layer, z, x, y, host=None):
        """The tile's address (from one of the topo servers) and its place on the PC"""
        if layer == AERIAL:
            f = self.aerial_fmt
            return (BASEMAPS_URL.format(z=z, x=x, y=y, fmt=f, key=self.key),
                    os.path.join(self.cache, "aerial-" + f, str(z), str(x), "%d.%s" % (y, f)))
        return (URL.format(s=host or HOSTS[(x + y) % len(HOSTS)], key=self.key, layer=layer, z=z, x=x, y=y),
                os.path.join(self.cache, str(layer), str(z), str(x), "%d.png" % y))

    def ask(self, url):
        """One request: (status, body, Retry-After). Each thread keeps its own connections open, but not one that
        has sat unused (a server left alone for a while, a pause): those can die without a word, and the next
        tile asked over one would wait for nothing."""
        now = time.monotonic()
        s = getattr(self.local, "s", None)
        if s is None:
            s = self.local.s = self.requests.Session()
            s.headers["User-Agent"] = "tropo-deck-mappack/" + VERSION
            self.local.used = {}
        server = url.split("/", 3)[2]
        if now - self.local.used.get(server, now) > IDLE:
            s.close()  # every connection of this thread's: they're made again as they're needed
            self.local.used.clear()
        self.local.used[server] = now
        r = s.get(url, timeout=TIMEOUT)
        return r.status_code, r.content, r.headers.get("Retry-After")

    def key_msg(self, layer, status):
        if layer == AERIAL:
            return ("LINZ Basemaps refused the key (HTTP %d). A standard key lasts 90 days: get a new one at "
                    "basemaps.linz.govt.nz and run it again. Everything so far is kept." % status)
        return ("LINZ refused the key (HTTP %d). Check the LINZ Data Service key (data.linz.govt.nz, your name, "
                "API Keys) and run it again. Everything so far is kept." % status)

    @staticmethod
    def no_key(layer, status):
        return status in (401, 403) or (layer == AERIAL and status == 400)

    def ready(self, layer, z):
        """Before the first tile is asked for: does a tile that's certainly there come with this key? A wrong key
        or a dead connection is said now, not found out as a map full of holes."""
        if self.probe:
            return
        with self.once:
            if self.probe:
                return
            x, y = (int(v) for v in lonlat_to_tile(PROBE[0], PROBE[1], z))
            hosts = HOSTS if layer != AERIAL else (None,)
            why = "no answer"
            bad = 0
            while bad < 2 * len(hosts):
                self.net.turn(probe=True)
                try:
                    status, body, after = self.ask(self.where(layer, z, x, y, hosts[bad % len(hosts)])[0])
                except Exception as e:
                    why = brief(e)
                else:
                    if status == 200 and decode(body) is not None:
                        self.probe = (layer, z, x, y)
                        return
                    if status == 429:
                        self.net.slow(self.busy_wait(after), self.busy_hint(layer))
                        continue
                    if self.no_key(layer, status):
                        raise self.net.halt(Halt(self.key_msg(layer, status)))
                    why = "HTTP %d" % status if status != 200 else "what came wasn't a tile"
                bad += 1
                if bad == len(hosts):
                    self.net.nap(3)
            raise self.net.halt(Halt(
                "LINZ didn't send a test tile (%s). Check the internet connection and the key, then run it again."
                % why))

    def alive(self):
        """Is LINZ there? Asked when many tiles in a row didn't come: the tile that came at the start is asked for
        again. Any answer but "our servers are in trouble" (HTTP 5xx) counts: a tile, "slow down", "not with this
        key" are each dealt with where the tiles are asked for."""
        layer, z, x, y = self.probe
        for host in (HOSTS if layer != AERIAL else (None,)):
            self.net.turn(probe=True)
            try:
                if self.ask(self.where(layer, z, x, y, host)[0])[0] < 500:
                    return True
            except Exception:
                continue
        return False

    def answers(self, layer, z, x, y):
        """Does LINZ answer for this tile at all, with a picture or with "nothing there"? For a tile of a kind it
        hasn't been asked for before (Topo50 far from any map): asked gently, and whatever comes, nothing is
        concluded from it about the key or about LINZ. The key and the connection are tried first, on a tile
        that's certainly there (ready)."""
        path = self.where(layer, z, x, y)[1]
        if self.cached(path)[0]:
            return True
        net = self.net
        for attempt in range(3):
            if self.limit and self.asked() >= self.limit:
                raise net.halt(FetchLimit())
            self.ready(layer, z)
            net.turn(again=attempt > 0)
            try:
                status, body, after = self.ask(self.where(layer, z, x, y, net.pick((x + y) % len(HOSTS) + attempt))[0])
            except Exception:
                status, body, after = None, b"", None
            if status == 200 and decode(body) is not None:
                self.keep(path, body)
                return True
            if status in (204, 404):
                return True  # nothing there: said twice before it's believed and kept, when the tile's turn comes
            if status == 429:
                net.slow(self.busy_wait(after), self.busy_hint(layer))
            else:
                net.nap(BACKOFF[min(attempt, len(BACKOFF) - 1)])
        return False

    def cached(self, path):
        """The tile kept on the PC: (True, picture or None for "LINZ has nothing there"), or (False, None) when it
        isn't there. A damaged one (cut short by a crash or a full disk) is thrown away and counts as not there."""
        try:
            with open(path, "rb") as f:
                data = f.read()
        except FileNotFoundError:
            return False, None
        except OSError:
            return False, None  # can't be read just now: LINZ is asked again
        if not data:
            return True, None
        img = decode(data)
        if img is None:
            try:
                os.remove(path)
            except OSError:
                pass
            return False, None
        return True, img

    def keep(self, path, data):
        """Keep a tile on the PC: written beside its place and then moved into it, so a crash, a full disk or
        Ctrl+C can never leave half a tile that a later run would take for a whole one."""
        tmp = "%s.%d-%d.tmp" % (path, os.getpid(), threading.get_ident())
        try:
            d = os.path.dirname(path)
            if d not in self.dirs:
                os.makedirs(d, exist_ok=True)
                self.dirs.add(d)
            with open(tmp, "wb") as f:
                f.write(data)
            for attempt in range(20):
                try:
                    os.replace(tmp, path)
                    return
                except PermissionError:  # Windows: something (a virus scanner) has the new file open for a moment
                    time.sleep(0.05 * (attempt + 1))
            raise PermissionError("the file stays in use")
        except OSError as e:
            try:
                os.remove(tmp)
            except OSError:
                pass
            if e.errno == errno.ENOSPC:
                raise self.net.halt(Halt(
                    "The PC's disk is full: the downloaded tiles are kept in %s. Free some space and run it again "
                    "(nothing is lost)." % self.cache))
            with self.net.lock:
                self.unkept += 1
                n = self.unkept
            if n >= 20:
                raise self.net.halt(Halt("Tiles can't be kept in %s (%s). Check that folder can be written to, "
                                         "or name another with --cache." % (self.cache, e.strerror or e)))
            # this tile goes into the map all the same; it just isn't kept, so another run would ask for it again

    def asked(self):
        """The requests that count against --max-fetch"""
        return self.month.total(self.net.asked) if self.month else self.net.asked

    def download(self, layer, z, x, y):
        """Ask LINZ for a tile: its picture, or None where LINZ has nothing. Raises Failed when it won't come."""
        net = self.net
        if self.limit and self.asked() >= self.limit:
            raise net.halt(FetchLimit())
        self.ready(layer, z)
        first = (x + y) % len(HOSTS)
        n = bad = 0
        nothing = False
        why = "no answer"
        while bad < TRIES:
            if self.limit and self.asked() >= self.limit:
                raise net.halt(FetchLimit())
            host = net.pick(first + n) if layer != AERIAL else None
            url, path = self.where(layer, z, x, y, host)
            net.turn(again=n > 0)
            n += 1
            if self.month and net.asked - self.month.saved >= 200:
                self.month.save(net.asked)
            try:
                status, body, after = self.ask(url)
            except Exception as e:
                why = brief(e)
                net.trouble(host, why)
            else:
                if status == 200:
                    img = decode(body)
                    if img is not None:
                        net.ok(host)
                        self.keep(path, body)
                        return img
                    why = "a damaged tile came"
                    net.trouble(host, why)
                elif status in (204, 404):
                    if nothing:
                        net.ok(host)
                        self.keep(path, b"")
                        return None
                    # "nothing there" is kept for good, and its square stays empty at every closer zoom, so it's
                    # only believed the second time (from another server, where there are several)
                    nothing = True
                    net.nap(0.2 + random.random() * 0.3 if layer == AERIAL else 0)
                    continue
                elif status == 429:
                    net.slow(self.busy_wait(after), self.busy_hint(layer))
                    continue  # not this tile's fault: it doesn't lose a try
                elif self.no_key(layer, status):
                    net.refused(self.key_msg(layer, status))
                    why = "LINZ refused it (HTTP %d)" % status
                else:  # LINZ's own trouble with this tile: the next try goes to another server anyway
                    why = "LINZ's trouble (HTTP %d)" % status
                    net.trouble(None, why)
            bad += 1
            if bad < TRIES:
                net.nap(BACKOFF[min(bad, len(BACKOFF)) - 1] * (0.5 + random.random()))
        raise Failed(why)

    @staticmethod
    def busy_wait(after):
        """How long to wait when told "too many requests": what LINZ says (Retry-After), within reason"""
        try:
            return min(BUSY_WAIT[1], max(BUSY_WAIT[0], int(after)))
        except (TypeError, ValueError):
            return min(BUSY_WAIT[1], 60)

    @staticmethod
    def busy_hint(layer):
        if layer == AERIAL:
            return ("With a standard Basemaps key that's most likely the month's 1,000,000 tiles used up: run it "
                    "again next month (everything so far is kept), or ask basemaps@linz.govt.nz for a developer "
                    "key.")
        return "Everything so far is kept: run it again later, with a lower --rate."

    def tile(self, layer, z, x, y):
        """(picture or None, where it came from: "pc", "linz" or "made")"""
        if self.synthetic:
            return (synthetic_photo(z, x, y) if layer == AERIAL else synthetic_tile(z, x, y)), "made"
        found, img = self.cached(self.where(layer, z, x, y)[1])
        if found:
            return img, "pc"
        return self.download(layer, z, x, y), "linz"


def tile_job(src, layer, z, x, y, pack):
    """One tile, in a worker thread: ("T", its packed bytes), ("E", None) for no map there, or ("F", why), with
    where it came from"""
    origin = "linz"
    try:
        img, origin = src.tile(layer, z, x, y)
        if img is None or is_empty(img):
            return "E", None, origin
        return "T", pack(img), origin
    except Failed as e:
        return "F", str(e), origin
    except (Halt, Stopped):
        raise
    except Exception as e:  # one odd tile mustn't end a day's run: it's reported, and tried again next time
        return "F", "%s: %s" % (type(e).__name__, str(e).replace(src.key or "\0", "<key>")), origin


def synthetic_tile(z, x, y):
    """A topo-looking test tile: land colour by a fake terrain, contour lines, a track, sea outside the islands"""
    lon, lat = tile_center(x, y, z)
    if not any(in_poly(lon, lat, poly) for poly in AREA):
        return None
    img = Image.new("RGB", (256, 256), (235, 238, 222))
    d = ImageDraw.Draw(img)
    n = 2 ** z
    for py in range(0, 256, 4):
        for px in range(0, 256, 4):
            gx = (x + px / 256) / n * 360
            gy = (y + py / 256) / n * 360
            h = math.sin(gx * 40) * math.cos(gy * 37) + 0.5 * math.sin(gx * 113 + gy * 71)
            if h > 0.6:
                d.rectangle([px, py, px + 3, py + 3], fill=(190, 222, 170))
    for k in range(0, 256, 24):
        d.arc([k - 60, k - 40, k + 200, k + 160], 0, 300, fill=(184, 120, 70), width=1)
    d.line([(0, 128), (256, 100)], fill=(0, 0, 0), width=2)
    d.text((8, 8), "%d/%d/%d" % (z, x, y), fill=(20, 20, 120))
    return img


def synthetic_photo(z, x, y):
    """A photo-looking test tile: paddocks and bush, speckle, a river; nothing outside the islands"""
    lon, lat = tile_center(x, y, z)
    if not any(in_poly(lon, lat, poly) for poly in AREA):
        return None
    img = Image.new("RGB", (256, 256))
    d = ImageDraw.Draw(img)
    colours = [(86, 120, 60), (52, 78, 42), (140, 150, 92), (118, 106, 78)]
    for py in range(0, 256, 32):
        for px in range(0, 256, 32):
            h = ((x * 8 + px // 32) * 73856093 ^ (y * 8 + py // 32) * 19349663 ^ z * 83492791) & 0xFFFF
            d.rectangle([px, py, px + 31, py + 31], fill=colours[h % 4])
    rnd = random.Random((z * 1000003 + x) * 1000003 + y)
    for _ in range(500):
        px, py, v = rnd.randrange(256), rnd.randrange(256), rnd.randrange(-30, 30)
        d.rectangle([px, py, px + 2, py + 2], fill=(60 + v, 90 + v, 50 + v))
    d.line([(0, 150), (256, 96)], fill=(64, 96, 118), width=5)
    d.text((8, 8), "%d/%d/%d" % (z, x, y), fill=(255, 255, 255))
    return img


def block_sig(recipe, layer, z, tiles):
    """The mark of a finished block: what it was made from (the map, how it's packed) and every tile that was
    looked at for it. A block on the card with the same mark needs nothing more."""
    h = hashlib.blake2b(digest_size=8)
    h.update(("%s|%s|%d|" % (recipe, layer, z)).encode())
    for x, y in tiles:
        h.update(struct.pack("<II", x, y))
    return h.digest()


def read_block(path, z, fmt, cx, cy, sig, deep=False):
    """The tiles (x, y) in a finished block on the card: None if the file isn't there, isn't whole, or doesn't carry
    this mark. deep (--verify): its contents are read back and checked against its checksum too."""
    try:
        size = os.path.getsize(path)
        with open(path, "rb") as f:
            head = f.read(HDR + INDEX)
            if len(head) != HDR + INDEX or head[:4] != b"TDPK":
                return None
            if struct.unpack_from("<HBBII", head, 4) != (1, z, fmt, cx, cy) or head[16:24] != sig or sig == NOSIG:
                return None
            crc, count = struct.unpack_from("<II", head, 24)
            ents = struct.unpack_from("<%dI" % (2 * BLOCK * BLOCK), head, HDR)
            tiles = set()
            end = HDR + INDEX
            for e in range(BLOCK * BLOCK):
                n = ents[2 * e + 1]
                if n:
                    if ents[2 * e] != end:  # the tiles follow one another, in the index's order
                        return None
                    end += n
                    tiles.add((cx * BLOCK + e % BLOCK, cy * BLOCK + e // BLOCK))
            if end != size or len(tiles) != count:
                return None
            if deep:
                c = zlib.crc32(head[HDR:])
                while True:
                    chunk = f.read(1 << 20)
                    if not chunk:
                        break
                    c = zlib.crc32(chunk, c)
                if c != crc:
                    return None
            return tiles
    except OSError:
        return None


def pack_tiles(root, top, unfinished=None):
    """{zoom: set of (x, y)} of the tiles in a pack on the card, for its zooms up to top. The names of the blocks
    without a finished block's mark are added to unfinished, when that's a list."""
    got = {}
    for name in os.listdir(root):
        if not name.isdigit() or int(name) > top:
            continue
        z = int(name)
        tiles = got.setdefault(z, set())
        for f in os.listdir(os.path.join(root, name)):
            m = re.match(r"(\d+)_(\d+)\.tdp$", f)
            if not m:
                continue
            cx, cy = int(m.group(1)), int(m.group(2))
            with open(os.path.join(root, name, f), "rb") as fh:
                head = fh.read(HDR + INDEX)
            if len(head) != HDR + INDEX or head[:4] != b"TDPK":
                raise OSError("%s isn't a whole block" % f)
            if unfinished is not None and head[16:24] == NOSIG:
                unfinished.append("%s/%s" % (name, f))
            ents = struct.unpack_from("<%dI" % (2 * BLOCK * BLOCK), head, HDR)
            for e in range(BLOCK * BLOCK):
                if ents[2 * e + 1]:
                    tiles.add((cx * BLOCK + e % BLOCK, cy * BLOCK + e // BLOCK))
    return got


def topo_info(root):
    """What the finished topo map in root says of itself: (what it covers: "both", "north", "south", "part" for a
    --bbox pack, or None when it doesn't say; its closest zoom, or None; whether Topo50 was looked for over the
    whole outline, or it has no Topo50 at all). None when there's no finished topo map there. That's its info.txt,
    which a run writes last, when everything is on the card: it tells of the last run that finished, whatever a
    later one that was stopped has added since."""
    try:
        with open(os.path.join(root, "info.txt"), errors="replace") as f:
            text = f.read(4000)
    except OSError:
        return None
    first = text.split("\n", 1)[0]
    covers = None
    for name, words in (("part", "Part map"),) + tuple((k, v[1]) for k, v in sorted(ISLANDS.items())):
        if words in first:
            covers = name
            break
    m = re.search(r"zoom (\d+)-(\d+)(?:, Topo50 from (\d+))?", text)
    top = int(m.group(2)) if m else None
    no50 = bool(m and m.group(3) and top < int(m.group(3)))
    return covers, top, WIDE in text or no50


def topo_mask(out, want, part):
    """Where the finished topo map in out has something, for the aerial photos to keep to: ({zoom: tiles} up to
    MASK_ZOOM, None or a word of warning), or (None, why there's nothing to keep to). LINZ's imagery covers the sea
    around the islands too, most of the tiles inside their outlines; the topo pack has a tile wherever Topo50 draws
    anything, so its tiles are the land, the coast, the islands, and the rocks and whatever else is marked in the
    water. The topo map has to be finished for what the photos are of (want: --islands; part: a --bbox run, which
    may be anywhere): half a topo map would quietly make half a photo map."""
    root = os.path.join(out, "maps", "topo")
    info = topo_info(root)
    if info is None:
        return None, "There's no finished topo map in %s." % root
    covers, top, wide = info
    if covers == "part" and not part:
        return None, "The topo map in %s is only a part of the country (made with --bbox)." % root
    if covers in ("north", "south") and covers != want and not part:
        return None, "The finished topo map in %s is the %s only (--islands %s keeps to it)." % (
            root, ISLANDS[covers][1], covers)
    unfinished = []
    try:
        mask = pack_tiles(root, min(MASK_ZOOM, top or MASK_ZOOM), unfinished)
    except OSError as e:
        return None, "The topo map in %s can't be read (%s)." % (root, e.strerror or e)
    if not any(mask.values()):
        return None, "The topo map in %s has no tiles up to zoom %d." % (root, MASK_ZOOM)
    top = max(mask)
    for z in mask:  # zoomed out, the photos are wherever they'll be zoomed in: Topo50 has islands and rocks in
        if z < top:  # the ocean that Topo250 (the topo map's zoomed-out levels) hasn't
            mask[z] |= {(x >> (top - z), y >> (top - z)) for x, y in mask[top]}
    notes = []
    if unfinished:
        notes.append("%s of that topo map %s finished (tiles that wouldn't come from LINZ, or an older builder "
                     "made %s): where a topo tile is missing, so are the photos under it." % (
                         plural(len(unfinished), "block"), "isn't" if len(unfinished) == 1 else "aren't",
                         "it" if len(unfinished) == 1 else "them"))
    if not wide:
        notes.append("That topo map hasn't had Topo50 looked for over the whole outline, only under what the "
                     "zoomed-out map (Topo250) shows, as the builders before version 4 did: an island or a rock "
                     "in the ocean that Topo250 leaves out may be missing from it, and so from the photos.")
    if notes:
        notes.append("Running the topo command again first puts that right.")
    return mask, " ".join(notes) or None


def kept_mask(src):
    """The same from the topo tiles that are kept on this computer, for a card that has no topo map of its own
    (Tropo Tab's, on which only the photos are): ({zoom: tiles}, None or a word of warning), or (None, why not).
    Every Topo50 tile of the outline at MASK_ZOOM is looked at. One that was never asked for is sea if the map
    before it is plain sea there, as builders before version 4 passed those over; if it isn't, the topo maps were
    never finished here, and where the land is isn't known."""
    def look(t):
        found, img = src.cached(src.where(LAYER_TOPO50, MASK_ZOOM, *t)[1])
        if found:
            return "sea" if img is None or is_empty(img) else "land"
        for by in range(1, MASK_ZOOM + 1):
            found, img = src.cached(src.where(LAYER_TOPO250, MASK_ZOOM - by, t[0] >> by, t[1] >> by)[1])
            if found:
                return "passed" if img is None or is_empty(img) else "unknown"
        return "unknown"

    todo = list(start_tiles(MASK_ZOOM))
    if len(todo) > 2000:
        say("Looking for the land on the topo maps kept on this computer (%s: a minute or two)..."
            % plural(len(todo), "tile"))
    with ThreadPoolExecutor(max_workers=8) as pool:
        seen = dict(zip(todo, pool.map(look, todo)))
    count = {k: sum(1 for v in seen.values() if v == k) for k in ("land", "passed", "unknown")}
    if count["unknown"] > len(todo) // 200 or not count["land"]:
        return None, "Nor are the topo maps on this computer (%s) all there: %d of %s are missing." % (
            src.cache, count["unknown"], plural(len(todo), "tile"))
    land = [t for t, v in seen.items() if v in ("land", "unknown")]  # (a few that never came: there may be land)
    mask = {z: {(x >> (MASK_ZOOM - z), y >> (MASK_ZOOM - z)) for x, y in land} for z in range(MASK_ZOOM + 1)}
    return mask, ("Topo50 hasn't been looked for over the whole outline, as builders before version 4 didn't: an "
                  "island or a rock in the ocean that the zoomed-out map leaves out may be missing from the photos. "
                  "Running the topo command again first puts that right.") if count["passed"] else None


def in_mask(mask, z, x, y):
    """Is this tile where the topo map has something? Above the mask's top zoom its ancestor there answers; at a
    zoom the topo map doesn't have, everything is."""
    top = max(mask)
    if z > top:
        x >>= z - top
        y >>= z - top
        z = top
    tiles = mask.get(z)
    return tiles is None or (x, y) in tiles


_rename = os.rename


def publish(part, final, nap=time.sleep):
    """A zoom is made in a folder named <zoom>.part, which the T-Deck doesn't look in, and gets its name when it's
    all there. So the T-Deck only ever finds whole zooms, and enlarges the closest one it has, however often the
    download stops and starts (an aerial run stops at the month's allowance by design). Returns None, or why the
    folder couldn't be renamed."""
    why = None
    for wait in tuple(NAME_WAITS) + (None,):  # Windows: a virus scanner may have a new file in it open for a moment
        try:
            _rename(part, final)
            return None
        except OSError as e:
            why = e.strerror or str(e)
            if wait is not None:
                nap(wait)
    return why


def write_block(zdir, z, cx, cy, items, fmt, sig=NOSIG, nap=time.sleep, waits=None):
    """One file: block (cx, cy)'s tiles, items {(x, y): bytes}. The header carries the block's mark (NOSIG: not
    finished) and a checksum of the rest. It's written beside the old file, pushed all the way to the card, then put
    in the old one's place; a write the card doesn't take is tried again after each of waits (CARD_WAITS). Returns
    the file's size; raises CardError when the card won't have it."""
    order = sorted(items, key=lambda t: (t[1], t[0]))
    index = bytearray(INDEX)
    at = HDR + INDEX
    for x, y in order:
        struct.pack_into("<II", index, ((y % BLOCK) * BLOCK + (x % BLOCK)) * 8, at, len(items[(x, y)]))
        at += len(items[(x, y)])
    crc = zlib.crc32(index)
    for k in order:
        crc = zlib.crc32(items[k], crc)
    hdr = b"TDPK" + struct.pack("<HBBII", 1, z, fmt, cx, cy) + sig + struct.pack("<II", crc, len(order))
    path = os.path.join(zdir, "%d_%d.tdp" % (cx, cy))
    part = path + ".part"
    waits = CARD_WAITS if waits is None else waits
    for attempt in range(len(waits) + 1):
        try:
            os.makedirs(zdir, exist_ok=True)
            with open(part, "wb", buffering=1 << 20) as f:
                f.write(hdr)
                f.write(index)
                for k in order:
                    f.write(items[k])
                f.flush()
                os.fsync(f.fileno())
            os.replace(part, path)
            if os.path.getsize(path) != at:
                raise OSError("it came out the wrong size")
            return at
        except OSError as e:
            why = e.strerror or str(e)
            if e.errno == errno.ENOSPC:
                raise CardError("no room left", True)
            if attempt == len(waits):
                raise CardError(why)
            say("  The card didn't take %s (%s): trying again in %d s" % (os.path.basename(path), why, waits[attempt]))
            nap(waits[attempt])


class Card:
    """Where the map goes, and whether it's taking writes. One that isn't mustn't stop the download, which is the
    slow part: the tiles are kept on the PC, and the next run makes the rest of the map from them without asking
    LINZ for anything."""

    def __init__(self):
        self.ok = True
        self.strikes = 0  # blocks in a row it wouldn't take
        self.look_at = 0.0  # when it's next tried, once it has stopped taking them
        self.why = ""
        self.missed = []  # the files that should be on it and aren't
        self.unnamed = None  # (the first zoom folder that couldn't be given its name, why)

    def write(self, zdir, z, cx, cy, items, fmt, sig, nap):
        """Write a block: True if it's on the card"""
        path = os.path.join(zdir, "%d_%d.tdp" % (cx, cy))
        if not self.ok and time.monotonic() < self.look_at:
            self.missed.append(path)
            return False
        try:
            write_block(zdir, z, cx, cy, items, fmt, sig, nap, None if self.ok else ())
        except CardError as e:
            self.missed.append(path)
            self.why = str(e)
            self.strikes += 1
            self.look_at = time.monotonic() + CARD_LOOK
            if self.ok and (e.full or self.strikes >= 2):
                self.ok = False
                say("  %s. The download carries on without it, and it's tried again every %s. Nothing is lost: the "
                    "tiles are kept on the PC, and the next run writes what's missing from them."
                    % ("There's no room left where the map goes" if e.full
                       else "The card isn't taking writes (%s)" % e,
                       how_long(CARD_LOOK) if CARD_LOOK >= 60 else "%d s" % CARD_LOOK))
            elif self.ok:
                say("  %s couldn't be written (%s). Carrying on: its tiles are kept on the PC, and the next run "
                    "writes it." % (os.path.basename(path), e))
            return False
        if not self.ok:
            self.ok = True
            say("  The card is taking writes again")
        self.strikes = 0
        return True


class Progress:
    """The lines that say how a zoom is going: what was already there, what's being downloaded, how long to go"""

    def __init__(self, total):
        self.total = total
        self.looked = self.card = self.pc = self.new = 0
        self.shown = 0
        self.shown_at = time.monotonic()
        self.marks = [(self.shown_at, 0, 0)]  # (when, tiles not already on the card, downloaded)

    def add(self, origin):
        self.looked += 1
        if origin == "linz":
            self.new += 1
        elif origin == "pc":
            self.pc += 1

    def skip(self, n):
        self.looked += n
        self.card += n

    def show(self, force=False):
        now = time.monotonic()
        if self.looked == self.shown and not force:
            return
        if not force and self.looked // 500 == self.shown // 500 and now - self.shown_at < 30:
            return
        self.marks.append((now, self.looked - self.card, self.new))
        while len(self.marks) > 2 and now - self.marks[1][0] > 120:
            self.marks.pop(0)
        t0, done0, new0 = self.marks[0]
        parts = []
        if self.card:
            parts.append("%d already on the card" % self.card)
        if self.pc:
            parts.append("%d from the PC" % self.pc)
        if self.new:
            pace = (self.new - new0) / (now - t0) if now - t0 >= 5 else 0
            parts.append("%d downloaded%s" % (self.new, ", %.1f a second" % pace if pace else ""))
            rate = (self.looked - self.card - done0) / (now - t0) if now - t0 >= 15 else 0
            if rate > 0 and self.looked < self.total:
                left = how_long((self.total - self.looked) / rate)
                parts.append("%s to go at this zoom" % (left if left.startswith("under") else "about " + left))
        say("  %d / %d%s" % (self.looked, self.total, "   (" + ", ".join(parts) + ")" if parts else ""))
        self.shown = self.looked
        self.shown_at = now


def gather(pool, src, layer, z, tiles, pack, prog):
    """Get and pack these tiles, several at once: ({(x, y): bytes} for those with map, [((x, y), why)] for those
    that wouldn't come)"""
    net = src.net
    results = queue.Queue()  # the jobs as they finish
    futs = {}
    for x, y in tiles:
        f = pool.submit(tile_job, src, layer, z, x, y, pack)
        futs[f] = (x, y)
        f.add_done_callback(results.put)
    items, failed = {}, []
    left = len(futs)
    try:
        while left:
            try:
                f = results.get(timeout=0.5)  # short waits, so Ctrl+C is noticed on Windows too
            except queue.Empty:
                if prog:
                    prog.show()
                continue
            left -= 1
            try:
                kind, data, origin = f.result()
            except Stopped:
                raise net.reason or Stopped()
            if kind == "T":
                items[futs[f]] = data
            elif kind == "F":
                failed.append((futs[f], data))
            if prog:
                prog.add(origin if kind != "F" else None)
                prog.show()
    except BaseException:
        net.stop.set()
        for f in futs:
            f.cancel()
        raise
    return items, failed


def stay_awake():
    """Windows: don't let the PC go to sleep while this runs (the screen still can)"""
    try:
        import ctypes
        ctypes.windll.kernel32.SetThreadExecutionState(0x80000000 | 0x00000001)
    except Exception:
        pass


def free_text(path):
    try:
        return "%.1f GB free" % (shutil.disk_usage(path).free / 1e9)
    except OSError:
        return "free space unknown"


def place_names(root):
    """maps/names.tnm, the names that the T-Deck writes over its maps: out of this project's latest release. One that is
    there is left alone unless the release has another. The maps work without them, so nothing here stops a run."""
    path = os.path.join(root, "maps", "names.tnm")
    there = os.path.exists(path)
    try:
        import requests
        with requests.get(NAMES_URL, timeout=TIMEOUT, stream=True) as r:
            if r.status_code != 200:
                raise ValueError("the answer was %d" % r.status_code)
            if there and r.headers.get("Content-Length") == str(os.path.getsize(path)):
                return
            data = r.content
        if data[:4] != b"TNLB" or len(data) != int(r.headers.get("Content-Length") or len(data)):
            raise ValueError("what came isn't all of it")
        os.makedirs(os.path.dirname(path), exist_ok=True)
        with open(path + ".part", "wb") as f:
            f.write(data)
        os.replace(path + ".part", path)
        say("The place names that the T-Deck writes over its maps are in %s (%.1f MB)." % (path, len(data) / 1e6))
    except ImportError:
        pass  # (said when the first tile is asked for)
    except (OSError, ValueError) as e:  # (requests' own are OSErrors)
        if not there:
            say("The place names for the T-Deck's map didn't come (%s). The maps work without them, and the next run "
                "asks again." % (str(e) if type(e) is ValueError else brief(e)))


def build(a, src, pool, outdir, islands, mask=None):
    """The whole pack, zoom by zoom, block by block; mask: only where these tiles are (topo_mask). Returns the tiles
    that wouldn't come, and the card (with the files it wouldn't take)."""
    net = src.net
    card = Card()
    whole = True  # every zoom so far is all there, under its own name
    if a.aerial:
        fmt = FMT_JPEG
        recipe = "%s|aerial|%s|q%d" % (RECIPE, "made" if a.synthetic else src.aerial_fmt, a.quality)

        def pack(img):
            return encode_jpeg(img, a.quality)
    else:
        fmt = FMT_PALETTE
        recipe = "%s|topo|%s|c%d|%s" % (RECIPE, "made" if a.synthetic else "linz", a.colors, TOPO_RECIPE)

        def pack(img):
            return encode_tile(img, a.colors)

    have = None  # the tiles with map in them at the zoom before: only their children are looked at
    wide = False  # Topo50 has been looked for over the whole outline (WIDE)
    lost = []  # (z, x, y, why): tiles that wouldn't come
    total_bytes = 0
    started = time.time()
    for z in range(a.min_zoom, a.max_zoom + 1):
        if a.aerial:
            layer, name = AERIAL, "aerial photos"
        elif z >= a.topo50_from:
            layer, name = LAYER_TOPO50, "Topo50"
        else:
            layer, name = LAYER_TOPO250, "Topo250"
        if have is None:
            todo = list(start_tiles(z))
            wide = wide or layer == LAYER_TOPO50
        else:
            todo = [(2 * x + dx, 2 * y + dy) for (x, y) in have for dx in (0, 1) for dy in (0, 1)
                    if tile_touches_area(2 * x + dx, 2 * y + dy, z)]
            if layer == LAYER_TOPO50 and z == a.topo50_from:
                # Where Topo50 takes over from Topo250, every tile of the outline is looked at, not only those
                # under Topo250's tiles with map: an island or a rock in the ocean that the zoomed-out map leaves
                # out (or whose square on it is plain sea, between two grid lines) is on Topo50 all the same.
                # LINZ has only ever been asked for tiles near the map, so the one farthest out is asked for
                # first: if LINZ won't answer for it, this run looks where it always did, and says so.
                everywhere = list(start_tiles(z))
                more = set(everywhere).difference(todo)
                wide = True
                if more and not a.synthetic:
                    mx = sum(t[0] for t in todo) / max(1, len(todo))
                    my = sum(t[1] for t in todo) / max(1, len(todo))
                    far = max(sorted(more), key=lambda t: (t[0] - mx) ** 2 + (t[1] - my) ** 2)
                    if not src.answers(layer, z, far[0], far[1]):
                        wide = False
                        say("LINZ doesn't answer for a Topo50 tile well away from the map (zoom %d, %d/%d): Topo50 "
                            "is looked for only under the zoomed-out map's tiles this time, as the earlier "
                            "builders did. Another run tries the whole outline again." % (z, far[0], far[1]))
                if wide:
                    todo = everywhere
        if a.tab:
            todo = [t for t in todo if tab_wants(t[0], t[1], z, a.near_to)]
        if mask:
            inside = len(todo)
            todo = [t for t in todo if in_mask(mask, z, t[0], t[1])]
            if inside and not todo and have is None:
                raise Halt("The topo map on the card has nothing where these photos would be, so there's nothing "
                           "to fetch. (--with-sea fetches them all the same.)")
        say("zoom %d (%s): %s to look at" % (z, name, plural(len(todo), "tile")))
        blocks = {}
        for x, y in todo:
            blocks.setdefault((x // BLOCK, y // BLOCK), []).append((x, y))
        final = os.path.join(outdir, str(z))
        zdir = final if os.path.isdir(final) else final + ".part"  # see publish()
        missed = len(card.missed)
        try:
            for leftover in os.listdir(zdir):
                if leftover.endswith(".part"):  # a write that a stop or a crash cut short
                    os.remove(os.path.join(zdir, leftover))
        except OSError:
            pass  # not there yet; or the card's trouble, which is found (and said) when a block is written
        prog = Progress(len(todo))
        now = set()  # this zoom's tiles with map
        maybe = set()  # and those that wouldn't come: their children are looked at all the same
        size = files = kept = 0
        for cx, cy in sorted(blocks):
            tiles = sorted(blocks[(cx, cy)], key=lambda t: (t[1], t[0]))
            path = os.path.join(zdir, "%d_%d.tdp" % (cx, cy))
            sig = block_sig(recipe, layer, z, tiles)
            there = read_block(path, z, fmt, cx, cy, sig, a.verify)
            if there is not None:  # finished by an earlier run: nothing to do
                now |= there
                files += 1
                kept += 1
                size += os.path.getsize(path) - HDR - INDEX
                prog.skip(len(tiles))
                prog.show()
                continue
            if a.verify and read_block(path, z, fmt, cx, cy, sig) is not None:
                say("  %s on the card is damaged: making it again" % os.path.basename(path))
            items, failed = gather(pool, src, layer, z, tiles, pack, prog)
            for pause in AGAIN:
                if not failed:
                    break
                say("  %s in this block didn't come (%s): another go in %d s"
                    % (plural(len(failed), "tile"), failed[-1][1], pause))
                net.nap(pause)
                more, failed = gather(pool, src, layer, z, [xy for xy, _ in failed], pack, None)
                items.update(more)
            for (x, y), why in failed:
                lost.append((z, x, y, why))
                maybe.add((x, y))
            if items:
                if card.write(zdir, z, cx, cy, items, fmt, NOSIG if failed else sig, net.nap):
                    files += 1
                    size += sum(len(v) for v in items.values())
                now.update(items)
        prog.show(force=prog.looked != prog.shown)
        total_bytes += size
        say("  %s with map, %.1f MB, %s%s" % (
            plural(len(now), "tile"), size / 1e6, plural(files, "file"),
            " (%d of them finished before)" % kept if kept else ""))
        if len(card.missed) > missed:
            whole = False  # and the zooms after it wait too: the T-Deck shouldn't find a gap
        elif zdir != final and os.path.isdir(zdir):
            why = publish(zdir, final, net.nap) if whole else None
            if why:
                whole = False
                card.unnamed = (zdir, why)
                say("  The folder %s couldn't be given its name, %s (%s). Carrying on: the next run names it."
                    % (zdir, os.path.basename(final), why))
        elif zdir != final and maybe:
            whole = False  # none of this zoom's tiles came: the zooms after it wait for it
        have = now | maybe
        if not have and (layer != LAYER_TOPO250 or a.max_zoom < a.topo50_from):
            break  # nothing here to look under (but where Topo250 has nothing, Topo50 is still looked at)
    if not card.missed and not card.unnamed:  # with the map itself not all there, the next run writes this
        try:
            with open(os.path.join(outdir, "info.txt"), "w") as f:
                # The first line is what the T-Deck's Settings shows (24 characters)
                f.write("%s %s\n" % ("Part map" if a.bbox else islands, time.strftime("%Y-%m-%d")))
                part = ", part (--bbox %s)" % a.bbox if a.bbox else ""
                if a.aerial:
                    f.write("LINZ Basemaps aerial photos, JPEG quality %d%s\n" % (a.quality, part))
                    f.write("Sourced from LINZ. CC BY 4.0\n")
                    if a.tab and a.max_zoom > EVERYWHERE_TO:
                        f.write("Closer in the cities and within 5 km of them (to zoom %d)\n"
                                % min(a.near_to, a.max_zoom))
                    f.write("zoom %d-%d\n" % (a.min_zoom, a.max_zoom))
                else:
                    f.write("Topo250 and Topo50%s\n" % part)
                    f.write("Sourced from Toitu Te Whenua LINZ, CC BY 4.0\n")
                    f.write("zoom %d-%d, Topo50 from %d\n" % (a.min_zoom, a.max_zoom, a.topo50_from))
                    if wide:
                        f.write(WIDE + "\n")
                f.write("map builder %s\n" % VERSION)
        except OSError as e:
            card.missed.append(os.path.join(outdir, "info.txt"))
            card.why = e.strerror or str(e)
    asked = ""
    if not a.synthetic:
        asked = ". LINZ was asked %d times" % net.asked
        if net.again:
            asked += " (%d of them a second or later try)" % net.again
    say("%s: %.0f MB in %s, %s%s" % (
        "Done" if not lost and not card.missed and not card.unnamed else "Finished, but not complete",
        total_bytes / 1e6, outdir, how_long(time.time() - started), asked))
    return lost, card


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--out", required=True, help="the microSD card's root, or a folder to copy to it")
    ap.add_argument("--min-zoom", type=int, default=8)
    ap.add_argument("--max-zoom", type=int, default=None,
                    help="15 is Topo50 at about 3.8 m a pixel (the default; not with --tab)")
    ap.add_argument("--topo50-from", type=int, default=13, help="the first zoom drawn from Topo50 (Topo250 below)")
    ap.add_argument("--cache", default=os.path.join(os.path.expanduser("~"), ".tdeck-tiles"),
                    help="where downloaded tiles are kept on this computer")
    ap.add_argument("--rate", type=float, default=None,
                    help="the most tiles asked of LINZ a second (be kind to LINZ): 8 for the topo maps, 12 for the "
                         "aerial photos, whose limit is 1,000 a minute")
    ap.add_argument("--colors", type=int, default=64)
    ap.add_argument("--workers", type=int, default=8, help="tiles on their way, or being packed, at once")
    ap.add_argument("--synthetic", action="store_true", help="fake tiles, no download (for testing)")
    ap.add_argument("--aerial", action="store_true", help="the aerial photos (LINZ Basemaps) instead of the topo maps")
    ap.add_argument("--tab", action="store_true",
                    help="the aerial photos for Tropo Tab's own card: the North Island as on the T-Deck's; zooms 16 and "
                         "17, about a metre a pixel, only in the cities, Cambridge, Huntly and Ngaruawahia and within "
                         "5 km of them; and 18, half a metre, in and round Hamilton (--max-zoom 18: that close in all of "
                         "those places)")
    ap.add_argument("--quality", type=int, default=75, help="the aerial photos' JPEG quality")
    ap.add_argument("--max-fetch", type=int, default=None,
                    help="the most times LINZ is asked. Aerial: in the calendar month, over every run (950000, "
                         "under a standard key's 1,000,000 a month). Topo: in this run (no limit). 0: no limit")
    ap.add_argument("--with-sea", action="store_true",
                    help="aerial: the photos for the whole outline, open sea too (about four times the tiles), "
                         "and not only where the finished topo map has something")
    ap.add_argument("--islands", choices=sorted(ISLANDS), default=None,
                    help="both (the default, but with --tab it's north), north or south; Stewart Island comes with the "
                         "South Island")
    ap.add_argument("--bbox", help="only lon0,lat0,lon1,lat1 (a smaller pack, or a test)")
    ap.add_argument("--verify", action="store_true",
                    help="read back every finished block on the card and make a damaged one again")
    a = ap.parse_args(argv)
    a.aerial = a.aerial or a.tab
    a.islands = a.islands or ("north" if a.tab else "both")
    a.near_to = TAB_TO if a.max_zoom is None else a.max_zoom
    if a.max_zoom is None:
        a.max_zoom = TAB_TO + 1 if a.tab else 15
    global BBOX, AREA
    AREA, islands = ISLANDS[a.islands]
    try:
        BBOX = tuple(float(v) for v in a.bbox.split(",")) if a.bbox else None
        if BBOX and len(BBOX) != 4:
            raise ValueError
    except ValueError:
        ap.error("--bbox is four numbers: lon0,lat0,lon1,lat1")
    if a.workers < 1 or (a.rate is not None and a.rate <= 0):
        ap.error("--workers and --rate must be more than 0")

    net = Net(a.rate or (12.0 if a.aerial else 8.0))
    pool = month = None
    limit = code = 0
    if hasattr(signal, "SIGBREAK") and threading.current_thread() is threading.main_thread():
        signal.signal(signal.SIGBREAK, signal.default_int_handler)  # Windows: Ctrl+Break stops it as Ctrl+C does
    try:
        say("Tropo Deck map builder %s: %s, %s%s" % (VERSION, "aerial photos" if a.aerial else "topo maps",
                                                     "part" if a.bbox else islands.lower(),
                                                     ", for Tropo Tab's card" if a.tab else ""))
        key = None
        if not a.synthetic and a.aerial:
            key = os.environ.get("LINZ_BASEMAPS_KEY") or getpass.getpass(
                "LINZ Basemaps API key, or a tile link with it in (not saved): ")
            m = re.search(r"[?&]api=([^&\s]+)", key or "")
            key = m.group(1) if m else (key or "").strip()
            if not key:
                raise Halt("A LINZ Basemaps key is needed (basemaps.linz.govt.nz)")
        elif not a.synthetic:
            key = (os.environ.get("LINZ_LDS_KEY") or getpass.getpass("LINZ Data Service API key (not saved): "))
            key = key.strip()
            if not key:
                raise Halt("A LINZ Data Service key is needed (data.linz.govt.nz, your name, API Keys)")
        limit = a.max_fetch if a.max_fetch is not None else (950000 if a.aerial else 0)
        try:
            from PIL import features
            aerial_fmt = "webp" if features.check("webp") else "jpeg"
        except Exception:
            aerial_fmt = "jpeg"
        if a.aerial and not a.synthetic:
            month = Month(a.cache, aerial_fmt)
        src = Source(key, a.cache, net, a.synthetic, limit, aerial_fmt, month)
        outdir = os.path.join(a.out, "maps", AERIAL if a.aerial else "topo")
        mask = None
        if a.aerial and not a.with_sea:
            where = "in " + os.path.join(a.out, "maps", "topo")
            mask, note = topo_mask(a.out, a.islands, bool(a.bbox))
            if not mask and not a.synthetic:  # (a card with only the photos on it: Tropo Tab's)
                where = "kept on this computer"
                mask, why = kept_mask(src)
                note = why if mask else note + " " + why
            if mask:
                say("Photos are fetched only where the topo map %s has something, so the open sea is left out "
                    "(--with-sea takes it too)." % where)
                if note:
                    say(note)
            elif not a.synthetic and not a.bbox:
                raise Halt(
                    "The aerial photos keep to where the topo map has something: LINZ's imagery covers the sea "
                    "around the islands too, and that's most of the tiles inside their outlines. %s Build the "
                    "topo maps first (the same command without --aerial, until it says Done), or add "
                    "--with-sea to take the photos for the whole outline, sea and all." % note)
            elif not a.synthetic:
                say("%s The photos for all of this part are fetched, any sea in it too." % note)
        try:
            os.makedirs(outdir, exist_ok=True)
        except OSError as e:
            raise Halt("Can't make the folder %s: %s. Is that the card's drive letter?" % (outdir, e.strerror or e))
        say("The map goes to %s (%s)." % (outdir, free_text(outdir)))
        if not a.synthetic:
            try:
                os.makedirs(a.cache, exist_ok=True)
            except OSError as e:
                raise Halt("Can't make the folder %s: %s" % (a.cache, e.strerror or e))
            say("Downloaded tiles are kept in %s (%s). No more than %g are asked of LINZ a second."
                % (a.cache, free_text(a.cache), net.rate))
            stay_awake()
            if not a.tab or os.path.isdir(os.path.join(a.out, "maps", "topo")):  # (a T-Deck's card: Tropo Tab's has no topo maps)
                place_names(a.out)
        pool = ThreadPoolExecutor(max_workers=a.workers)
        lost, card = build(a, src, pool, outdir, islands, mask)
        if card.missed:
            say("%s of the map %s on the card (the last: %s: %s). Everything downloaded is kept on the PC. Check "
                "the card is in, has room and isn't damaged (Windows: chkdsk on its drive with /f, or format it "
                "FAT32), then run the same command again: it writes them from the tiles on the PC, and asks LINZ "
                "for nothing it has. Or give --out a folder on the PC, and copy its maps folder to the card "
                "afterwards." % (plural(len(card.missed), "file"), "isn't" if len(card.missed) == 1 else "aren't",
                                 card.missed[-1], card.why))
            code = 4
        elif card.unnamed:
            say("The map is on the card, but the folder %s (and any zoom after it) still has its .part name, which "
                "the T-Deck doesn't read: it couldn't be renamed (%s). Close anything that has it open (a window, a "
                "command prompt in it) and run the same command again: it only gives the folders their names."
                % card.unnamed)
            code = 4
        if lost:
            z, x, y, why = lost[-1]
            say("%s wouldn't come from LINZ (the last one: zoom %d, %d/%d: %s). The map works, with those "
                "squares missing. Run the same command again: it only asks for what's missing."
                % (plural(len(lost), "tile"), z, x, y, why))
            code = code or 3
    except KeyboardInterrupt:
        net.stop.set()
        say("\nStopped. Every tile downloaded is kept on this computer and the finished blocks are on the card: "
            "run the same command again and it carries on.")
        code = 130
    except FetchLimit:
        if month:
            say("Stopped: LINZ Basemaps has been asked %d times this month from this computer, and --max-fetch is "
                "%d (a standard key allows 1,000,000 a month). Everything so far is kept: run it again next month "
                "and it carries on. A developer key (ask basemaps@linz.govt.nz) has no monthly limit: with one, "
                "add --max-fetch 0." % (month.total(net.asked), limit))
        else:
            say("Stopped after asking LINZ %d times (--max-fetch). Everything so far is kept: run it again and it "
                "carries on." % net.asked)
        code = 2
    except (Halt, Stopped) as e:
        net.stop.set()
        say("\n" + str(net.reason if isinstance(e, Stopped) and net.reason else e or "Stopped."))
        code = 1
    finally:
        if month:
            month.save(net.asked)
        if pool:
            try:
                try:
                    pool.shutdown(wait=True, cancel_futures=True)
                except TypeError:  # Python 3.8
                    pool.shutdown(wait=True)
            except KeyboardInterrupt:
                os._exit(130)
        try:
            _lines.join()  # everything said is on the screen before this returns
        except KeyboardInterrupt:
            pass
    return code


if __name__ == "__main__":
    sys.exit(main())
