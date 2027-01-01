# SPDX-License-Identifier: MIT
# Copyright (c) 2026 The Tropo Deck Authors
#
# The colour of the land: NASA's Blue Marble Next Generation, summer in both halves of the world (August north of the equator, January south of it), with the sea and the lakes taken out of it
# and what is beside them carried on into them, so that a coast drawn over it later has no dark rim. -> land6.npy, 16384 x 16384 x 3 in Web Mercator
import json, sys, time
import cv2, numpy as np, shapely
from shapely.geometry import shape
from PIL import Image
Image.MAX_IMAGE_PIXELS = None
W, H = 21600, 10800
t0 = time.time(); say = lambda *a: print("%5.0f s" % (time.time() - t0), *a, flush=True)
def rings(path):
    for q in json.load(open(path))["features"]:
        if q["geometry"]:
            for p in shapely.get_parts(shape(q["geometry"])):
                yield p
def fill(img, polys, v):
    S = 16
    for p in polys:
        for r, c in [(p.exterior, v)] + [(i, 255 - v if v == 255 else 255) for i in p.interiors]:
            a = np.asarray(r.coords)[:, :2]
            cv2.fillPoly(img, [np.round(np.stack([(a[:, 0] + 180) / 360 * W - .5, (90 - a[:, 1]) / 180 * H - .5], 1) * S).astype(np.int32)], int(c), lineType=cv2.LINE_8, shift=4)
mask = np.zeros((H, W), np.uint8)
fill(mask, sorted(rings("ne/ne_10m_land.geojson"), key=lambda p: -p.area), 255)
fill(mask, rings("ne/ne_10m_minor_islands.geojson"), 255)
fill(mask, rings("ne/ne_10m_lakes.geojson"), 0)
inner = cv2.erode(mask, np.ones((5, 5), np.uint8))
w0 = np.where(inner > 0, 100, np.where(mask > 0, 1, 0)).astype(np.uint8)     # (hundredths)
say("land", float((mask > 0).mean()), "well inside", float((inner > 0).mean()))
del inner, mask
lat = 90 - (np.arange(H) + .5) / H * 180
k = np.clip((lat + 8) / 16, 0, 1); k = (k * k * (3 - 2 * k)).astype(np.float32)[:, None, None]          # 1: August
both = np.lib.format.open_memmap("both.npy", mode="w+", dtype=np.uint8, shape=(H, W, 3))
im = cv2.imread("bm/01.jpg")                                                 # (BGR)
both[:] = im; del im
im = cv2.imread("bm/08.jpg")
for r in range(0, H, 400):
    both[r:r + 400] = np.round(both[r:r + 400] * (1 - k[r:r + 400]) + im[r:r + 400] * k[r:r + 400]).astype(np.uint8)
del im
for r in range(0, H, 600):                                                   # (what looks like water isn't land, whatever the coast says: B, G, R)
    q = both[r:r + 600].astype(np.int16)
    wet = (q[:, :, 0] > q[:, :, 2] + 5) & (q[:, :, 2] < 48)
    wet = cv2.dilate(wet.astype(np.uint8), np.ones((3, 3), np.uint8)) > 0
    w0[r:r + 600][wet] = 0
say("the two halves")
N = 16384
y = (np.arange(N) + .5) / N
row = ((90 - np.degrees(np.arctan(np.sinh(np.pi * (1 - 2 * y))))) / 180 * H - .5).astype(np.float32)
col = ((np.arange(N) + .5) / N * W - .5).astype(np.float32)
out = np.lib.format.open_memmap("land6.npy", mode="w+", dtype=np.uint8, shape=(N, N, 3))
def half(a, w):
    h, l = a.shape[0] // 2 * 2, a.shape[1] // 2 * 2
    return [(q[0:h:2, 0:l:2] + q[1:h:2, 0:l:2] + q[0:h:2, 1:l:2] + q[1:h:2, 1:l:2]) / 4 for q in (a, w)]
for ch in range(3):
    A, B = np.empty((H // 2, W // 2), np.float32), np.empty((H // 2, W // 2), np.float32)
    for r in range(0, H, 600):
        w = w0[r:r + 600].astype(np.float32) / 100
        A[r // 2:r // 2 + 300], B[r // 2:r // 2 + 300] = half(both[r:r + 600, :, ch] * w, w)
    m = np.maximum(B, 1e-9); s = np.minimum(B * 4, 1); a, w = A / m * s, s
    levels = []
    while min(a.shape) > 3:                                                  # gathered from closer in
        levels.append((a, w))
        a, w = half(a, w)
        m = np.maximum(w, 1e-9); s = np.minimum(w * 4, 1); a, w = a / m * s, s  # (one good one in four is enough)
    up = a / np.maximum(w, 1e-9)
    while levels:                                                            # and handed out again where there is none
        a, w = levels.pop()
        up = a + (1 - w) * cv2.resize(up, (a.shape[1], a.shape[0]), interpolation=cv2.INTER_LINEAR)
    del a, w, A, B, m, s
    full = np.empty((H, W), np.uint8)
    for r in range(0, H, 600):                                               # (a row more on either side, for the resize)
        lo, hi = max(0, r // 2 - 2), min(H // 2, (r + 600) // 2 + 2)
        u = cv2.resize(up[lo:hi], (W, 2 * (hi - lo)), interpolation=cv2.INTER_LINEAR)[r - 2 * lo:r - 2 * lo + 600]
        w = w0[r:r + 600].astype(np.float32) / 100
        full[r:r + 600] = np.clip(both[r:r + 600, :, ch] * w + (1 - w) * u + .5, 0, 255).astype(np.uint8)
    del up
    for r0 in range(0, N, 1024):
        q = cv2.remap(full, np.broadcast_to(col, (1024, N)).copy(), np.broadcast_to(row[r0:r0 + 1024, None], (1024, N)).copy(), cv2.INTER_LINEAR, borderMode=cv2.BORDER_REPLICATE)
        out[r0:r0 + 1024, :, 2 - ch] = q
    del full
    say("channel", ch)
out.flush()
o = cv2.resize(out, (1000, 1000), interpolation=cv2.INTER_AREA)
Image.fromarray(o).save("shots0/land.png")
say("done")
