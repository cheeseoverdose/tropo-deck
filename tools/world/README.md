# The map of the world

All of Tropo's maps have the whole world under them: the land in the colours satellites see it in, the water, and the countries' borders, with no
names and no roads. Tropo Pi and Tropo Tab draw it from one file of 8 MB, `world.map`, piece by piece (it is in
[tropo-pi](https://github.com/cheeseoverdose/tropo-pi), `pi/maps/world.map`; the comment over `World` in `pi/map.js` says what is where in it). A T-Deck and a
T-Display P4 read it off their card as pictures, like their other maps: `world_pack.py` makes those out of `world.map`.

## For a card

Each release of this repository has them ready: `tropo-world-map.zip`, 38 MB. To make them instead:

```
pip install numpy pillow opencv-python-headless
python3 tools/world/world_pack.py world.map OUT
```

and copy the folder `OUT/world` into `maps` on the card. Zooms 0 to 7 are all of the world (the last without the ice at either end), 8 to 10 New Zealand.

## world.map itself

In an empty folder, with Python and `numpy pillow opencv-python-headless shapely`:

1. `ne/`: from [Natural Earth](https://github.com/nvkelso/natural-earth-vector/tree/master/geojson) the files `ne_10m_land`, `ne_10m_minor_islands`, `ne_10m_lakes`,
   `ne_10m_rivers_lake_centerlines`, `ne_10m_admin_0_boundary_lines_land`, `ne_10m_admin_0_disputed_areas`, `ne_50m_land`, `ne_50m_lakes`,
   `ne_50m_admin_0_boundary_lines_land` and `ne_110m_land`, each `.geojson`.
2. `bm/`: NASA's Blue Marble: Next Generation, 21600 x 10800, of January, February, July and August, as `01.jpg`, `02.jpg`, `07.jpg` and `08.jpg`.
3. `linz.py` fetches New Zealand's coast and larger lakes; then `colour.py`, `vectors.py` and `tiles.py`, in that order.
4. `pack.py world.map vec-full.pickle col-full.pickle`

## Whose it is

Coasts, lakes, rivers and borders: [Natural Earth](https://www.naturalearthdata.com), public domain. New Zealand's coast and larger lakes: sourced from the LINZ Data
Service and licensed by Toitū Te Whenua Land Information New Zealand for re-use under CC BY 4.0. The colour of the land: NASA's Blue Marble: Next Generation (Reto
Stöckli, NASA Earth Observatory). A border is where Natural Earth has it, which is who holds the ground, not who claims it; dashed, it is in dispute.
