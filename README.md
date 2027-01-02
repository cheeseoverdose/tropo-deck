<!-- SPDX-License-Identifier: MIT -->
<!-- Copyright (c) 2026 The Kerchunk Deck Authors -->
<!-- Copyright (c) 2026 The Tropo Deck Authors -->
# Tropo Deck, Tropo Beam and Tropo P4

Ham radio and maps firmware for LilyGO's SX1262 radios, the third part of **Tropo**:

| Part | What it is |
|---|---|
| [Tropo](https://github.com/cheeseoverdose/tropo) | Firmware for the Baofeng DM-32UV |
| [Tropo Pi](https://github.com/cheeseoverdose/tropo-pi) | A Raspberry Pi beside the DM-32UV, run from a phone, an iPad or a computer |
| **Tropo Deck** (this) | The LilyGO T-Deck and T-Deck Plus (433 MHz): full Topo50 maps of the North and South Islands, LINZ's aerial photos and a sea-floor map of the east Coromandel, navigation, APRS messages, voice memos, stations and weather |
| **Tropo Beam** (this, its other builds) | The LilyGO T-Beam 1W (433 MHz): the same link, messages, stations and navigation on its small screen and two buttons, with a breadcrumb map (`docs/tbeam-1w.md`). And the T-Beam Supreme (868/915 MHz, u-blox GPS), by itself or as the radio of a tablet with [Tropo Tab](https://github.com/cheeseoverdose/tropo-tab) over USB (`docs/tbeam-supreme.md`) |
| **Tropo P4** (this, another build) | The LilyGO T-Display P4 (TFT screen, SX1262, 400-520 MHz): all of Tropo Deck on a 4-inch touch screen, with a camera whose photos go on the map and to other stations, a compass, a CW tone and an iambic keyer. It starts on a choice of apps: everything in one, or one each for the radio inside, for GPS and maps, and for a DM-32UV on its USB socket: messages, slow scan TV both ways, voice on FM, its GPS, waypoints and beacon, its track kept by the day, the satellites it follows, packet radio with it as the modem (a terminal, a mailbox, the APRS stations it hears, voice memos), messages, photos and files as DMR data and over the 70 cm link, email through a home station, its codeplug, backed up and changed on the P4, a newer Tropo put on it, also when it doesn't start any more, and its contour map loaded. Held sideways every screen turns, and with LilyGO's keyboard board on it all of them work from the keys (`docs/t-display-p4.md`) |

All of them but the T-Beam Supreme, which is on another band and talks to its own kind, share one 70 cm channel. A short **speed header** opens every transmission and says how fast the
sender's radio can go, and the receiving radio picks the speed for the next one. So each pair runs as fast as both
radios and the signal allow, and drops back on its own when it fades: a DM-32UV has one speed (1 kbit/s through its
FM audio path), two LilyGO radios go from LoRa at 0.3 kbit/s up to 15 kbit/s. Messages and files sent from a Tropo
Pi through a DM-32UV arrive here: a message in the Messages list, a file in `inbox/` on the card (in the radio's own
flash without a card).

It grew from Kerchunk Deck (github.com/cheeseoverdose/kerchunk-deck, MIT) and speaks the same air protocol.

**Status: not yet run on a T-Deck, a T-Beam or a T-Display P4.** The radio link, the modem for the DM-32UV's level,
the map reader and the handling of what comes over the link pass their tests on a computer, where all the boards'
programs also build and every screen has been drawn. Their firmware builds for the ESP32-S3 and the ESP32-P4 with
ESP-IDF v5.5.7 without a warning, which `.github/workflows/build.yml` checks on every push.

## What it does

| | |
|---|---|
| Maps | LINZ Topo50 and Topo250 for the North and South Islands (or one) from the microSD card (`docs/maps.md`), and LINZ's aerial photos to switch to; a sea-floor layer for the east Coromandel and its islands (depth contours, spot depths and names from open survey data; not for navigation); track, waypoints, the way to go, where you are, crosshair panning, scale bar |
| Navigation | the DM-32UV's engine: Record tracks (on at every start, after a reliable lock), track spacing, waypoints (mark, mark at the crosshair, rename, delete, nearest first), courses (make, follow, reverse), Back to start, TracBack, pointer, trip computer with sunrise and sunset, true or magnetic north |
| Messages | APRS messages to and from DM-32UVs and T-Decks: numbers, acks, three retries, inbox and threads, typed on the keyboard. **Send to everyone** in the same list writes one for every T-Deck, T-Beam and P4 in range (`docs/air-link.md`) |
| Voice memos (T-Deck, T-Display P4) | hold the trackball down, or the button on the P4's screen, and talk: up to 30 s of speech goes to a station over the link as a small Codec2 file, and a radio with a speaker plays the one it gets (`docs/voice.md`). Store and forward, not a live channel; a T-Beam or a Tropo Pi keeps a memo as a file. The microphones and the speakers have not been tried on a real radio yet |
| Photos (T-Display P4) | taken with the board's camera, with the time, the place and the callsign in the file; on the map, in the message threads, and sent to any station as an ordinary file, packed small enough for the link; other stations' JPEG files shown the same way (`docs/t-display-p4.md`). The camera hasn't been tried on a real board yet |
| Slow scan TV (T-Display P4) | a photo sent as Martin 1, Scottie 1, PD 90 or Robot 36 for a receiver on upper sideband with an SSTV program; sending only. With a DM-32UV on the USB socket, on FM, both ways, in color, in eleven modes. The tones pass their tests on a computer, not yet on a radio |
| Stations | everyone heard with distance and bearing, the heard map, go to a station, message it or send it a voice memo; DM-32UVs marked as shared-level only |
| Weather | the APRS weather stations heard, the nearest within 30 km (a Tropo Pi's Kestrel among them), on Home and the Weather page |
| Kestrel (T-Deck, T-Display P4) | a Kestrel DROP read over Bluetooth every 15 s (`docs/bluetooth.md`) as the radio's own weather, and in its position beacon when you turn that on |
| Wi-Fi (T-Display P4) | off, on a network that is there already (its password typed once and kept, eight networks), or a hotspot for the phone app; one at a time, chosen on one page (`docs/t-display-p4.md`). Not yet run on the board |
| Tropo Chat (T-Display P4) | a board of messages and photos that every Tropo device on the same Wi-Fi shares, a Tropo Pi and a tablet with it: no radio, no internet, nothing on the air (`docs/chat.md`). Tested between programs on a computer, not yet on the board |
| Tides (T-Display P4) | high and low water at the port nearest to where the GPS says you are, or at any of 192 places round New Zealand: now, today and on any other day, worked out on the radio with no network, from LINZ's tables; not for navigation (`docs/t-display-p4.md`) |
| Star fix (T-Display P4) | where you are by the stars, with no GPS: it lies on its back, photographs them with its own camera, names them, and works the place out from which one is straight overhead by its tilt sensor and the time; within about a kilometre in made-up nights, not yet tried under a real sky. A DS3231 clock plugged into one of its side sockets keeps the time for it away from Wi-Fi (`docs/t-display-p4.md`) |
| Phone app | the radio's own Wi-Fi and page (`docs/companion.md`): send a file or a message to a station from a phone, tablet or computer, watch it go, fetch the files that came; a file's size is fitted to the station (14 KB to a DM-32UV, up to 255 KB between LilyGO radios) and its time on the air is 2 min 30 s at most |
| USB (T-Beam Supreme, T-Display P4) | a tablet with Tropo Tab, or a Tropo Pi, on the USB cable runs through it: the GPS track, APRS, messages, photos and files of up to some 200 KB, mail, packet radio, and its settings (`docs/cable.md`) |
| CW | real Morse on 70 cm (`docs/cw.md`): the carrier keyed from a key on a pin, the keyboard or the phone page; a carrier heard by its strength, decoded to text and played as a tone by the phone page and the P4's own speaker. No key jack on these boards: the key goes on IO17 (T-Beam), across the trackball switch (T-Deck) or on the expansion header (P4, which has an iambic keyer for paddles). Not yet on a radio |
| WSPR beacon | sends WSPR on 432.3015 MHz (`docs/wspr.md`): callsign, locator and power, on a schedule or one at a time, with a drift correction; sending only, a receiver with WSJT-X decodes it. Checked against the reference decoder on a computer, not yet on a radio |
| From the link | a text from another station's computer in the Messages list; a file checked (CRC-32) and kept in `inbox/` on the card, or in the radio's flash without one |
| Radio | the speed header and automatic levels from LoRa SF9 (0.3 kbit/s) to 15 kbit/s FSK; the shared 1 kbit/s level for DM-32UVs; listen before talk; nothing keyed over 2 min 30 s; frequency, power, calling level, fastest level, frequency trim, position beacons |
| Other | night colours, keyboard light, battery, GPS auto-detect (u-blox M10 or L76K on the Plus); on the P4 a page that measures what the battery gives and how long it lasts, and everything nothing is using turned off |

Not yet: picking a file to send on the radio's own screen (the phone app sends them; the P4 has its photos there), mail
with the radio inside (the P4 has it through a DM-32UV), the elevation page, CW's tone from the T-Deck's own speaker,
live voice, voice on the phone page (which is what would give the T-Beam voice), SSTV from the T-Deck and the T-Beam.
DMR and FM voice can't be done with these boards' own radio, nor can SSTV be received: the chip doesn't do FM audio,
and gives no sound of what it hears.

## Flash it (Windows, Chrome or Edge)

GitHub builds every push: the newest image is in the repository's **Actions** tab, **Build firmware**, the newest
run, download **tropo-deck-firmware** (a zip, signed in to GitHub). `tropo-deck.bin` in it is the one to flash.
For the T-Beam 1W it's **tropo-beam-firmware** and `tropo-beam.bin`, flashed the same way
(`docs/tbeam-1w.md`); for the T-Beam Supreme **tropo-supreme-firmware** and `tropo-supreme.bin`
(`docs/tbeam-supreme.md`). For the T-Display P4 it's `tropo-p4.bin` in the release
[Tropo P4](https://github.com/cheeseoverdose/tropo-deck/releases/tag/p4), or a tablet with Tropo Tab puts it on:
`docs/t-display-p4.md` says how, by which socket and which buttons.

1. Plug the T-Deck into the PC by USB-C.
2. Open https://espressif.github.io/esptool-js/ and press **Connect**; pick the T-Deck's port (USB JTAG/serial
   debug unit). If it doesn't appear, hold the trackball pressed in while you plug the cable in (or press the reset
   button on the side), then let go and connect again.
3. Flash address `0x0`, file `tropo-deck.bin`, **Program**. Then press reset.

This replaces whatever firmware is on it; LilyGO's or Meshtastic can always be flashed back.

## First steps

1. **Radio > Callsign**: type yours (it's stored on the T-Deck only), and an SSID if you like.
2. **Radio > Board**: 433 MHz for the new T-Deck. Set the other one to its band: it then works on 70 cm only at
   -9 dBm for bench tests (the status bar says BENCH).
3. **Radio > Frequency**: the channel the DM-32UVs use for the T-Deck (432.650 MHz until you choose).
4. Put the map pack on the card (`docs/maps.md`).

Keys: the trackball moves, pressing it is OK, holding it (or `$`) opens a screen's menu; Enter is OK and Backspace
goes back. On Home, `m`, `n`, `t` and `v` open the map, navigation, messages and voice; on the Voice screen the
trackball held down is the talk key. Map: `i` / `o` zoom, `c` or Space comes back to you, `g` goes to the crosshair, `h` the heard map, `a`
topo, aerial photos or the sea floor, Enter marks a waypoint. Numbers without the Sym key: `w e r s d f z x c` are 1 to 9 and Space is 0.

## Build it

ESP-IDF 5.5 (`idf.py build`; `idf.py merge-bin` makes the one-file image). The T-Beam 1W build puts its own
defaults on top, in a build folder of its own (the T-Beam Supreme's the same way: `docs/tbeam-supreme.md`):

```
idf.py -B build-tbeam1w -D SDKCONFIG=build-tbeam1w/sdkconfig \
       -D "SDKCONFIG_DEFAULTS=sdkconfig.defaults;sdkconfig.defaults.tbeam1w" build merge-bin
```

The T-Display P4 has another chip, so its build has its own defaults and nothing of the others':

```
idf.py -B build-tdp4 -D IDF_TARGET=esp32p4 -D SDKCONFIG=build-tdp4/sdkconfig \
       -D SDKCONFIG_DEFAULTS=sdkconfig.defaults.tdp4 build merge-bin
```

The radio link's, the modem's, the map reader's, the inbox's and the voice memos' tests and the screen drawings run on a PC: `make -C host test`,
`make -C host shots` (the T-Deck's; needs zlib and Pillow), `make -C host tbeam-shots` (the T-Beam's, by pressing
its buttons), `make -C host supreme-shots` (the Supreme's) and `make -C host p4-shots` (the T-Display P4's, worked with
a finger). `make -C host build/cable-sim build/cable-sim-p4` makes the T-Beam Supreme and the T-Display P4 programs with a
serial port and a pretend air, which Tropo Pi's tests run two of (`docs/cable.md`; the first takes cJSON from ESP-IDF: `IDF_PATH`).
With Codec2's own `c2enc` and `c2dec` built somewhere, `CODEC2_TOOLS=<their folder> make -C host test`
also checks the voice memos' files against them. One of the tests (`host/test_random.c`) gives everything that takes
bytes from outside (the link, APRS, the GPS, Bluetooth, memos, map tiles) wrong ones by the thousand, another puts
fingers and keys at random all over the T-Display P4's screens (`p4-sim --shake`, `--shake-keys`), and `make -C host san` runs all of them again under the compiler's checks for misused memory and undefined behavior.
GitHub does the same for every push and pull request (`.github/workflows/build.yml`): the host tests, twice,
and the T-Beams' screens, then each board's firmware with ESP-IDF v5.5.7 and no compiler warnings, then each image
and its parts with their SHA-256 sums. It also runs the map builder's own tests
(`tools/mappack/test_build_mappack.py`: the script against a pretend LINZ; `test_sea.py` and `test_sea_print.py`: the
sea-floor map against a made-up coast, and the names printed on a made-up map) on Windows and Linux.

| Folder | |
|---|---|
| `main/` | the firmware: the T-Deck's hardware (`hw_tdeck.c`), SX1262 and the radio task for every board (`radio.c`), what comes over the link (`aprs_svc.c`, `inbox.c`), services, screens |
| `main/tbeam/` | the T-Beams' hardware (`hw_tbeam1w.c`, `hw_supreme.c`), OLED drawing, screens, settings and Wi-Fi page |
| `main/p4/` | the T-Display P4's hardware, touch screens, map, camera and photos, slow scan TV, compass and keyer |
| `components/tlink/` | the link: frames, speed header, Reed-Solomon, the state machine, the shared level's audio modem (for the DM-32UV too) |
| `components/tnb/` | the DM-32UV firmware's navigation, APRS, NMEA and weather modules, unchanged (`NOTICE.md` says from where) |
| `components/tjpgd/` | ChaN's TJpgDec, which decodes the aerial photo tiles |
| `components/codec2/` | David Rowe's Codec2, the speech codec of the voice memos, unchanged (its `README.md` says from where; LGPL 2.1) |
| `components_p4/` | Espressif's ESP-Hosted, for the T-Display P4's Wi-Fi and Bluetooth chip, its USB serial drivers, and what packs photos and files, from libwebp and zlib (its `README.md` says from where; Apache-2.0, BSD-3-Clause, Zlib) |
| `browser/` | the T-Display P4's web browser: NetSurf, its libraries and what ties them to the P4, a program of its own (its `README.md` says from where and what was changed; GPL 2) |
| `tools/mappack/` | the map pack builder |
| `tools/p4assets/` | makes the T-Display P4's letters and icons |
| `tools/tides.py` | works the waves of each port's tide out of LINZ's tide tables |
| `tools/stars.py` | packs the stars and the maps of how gravity leans that Star fix has in it |
| `docs/` | the air protocol, the USB cable, maps, the T-Beams, the T-Display P4 |
| `host/` | tests and the screen simulator |

MIT licence (`LICENSE`); fonts and map data under their own (`LICENSES/`). Codec2 in `components/codec2/` is under the
LGPL 2.1 and its FFT under a BSD licence (`components/codec2/README.md`): a firmware image for the T-Deck or the
T-Display P4 contains it. The P4's has Espressif's ESP-Hosted (`components_p4/`), the start-up tables of the TFT and the
camera (`main/p4/hi8561_init.inc`, `main/p4/ov2710_init.inc`, `main/p4/ov2710_full.inc`) and the numbers for the camera's colors
(`main/p4/camtune.c`) in it as well, all Apache-2.0, and libwebp (BSD-3-Clause) and zlib (Zlib), whose copyright notices
are in `components_p4/webp/COPYING` and `components_p4/zlib/LICENSE`. The small program that it gives a DM-32UV to write
its memory with (`main/dm32_stub.h`) is RadioFoundry's, MIT as well. Its tides (`main/p4/tidedata.inc`) contain data
sourced from Toitū Te Whenua Land Information New Zealand's tide tables and Nautical Almanac, licensed for reuse under
CC BY 4.0 and worked up; so are the maps of how gravity leans in New Zealand that its Star fix has (`main/p4/star_data.inc`), from
Toitū Te Whenua Land Information New Zealand's NZGeoid2016, licensed for reuse under CC BY 4.0. The stars beside them are from the Yale Bright Star Catalogue (Hoffleit and
Warren, 5th edition), by way of YaleBrightStarCatalog (MIT, Bretton Wade). The P4's image also carries a second program beside the firmware, the web browser's engine in
`browser/`, which is under the GNU GPL 2 (`browser/COPYING`): its whole source is there.
