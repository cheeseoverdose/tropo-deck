# The 3D sea floor for the T-Display P4's card

This branch holds only a map, no program: the one Tropo P4 draws under **GPS and maps** > **Map** > layers > **Sea floor
in 3D** (`docs/t-display-p4.md` on the `t-display-p4` branch).

**Not for navigation.**

## Put it on the card

1. **Code** (the green button) > **Download ZIP**: 380 MB.
2. Unzip it and copy the `maps` folder to the microSD card. It goes in beside the maps that are there already, and nothing
   on the card is written over: the map is `maps/sea3d/`.
3. Put the card in the P4.

## What is in it

`maps/sea3d/` is Tropo Pi's map from the Hauraki Gulf to White Island and Cape Runaway (the `map-3d` branch of `tropo-pi`,
commit 512f66d of 25 December 2026, whose README says what is surveyed and what is an estimate), made into squares a P4
can draw by `tools/sea3d/` on the `t-display-p4` branch. Nothing is added to it. The walking tracks aren't in it, and land
over 600 m is drawn lower than it is.

| File | What it is |
|---|---|
| `squares.ix` | which square is where |
| `squares-1.bin` to `squares-8.bin` | 38,477 squares of 128 x 128 cells, in thirteen sizes of cell from 1 m to 4096 m |
| `scene.bin` | the names, soundings, shore, the reserve's edge, the places to go to, which survey is where, and Tauranga's highs and lows to the end of 2031 |
| `info.txt` | what the map is called |

## Where it comes from, and the licenses

| What | Source | License |
|---|---|---|
| Surveyed depths | Toitū Te Whenua Land Information New Zealand (LINZ): Bay of Plenty multibeam survey HS39, 2012, Coromandel multibeam survey HS71, 2020, and Bay of Plenty multibeam survey HS79, 2024-25, a depth every 2 m each; Auckland Explosives Dumping Ground multibeam survey, 2008, a depth every 5 m; Shipping Lane 1 multibeam surveys HS6 and HS15, 1999 to 2004, a depth every 20 m | CC BY 4.0 |
| The sea between the surveys (kind 6), and the land where the 8 m model has no sheet here (Auckland, Great Barrier, Whakatāne) | NIWA: the Bay of Plenty 25 m bathymetry model (Lamarche, G., Guntz, M., Mackay, K., Pallentin, A., and Mackay, E., 2018. Bay of Plenty. NIWA Miscellaneous Chart Series 109) and the Hauraki Gulf 20 m grid (the file `Hauraki_topobathy_DEM`) | **Not CC BY**: see below |
| Great Mercury's sea floor and shore (kind 2 there) | LINZ: Great Mercury Island Bathymetric LiDAR 2.5m Depth Model (2013) | CC BY 4.0 |
| The islands' heights (the Mercury Islands, Cuvier, Slipper, Shoe, Castle, the Aldermen; White Island, Motiti, Motunau) and the strip of coast by Opoutere | LINZ: New Zealand LiDAR 1m DEM (its Waikato survey of 2021 and its Bay of Plenty survey of 2019 to 2022) | CC BY 4.0 |
| Ships' sonar further out (kind 10), and the ocean grid between the ships (kind 11) | GMRT, the Global Multi-Resolution Topography synthesis, version 4.5.1 (Ryan, W. B. F., et al., 2009. Global Multi-Resolution Topography synthesis. Geochemistry, Geophysics, Geosystems 10, Q03014); GEBCO's grid is in it | CC BY 4.0 |
| Mayor Island's heights and bush | LINZ: its laser (LiDAR) survey's 1 m ground and surface models | CC BY 4.0 |
| The rest of the land | LINZ: the New Zealand Contour-Interpolated 8 m DEM | CC BY 4.0 |
| Names, rocks, tracks, coastline, lakes, islets | LINZ: Topo50 map data and the New Zealand Gazetteer | CC BY 4.0 |
| The marine reserve | Department of Conservation Te Papa Atawhai | CC BY 4.0 |
| The tide | Worked out from LINZ's tide table for Tauranga, 2027 | CC BY 4.0 |
| The positions of a few reefs and dive sites | Wikivoyage: Mayor Island | CC BY-SA 4.0 |
| The Aldermen's reefs and dive spots | Names, places and a few depths read by hand off a hand-drawn dive sites map; Stingray Rock's depth from dive guides | Facts only: the map itself isn't here |

Sourced from the LINZ Data Service and licensed by Toitū Te Whenua Land Information New Zealand for re-use under the
Creative Commons Attribution 4.0 International licence. Crown Copyright: Department of Conservation Te Papa Atawhai.

**NIWA's grids are under NIWA's own terms, not CC BY.** Content, datasets and imagery provided by NIWA. NIWA marks both
grids "not to be used for navigation". Its catalogue says of the Hauraki Gulf grid that, if distributed, it must be under
the NIWA Open Data Licence BY-NN-NC-SA 1.0: credit NIWA, no commercial use, and pass it on under the same licence. Where
the Bay of Plenty grid is served no licence is stated beyond the navigation warning; it is treated the same here. So the
cells of kind 6 in the squares, and the rough land outside LINZ's 8 m sheets, are for your own use and not for sale, and
whoever passes this map on passes those terms on with it. Everything else in the map stays CC BY 4.0 (the dive sites'
positions CC BY-SA 4.0).

Changed from the originals: as `tropo-pi`'s README says, and then cut into smaller squares with the light on them worked
out, heights kept to a centimetre down to 273 m, to 20 cm under that and to 5 cm on the land. Neither LINZ, DOC nor NIWA
endorses this map.
