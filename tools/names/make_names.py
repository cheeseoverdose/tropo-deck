#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 The Tropo Deck Authors
"""The names that the T-Deck writes over its maps itself (docs/maps.md), into one file for the card: maps/names.tnm.

    make_names.py --fetch FOLDER      LINZ's place names and its named rivers and streams, and DOC's huts, into FOLDER (all CC BY 4.0)
    make_names.py --make FOLDER OUT   the file out of them

LINZ's maps are pictures, and the words in them are as small as the map is drawn: a zoom or two out of their own they can't be read, and the
aerial photos have none. So the T-Deck writes the names over both, in its own letters.

The file, all numbers low byte first:
  "TNLB", version u16 (1), zoom of the squares u8 (10), 0 u8, x0 u16, y0 u16, across u16, down u16, how many names u32, 12 bytes 0
  then where each begins in the file, u32: the names seen from far off, and those of each square, row by row, and the end
  A group: its names, those seen from furthest off first:
    x u16, y u16 (65536ths of the square, from its north-west corner; those seen from far off: of the whole world, in u32 each)
    kind u8, the zoom that it is shown from u8, letters u8, the letters: Latin-1, and 0x80 to 0x89 for a e i o u A E I O U with macrons
"""
import argparse
import collections
import concurrent.futures
import gzip
import json
import math
import os
import re
import struct
import sys
import time
import urllib.parse
import urllib.request

LINZ = "https://services.arcgis.com/xdsHIIxuCWByZiCB/ArcGIS/rest/services/"
DOC = "https://services1.arcgis.com/3JjYDyG3oajxU6HO/arcgis/rest/services/DOC_Huts/FeatureServer/0"
GONE = " AND ".join("status NOT LIKE '%%%s%%'" % s for s in ("Replaced", "Discontinued", "Original"))
NEAR = "crd_latitude > -48 AND crd_latitude < -33.5 AND crd_longitude > 166 AND crd_longitude < 180"
WANT = {"places": (LINZ + "LINZ_NZ_Place_Names/FeatureServer/0", GONE + " AND " + NEAR, "name,feat_type,status,label_hierarchy"),
        "rivers": (LINZ + "LINZ_NZ_River_Name_Lines_Pilot/FeatureServer/0", "name IS NOT NULL AND name <> ''", "name,feat_type"),
        "huts": (DOC, "1=1", "name")}

TOWN, HILL, WATER, LAND, HUT, PARK = range(6)
ZCELL = 10
FAR = 10            # those shown from this zoom or further out are in the one group
TOP = 255           # letters, at most


# --- Fetch -------------------------------------------------------------------------------------------------------------------------

def get(url):
    for k in range(6):
        try:
            q = urllib.request.Request(url, headers={"User-Agent": "Tropo Deck's names (github.com/cheeseoverdose/tropo-deck)", "Accept-Encoding": "gzip"})
            with urllib.request.urlopen(q, timeout=180) as r:
                b = r.read()
                b = gzip.decompress(b) if r.headers.get("Content-Encoding") == "gzip" else b
            j = json.loads(b.decode("utf-8-sig"))
            if "error" in j:
                raise RuntimeError(json.dumps(j["error"])[:200])
            return j
        except (OSError, ValueError, RuntimeError):
            if k == 5:
                raise
            time.sleep(2 * k + 2)


def fetch(folder):
    os.makedirs(folder, exist_ok=True)
    for what, (layer, where, fields) in WANT.items():
        path = os.path.join(folder, what + ".ndjson")
        if os.path.exists(path):
            continue

        def ask(**kw):
            return get(layer + "/query?" + urllib.parse.urlencode(dict(f="json", **{k: str(v) for k, v in kw.items()})))
        about = get(layer + "?f=json")
        oid = about.get("objectIdField") or next(f["name"] for f in about["fields"] if f["type"] == "esriFieldTypeOID")
        ids = sorted(ask(where=where, returnIdsOnly="true")["objectIds"])
        size = min(1000, about.get("maxRecordCount") or 1000)
        print(what, len(ids), flush=True)

        def page(at):
            t = ids[at:at + size]
            j = ask(where="(%s) AND %s >= %d AND %s <= %d" % (where, oid, t[0], oid, t[-1]), outFields=fields, outSR=4326, geometryPrecision=5,
                    maxAllowableOffset=0.0002, orderByFields=oid, resultRecordCount=size)
            if len(j["features"]) != len(t):
                raise RuntimeError("%s: %d of %d came" % (what, len(j["features"]), len(t)))
            return j["features"]
        with open(path + ".part", "w", encoding="utf-8") as f, concurrent.futures.ThreadPoolExecutor(4) as pool:
            for got in pool.map(page, range(0, len(ids), size)):
                for a in got:
                    f.write(json.dumps(dict(a["attributes"], g=a.get("geometry")), ensure_ascii=False, separators=(",", ":")) + "\n")
        os.replace(path + ".part", path)


def rows(folder, what):
    path = os.path.join(folder, what + ".ndjson")
    if os.path.exists(path):
        with open(path, encoding="utf-8") as f:
            for line in f:
                yield json.loads(line)


# --- What is shown, and from how far off -----------------------------------------------------------------------------------------------

KINDS = {  # LINZ's kind of place: ours, and the zoom it is shown from where LINZ itself doesn't say (label_hierarchy)
    "City": (TOWN, 7), "Town": (TOWN, 9), "Village": (TOWN, 11), "Locality": (TOWN, 11), "Suburb": (TOWN, 13),
    "Range": (HILL, 10), "Hill": (HILL, 12), "Peak": (HILL, 12), "Volcano": (HILL, 11), "Ridge": (HILL, 13), "Pass": (HILL, 12), "Saddle": (HILL, 12), "Plateau": (HILL, 11),
    "Cliff": (HILL, 14), "Spur": (HILL, 14), "Crater": (HILL, 13), "Glacier": (WATER, 11),
    "Lake": (WATER, 11), "Bay": (WATER, 12), "Channel": (WATER, 12), "Estuary": (WATER, 12), "Waterfall": (WATER, 13), "Pool": (WATER, 14), "Spring": (WATER, 14),
    "Wetland": (WATER, 13), "Sea": (WATER, 9), "Canal": (WATER, 14), "Rapid": (WATER, 14),
    "Island": (LAND, 11), "Point": (LAND, 12), "Cape": (LAND, 10), "Peninsula": (LAND, 11), "Rock": (LAND, 13), "Reef": (LAND, 13), "Beach": (LAND, 12), "Spit": (LAND, 12),
    "Isthmus": (LAND, 13), "Shoal": (LAND, 14), "Pinnacle": (LAND, 14), "Coast Feature": (LAND, 14), "Cave": (LAND, 14),
    "Flat": (LAND, 14), "Valley": (LAND, 13), "Basin": (LAND, 13), "Clearing": (LAND, 14), "Gap": (LAND, 14), "Plain": (LAND, 12), "Terrace": (LAND, 14), "Place": (LAND, 14), "Bush": (LAND, 14),
    "National Park": (PARK, 9), "Conservation Park": (PARK, 10), "Forest": (PARK, 12), "Marine Reserve": (PARK, 12),
}
SHORT = [(r"\bStream$", "Stm"), (r"\bMount ", "Mt "), (r"\bPoint$", "Pt"), (r"\bIsland$", "I"), (r"\bIslands$", "Is"), (r" Conservation Park$", " Cons Park"), (r"\bCreek$", "Ck")]
RIVER_KM = {10: 60.0, 11: 26.0, 12: 11.0, 13: 4.5, 14: 2.2}              # a river's name again, each so many km of it, by the zoom it is shown from
STREAM_KM = {12: 11.0, 13: 4.5, 14: 2.2}
FIRST = {TOWN: 0, HUT: 1, HILL: 2, WATER: 3, LAND: 4, PARK: 5}           # of those shown from the same zoom, which get their room first
NOT = {"Te Ika-a-Māui", "North Island", "Te Waipounamu", "South Island", "Wanganui"}     # (nobody needs telling; and one that is there by its other spelling)


def shown(name):
    """As the screen has it: one of two names, and the words that every second one has made short, as the map itself does"""
    name = re.sub(r"\s+", " ", name or "").strip()
    if "/" in name:         # ("Aoraki/Mount Cook": both, where they are short)
        both = [s.strip() for s in name.split("/")]
        name = name if len(name) <= 22 else min(both, key=len)
    for a, b in SHORT:
        name = re.sub(a, b, name)
    return name


def world(lat, lon, z):
    n = 2.0 ** z
    la = math.radians(lat)
    return (lon + 180.0) / 360.0 * n, (1.0 - math.log(math.tan(la) + 1.0 / math.cos(la)) / math.pi) / 2.0 * n


def km(a, b):
    return math.hypot((a[0] - b[0]) * 111.2, (a[1] - b[1]) * 111.2 * math.cos(math.radians(a[0])))


def along(lines, every):
    """Places for a name on a river, no two nearer than that; the middle of its longest piece first"""
    lines = sorted(lines, key=lambda g: -sum(km(a, b) for a, b in zip(g, g[1:])))
    got = []
    order = [g[len(g) // 2] for g in lines] + [p for g in lines for p in g]
    cells = collections.defaultdict(list)
    step = every / 111.2
    for p in order:
        c = (int(p[0] / step), int(p[1] / step * 0.7))
        if all(km(p, q) >= every for i in (-1, 0, 1) for j in (-1, 0, 1) for q in cells[(c[0] + i, c[1] + j)]):
            cells[c].append(p)
            got.append(p)
    return got


def names(folder):
    """[(zoom, how much it matters (less is more), kind, lat, lon, name)]"""
    out, seen = [], set()
    rivers = collections.defaultdict(list)
    for r in rows(folder, "rivers"):
        for g in ((r["g"] or {}).get("paths") or []):
            if len(g) > 1:
                rivers[r["name"].strip()].append([(p[1], p[0]) for p in g])
    for name, lines in rivers.items():
        # (one name can be of many streams: each group of pieces that hang together is one of them)
        ends = collections.defaultdict(list)
        group = list(range(len(lines)))

        def root(i):
            while group[i] != i:
                group[i] = group[group[i]]
                i = group[i]
            return i
        for i, g in enumerate(lines):
            for p in (g[0], g[-1]):
                for q in ends[(round(p[0], 3), round(p[1], 3))]:
                    group[root(i)] = root(q)
                ends[(round(p[0], 3), round(p[1], 3))].append(i)
        each = collections.defaultdict(list)
        for i, g in enumerate(lines):
            each[root(i)].append(g)
        for pieces in each.values():
            long = sum(km(a, b) for g in pieces for a, b in zip(g, g[1:]))
            big = long > 45 and re.search(r"\b(River|Awa)\b", name)
            for z, every in (RIVER_KM if big else STREAM_KM).items():
                if z > 10 and (z != 12 or long > 6) or long > 90:
                    for la, lo in along(pieces, every):
                        out.append((z, (FIRST[WATER], -long), WATER, la, lo, shown(name)))
    for r in rows(folder, "places"):
        kind, g = KINDS.get(r["feat_type"]), r.get("g") or {}      # (where it is: not from its crd_latitude, which is cut to whole degrees in some)
        if not kind or not r["name"] or r["name"] in NOT or "y" not in g:
            continue
        z = kind[1]
        h = str(r.get("label_hierarchy") or "")
        if h.isdigit():
            z = max(6, min(z, int(h)))
        if r["feat_type"] == "Hill" and r["name"].startswith("Mount "):
            z = min(z, 11)
        name = shown(r["name"])
        if (name, round(g["y"], 2), round(g["x"], 2)) in seen:
            continue
        seen.add((name, round(g["y"], 2), round(g["x"], 2)))
        out.append((z, (FIRST[kind[0]], 0 if r["status"].startswith("Official") else 1), kind[0], g["y"], g["x"], name))
    for r in rows(folder, "huts"):
        g = r.get("g") or {}
        name = next((r[k] for k in r if k.lower() in ("name", "description")) if r else (), None)
        if name and "y" in g:
            out.append((11, (FIRST[HUT], 0), HUT, g["y"], g["x"], shown(name)))
    return out


# --- The file --------------------------------------------------------------------------------------------------------------------------

MACRON = {"ā": 0x80, "ē": 0x81, "ī": 0x82, "ō": 0x83, "ū": 0x84, "Ā": 0x85, "Ē": 0x86, "Ī": 0x87, "Ō": 0x88, "Ū": 0x89, "‘": 0x27, "’": 0x27, "ʻ": 0x27, "–": 0x2D}


def letters(s):
    b = bytes(MACRON.get(c) or (ord(c) if 0x20 <= ord(c) < 0x7F or 0xA0 <= ord(c) <= 0xFF else 0x3F) for c in s)
    return b[:TOP]


def write(every, out):
    far, near = [], collections.defaultdict(list)
    for z, rank, kind, la, lo, name in every:
        b = letters(name)
        if z <= FAR:
            x, y = world(la, lo, 32)
            far.append((z, rank, struct.pack("<II", int(x), int(y)) + bytes([kind, z, len(b)]) + b))
        # (near by they are all there: a T-Deck that is close in looks at one group)
        x, y = world(la, lo, ZCELL)
        near[(int(x), int(y))].append((z, rank, struct.pack("<HH", int(x % 1 * 65536), int(y % 1 * 65536)) + bytes([kind, z, len(b)]) + b))
    x0, x1 = min(c[0] for c in near), max(c[0] for c in near)
    y0, y1 = min(c[1] for c in near), max(c[1] for c in near)
    across, down = x1 - x0 + 1, y1 - y0 + 1
    groups = [far] + [near.get((x0 + i % across, y0 + i // across), []) for i in range(across * down)]
    at, index, body = 32 + 4 * (len(groups) + 1), [], []
    for g in groups:
        index.append(at)
        for _, _, b in sorted(g):
            body.append(b)
            at += len(b)
    index.append(at)
    with open(out, "wb") as f:
        f.write(b"TNLB" + struct.pack("<HBBHHHHI", 1, ZCELL, 0, x0, y0, across, down, len(every)) + bytes(12))
        f.write(struct.pack("<%dI" % len(index), *index))
        f.write(b"".join(body))
    big = max(index[i + 1] - index[i] for i in range(1, len(groups)))
    return at, len(far), big


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--fetch", metavar="FOLDER")
    ap.add_argument("--make", nargs=2, metavar=("FOLDER", "OUT"))
    a = ap.parse_args()
    if a.fetch:
        fetch(a.fetch)
    if a.make:
        every = names(a.make[0])
        size, far, big = write(every, a.make[1])
        by = collections.Counter((e[2], e[0]) for e in every)
        print("%d names, %d of them seen from far off; %.2f MB, the largest square %d bytes" % (len(every), far, size / 1e6, big))
        print("by kind and zoom:", sorted(by.items()))
    if not a.fetch and not a.make:
        ap.print_help()
        return 2
    return 0


if __name__ == "__main__":
    sys.exit(main())
