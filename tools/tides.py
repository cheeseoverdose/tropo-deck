#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 The Tropo Deck Authors
"""
The tides (main/p4/tidecalc.c): each port's constants, worked back out of LINZ's own tables of high and low water.

    tools/tides.py <folder of tables> <secondary ports.csv>  ->  main/p4/tidedata.inc and host/tides_ref.inc

The tables are Toitu Te Whenua LINZ's, a file a port a year, "Whitianga_2027.csv", as its page of tide predictions gives them;
the secondary ports are the table of time differences in its Nautical Almanac. Both are licensed for reuse under CC BY 4.0.

A tide is the sum of some fifty waves whose speeds are the moon's and the sun's, and whose sizes and delays are the port's own.
LINZ prints when and how high, not the waves; but a year of it has 1400 highs and lows, which leave little to choose. They are
fitted to the times and the heights at once. How well: with each port's newest year left out and then foretold, at the 84 that
have a year to spare, the times come within 1.4 minutes of LINZ's (rms over all of them) and the heights within 3.3 cm, 2.9 of
which is the table's own rounding.
"""
import csv, datetime, glob, math, os, re, sys, unicodedata, zoneinfo
import numpy as np

HERE = os.path.dirname(os.path.abspath(__file__))
R = math.pi / 180
EPOCH = 946684800                       # 2000-01-01, which the radio's clock counts from

# ---- LINZ's tables ----------------------------------------------------------------------------------------------------
def text(path):
    b = open(path, "rb").read()
    try:
        return b.decode("utf-8-sig")
    except UnicodeDecodeError:
        return b.decode("windows-1252")

def table(path):                        # its name, latitude, longitude, [(Unix time, metres), ...]
    lines = [l.strip() for l in text(path).split("\n")]
    m = re.match(r"(\d+),(.*?),(\d+)°([\d.]+)'?S,(\d+)°([\d.]+)'?([EW])", lines[0])
    name = unicodedata.normalize("NFC", m[2]).strip()
    lat, lon = -(int(m[3]) + float(m[4]) / 60), (int(m[5]) + float(m[6]) / 60) * (1 if m[7] == "E" else -1)
    # by the clocks there, summer time and all. The Chathams have their own, 45 minutes on
    zone = zoneinfo.ZoneInfo("Pacific/Chatham" if "Chatham" in name else "Pacific/Auckland")
    rows = []
    for line in lines[3:]:
        c = line.split(",")
        if len(c) < 6 or not c[0].isdigit():
            continue
        for i in range(4, len(c) - 1, 2):
            if c[i]:
                h, mi = map(int, c[i].split(":"))
                t = datetime.datetime(int(c[3]), int(c[2]), int(c[0]), h, mi, tzinfo=zone)
                u = t.timestamp()
                if u == t.replace(fold=1).timestamp():  # (the hour that comes twice in April: it doesn't say which)
                    rows.append((u, float(c[i + 1])))
    return name, lat, lon, rows

# ---- The waves ----------------------------------------------------------------------------------------------------------
# How each goes with the moon's own day (24 h 50 min), the moon, the sun, the nearest points of the moon's path and of the
# sun's; then how the moon's node, once round in 18.6 years, swells it and holds it back
WAVES = """SA 0 0 1 0 -1|SSA 0 0 2 0 0|MM 0 1 0 -1 0 MM|MSF 0 2 -2 0 0|MF 0 2 0 0 0 MF
2Q1 1 -3 0 2 0 O1|SIG1 1 -3 2 0 0 O1|Q1 1 -2 0 1 0 O1|RHO1 1 -2 2 -1 0 O1|O1 1 -1 0 0 0 O1|M1 1 0 0 1 0 K1|PI1 1 1 -3 0 1
P1 1 1 -2 0 0|S1 1 1 -1 0 1|K1 1 1 0 0 0 K1|PHI1 1 1 2 0 0|J1 1 2 0 -1 0 J1|OO1 1 3 0 0 0 OO1
EPS2 2 -3 2 1 0 M2|2N2 2 -2 0 2 0 M2|MU2 2 -2 2 0 0 M2|N2 2 -1 0 1 0 M2|NU2 2 -1 2 -1 0 M2|MA2 2 0 -1 0 0 M2|M2 2 0 0 0 0 M2
MB2 2 0 1 0 0 M2|LDA2 2 1 -2 1 0 M2|L2 2 1 0 -1 0 M2|T2 2 2 -3 0 1|S2 2 2 -2 0 0|R2 2 2 -1 0 -1|K2 2 2 0 0 0 K2
MSN2 2 3 -2 -1 0 M2|2SM2 2 4 -4 0 0 M2|MO3 3 -1 0 0 0 M2 O1|M3 3 0 0 0 0 M2 HALF|SO3 3 1 -2 0 0 O1|MK3 3 1 0 0 0 M2 K1
SK3 3 3 -2 0 0 K1|3MS4 4 -2 2 0 0 M2 M2 M2|MN4 4 -1 0 1 0 M2 M2|MNU4 4 -1 2 -1 0 M2 M2|M4 4 0 0 0 0 M2 M2|SN4 4 1 -2 1 0 M2
MS4 4 2 -2 0 0 M2|MK4 4 2 0 0 0 M2 K2|S4 4 4 -4 0 0|2MO5 5 -1 0 0 0 M2 M2 O1|2MK5 5 1 0 0 0 M2 M2 K1|MSK5 5 3 -2 0 0 M2 K1
4MS6 6 -2 2 0 0 M2 M2 M2 M2|2MN6 6 -1 0 1 0 M2 M2 M2|M6 6 0 0 0 0 M2 M2 M2|MSN6 6 1 -2 1 0 M2 M2|2MS6 6 2 -2 0 0 M2 M2
2MK6 6 2 0 0 0 M2 M2 K2|2SM6 6 4 -4 0 0 M2|3MN8 8 -1 0 1 0 M2 M2 M2 M2|M8 8 0 0 0 0 M2 M2 M2 M2|2MSN8 8 1 -2 1 0 M2 M2 M2
3MS8 8 2 -2 0 0 M2 M2 M2|2MS8 8 4 -4 0 0 M2 M2|M10 10 0 0 0 0 M2 M2 M2 M2 M2|4MS10 10 2 -2 0 0 M2 M2 M2 M2"""
WAVES = [(p[0], *map(int, p[1:6]), p[6:]) for p in (w.split() for w in re.split(r"[|\n]", WAVES))]
# 1 and its share of the node's cosine; degrees of its sine
NODE = {"MM": (1, -0.13, 0), "MF": (1.043, 0.414, -23.7), "O1": (1.009, 0.187, 10.8), "K1": (1.006, 0.115, -8.9), "M2": (1, -0.037, -2.1),
        "K2": (1.024, 0.286, -17.7), "J1": (1.013, 0.198, -12.9), "OO1": (1.122, 0.636, -36.7), "HALF": (1, -0.0185, -1.05)}
KINDS = list(NODE)
RATE = (360, 13.17639648, 0.98564736, 0.11140353, 0.00004708)    # degrees a day: the sun's hour, the moon, the sun, those two points
# How big one may be for want of anything that says so, as a share of half the tide: highs and lows alone can't tell a wave of
# four hours that flattens both from a smaller tide, and there is none such on this coast
SMALL = {0: .3, 1: .3, 2: .6, 3: .04, 4: .12, 5: .02, 6: .012, 8: .005, 10: .003}

def basis(t):                           # each wave's angle, the node's share, its speed
    d = np.asarray(t) / 86400 + 2440587.5 - 2451545
    moon, sun, near = 218.3164477 + RATE[1] * d, 280.4664567 + RATE[2] * d, 83.3532465 + RATE[3] * d
    node, p1, hour = (125.0445479 - 0.05295377 * d) * R, 282.93768 + RATE[4] * d, 360 * ((d + .5) % 1)
    A, F, S = [], [], []
    for _, l, s, h, p, q, rule in WAVES:
        f, u = np.ones_like(d), np.zeros_like(d)
        for k in rule:
            f, u = f * (NODE[k][0] + NODE[k][1] * np.cos(node)), u + NODE[k][2] * np.sin(node)
        A.append((l * (hour + sun - moon) + s * moon + h * sun + p * near + q * p1 + u) * R)
        F.append(f)
        S.append((l * (RATE[0] + RATE[2] - RATE[1]) + s * RATE[1] + h * RATE[2] + p * RATE[3] + q * RATE[4]) * R / 86400)
    return np.array(A), np.array(F), np.array(S)

def fit(rows):                          # (the mean level, each wave's cosine and sine, metres)
    t, h = (np.array(v) for v in zip(*rows))
    n, size, one = len(WAVES), np.ptp(h), np.ones((len(t), 1))
    A, F, S = basis(t)
    C, Q, w = F * np.cos(A), F * np.sin(A), S[:, None]
    curve = np.maximum(np.abs(np.convolve(h, [1, -1], "same")) / 2, .1) * (2 * math.pi / 44714) ** 2
    height = np.hstack([one, C.T, Q.T]) / .03
    slope, bend = np.hstack([0 * one, (-Q * w).T, (C * w).T]), np.hstack([0 * one, (-C * w * w).T, (-Q * w * w).T])
    # half way from one to the next it is about half way up: loosely, only so that nothing is made up in between
    gap = np.diff(t)
    k = np.nonzero((gap > 7200) & (gap < 60000))[0]
    half, level, loose = (t[k] + t[k + 1]) / 2, (h[k] + h[k + 1]) / 2, 1 / (.12 * size)
    Ah, Fh, _ = basis(half)
    mid = np.hstack([np.ones((len(half), 1)), (Fh * np.cos(Ah)).T, (Fh * np.sin(Ah)).T]) * loose
    small = np.array([1 / (SMALL[x[1]] * max(size, .5) / 2) for x in WAVES])
    M = np.vstack([height, slope / (curve * 25)[:, None], mid, np.diag(np.concatenate([[0], small, small]))])
    y = np.concatenate([h / .03, np.zeros(len(t)), level * loose, np.zeros(2 * n + 1)])
    x = np.linalg.lstsq(M, y, rcond=None)[0]
    # ... and then on how far off the times are, not the slopes: a slope that is a little off weighs less where the top is flat,
    # and would make the tops flatter than they are
    for _ in range(8):
        v, c = slope @ x, bend @ x
        c = np.where(abs(c) < .25 * curve, np.sign(c) * .25 * curve + (c == 0) * curve, c)
        e = np.clip(v / c, -1500, 1500)
        J = (slope - e[:, None] * bend) / (c * 25)[:, None]
        M[len(t):2 * len(t)], y[len(t):2 * len(t)] = J, J @ x - e / 25
        was, x = x, np.linalg.lstsq(M, y, rcond=None)[0]
        if abs(x - was).max() < 2e-5:
            break
    return x[0], x[1:1 + n], x[1 + n:]

def turns(m, t0, t1):                   # its highs and lows, as main/p4/tidecalc.c finds them: [(Unix time, metres), ...]
    z, a, b = m
    out, s0 = [], t0
    while s0 < t1:                      # ten days at a time: the node hardly moves in that
        s1 = min(s0 + 864000, t1)
        mid = (s0 + s1) / 2
        A, F, S = basis(np.array([mid]))
        A, F, S = A[:, :1], F[:, :1], S[:, None]
        fa, fb = F * a[:, None], F * b[:, None]
        slope = lambda x: (S * (fb * np.cos(A + S * x) - fa * np.sin(A + S * x))).sum(0)
        x = np.arange(s0, s1 + 600, 600) - mid
        v = slope(x)
        i = np.nonzero(v[:-1] * v[1:] < 0)[0]
        lo, hi, up = x[i], x[i + 1], np.sign(v[i])
        for _ in range(14):
            c = (lo + hi) / 2
            on = slope(c) * up > 0
            lo, hi = np.where(on, c, lo), np.where(on, hi, c)
        c = (lo + hi) / 2
        for t, h, k in zip(c + mid, z + (fa * np.cos(A + S * c) + fb * np.sin(A + S * c)).sum(0), up):
            if not out or k != out[-1][2]:      # (two highs running: the same one, found from both sides of the join)
                out.append((t, h, k))
        s0 = s1
    while len(out) > 3:                 # a wobble of a centimetre or so on the way isn't a tide
        d = [abs(p[1] - q[1]) for p, q in zip(out, out[1:])]
        k = int(np.argmin(d))
        if d[k] > .015:
            break
        del out[k:k + 2]
    return out

def off(m, rows):                       # minutes and metres from LINZ's
    p = np.array(turns(m, rows[0][0] - 43200, rows[-1][0] + 43200))
    k = [int(np.argmin(abs(p[:, 0] - t))) for t, _ in rows]
    return (p[k, 0] - [t for t, _ in rows]) / 60, p[k, 1] - [h for _, h in rows]

def rms(v):
    return float(np.sqrt((np.minimum(abs(v), 30) ** 2).mean()))

# ---- The secondary ports: when, and how much, next to another -----------------------------------------------------------------
STANDARD = {"BLUFF": "Bluff", "LYTTELTON": "Lyttelton", "MARSDEN POINT": "Marsden Point", "NAPIER": "Napier", "NELSON": "Nelson",
            "ONEHUNGA": "Onehunga", "PICTON": "Picton", "PORT CHALMERS": "Port Chalmers", "PORT TARANAKI": "Port Taranaki", "TAURANGA": "Tauranga",
            "TIMARU": "Timaru", "WELLINGTON": "Wellington", "WESTPORT": "Westport", "AUCKLAND": "Auckland", "GISBORNE": "Gisborne"}
MACRONS = {"Opotiki": "Ōpōtiki", "Opunake": "Ōpunake", "Okarito": "Ōkārito", "Patea": "Pātea"}
WHERE = {"Stewart Island/Rakiura": "Stewart Island", "Chatham Island": "Chatham Island", "Kermadec Islands - Raoul Island": "Raoul Island",
         "Mokohinau Islands": "Mokohinau Islands", "Great Barrier Island (Aotea Island)": "Great Barrier Island", "Awanui River": "Awanui River",
         "Manawatawhi/Three Kings Islands": "Three Kings Islands", "Parengarenga Harbour": "Parengarenga Harbour", "Doubtful Sound/Patea": "Doubtful Sound",
         "Rangaunu Harbour": "Rangaunu Harbour", "Dusky Sound": "Dusky Sound", "Breaksea Sound": "Breaksea Sound", "Chalky Inlet": "Chalky Inlet",
         "Preservation Inlet": "Preservation Inlet", "Milford Sound/Piopiotahi": "Milford Sound", "Kaipara Harbour": "Kaipara Harbour"}
def secondary(path):                    # [(name, the port it goes by, latitude, longitude, minutes at high, at low, mean level, ratio, about), ...]
    out, std, group = [], None, ""
    minutes = lambda s: (lambda m: m and (-1 if m[1] == "-" else 1) * (int(m[2]) * 60 + int(m[3])))(re.match(r"([+-]?)(\d\d)(\d\d)$", s.replace(" ", "")))
    for r in list(csv.reader(open(path, encoding="latin-1")))[3:]:
        r = [re.sub(r"\s+", " ", x).strip() for x in r + [""] * 20]
        if not r[0]:
            group = r[1] or group
            continue
        lat, lon = -(int(r[2]) + float(r[3]) / 60), (int(r[4]) + float(r[5].rstrip("W")) / 60) * (-1 if "W" in r[5] else 1)
        if r[6].startswith("hhmm"):     # a standard port: those after it go by it
            std, group = r[1].upper(), ""
            continue
        hw, lw = minutes(r[6]), minutes(r[8])
        try:
            mean, ratio = float(r[14]), float(r[15])
        except ValueError:
            continue
        if hw is None or lw is None:
            continue
        name = r[1].split("(")[0].split(" x")[0].strip(" û")
        for a, b in MACRONS.items():
            name = name.replace(a, b)
        if group in WHERE and WHERE[group].split()[0] not in name:
            name = name.split(" - ")[0] + " - " + WHERE[group]
        out.append((name, STANDARD[std], lat, lon, hw, lw, mean, ratio, "*" in "".join(r[12:20])))
    return out

def km(a, b):
    return math.hypot((a[0] - b[0]) * 111.2, ((a[1] - b[1] + 540) % 360 - 180) * 111.2 * math.cos((a[0] + b[0]) / 2 * R))

def main(folder, almanac):
    after = secondary(almanac)          # (read first: better to stumble over it now than when all the fitting is done)
    ports, ref, told = [], [], []
    names = sorted({os.path.basename(f)[:-9] for f in glob.glob(os.path.join(folder, "*_20??.csv"))})
    for n in names:
        years = sorted(int(f[-8:-4]) for f in glob.glob(os.path.join(folder, glob.escape(n) + "_20??.csv")))
        tab = {y: table(os.path.join(folder, f"{n}_{y}.csv")) for y in years}
        name, lat, lon, rows = tab[years[-1]]
        if lat < -60:                   # (Scott Base: the ice's, not the coast's)
            continue
        use, m = [years[-1]], fit(rows)
        for y in reversed(years[:-1]):  # LINZ works a port's constants out afresh now and then: only the years that go with the newest
            dt, dh = off(m, tab[y][3])
            if rms(dt) > 6 or rms(dh) > .045:
                break
            use.append(y)
        if len(use) > 1:                # how well it does on a year it hasn't seen
            dt, dh = off(fit(sum((tab[y][3] for y in sorted(use[1:])), [])), rows)
            told.append((name, rms(dt), float(np.percentile(abs(dt), 95)), rms(dh)))
        m = fit(sum((tab[y][3] for y in sorted(use)), []))
        dt, dh = off(m, rows)
        print(f"{name:28} {len(use)} years: {rms(dt):.1f} min, {rms(dh) * 100:.1f} cm", flush=True)
        ports.append((name, lat, lon, m))
        for d in (12, 100, 193, 286):   # two days and a half in each quarter of the newest year, moved on a day from port to port
            t = rows[0][0] + (d + len(ports)) * 86400 - 43200
            if t + 2.5 * 86400 < rows[-1][0]:
                ref += [(len(ports) - 1, int(q[0]) - EPOCH, q[1]) for q in rows if t <= q[0] < t + 2.5 * 86400]
    print("a year unseen: %.1f min and %.1f cm rms over %d ports; 95 of 100 within %.1f min in the worst of them" %
          (math.sqrt(np.mean([x[1] ** 2 for x in told])), 100 * math.sqrt(np.mean([x[3] ** 2 for x in told])), len(told), max(x[2] for x in told)))
    index = {p[0]: i for i, p in enumerate(ports)}
    # those that aren't beside one of LINZ's own, nor its own at an earlier place
    more = [s for s in after if min(km(s[2:4], p[1:3]) for p in ports) > 4 and s[0] not in index and s[2] > -49]
    keep = []
    for s in more:                      # (two that lie on top of each other: the first)
        if all(km(s[2:4], k[2:4]) > 2 for k in keep):
            keep.append(s)
    c = lambda s: '"' + s.replace('"', '\\"') + '"'
    with open(os.path.join(HERE, "../main/p4/tidedata.inc"), "w", encoding="utf-8") as f:
        f.write("// Made by tools/tides.py. Contains data sourced from Toitu Te Whenua Land Information New Zealand (its tide tables and\n"
                "// its Nautical Almanac), licensed for reuse under CC BY 4.0, and worked up: the waves were fitted to its highs and lows\n")
        f.write(f"#define WAVES {len(WAVES)}\n#define PORTS {len(ports)}\n#define PLACES {len(ports) + len(keep)}\n#define KINDS {len(KINDS)}\n")
        f.write("// how the moon's node acts, in so many ways\nstatic const float node[KINDS][3] = {\n")
        f.write("".join(f"\t{{ {float(a[0])}f, {float(a[1])}f, {float(a[2])}f }},\t// {k}\n" for k, a in NODE.items()) + "};\n")
        f.write("// how each goes with the moon's day, the moon, the sun and their nearest points, and how often each way of the node's acts on it\n")
        f.write("static const struct { int8_t l, s, h, p, q; uint8_t by[KINDS]; } wave[WAVES] = {\n")
        for w in WAVES:
            f.write(f"\t{{ {', '.join(map(str, w[1:6]))}, {{ {', '.join(str(w[6].count(k)) for k in KINDS)} }} }},\t// {w[0]}\n")
        f.write("};\n// each port's: its cosine and sine, tenths of a millimetre\nstatic const int16_t port[PORTS][WAVES][2] = {\n")
        for name, _, _, m in ports:
            f.write(f"\t{{\t// {name}\n")
            v = [f"{{ {round(x * 1e4)}, {round(y * 1e4)} }}," for x, y in zip(m[1], m[2])]
            for i in range(0, len(v), 8):
                f.write("\t\t" + " ".join(v[i:i + 8]) + "\n")
            f.write("\t},\n")
        f.write("};\nstatic const tide_place_t place[PLACES] = {\n")
        for name, lat, lon, m in ports:
            f.write(f"\t{{ {c(name.replace(' / ', ' - '))}, {round(lat * 1e7)}, {round(lon * 1e7)}, -1, 0, 0, {m[0]:.3f}f, 1.0f, false }},\n")
        for name, std, lat, lon, hw, lw, mean, ratio, about in keep:
            f.write(f"\t{{ {c(name)}, {round(lat * 1e7)}, {round(lon * 1e7)}, {index[std]}, {hw}, {lw}, {mean}f, {ratio}f, {'true' if about else 'false'} }},\t// {std}\n")
        f.write("};\n")
    with open(os.path.join(HERE, "../host/tides_ref.inc"), "w") as f:
        f.write("// Made by tools/tides.py: high and low water as Toitu Te Whenua LINZ prints them (CC BY 4.0), to hold main/p4/tidecalc.c against.\n"
                "// Which port, seconds since 2000, metres\n")
        for i in range(0, len(ref), 5):
            f.write(" ".join(f"{{ {p}, {t}, {h}f }}," for p, t, h in ref[i:i + 5]) + "\n")
    print(len(ports), "ports,", len(keep), "secondary ones,", len(ref), "highs and lows to test with")

if __name__ == "__main__":
    if len(sys.argv) != 3:
        sys.exit(__doc__)
    main(*sys.argv[1:])
