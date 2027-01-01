# SPDX-License-Identifier: MIT
# Copyright (c) 2026 The Tropo Deck Authors
#
# pack.py OUT vec.pickle col.pickle : the two in one file. "TWM1", how many pieces, how long the text is; for each piece its key (what << 28 | zoom << 24 | y << 12 | x; what: 0 colour, 1 lines),
# where it begins and how long it is, by key; the text (credits); the pieces
import json, pickle, struct, sys
out, vec, col = sys.argv[1:4]
v, c = pickle.load(open(vec, "rb")), pickle.load(open(col, "rb"))
text = json.dumps({"about": "The world under Tropo's maps", "coasts, lakes, rivers, borders": "Natural Earth, public domain", "New Zealand's coast and larger lakes": "LINZ, CC BY 4.0",
                   "colour": "NASA's Blue Marble Next Generation (Reto Stoeckli, NASA Earth Observatory), August in the north and January in the south"}, separators=(",", ":")).encode()
key = lambda w, k: w << 28 | k[0] << 24 | k[2] << 12 | k[1]
# (the pieces themselves by zoom, and in one those that are near each other on the map near each other in the file, a place's colour and lines together: what is in sight is a few stretches of it)
def near(x, y): return sum((x >> i & 1) << 2 * i | (y >> i & 1) << 2 * i + 1 for i in range(12))
order = sorted([(k[0], near(k[1], k[2]), w, 0, key(w, k), b) for w, d in ((0, c), (1, v)) for k, b in d.items()], key=lambda t: t[:4])
at, rows, body = 12 + 12 * len(order) + len(text), [], []
for _, _, _, _, k, b in order: rows.append((k, at, len(b))); body.append(b); at += len(b)
with open(out, "wb") as f:
    f.write(b"TWM1" + struct.pack("<II", len(rows), len(text)) + b"".join(struct.pack("<III", *r) for r in sorted(rows)) + text + b"".join(body))
print(out, len(rows), "pieces", at, "bytes")
