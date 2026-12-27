<!-- SPDX-License-Identifier: MIT -->
<!-- Copyright (c) 2026 The Tropo Deck Authors -->
# The 3D sea floor for the T-Display P4's card

The map is ready made in this repository's `map-3d` branch (`docs/maps.md` says how it gets onto the card). These are
the tools that made it, for when Tropo Pi's map has grown: that one is in `tropo-pi`'s `map-3d` branch, and everything
here starts from its folder.

```
pip install numpy pillow
cc -O2 -I../../main -I../../main/p4 squares.c bake.c ../../main/p4/sqpack.c -lm -o squares
python3 feed.py coromandel-to-tauranga | ./squares E:\maps\sea3d
python3 scene.py coromandel-to-tauranga E:\maps\sea3d\scene.bin
```

On Windows that is for WSL, or do it on the Pi; it takes a minute or two and some 600 MB of memory. Add an `info.txt`
with the map's name and date on its first line: the P4 shows it under Layers.

| File | What it does |
|---|---|
| `feed.py` | Unpacks the Pi's squares (512 x 512 cells, PNG) one after another |
| `bake.c` | Makes the radio's squares of them, 128 x 128 cells: how high each dot is, and the light on it, worked out once so that the P4 needn't |
| `squares.c` | Packs those (`main/p4/sqpack.h`), unpacks each again and compares it, and writes `squares.ix` and the `squares-N.bin` files, 48 MB each |
| `codes.h` | How long each of the packing's codes is. `./squares --codes codes.h` counts it afresh, for a map of a very different kind; the codes go with the map, so a radio reads one packed with others |
| `scene.py` | The names, soundings, shore, the reserve, places and surveys, and the tide's highs and lows to the end of 2031 (`--tides 2040` for longer) |

38,477 squares of 68 KB pack into 376 MB, about 10 KB each: as small as zlib gets them. The packing is made to be quick to
undo, for they come by the dozen while the map is moved: an estimated 2.2 ms for one on a P4, plus the card's own time.
