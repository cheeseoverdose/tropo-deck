<!-- SPDX-License-Identifier: MIT -->
<!-- Copyright (c) 2026 The Kerchunk Deck Authors -->
# Maps on the T-Deck: topo and aerial photos

The map draws LINZ's Topo50 maps (zoom 13 to 15, about 3.8 m a pixel at the closest) and Topo250 (zoom 8 to 12) for the
North and South Islands (Stewart Island included) from the microSD card. Zooming in past 15 magnifies the Topo50 tiles
once more. With the aerial pack on the card too, **A** on the map switches between the topo map and LINZ's aerial photos (the
bar along the bottom says so, and Settings > Map shows does the same); where a photo is missing the topo map shows instead. The T-Deck
remembers which. Round New Zealand, and
further out than those go, it has the whole world, if that is on the card: [below](#the-whole-world).

How close in it goes: to 100 m in the scale. On the aerial photos it goes on to 50 m, and to 20 m, wherever the card has photos that are
that sharp (zoom 17 and 18: [below](#closer-photos-of-the-towns)). On the topo map it doesn't: picking that while closer in steps back out to 100 m.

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
  so sea with no map is skipped. Where Topo50 takes over (zoom 13) it looks at every tile of the islands' outline
  instead, about 17,000 more for both islands: an island or a rock in the ocean that the zoomed-out map (Topo250)
  leaves out is on Topo50 all the same, and is found. (It asks for the tile farthest out first; if LINZ won't
  answer for that one, the run says so and looks only under Topo250's tiles, as versions before 4 did.)
- It asks LINZ for no more than 8 tiles a second (`--rate`), with several on their way at once (`--workers`, 8), so
  a slow tile doesn't hold the others up. LINZ's servers keep a tile ready only once someone has asked for it, so
  seldom-viewed back country comes slower than the towns. Both islands are roughly half a million tiles, about a
  day, and the North Island alone most of a night. LINZ gives no figure for this service's limit and calls it best
  suited to small and medium use: 8 a second is this script's choice, not LINZ's, so raise it with care.
- Downloaded tiles are kept in `~/.tdeck-tiles` (`--cache`; about 20 GB for both islands), so a rebuild only
  fetches what isn't there, and a North Island pack built first is reused when you build both.
- Expect roughly 8 to 10 GB on the card for both islands (3 to 4 GB for the North Island): a 16 GB card holds it, a
  32 GB one leaves room. FAT32 or exFAT will do, so a new card of any size goes in as it is.
- `--bbox 175.4,-39.4,175.9,-39.0` builds only part of the island (a quick test, or one trip's area).
- It packs and writes one block of tiles at a time, so it needs little memory.

## The card in the T-Deck

- Put the card in with the T-Deck on or off: it looks for one every few seconds, and says so when it has found the maps. (What else is kept
  on the card, messages, voice memos and files, goes there from the next start on.)
- **Settings > Storage** says how it stands. **microSD card**: how much is free, or what is wrong with it: none in it, NTFS, not formatted,
  damaged. **Map pack** and **Aerial photos**: when each was made, or which folder is missing.
- The maps belong in `maps/topo` and `maps/aerial`, at the top of the card. A folder that was copied a level too high or too low, or into
  another folder, is found too.
- A card that doesn't take the full speed (20 MHz) is run slower, down to 0.8 MHz: the map is slow to draw then. Another card is the
  answer.

## Names large enough to read

Topo50 is drawn for paper. On the T-Deck's screen its words can be read where the scale says 500 m and closer, and Topo250's at 2 km; at 1 km, and
from 5 km out, they are too small, and the aerial photos have none at all. There the T-Deck writes the names itself, in its own letters: towns,
hills and ranges (brown), rivers, streams, lakes and bays (blue), points, islands and beaches, huts (red, with a mark where they are) and parks
(green). The more you zoom in, the more there are.

1. Download [names.tnm](https://github.com/cheeseoverdose/tropo-deck/releases/latest/download/names.tnm) (2 MB).
2. Copy it into the folder `maps` on the card, beside `topo`. The map builder (version 10 and on) does both by itself.

**E** in the map's menu hides them and shows them again, and so does **Settings > Place names**, which also says whether the file has been found.
There are 109,000 in it, for the whole country. Where they come from, and how to make it: `tools/names/make_names.py`.

The topo map's own words are made darker as it is drawn, and the shade of the hills lighter: that needs nothing on the card. Where the scale says
1 km the map is half the size that it is meant to be seen at, and its contour lines lie too close for this screen: they are fainter there, and the
finest of them are left out. Streams, tracks, roads and words are as strong as anywhere, and a zoom further in has all of it. Streams are blue on
a topo map from map builder 10 or later; on one from before, most of those in the hills are as dark as a contour line. The same command as for the
topo maps makes them again from what is kept on the PC: it downloads nothing, and should take an ordinary PC an hour or two.

## By night

**D** on the map makes it dark, and light again: black paper with light lines and names, the sea and the bush with a little of their blue and green,
and the photos less than half as light as they are. It is the same switch as **Settings > Night colors**, so all else on the T-Deck is red on black with
it, and it stays as you leave it.

There is nothing to build or to copy for it: the squares on the card are made dark as they are read. So just after D the map takes as long to
appear as it does after a jump to another place. How bright the screen's own light is, is another setting (**Settings > Brightness**): turn that down too.

## The whole world

Every country, with its land in the colours satellites see it in, its coast, its lakes and its borders, from the whole globe down to where a
dot is a kilometre, and New Zealand to where it is 120 m. No names and no roads.

1. Download [tropo-world-map.zip](https://github.com/cheeseoverdose/tropo-deck/releases/latest/download/tropo-world-map.zip) (38 MB).
2. Unzip it, and copy the folder `world` into the folder `maps` on the card, beside `topo` and `aerial`. With none of those on it, make the
   folder `maps`: the world works by itself as well.

`o` on the map then zooms out until all of it is in sight, and the ball goes round it. Settings > **World map** says whether the T-Deck has
found it. The same folder is for a T-Display P4's card too. Where it comes from, and how to make it: `tools/world`.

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

Build the topo maps first: the photos keep to where the finished topo map has something. LINZ's imagery covers the
sea around the islands as well as the land, and the sea is most of the tiles inside the islands' outlines (three in
four for the North Island). The topo pack has a tile wherever Topo50 draws anything, so its tiles at zoom 13 (3.8 km
squares) are the land, the coast, the islands, and the rocks, reefs and whatever else is marked in the water; the
photos are fetched under those, at every zoom, and open ocean with nothing on the map is left out. (Where Topo50's
grid lines run over the sea of a map sheet, that sea counts as map and its photos are kept too.) `--with-sea` takes
the photos for the whole outline all the same.

The topo map it goes by is the one on the card in `--out`, or, where that has none, the topo tiles that are kept on
this computer: so a card can have the photos alone. It has to be a finished one (the run said Done) for the islands
the photos are of. Without either, a whole-island photo run says so and doesn't start, since half a topo map would
quietly make half a photo map. A topo map made by a builder before version 4 may lack an island or rock that Topo250
leaves out: the photo run says so, and running the topo command again first finds them (it asks LINZ only for the
tiles not looked at before).

The photos come from LINZ Basemaps, with a Basemaps API key (free; a different key from the topo one). A standard
key needs no sign-up: open basemaps.linz.govt.nz, and the key is the `api=` part of any tile link it gives you (the
script takes the whole link too). It lasts 90 days, then the site gives you a new one. A developer key (ask
basemaps@linz.govt.nz) doesn't expire and has no monthly limit.

```
python3 tools/mappack/build_mappack.py --aerial --out E:\
```

- The pack goes in `maps/aerial/`, beside the topo maps, with the same islands (`--islands`) and zooms (8 to 15).
- A standard key allows 1,000 tiles a minute and 1,000,000 a month. The script asks for no more than 12 a second
  (`--rate`), 720 a minute. Both islands to zoom 15 are roughly 450,000 tiles, about 11 hours, so they fit a
  month. It stops once LINZ has been asked 950,000 times in the calendar month (`--max-fetch`, 0 for no limit with
  a developer key): the count is kept beside the downloaded tiles (`basemaps-asked.txt`) and holds over every run
  from this computer, so starting it again the same month asks for nothing more. Run it again the next month and
  it carries on (for the count a month begins when it has in UTC as well: in New Zealand, the afternoon of the
  1st). One photo download at a time: both limits are the key's.
- Expect roughly 8 GB on the card for both islands (about 3 GB for the North Island): with the topo maps, a 32 GB
  card. The tiles are JPEG (`--quality`, 75 by default); downloaded ones are kept in `~/.tdeck-tiles`
  (roughly 10 GB more).
- Zoom 16 (about 1.9 m a pixel) is roughly four times zoom 15's tiles and space: `--max-zoom 16`. The North
  Island's zoom 16 alone is somewhere between 500,000 and 800,000 tiles (12 to 19 hours, 10 GB or so), depending on
  how much sea the topo map's tiles take in; both islands take two months on a standard key. Each zoom's first
  line says how many tiles it is before any are fetched. Where the card has no photo at that zoom the T-Deck magnifies the
  one from the zoom before, so zoom 16 can be of a part of the country: of the cities and 5 km round them (the next heading), or of a
  box of your own with `--aerial --min-zoom 16 --max-zoom 16 --bbox 175.4,-37.3,176.0,-36.4`.
- A zoom is made in a folder named `<zoom>.part`, which the T-Deck doesn't look in, and gets its name when it's
  all there (the topo maps' too). So a run that stops partway, as a photo run does at the month's allowance,
  leaves a card that works: the T-Deck finds whole zooms only and enlarges the closest one it has. If a folder
  can't be renamed (something has it open), the run says so, and running it again names it.

## Closer photos of the towns

The cities, Cambridge, Huntly and Ngaruawahia, and 5 km round them, close up; what is on the card already stays:

```
python3 tools/mappack/build_mappack.py --tab --min-zoom 16 --out E:\
```

That is zooms 16 and 17 in all of those places, and 18 in and round Hamilton: 194,000 photos, about four and a half hours and 4 GB. With
`--max-zoom 17` it leaves Hamilton's 18 out (3.3 GB); with `--max-zoom 18` it has 18 everywhere (13 GB in all, most of a day). The table
under the next heading has what each of them takes. The T-Deck zooms in as far as the card has a photo for the spot under the crosshair, and says
"No closer photos here" where it hasn't.

## A card for Tropo Tab

[Tropo Tab](https://github.com/cheeseoverdose/tropo-tab#a-memory-card-for-the-biggest-maps) can have a card of its own that stays in
the tablet's slot. The topo maps are in the app already, so that card needs only the photos:

```
python3 tools/mappack/build_mappack.py --tab --out E:\
```

They are the North Island's, zooms 8 to 15, as on the T-Deck's card, and what this computer has kept of those isn't
downloaded again. On top of that come two zooms closer, to about a metre a pixel, only in the cities and within 5 km of
them: Whangarei, Auckland, Hamilton, Tauranga, Rotorua, Gisborne, New Plymouth, Napier and Hastings, Whanganui,
Palmerston North, and Wellington with Porirua and the Hutt Valley (Stats NZ's urban areas of 30,000 people or more), and
Cambridge, Huntly and Ngaruawahia. And one closer still in Hamilton and within 5 km of it. How many photos that is, with a standard key's 12 a second:

| Zoom | A pixel is | Photos | About |
| ---- | ---------- | ------ | ----- |
| 16 | 1.9 m | 33,000 | 45 minutes, 0.7 GB |
| 17 | 0.9 m | 128,000 | 3 hours, 2.6 GB |
| 18, in and round Hamilton | 0.5 m | 33,000 | 45 minutes, 0.7 GB |
| 18, in all of those places: `--max-zoom 18` | 0.5 m | 506,000 | 12 hours, 10 GB |

All of it is some 670,000, and fits in one month's allowance. Zoom 19 would be two million more, and doesn't. The last
row can be added later, with the same command and `--max-zoom 18`: what is on the card stays as it is.

The folder `maps/aerial` of a card like that can be copied to a T-Deck's card as it is: it shows all of it.

## How it is stored

`maps/topo/<zoom>/<x/64>_<y/64>.tdp` (and `maps/aerial/...`; `<zoom>.part` while that zoom is being made): each
file holds a block of 64 x 64 Web Mercator tiles, so no file gets near FAT32's 4 GB limit and the card never holds
hundreds of thousands of small files. A file
starts with a 32-byte header: `TDPK`, a version, the zoom, the tiles' format and the block, then (for the builder,
the T-Deck doesn't read them) the builder's mark of a finished block at byte 16, a CRC-32 of everything after the
header at 24 and the number of tiles at 28. The mark is a hash of what the block was made from: the map, how it's
packed and every tile looked at for it; all zeros means a tile wouldn't come and the block isn't finished. Then
4096 entries (offset, length; length 0 for sea), then the tiles, in the entries' order. A topo tile (format 0) is
up to 64 colours (RGB565) and zlib-packed palette indices, which keeps the lines and lettering of a topo map
sharp (water and words have a part of the 64 to themselves, or the browns of a hillside would take them all); a photo tile (format 1) is a baseline JPEG, which the T-Deck decodes with ChaN's TJpgDec
(`components/tjpgd`). `info.txt` in each pack says what it holds and when it was built (its first line is the
Settings row) and carries LINZ's attribution.

`maps/names.tnm` is one file for the whole country: `tools/names/make_names.py` says what is where in it.

## Licence

Topo50 and Topo250 are Toitu Te Whenua LINZ's, CC BY 4.0; the map screen shows "LINZ CC BY 4.0". The names over the maps are from LINZ's New Zealand
Gazetteer and its named rivers, and the huts from the Department of Conservation (Crown Copyright: Department of Conservation Te Papa Atawhai), all
CC BY 4.0: About on the T-Deck says so. The aerial
imagery isn't LINZ's own copyright: it is open data LINZ publishes under CC BY 4.0, credited as LINZ asks, "Sourced
from LINZ. CC BY 4.0", which the map shows over the photos. Topo50 is a 1:50,000 map: carry a printed map and a
compass in the hills.
