# SPDX-License-Identifier: MIT
# Copyright (c) 2026 The Tropo Deck Authors
#
# New Zealand's coast and larger lakes from LINZ (CC BY 4.0), simplified to some 40 m, as WGS84-like degrees: nz-land.json, nz-lakes.json: [[ring, ...], ...]
import gzip, json, sys, time, urllib.parse, urllib.request
L = "https://services.arcgis.com/xdsHIIxuCWByZiCB/ArcGIS/rest/services/"
def get(url):
    for k in range(5):
        try:
            q = urllib.request.Request(url, headers={"User-Agent": "Tropo's world map (github.com/cheeseoverdose)", "Accept-Encoding": "gzip"})
            with urllib.request.urlopen(q, timeout=180) as r:
                b = r.read(); b = gzip.decompress(b) if r.headers.get("Content-Encoding") == "gzip" else b
            j = json.loads(b)
            if "error" in j: raise RuntimeError(str(j["error"])[:200])
            return j
        except Exception as e:
            print("again:", str(e)[:120], flush=True); time.sleep(4 * (k + 1))
    raise SystemExit("no answer")
def all_of(layer, where, off):
    url = L + layer + "/query?"
    ids = sorted(get(url + urllib.parse.urlencode({"where": where, "returnIdsOnly": "true", "f": "json"}))["objectIds"]); out = []
    print(layer, len(ids), flush=True)
    i, page = 0, 400
    while i < len(ids):
        these = ids[i:i + page]
        j = get(url + urllib.parse.urlencode({"where": "(%s) AND OBJECTID >= %d AND OBJECTID <= %d" % (where, these[0], these[-1]), "outFields": "OBJECTID,Shape__Area", "outSR": 4326, "maxAllowableOffset": off,
                                               "geometryPrecision": 5, "orderByFields": "OBJECTID", "f": "json"}))
        got = j.get("features", [])
        if len(got) < len(these) and page > 1:
            page = max(1, page // 4); continue
        out += [[f["attributes"]["Shape__Area"], f["geometry"]["rings"]] for f in got if f.get("geometry") and f["geometry"].get("rings")]
        i += len(these); page = min(400, page * 2)
    return out
for name, layer, where, off in (("nz-land", "LINZ_NZ_Coastline/FeatureServer/0", "Shape__Area > 40000", 0.0004), ("nz-lakes", "NZ_Lake_Polygons_Topo_1_50k/FeatureServer/0", "Shape__Area > 400000", 0.0003)):
    a = all_of(layer, where, off)
    json.dump(a, open(name + ".json", "w"), separators=(",", ":"))
    n = sum(len(r) for _, q in a for r in q); xs = [p[0] for _, q in a for r in q for p in r]; ys = [p[1] for _, q in a for r in q for p in r]
    print(name, len(a), "areas", n, "points", min(xs), max(xs), min(ys), max(ys), flush=True)
