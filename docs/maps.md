<!-- SPDX-License-Identifier: MIT -->
<!-- Copyright (c) 2026 The Kerchunk Deck Authors -->
# Maps on the T-Deck and the T-Display P4: topo, aerial photos and the sea floor

The map draws LINZ's Topo50 maps (zoom 13 to 15, about 3.8 m a pixel at the closest) and Topo250 (zoom 8 to 12) for the
North and South Islands (Stewart Island included) from the microSD card. Zooming in past 15 magnifies the Topo50 tiles
twice more. With the aerial pack on the card too, `a` on the map (or Settings > Map shows) switches between the topo
map and LINZ's aerial photos; where a photo is missing the topo map shows instead. A third pack, the sea floor, puts
depth contours, spot depths and names on the topo map's sea for one stretch of coast (below): `a` goes round the
packs that are on the card, topo, aerial photos, sea floor. The T-Deck remembers which. On the T-Display P4 the
button with the layers on it, at the top right of the map, chooses.

## Build the map pack (once, and again when LINZ updates the maps)

You need a LINZ Data Service API key (free): sign in at data.linz.govt.nz, then My Account > API keys. The script asks
for it each time (or reads `LINZ_LDS_KEY`) and never writes it anywhere, so it stays out of the repository.

On the PC (Windows, with Python 3) or the Pi:

```
pip install requests pillow
python3 tools/mappack/build_mappack.py --out E:\
```

`--out` is the card's root (FAT32), or a folder you copy to the card afterwards. The pack goes in `maps/topo/`. It
builds both islands; `--islands north` or `--islands south` builds one.

- It fetches only tiles that have map in them: each zoom looks only under the tiles that had map at the zoom before,
  so the sea is skipped.
- It asks LINZ for no more than 8 tiles a second (`--rate`), with several on their way at once (`--workers`, 8), so
  a slow tile doesn't hold the others up. LINZ's servers keep a tile ready only once someone has asked for it, so
  seldom-viewed back country comes slower than the towns. Both islands are roughly half a million tiles, about a
  day, and the North Island alone most of a night. LINZ gives no figure for this service's limit and calls it best
  suited to small and medium use: 8 a second is this script's choice, not LINZ's, so raise it with care.
- Downloaded tiles are kept in `~/.tdeck-tiles` (`--cache`; about 20 GB for both islands), so a rebuild only
  fetches what isn't there, and a North Island pack built first is reused when you build both.
- Expect roughly 8 to 10 GB on the card for both islands (3 to 4 GB for the North Island): a 16 GB card holds it, a
  32 GB one leaves room. Formatted FAT32.
- `--bbox 175.4,-39.4,175.9,-39.0` builds only part of the island (a quick test, or one trip's area).
- It packs and writes one block of tiles at a time, so it needs little memory.

## Stopping, starting again, and trouble

Stop it whenever you like (Ctrl+C) and run the same command again: every downloaded tile is on the PC and is never
asked for twice, and the blocks already finished on the card are passed over, so it is back where it stopped in
seconds. The lines it prints say where each zoom's tiles came from (already on the card, from the PC, downloaded)
and about how long the zoom has to go. It keeps a Windows PC awake while it runs, and a click in its window, which
makes Windows hold a program's output, doesn't hold up the download.

- A LINZ server that doesn't answer is left alone for a minute (longer if it goes on) while the other three carry
  on. If nothing answers at all, LINZ or the internet is down: it waits, looks again every so often, and carries
  on when it's back. "Too many requests" is waited out, and then it asks a little slower.
- A tile that won't come is tried five times, again at the end of its block, and after that by the next run. The
  last lines say if any are missing ("3 tiles wouldn't come"): the map works with those squares empty, and
  running the same command again asks only for them. "Nothing there" is only believed when LINZ says it twice.
- A tile that arrives damaged is never kept, and a kept one that turns out damaged (a full disk, a crash) is
  fetched again.
- A write the card doesn't take is tried five times over about half a minute. A card that goes on refusing (it
  came out, it's full, its file system is damaged) doesn't stop the download, which is the slow part: the script
  says what the computer reported, carries on, tries the card again every ten minutes, and its last lines say how
  many files aren't on the card. Running the same command again writes them from the tiles on the PC without
  asking LINZ for anything. A card that keeps failing can be left out of it altogether: `--out` a folder on the
  PC, and copy its `maps` folder to the card afterwards.
- `--verify`, added to the same command, also reads back every finished block on the card against the checksum in
  its header and makes a damaged one again (from the tiles on the PC: it downloads nothing it already has).
- A wrong or expired key is said before anything is asked for or kept.

`python3 tools/mappack/test_build_mappack.py` puts the script through all of this against a pretend LINZ on your
own computer (no real request is made).

## Build the aerial photos (as well, if you like)

The photos come from LINZ Basemaps, with a Basemaps API key (free; a different key from the topo one). A standard
key needs no sign-up: open basemaps.linz.govt.nz, and the key is the `api=` part of any tile link it gives you (the
script takes the whole link too). It lasts 90 days, then the site gives you a new one. A developer key (ask
basemaps@linz.govt.nz) doesn't expire and has no monthly limit.

```
python3 tools/mappack/build_mappack.py --aerial --out E:\
```

- The pack goes in `maps/aerial/`, beside the topo maps, with the same islands (`--islands`) and zooms (8 to 15).
- A standard key allows 1,000 tiles a minute and 1,000,000 a month. The script asks for no more than 12 a second
  (`--rate`), 720 a minute. Both islands to zoom 15 are roughly 450,000 tiles, about 11 hours, so one run fits a
  month. It stops after asking LINZ 950,000 times in one run (`--max-fetch`, 0 for no limit with a developer
  key); run it again the next month and it carries on.
- Expect roughly 8 GB on the card for both islands (about 3 GB for the North Island): with the topo maps, a 32 GB
  card. The tiles are JPEG (`--quality`, 75 by default); downloaded ones are kept in `~/.tdeck-tiles`
  (roughly 10 GB more).
- Zoom 16 (about 1.9 m a pixel) is roughly four times zoom 15's tiles and space: `--max-zoom 16`, over two
  months on a standard key. Past zoom 15 the T-Deck magnifies the photos it has, smoothly, as it does the topo maps.

## Build the sea floor (the east Coromandel and its islands)

The topo map with its sea filled in: depth tints, a contour for every metre where the survey is good enough for
one, spot depths, and the names of reefs, rocks, pinnacles and bays. It covers the east Coromandel coast from just
north of Kennedy Bay round to Whiritoa, the Mercury Islands, Cuvier Island, the Aldermen and Mayor Island (Tuhua),
out to 10 km from the shore or 50 m of water, whichever comes first. Depths are metres below chart datum (about the
lowest tide), as on a chart. **It is not a chart and it is not for navigation**: it is put together from open
survey data of very different ages and quality, and nothing corrects it the way a chart is corrected.

```
pip install requests pillow numpy
python3 tools/mappack/build_mappack.py --sea --out E:\ --sea-data C:\sea-data
```

It asks for two keys and saves neither: the LINZ Data Service key (the topo tiles it draws on, mostly on the PC
already from the topo pack, and the official names) and the Basemaps key (the coastal LiDAR; just Enter leaves the
LiDAR out). The pack goes in `maps/sea/`, zoom 10 to 16. Keep the topo pack on the card: the sea floor has tiles
only where there are depths, and the T-Deck shows the topo map everywhere else.

**How far and how deep.** `--shore-km 5` or `--max-depth 80` on the end of the command change the two limits (1 to
20 km, 5 to 200 m). On the open coast the sea floor here falls away steadily, so 50 m of water often comes before
10 km does, and round Cuvier, the Aldermen and Mayor Island long before: the end of the run says how much of each
area's water was too deep and left off. Further out the depths are mostly from the coarse grids and the charts, so
mostly broken contours. A run with narrower limits takes the wider one's files off the card.

**Before the long run, try it with `--check` on the end** of the same command: a minute or two, one small thing from
every server, and a line for each: OK, or NO with the reason and what the map would be without it. It draws nothing.

Where the depths come from, the finest grid first, each filling only what the ones before it left empty:

1. **Depth files of your own** (`--sea-data`, a folder; leave it out if you have none). GeoTIFFs, or the zips the
   LINZ Data Service sends them in, in NZTM, UTM 60S, longitude and latitude or NIWA's Mercator. Depths (positive
   down) and heights (negative down) are told apart. Free from data.linz.govt.nz (Export, GeoTIFF), and worth
   getting before the first run:
   - Coromandel Peninsula, Mercury Bay and Mercury Islands Multibeam 5m Depth Model (a ship's survey, 2009-10)
   - Great Mercury Island Bathymetric LiDAR 2.5m (2013)
   - Whitianga Harbour Multibeam 1m (2013)

   NIWA's Hauraki Gulf grid (20 m, 2025 revision, on Zenodo: `Hauraki_topobathy_DEM.tif`) may reach Cuvier Island,
   and is finer than the charts there if it does. Anything LINZ sends you from its archive goes in the same folder. A file whose
   heights are in NZVD2016 rather than chart datum needs `nzvd` somewhere in its name.
2. **Your own sounder logs**, in the same folder: a GPX track with depths in it (Garmin's), a CSV with columns called
   latitude, longitude and depth (and time; depths in feet if the column says ft), or a plotter's NMEA log. This is
   the way to whole-metre contours where nobody has published a survey: the sea floor is filled in 25 m either side
   of where the boat went, so runs up to 50 m apart join up, and nothing is claimed beyond that. The depths are
   brought to chart datum with LINZ's tide tables for Whitianga, fetched for the year of the log (or saved by
   hand in the same folder, with the year in the file's name). That tide is
   Whitianga's: at Cuvier or Mayor Island the real one is a little different, and so is a day of big swell or a
   low barometer. A log with no times counts as an estimate (broken contours). `--sounder-offset 0.4` adds the
   transducer's depth under the surface, if your sounder doesn't. They rank after LINZ's surveys and LiDAR.
3. **LINZ's coastal LiDAR, 1 m** (3D Coastal Mapping, 2024-26), fetched as height tiles from LINZ Basemaps and kept
   in `~/.tdeck-tiles/sea`. When this was written it covered Kennedy Bay round to Whitianga and Hahei, Tairua to
   Whangamata and Whiritoa, and Mayor Island. The script looks first at where there is any, so new areas LINZ
   publishes are picked up by running it again.
4. **NIWA's Bay of Plenty grid, 25 m** (Lamarche et al. 2018), from NIWA's image server: south of about 36 46 S, so
   the Aldermen, Mayor Island and the gaps on the mainland coast. A coarse grid, filled in from old soundings near
   the islands.
5. **LINZ's chart soundings and depth contours** (from the LINZ Data Service, the 1:45,000 electronic charts), with
   the depths between them worked out: an estimate, and what there is round Cuvier Island and wherever nothing
   above reaches. Nothing further than 2 km from a depth on the chart is guessed at, and a rock nobody has sounded
   isn't on it. LINZ has paused its updates of this copy of the charts since May 2024.

What you see:

- Zoom 15 and 16: a contour every metre, every fifth darker, every tenth darkest. Zoom 14: every 2 m. Zoom 13:
  5 m. Zoom 12: 10 m. Further out: 20 m. On a steep face the fine contours give way to the darker ones.
- Spot depths in metres; where the water is shallow and closely surveyed the tenths follow, small and low, as on
  a chart (`7` with a small `6` is 7.6 m). What dries at low water is sand-coloured.
- From a coarse grid the contours are broken, no closer than 5 m, and the spot depths are paler, with no tenths:
  an estimate, not a survey. Where two surveys meet there can be a step.
- Where nothing has depths, nothing is drawn: the plain topo map.
- "Not for navigation" stays on the screen while the sea floor is the map.

**Areas closed to fishing** are drawn with a red line and broken red diagonals, and NO FISHING over and over inside:
marine reserves, and the high protection areas that came in on 25 October 2025. On this coast those are the Aldermen
Islands (north and south), Slipper Island, Te Whanganui-o-Hei / Cathedral Cove and Tuhua (Mayor Island). The
boundaries are the Department of Conservation's, asked for on every run. If one of the five doesn't come, the run
ends with a WARNING that names it (so does `info.txt`): **no red line is not a promise that you may fish there.**
To put that right by hand, save DOC's overview GPS file (GPX; doc.govt.nz, "Hauraki Gulf marine protection maps")
in the `--sea-data` folder and run it again. The line on the law's own maps is the one that counts, other rules
(seafloor protection areas, closures by species, rahui) aren't shown, and DOC and MPI have the current ones.

**The names** are the NZ Gazetteer's and LINZ's charts' reefs, rocks, banks, passages, bays and points that the topo
map doesn't already print, and the local names in `tools/mappack/sea_names.csv` (dive sites, fishing marks, the
islands' own names). Add your own there, one line each. A local name with no position of its own is looked up among the
official ones in its own part of the coast; one that isn't found there, or is found twice, is listed at the end of the
run and left off the map rather than guessed at.

They aren't in the tiles but beside them, in `names.txt`, and whatever shows the map writes them over it in its own
letters: the same size and as sharp at every zoom, black with white round them (water in blue, an area closed to
fishing in red), the most important first where there isn't room for all. Rocks, reefs and pinnacles have a cross. The
best known show from zoom 12, the rest from 13 and 14.

**The topo map's own names** are part of LINZ's picture: soft when it is magnified, broken up when it is made smaller. So
they are taken off it and put in `names.txt` with the rest, each to be written where LINZ has it, beside its island or
over its bay. LINZ lists what its maps print, with the place and the size of each, but not where on the paper the
printing is. The script finds that by its shape: the name in Arial, whose letters are as wide as LINZ's, laid over every
place round about, until it fits (`tools/mappack/sea_print.py`). That takes a few minutes, and the run says how many it
found. A name it isn't sure of stays as LINZ printed it, and so do the heights, and what is printed along a stream or a
range; where those are too small to read (zoom 10, 11 and 13) the names of the sea, the shore and the towns among them are
written over the top. It needs Arial, which every Windows PC has (or Liberation Sans, on Linux). The topo map under each
zoom is made from the map at its own size as well, zoom 13 for the 1:250,000 one (or 12, if LINZ's tiles of it stop there)
and 15 for the 1:50,000, and is smoother than LINZ's own smaller tiles; what of that isn't on the PC yet is fetched.

**Update the T-Deck's firmware before you put this pack on its card**: one from before 24 December 2026 doesn't know of
`names.txt` and shows none of these names (the depths, and the red round the closed areas, are there all the same). A pack
from before then has its names in its tiles, a bit ragged, and still shows as it did.

The last lines say where the depths came from, source by source, and the whole map is also saved as one picture
to look over on the PC (`~/.tdeck-tiles/sea/overview.png`). Running it again asks for nothing it already has.
Chart datum is taken as 1.26 m under NZVD2016 for the whole coast, from LINZ's figures for one tide gauge (mean sea
level 1.14 m above chart datum and 0.12 m under NZVD2016), so the LiDAR's depths can be out by a hand's width or
two. The area is set at the top of `tools/mappack/sea_sources.py` (`AREAS`).

`python3 tools/mappack/test_sea.py` builds a made-up coast from pretend copies of every source and checks the
map against it (no real request is made); `test_sea_print.py` finds names on a made-up map and takes them off.
`--synthetic --sea` makes that coast's pack for the simulator.

## How it is stored

`maps/topo/<zoom>/<x/64>_<y/64>.tdp` (and `maps/aerial/...`, `maps/sea/...`): each file holds a block of 64 x 64 Web Mercator
tiles, so no file gets near FAT32's 4 GB limit and the card never holds hundreds of thousands of small files. A file
starts with a 32-byte header: `TDPK`, a version, the zoom, the tiles' format and the block, then (for the builder,
the T-Deck doesn't read them) the builder's mark of a finished block at byte 16, a CRC-32 of everything after the
header at 24 and the number of tiles at 28. The mark is a hash of what the block was made from: the map, how it's
packed and every tile looked at for it; all zeros means a tile wouldn't come and the block isn't finished. Then
4096 entries (offset, length; length 0 for sea), then the tiles, in the entries' order. A topo tile (format 0) is
up to 64 colours (RGB565) and zlib-packed palette indices, which keeps the lines and lettering of a topo map
sharp (a sea-floor tile is the same, with up to 128: the topo tile with its sea drawn on); a photo tile (format 1)
is a baseline JPEG, which the T-Deck decodes with ChaN's TJpgDec (`components/tjpgd`). `info.txt` in each pack says
what it holds and when it was built (its first line is the Settings row) and carries LINZ's attribution.

`maps/sea/names.txt` is the sea floor's names (`main/names.c` reads it): UTF-8, `# names 1` on its first line, then a
line for each, the most important first, with tabs between: latitude, longitude, kind, rank (0 to 2), the first and the
last zoom it is shown at, the name (`|` where a long one goes on in a new line). Kinds: `p` a rock, reef or pinnacle,
`w` water, `a` an island, point, beach or town, `x` an area closed to fishing. `W` and `A` are names the topo map has in
its picture too, at the zooms where they're too small to read there (a screen with very small pixels, like the T-Display
P4's, shows them a zoom further in as well). After `w` or `a` may come where the topo map had the name, a side and a
latitude and longitude, as in `a<-36.993500,175.901000`: `<` it ends there, `>` it starts there, `^` it stands on it, `v`
it hangs from it, `o` its middle is there. It is written there while that is on the screen, else as far off on the other
side of its place, or, a big island's, over it.

## Licence

Topo50 and Topo250 are Toitu Te Whenua LINZ's, CC BY 4.0; the map screen shows "LINZ CC BY 4.0". The aerial
imagery isn't LINZ's own copyright: it is open data LINZ publishes under CC BY 4.0, credited as LINZ asks, "Sourced
from LINZ. CC BY 4.0", which the map shows over the photos. Topo50 is a 1:50,000 map: carry a printed map and a
compass in the hills.

The sea floor's depths are LINZ's (its hydrographic surveys and coastal LiDAR, CC BY 4.0) and NIWA's (the Bay of
Plenty grid, Lamarche et al. 2018, NIWA chart 109; the areas closed to fishing are the Department of Conservation's, CC
BY 4.0; NIWA's grids come with NIWA's own terms, so read them before passing a pack on); its names are the NZ
Gazetteer's (LINZ, CC BY 4.0) and local knowledge. The map shows "LINZ, DOC CC BY 4.0; NIWA" and "Not for navigation".
Carry the chart.
