<!-- SPDX-License-Identifier: MIT -->
<!-- Copyright (c) 2026 The Kerchunk Deck Authors -->
<!-- Copyright (c) 2026 The Tropo Deck Authors -->
# Modules from the DM-32UV firmware

The folders `navigate/`, `aprs/`, `position/` and `weather/` are unchanged copies of the same files in the DM-32UV
firmware built on RadioFoundry:

- `navigate/navigate.c`, `navigate/navigate.h`, `weather/weather.c` and `weather/weather.h` as they are in Tropo
  (github.com/cheeseoverdose/tropo, `core/navigate` and `core/weather`);
- the rest as in Tramper Nav Basic, which Tropo grew from (github.com/cheeseoverdose/tramper-nav-basic, branch
  `tramper-nav`, commit 90ebfed), where Tropo has them unchanged.

They are MIT licensed; their SPDX and copyright lines stay as they are, and `LICENSE` in this repository carries the
RadioFoundry and Tramper Nav Basic notices.

`shim/` stands in for the parts of RadioFoundry they expect around them: `config.h` (the build switches),
`board.h` (the data flash) and `storage/storage.h` (locking and sector writes). The radios implement them in
`main/tnb_glue.c` on a raw flash partition; the host build implements them in RAM.

To take a fix from Tropo, copy the file over; keep these copies identical so all the radios behave alike.
