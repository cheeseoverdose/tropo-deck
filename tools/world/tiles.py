# SPDX-License-Identifier: MIT
# Copyright (c) 2026 The Tropo Deck Authors
#
# The land's colour as tiles of 256 dots, WebP or JPEG, only where there is land: col-<q>.pickle {(z, x, y): bytes}
import io, pickle, sys, time
import cv2, numpy as np
from PIL import Image
t0 = time.time(); say = lambda *a: print("%5.0f s" % (time.time() - t0), *a, flush=True)
import multiprocessing as mp
vec = pickle.load(open("vec-full.pickle", "rb"))
def has(z, x, y):                                     # (whether there is any land in it)
    if z > 6: return False
    for l in (6, 4, 2, 0):
        if z >= l: break
    k = z - l
    return (l, x >> k, y >> k) in vec if z == l or l == 6 else any((6, a, b) in vec for a in range(x << 6 - z, x + 1 << 6 - z) for b in range(y << 6 - z, y + 1 << 6 - z))
def one(a):
    k, px, fmt, q = a
    b = io.BytesIO(); im = Image.fromarray(px)
    if fmt == "webp": im.save(b, "WEBP", quality=q, method=6)
    else: im.save(b, "JPEG", quality=q, optimize=True, subsampling=2)
    return k, b.getvalue()
def tone(a, g):                                       # (its dark greens a little lighter)
    lut = np.clip(np.round(255 * (np.arange(256) / 255) ** g), 0, 255).astype(np.uint8)
    return lut[a]
if __name__ == "__main__":
    fmt, q, top, g, out = sys.argv[1], int(sys.argv[2]), int(sys.argv[3]), float(sys.argv[4]), sys.argv[5]
    a = np.load("land6.npy", mmap_mode="r"); n = 6; res = {}
    with mp.Pool(2) as pool:
        while True:
            if n <= top:
                jobs = (((n, x, y), tone(np.asarray(a[y * 256:y * 256 + 256, x * 256:x * 256 + 256]), g), fmt, q) for y in range(2 ** n) for x in range(2 ** n) if has(n, x, y))
                r = dict(pool.imap_unordered(one, jobs, chunksize=8)); res.update(r)
                say("zoom", n, len(r), "tiles", sum(map(len, r.values())) // 1000, "kB")
            if n == 0: break
            b = np.empty((a.shape[0] // 2, a.shape[1] // 2, 3), np.uint8)
            for y in range(0, b.shape[0], 256): b[y:y + 256] = cv2.resize(np.asarray(a[2 * y:2 * y + 512]), (b.shape[1], min(256, b.shape[0] - y)), interpolation=cv2.INTER_AREA)
            a = b; n -= 1
    pickle.dump(res, open(out, "wb")); say("in all", sum(map(len, res.values())) // 1000, "kB")
