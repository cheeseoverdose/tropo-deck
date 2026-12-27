#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 The Tropo Deck Authors
"""The Pi's 3D sea floor (its folder, coromandel-to-tauranga), square by square, as squares.c takes it.

    python3 feed.py coromandel-to-tauranga | ./squares /media/card/maps/sea3d

The Pi keeps a square of 512 x 512 cells, with six more all round, as one grey PNG 525 dots wide and three times as high: the upper
and the lower bytes of the heights, each less what the dots before it make likely, and then where each dot is from.
"""
import json
import os
import struct
import sys
from concurrent.futures import ProcessPoolExecutor

import numpy as np
from PIL import Image

SIDE = 525


def square(path):
    level, i, j = (int(v) for v in os.path.basename(path)[:-4].split("_"))
    p = np.asarray(Image.open(path))
    if p.shape != (3 * SIDE, SIDE):
        raise SystemExit(f"{path} isn't one of the map's squares")
    z = p[:SIDE].astype(np.int64) << 8 | p[SIDE:2 * SIDE]
    steps = np.where(z & 1, -((z + 1) >> 1), z >> 1)
    heights = np.cumsum(np.cumsum(steps, 1), 0) & 65535
    return struct.pack("<3i", level, i, j) + heights.astype("<u2").tobytes() + p[2 * SIDE:].tobytes()


def main():
    if len(sys.argv) != 2:
        raise SystemExit(__doc__)
    folder = sys.argv[1]
    with open(os.path.join(folder, "about.json"), encoding="utf-8") as f:
        world = json.load(f)["world"]
    with open(os.path.join(folder, "reserve.json"), encoding="utf-8") as f:
        reserve = [(x - world["cx"], y - world["cy"]) for _, x, y in json.load(f)]
    tiles = os.path.join(folder, "t")
    files = sorted(os.path.join(tiles, n) for n in os.listdir(tiles) if n.endswith(".png"))
    out = sys.stdout.buffer
    out.write(b"TR3F" + struct.pack("<3i", len(files), world["levels"], len(reserve)))
    out.write(struct.pack("<5d", world["x"], world["y"], world["side"], world["cx"], world["cy"]))
    out.write(struct.pack(f"<{world['levels']}f", *world["step"]) + struct.pack(f"<{world['levels']}f", *world["offset"]))
    for x, y in reserve:
        out.write(struct.pack("<2f", x, y))
    with ProcessPoolExecutor() as pool:
        for one in pool.map(square, files, chunksize=8):
            out.write(one)


if __name__ == "__main__":
    main()
