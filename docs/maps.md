<!-- SPDX-License-Identifier: MIT -->
<!-- Copyright (c) 2026 The Kerchunk Deck Authors -->
# Maps on the T-Deck and the T-Display P4: topo, aerial photos and the sea floor

The map draws LINZ's Topo50 maps (zoom 13 to 15, about 3.8 m a pixel at the closest) and Topo250 (zoom 8 to 12) for the
North and South Islands (Stewart Island included) from the microSD card. Zooming in past 15 magnifies the Topo50 tiles
twice more. With the aerial pack on the card too, `a` on the map (or Settings > Map shows) switches between the topo
map and LINZ's aerial photos; where a photo is missing the topo map shows instead. A third pack, the sea floor, has
depth contours, spot depths and names for one stretch of coast (below): `a` goes round the packs that are on the card,
topo, aerial photos, sea floor. The T-Deck remembers which. Round New Zealand, and further out than those go, it has the
whole world, if that is on the card: [below](#the-whole-world).

**With the sea floor picked there is no topo on the map**, at any zoom, on its own tiles or anywhere round them: the
land is a bare map, the coast, rivers, roads, tracks, buildings and names, with no contour lines, bush or shading. It is
made from the same tiles as they are read, by their colors, so there is no other pack to build. (LINZ prints contour
lines and the roads' filling in the same orange, so the roads are left as their two black edges. And on a sea floor
built before the afternoon of 24 December 2026 what dries at low water is land too: it has the color of the bush, and
such a map doesn't say yet which colors are its own.)

On the T-Display P4 the button with the layers on it, at the top right of the map, chooses among the three, and the one
with the waves on it, there when the sea floor is on the card, goes to the sea floor and back to the map before. With
none of it in view, it takes the map to the nearest. The radio remembers which map it was. It has a fourth, **the sea
floor in 3D**, in its GPS and maps app: how that gets onto the card is below, and `docs/t-display-p4.md` has the rest.

## The whole world

Every country, with its land in the colours satellites see it in, its coast, its lakes and its borders, from the whole globe down to where a
dot is a kilometre, and New Zealand to where it is 120 m. No names and no roads.

1. Download [tropo-world-map.zip](https://github.com/cheeseoverdose/tropo-deck/releases/latest/download/tropo-world-map.zip) (38 MB).
2. Unzip it, and copy the folder `world` into the folder `maps` on the card, beside `topo` and `aerial`. With none of those on it, make the
   folder `maps`: the world works by itself as well.

The map then zooms out until all of it is in sight, and goes round it. On the T-Display P4, **Settings > The world** says whether it has found it.
The same folder is for the T-Deck's card and for the P4's. Where it comes from, and how to make it: `tools/world` on this repository's main branch.

## Build the map pack (once, and again when LINZ updates the maps)

You need a LINZ Data Service API key (free): sign in at data.linz.govt.nz, then My Account > API keys. The script asks
for it each time (or reads `LINZ_LDS_KEY`) and never writes it anywhere, so it stays out of the repository.

On the PC (Windows, with Python 3) or the Pi:

```
pip install requests pillow
python3 tools/mappack/build_mappack.py --out E:\
```

`--out` is the card's root, or a folder you copy to the card afterwards. The pack goes in `maps/topo/`. It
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
  32 GB one leaves room. Formatted FAT32 for the T-Deck. The T-Display P4 reads exFAT as well, which is how cards of
  64 GB and up are sold, so a new card of any size goes straight into that one.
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
out to 50 km from the shore, however deep that is. Of the mainland only the first kilometre in from the sea is kept:
the rest of it is one plain colour, and the islands are whole. Depths are metres below chart datum (about the lowest
tide), as on a chart. **It is not a chart and it is not for navigation**: it is put together from open
survey data of very different ages and quality, and nothing corrects it the way a chart is corrected.

```
pip install requests pillow numpy
python3 tools/mappack/build_mappack.py --sea --out E:\ --sea-data C:\sea-data
```

It asks for two keys and saves neither: the LINZ Data Service key (the topo tiles it draws on, mostly on the PC
already from the topo pack, and the official names) and the Basemaps key (the coastal LiDAR; just Enter leaves the
LiDAR out). The pack goes in `maps/sea/`, zoom 10 to 17, about half a gigabyte. Zoom 17 is a metre a pixel, as fine as
the finest surveys, and has tiles only where there is a survey (a grid of 10 m or finer): everywhere else zoom 16 is
all there is to show, and the T-Deck magnifies it. Keep the topo pack on the card: past the sea floor's edge the map is
the topo pack's, without its topo. The PC needs about 20 GB free for what is downloaded and unzipped on the way, and
the first run takes a few hours, most of it the LiDAR coming and the closest zoom being drawn.

**How far.** `--shore-km 20` on the end of the command sets another distance (1 to 100 km), and `--max-depth 80` stops
the map at a depth, which it otherwise doesn't. `--max-zoom 16` leaves zoom 17 out. Past the grids, 20 km or so out
from the islands, the depths are an ocean grid's with a value every kilometre or so: broken contours, and few numbers.
A run with narrower limits takes the wider one's files off the card.

**Before the long run, try it with `--check` on the end** of the same command: a minute or two, one small thing from
every server, and a line for each: OK, or NO with the reason and what the map would be without it. It draws nothing.

Where the depths come from, the best first. Each fills only what the ones before it left empty, and where two
meet, the poorer one is brought to the better one over the last few hundred metres, so a contour runs on from one
into the other; the better one is never changed. Only the sea floor is compared: a laser survey has the cliffs as
well as the water, and what two sources say of the land moves nothing. Among surveys the best is the one whose depths,
read off its grid, are likely to be nearest the truth. That is what LINZ says the survey may be out by (0.2 m for the
Bay of Plenty 2012 and Whitianga Harbour surveys, 0.31 m for the Bay of Plenty 2024, 0.4 m for Mercury Bay 2009, 0.47 m
for the laser surveys of 2013, 0.51 m for the Coromandel 2020, 0.7 m for Great Barrier 2008, 0.9 m for the Auckland
Marine Disposal Site, about 0.35 m for the coastal LiDAR) together with what
its grid can't show: a tenth of a metre for each metre of its cell (half a cell from a measured depth, on ground that
slopes 1 in 5). So the Coromandel's 2 m grid of 2020 comes before Mercury Bay's 5 m grid of 2009, though LINZ gives the
older survey the smaller figure, and neither before the Bay of Plenty's 2 m grid, good to 0.2 m. Of two that come out
the same, the newer. The run says the order it will use. For any other survey LINZ's figure is read from the description the Data
Service puts in the zip beside the file (its `.txt`: "Vertical accuracy is +/- 0.2m"), so leave the zips as they
come; a file with no figure is taken as what is usual for its kind and year, gets no half-metre lines, and the run's
line for each file says which it was. The end of the
run lists how far apart each two were where they met.

1. **Depth files of your own** (`--sea-data`, a folder; leave it out if you have none). GeoTIFFs, or the zips the
   LINZ Data Service sends them in, in NZTM, UTM 60S, longitude and latitude or NIWA's Mercator, of any size (they are
   read a piece at a time). Depths (positive down) and heights (negative down) are told apart. Free from
   data.linz.govt.nz (Export, GeoTIFF), and worth getting before the first run:
   - Bay of Plenty Multibeam 2m Depth Model (2012), which has Mayor Island, and the one of 2024 (LINZ's survey of
     2024-25, off the Bay of Plenty coast)
   - Coromandel Peninsula, Mercury Bay and Mercury Islands Multibeam 5m Depth Model (a ship's survey, 2009-10)
   - Great Barrier Island (Aotea Island) Multibeam 1m Depth Model (2008)
   - Auckland Marine Disposal Site Multibeam 5m (2008) and Auckland Explosives Dumping Ground Multibeam 5m (2008): deep
     water off Great Barrier and Cuvier, where there is otherwise a grid of 20 m or the ocean's
   - Whitianga Harbour Multibeam 1m (2013), and the laser surveys of 2013: Great Mercury Island Bathymetric LiDAR
     2.5m, Motiti Island Bathymetric LiDAR 2.5m, Whitianga Harbour Bathymetric LiDAR 5m
   - Coromandel Multibeam 2m Depth Model (2020)

   **The run tells you which you have and which you haven't.** After the folder's own files it asks LINZ's own list
   of its depth surveys (the NZ Bathymetric Surface Model Index, with the same key) which of them have water in this
   map, and says three things: the ones in your folder; the ones that are free to download and aren't in it; and the
   ones LINZ holds, finer than anything it has put up of the same water, to ask hydro@linz.govt.nz for by name. It
   goes by where the map roughly reaches, without the shore, so a survey on the map's very edge can be listed and
   add nothing. If the list doesn't come the run says so and carries on: nothing else depends on it.

   Export as **GeoTIFF**. A zip with a picture of the layer in it (JPEG, PNG) or an ASCII grid is left out, and so is
   a GeoTIFF that is a picture (greys, colours, or kept as JPEG); the run says which and why.

   Anything LINZ sends you from its archive goes in the same folder. A file whose heights are in NZVD2016 rather than
   chart datum needs `nzvd` somewhere in its name.
2. **Your own sounder logs**, in the same folder: a GPX track with depths in it (Garmin's), a CSV with columns called
   latitude, longitude and depth (and time; depths in feet if the column says ft), or a plotter's NMEA log. This is
   the way to whole-metre contours where nobody has published a survey: the sea floor is filled in 25 m either side
   of where the boat went, so runs up to 50 m apart join up, and nothing is claimed beyond that. The depths are
   brought to chart datum with LINZ's tide tables for Whitianga, fetched for the year of the log (or saved by
   hand in the same folder, with the year in the file's name). That tide is
   Whitianga's: at Cuvier or Mayor Island the real one is a little different, and so is a day of big swell or a
   low barometer. A log with no times counts as an estimate (broken contours). `--sounder-offset 0.4` adds the
   transducer's depth under the surface, if your sounder doesn't.
3. **LINZ's coastal LiDAR, 1 m** (3D Coastal Mapping, 2024-26), fetched as height tiles of 0.6 m pixels from LINZ
   Basemaps and kept in `~/.tdeck-tiles/sea` (LINZ's tiles take the nearest value of its 1 m grid, and at that size
   none is left out; some tens of thousands of tiles, about an hour the first time). When this was written it covered
   Kennedy Bay round to Whitianga and Hahei, Tairua to Whangamata and Whiritoa, and Mayor Island. The script looks
   first at where there is any, so new areas LINZ publishes are picked up by running it again. Every depth it has is used: where its last ones thin out,
   in water too deep for it, they pull the grid under them to themselves.
4. **NIWA's Hauraki Gulf grid, 20 m** (Mackay 2025, CC BY 4.0), one file of 223 MB that the script fetches from Zenodo
   once and keeps: the Coromandel's north and east as far as Cuvier Island and Great Mercury. If it won't come, the run
   says so, with where to get `Hauraki_topobathy_DEM.tif` by hand for the `--sea-data` folder.
5. **NIWA's Bay of Plenty grid, 25 m** (Lamarche et al. 2018), from NIWA's image server: south of about 36 46 S, so
   the Aldermen, Mayor Island and the mainland coast. Both grids are put together from ships' sonar and old soundings:
   a contour every 2 m, drawn paler than a survey's.
6. **LINZ's chart soundings and depth contours** (from the LINZ Data Service, the electronic charts), with
   the depths between them worked out: an estimate, with broken contours, and what there is round the outer Mercury
   Islands. Nothing further than 2 km from a depth on the chart is guessed at. LINZ has paused its updates of this copy
   of the charts since May 2024.
7. **The ocean grid** of the Global Multi-Resolution Topography synthesis (GMRT, CC BY 4.0), a value every kilometre
   or so, moved up or down to agree with every sounding the charts have: the open sea beyond all of the above.

**The charts' rocks.** A rock, wreck or shallow sounding on LINZ's charts that a grid runs over (a grid of 20 m has
no pinnacle 10 m across) is put back into it, as high as the chart says, with sides of one in five. How high it stands
is the chart's; its shape isn't known, so the contours round it are broken ones. From zoom 14 each of the charts' rocks
that stays under water has a cross, and from zoom 15 the depth over it.

**How true it is.** A survey's depths are used as they are, to the centimetre. A between-values depth in a grid is on a
smooth curve that never goes past the values round it. The depths a contour is drawn through are smoothed, or a
survey's noise would break every line up, but by no more than 0.1 m at zoom 15 to 17 (half of what the best survey may
itself be out), and no more than a tenth of the step between two lines further out; spot depths are never smoothed, and
as on a chart they are never rounded up. Where two surveys cover the same water the map is the one whose depths are
likely nearer the truth: its accuracy as LINZ gives it, and how fine its grid is (above). Zoomed out, a pixel is the mean of the sea floor in it, without the land in it. `test_sea.py` holds it to that.

What you see:

- From a survey, zoom 15 to 17: a contour every metre, every fifth darker, every tenth darkest. Zoom 14: every 2 m.
  Zoom 13: 5 m. Zoom 12: 10 m. Further out: 20 m. On a steep face the fine contours give way to the darker ones.
- At zoom 17, where LINZ says the survey is good to a third of a metre or better, on a grid of 2.5 m or finer (the
  two Bay of Plenty ones and Whitianga Harbour's), a paler line every half metre between those: the lines are then
  one and a half times the survey's error apart. A survey that may be 0.4 m or more out gets none: half a metre of
  that would be a line through its own error.
- From NIWA's grids: a paler line every 2 m (5 m at zoom 13). From the charts and the ocean grid: broken lines, every
  5 or 10 m: an estimate, not a survey.
- The lines are drawn where the depth is, soft-edged, and run on from tile to tile and from one survey into the next.
- Spot depths in metres; where the water is shallow and closely surveyed the tenths follow, small and low, as on
  a chart (`7` with a small `6` is 7.6 m). What dries at low water is sand-coloured.
- The topo map's kilometre grid goes on across the sea, thin and even.
- Where nothing has depths, nothing is drawn: the bare map, off the topo pack, so keep that one on the card.
- "Not for navigation" stays on the screen while the sea floor is the map.

**Light and dark.** The same tiles can be shown in other colours: black water, bright blue lines, the shallows
blue, the land dark and the names white, as on a plotter. Water that has no depths (past the map's edge, or up a
harbour nobody has surveyed) is dark grey there, not black: black is deep water that was measured. `colours.txt`,
beside the tiles, says what each colour becomes, and the T-Deck (the layer key goes on from "Sea floor" to "Sea
floor: Dark"), the T-Display P4 and the Pi (their layer menus) offer both.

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

**Update the T-Deck's firmware before you put this pack on its card.** The firmware that knows this pack is the one
whose layer key goes on from "Sea floor" to "Sea floor: Dark" (from the afternoon of 24 December 2026). An older one
has no dark colours and shows the topo map at the closest zoom wherever the sea floor has no tile there; one from
before 24 December doesn't know of `names.txt` either and shows none of these names. A pack from before then has its
names in its tiles, a bit ragged, and still shows as it did.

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

`maps/sea/colours.txt` is the sea floor's other colours (`main/tiles.c` reads it): `# colours 1`, what they are called,
then a line for each thing, with tabs between: `sea`, the topo map's own sea colour and what it becomes; `land`, what
the topo map's paper becomes and what its black ink (every other colour of its, by how dark it is); `name`, the names'
letters and what is round them; `water` and `closed`, the names of water and of closed areas; and `c`, one of the sea
floor's own colours as a tile has it (RGB565, four hex digits) and what it becomes. A sea-floor tile's pixels are told
apart by their colour alone, so the builder keeps everything of the topo map's in such a tile off those colours (a
pixel that would have one is a shade to the side of it), and the white round a spot depth is not the paper's white.
The topo pack's own tiles, where they show under the dark sea floor, go by `sea` and `land` only.

`maps/sea/names.txt` is the sea floor's names (`main/names.c` reads it): UTF-8, `# names 1` on its first line, then a
line for each, the most important first, with tabs between: latitude, longitude, kind, rank (0 to 2), the first and the
last zoom it is shown at, the name (`|` where a long one goes on in a new line). Kinds: `p` a rock, reef or pinnacle,
`w` water, `a` an island, point, beach or town, `x` an area closed to fishing. `W` and `A` are names the topo map has in
its picture too, at the zooms where they're too small to read there (a screen with very small pixels, like the T-Display
P4's, shows them a zoom further in as well). After `w` or `a` may come where the topo map had the name, a side and a
latitude and longitude, as in `a<-36.993500,175.901000`: `<` it ends there, `>` it starts there, `^` it stands on it, `v`
it hangs from it, `o` its middle is there. It is written there while that is on the screen, else as far off on the other
side of its place, or, a big island's, over it.

## Put the 3D sea floor on the card (the T-Display P4 only)

It is ready made: nothing to build. It covers what Tropo Pi's 3D page does, the coast from Cape Colville to White Island
and the sea to some 200 km out, and takes 380 MB of the card.

1. On GitHub open this repository's **map-3d** branch: **Code**, **Download ZIP**.
2. Unzip it, and copy its `maps` folder to the card. It goes in beside the maps already there: `maps/sea3d/` with
   `squares.ix`, eight files `squares-1.bin` to `squares-8.bin`, `scene.bin` and `info.txt`.
3. Put the card in, open **GPS and maps** > **Map**, press the layers button and choose **Sea floor in 3D**.

A square that got damaged on the way to the card is left out, and a coarser one shows in its place. `tools/sea3d/` has
what made it, for when the Pi's map has grown.

## Licence

Topo50 and Topo250 are Toitu Te Whenua LINZ's, CC BY 4.0; the map screen shows "LINZ CC BY 4.0". The aerial
imagery isn't LINZ's own copyright: it is open data LINZ publishes under CC BY 4.0, credited as LINZ asks, "Sourced
from LINZ. CC BY 4.0", which the map shows over the photos. Topo50 is a 1:50,000 map: carry a printed map and a
compass in the hills.

The sea floor's depths are LINZ's (its hydrographic surveys, charts and coastal LiDAR, CC BY 4.0), NIWA's (the Hauraki
Gulf grid, Mackay 2025, CC BY 4.0; the Bay of Plenty grid, Lamarche et al. 2018, NIWA chart 109) and GMRT's (Ryan et al.
2009, CC BY 4.0; the areas closed to fishing are the Department of Conservation's, CC
BY 4.0; NIWA's grids come with NIWA's own terms, so read them before passing a pack on); its names are the NZ
Gazetteer's (LINZ, CC BY 4.0) and local knowledge. The map shows "LINZ, DOC CC BY 4.0; NIWA" and "Not for navigation".
Carry the chart.
