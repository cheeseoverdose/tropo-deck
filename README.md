<!-- SPDX-License-Identifier: MIT -->
<!-- Copyright (c) 2026 The Kerchunk Deck Authors -->
<!-- Copyright (c) 2026 The Tropo Deck Authors -->
# Tropo Deck, Tropo Beam and Tropo Relay

Ham radio and maps firmware for LilyGO's SX1262 radios, the third part of **Tropo**:

| Part | What it is |
|---|---|
| [Tropo](https://github.com/cheeseoverdose/tropo) | Firmware for the Baofeng DM-32UV |
| [Tropo Pi](https://github.com/cheeseoverdose/tropo-pi) | A Raspberry Pi beside the DM-32UV, run from a phone, an iPad or a computer |
| **Tropo Deck** (this) | The LilyGO T-Deck and T-Deck Plus, with the 433 MHz radio or the 868/915 MHz one (`docs/t-deck.md`), by themselves or as the radio of a tablet over USB: full Topo50 maps of the North and South Islands and LINZ's aerial photos, navigation, APRS messages, voice memos, stations and weather |
| **Tropo Beam** (this, its other builds) | The LilyGO T-Beam 1W (433 MHz): the same link, messages, stations and navigation on its small screen and two buttons, with a breadcrumb map (`docs/tbeam-1w.md`). And the T-Beam Supreme (868/915 MHz, u-blox GPS), by itself or as the radio of a tablet with [Tropo Tab](https://github.com/cheeseoverdose/tropo-tab) over USB (`docs/tbeam-supreme.md`) |
| **Tropo Relay** (this, its fourth build) | The LilyGO T3-S3 (868/915 MHz) on a high place: T-Decks and T-Beam Supremes that can't hear each other reach each other through it, and it brings a Wi-Fi along for Tropo Chat (`docs/t3-s3-relay.md`) |

All of them share one 70 cm channel, but for the T-Beam Supreme, the relay and a T-Deck with the 868/915 MHz radio: those three are on another band
and talk to each other. A short **speed header** opens every transmission and says how fast the
sender's radio can go, and the receiving radio picks the speed for the next one. So each pair runs as fast as both
radios and the signal allow, and drops back on its own when it fades: a DM-32UV has one speed (1 kbit/s through its
FM audio path), two LilyGO radios go from LoRa at 0.3 kbit/s up to 15 kbit/s. Messages and files sent from a Tropo
Pi through a DM-32UV arrive here: a message in the Messages list, a file in `inbox/` on the card (in the radio's own
flash without a card).

It grew from Kerchunk Deck (github.com/cheeseoverdose/kerchunk-deck, MIT) and speaks the same air protocol.

**Status: the T-Beam Supreme's runs on one since 29 December 2026. Not yet run on a T-Deck, a T-Beam 1W or a T3-S3.** The radio link, the modem for the DM-32UV's level, the map reader
and the handling of what comes over the link pass their tests on a computer, where the boards' programs also build
and every screen has been drawn. All four boards' firmware builds for the ESP32-S3 with ESP-IDF v5.5.7 without a
warning, which `.github/workflows/build.yml` checks on every push.

## What it does

| | |
|---|---|
| Maps | LINZ Topo50 and Topo250 for the North and South Islands (or one) from the microSD card (`docs/maps.md`), and LINZ's aerial photos to switch to; place names in letters that can be read over both; track, waypoints, the way to go, where you are, crosshair panning, scale bar |
| GPS page | the fix, how far off it may be, the satellites in the sky and how strong each is, height, speed, dilution, SouthPAN: on every radio here that has a GPS |
| Navigation | the DM-32UV's engine: Record tracks (on at every start, after a reliable lock), track spacing, waypoints (mark, mark at the crosshair, rename, delete, nearest first), courses (make, follow, reverse), Back to start, TracBack, pointer, trip computer with sunrise and sunset, true or magnetic north |
| Messages | APRS messages to and from DM-32UVs and T-Decks: numbers, acks, three retries, inbox and threads, typed on the keyboard. **Send to everyone** in the same list writes one for every T-Deck, T-Beam and P4 in range (`docs/air-link.md`) |
| Voice memos (T-Deck) | hold the trackball down and talk: up to 30 s of speech goes to a station over the link as a small Codec2 file, and a T-Deck that gets one plays it (`docs/voice.md`). Store and forward, not a live channel; a T-Beam or a Tropo Pi keeps a memo as a file. The microphone and the speaker have not been tried on a real T-Deck yet |
| Stations | everyone heard with distance and bearing, the heard map, go to a station, message it or send it a voice memo; DM-32UVs marked as shared-level only |
| Weather | the APRS weather stations heard, the nearest within 30 km (a Tropo Pi's Kestrel among them), on Home and the Weather page |
| Kestrel (T-Deck) | a Kestrel DROP read over Bluetooth every 15 s (`docs/bluetooth.md`) as the radio's own weather, and in its position beacon when you turn that on |
| Tropo Chat | a board of messages and photos that every Tropo device on the same Wi-Fi shares, a Tropo Pi, a tablet and a T-Display P4 with them: no radio, no internet, nothing on the air (`docs/chat.md`). The T-Beams have its words, and say where there is a photo |
| Wi-Fi | off, or on a network that is there already, for Tropo Chat and for the time where the GPS has none; eight networks are kept |
| Phone app | the radio's own Wi-Fi and page (`docs/companion.md`): send a file or a message to a station from a phone, tablet or computer, watch it go, fetch the files that came; a file's size is fitted to the station (14 KB to a DM-32UV, up to 255 KB between LilyGO radios) and its time on the air is 2 min 30 s at most |
| A tablet or a Pi (T-Deck, T-Beam Supreme) | a tablet with Tropo Tab, or a Tropo Pi, on the USB cable runs through it: the GPS track, APRS, messages, photos and files of up to some 200 KB, mail, packet radio, and its settings (`docs/cable.md`). The tablet does the same by Bluetooth, with no cable in, once the two are paired |
| CW | real Morse on the radio's own band (`docs/cw.md`): the carrier keyed from a key on a pin, the keyboard or the phone page; a carrier heard by its strength, decoded to text and played as a tone by the phone page. No key jack on these boards: the key goes on IO17 (T-Beam) or across the trackball switch (T-Deck). Not yet on a radio |
| WSPR beacon (433 MHz radios) | sends WSPR on 432.3015 MHz (`docs/wspr.md`): callsign, locator and power, on a schedule or one at a time, with a drift correction; sending only, a receiver with WSJT-X decodes it. Checked against the reference decoder on a computer, not yet on a radio |
| From the link | a text from another station's computer in the Messages list; a file checked (CRC-32) and kept in `inbox/` on the card, or in the radio's flash without one |
| Relay | two that don't hear each other reach each other through a LilyGO T3-S3 that hears both: positions, messages, texts, files, photos, voice memos, mail and packets (`docs/t3-s3-relay.md`) |
| Radio | the speed header and automatic levels from LoRa SF9 (0.3 kbit/s) to 15 kbit/s FSK; the shared 1 kbit/s level for DM-32UVs; listen before talk; nothing keyed over 2 min 30 s; frequency, power, calling level, fastest level, frequency trim, position beacons |
| Other | night colours, with dark maps (**D** on the map), keyboard light, battery, GPS auto-detect (u-blox M10 or L76K on the Plus) |

Not yet: picking a file to send on the radio's own screen (the phone app sends them), mail over the link, the
elevation page, CW's tone from the T-Deck's own speaker, live voice, voice on the phone page (which is what would
give the T-Beam voice). SSTV, DMR and FM voice can't be done: the radio chip doesn't do FM audio.

## Flash it

**From the tablet:** plug the radio into one with [Tropo Tab](https://github.com/cheeseoverdose/tropo-tab), and go to More >
**LilyGO firmware**. It fetches the newest image and writes it; the settings stay.

**From a computer** (Windows, Chrome or Edge): GitHub builds every push to `main`, and the newest images are in the
[newest release](https://github.com/cheeseoverdose/tropo-deck/releases/latest): `tropo-deck.bin` for the T-Deck, `tropo-beam.bin`
for the T-Beam 1W (`docs/tbeam-1w.md`), `tropo-supreme.bin` for the T-Beam Supreme (`docs/tbeam-supreme.md`), `tropo-relay.bin` for the T3-S3
(`docs/t3-s3-relay.md`). All are flashed the same way:

1. Plug the T-Deck into the PC by USB-C.
2. Open https://espressif.github.io/esptool-js/ and press **Connect**; pick the T-Deck's port (USB JTAG/serial
   debug unit). If it doesn't appear, hold the trackball pressed in while you plug the cable in (or press the reset
   button on the side), then let go and connect again.
3. Flash address `0x0`, file `tropo-deck.bin`, **Program**. Then press reset.

This replaces whatever firmware is on it, and the settings with it; LilyGO's or Meshtastic can always be flashed back.

## First steps

1. **Which radio is in it?** The T-Deck asks at its first start, 433 MHz or 868/915 MHz: the two look alike (`docs/t-deck.md`).
2. **Radio > Callsign**: type yours (it's stored on the T-Deck only), and an SSID if you like.
3. **Radio > Frequency**: the channel your other radios are on. It starts on 432.650 MHz, where the DM-32UVs are, or with the
   868/915 MHz radio on 865 MHz, where the T-Beam Supremes are.
4. Put the map pack on the card (`docs/maps.md`).

## The controls

**The bar along the bottom of every screen says what the keys do there.** They mean the same everywhere:

| | |
|---|---|
| Roll the trackball | moves: the row, the tile, the map, the cursor in a text |
| Press it, or Enter | OK |
| Backspace | goes back; in a text it deletes |
| `$`, or hold the trackball | the menu: everything that can be done there, each with its key. In a text it leaves it, and asks first when something would be lost |

- **Home:** every tile has its letter, which opens it from anywhere there: `m` the map, `a` the APRS map, `n` navigate, `t` messages, `v` voice, and so on.
- **The map:** rolled slowly it goes a little at a time, to put the crosshair on a spot; the faster the ball is rolled the further each step
  of it goes, and a flick is about a screen. It glides, and doesn't wait for the card: a place that hasn't been read yet is coarse at first. A
  press opens the menu: **Mark a waypoint** is first, and the menu says which place it is about. `c` finds you, `i` and `o` zoom in and out (out to the whole world, where [that is on the card](docs/maps.md#the-whole-world)), `w` marks a waypoint, `g`
  goes to the crosshair, `s` stops, `a` topo or aerial photos, `l` the waypoints, `t` tracks, trip and courses, `h` the stations heard, and among
  those `n` and `p` the next and the one before. With a station picked, a press opens that one.
- **Voice:** the trackball held down, or Space, is the talk key. **CW:** its press is the Morse key.
- **A long list:** a letter goes to the next row that begins with it.
- **Numbers without the Sym key:** `w e r s d f z x c` are 1 to 9, and Space is 0.
- **The screen goes out** after 30 seconds without a key. Any key, the ball or a new message puts it on again, and the time is yours to set
  (`docs/t-deck.md`).
- **A T-Deck with a touch screen:** tap a tile, or a key on the bar. In a list the first tap picks the row, as they are small, and the next opens
  it. Drag a list or the map; held still, a finger opens the menu. **Settings > Touch screen** turns it off.

**Settings > How the controls work** has the short version, which is also what a new T-Deck shows first.

## Build it

ESP-IDF 5.5 (`idf.py build`; `idf.py merge-bin` makes the one-file image). The T-Beam 1W build puts its own
defaults on top, in a build folder of its own (the T-Beam Supreme's the same way: `docs/tbeam-supreme.md`; the relay's too: `docs/t3-s3-relay.md`):

```
idf.py -B build-tbeam1w -D SDKCONFIG=build-tbeam1w/sdkconfig \
       -D "SDKCONFIG_DEFAULTS=sdkconfig.defaults;sdkconfig.defaults.tbeam1w" build merge-bin
```

The radio link's, the modem's, the map reader's, the inbox's and the voice memos' tests, the screens' and the screen drawings run on a PC: `make -C host test`,
`make -C host shots` (the T-Deck's; needs zlib and Pillow), `make -C host tbeam-shots` (the T-Beam's, by pressing
its buttons), `make -C host supreme-shots` (the Supreme's), `make -C host relay-shots` (the relay's) and `make -C host chat-shots` (Tropo Chat's, on both). `make -C host build/cable-sim
build/cable-sim-tdeck build/cable-sim-relay` makes the T-Beam Supreme, the T-Deck and the relay programs with a serial port and a pretend air, which Tropo Pi's tests run two of, with the relay
between them or without (`docs/cable.md`; it takes cJSON from ESP-IDF: `IDF_PATH`). With Codec2's own `c2enc` and `c2dec` built somewhere, `CODEC2_TOOLS=<their folder> make -C host test`
also checks the voice memos' files against them. `host/test_ui.c` goes through every page of the T-Deck, row by row and key by key: what
the bar says is what the keys do, and no key does anything that isn't said. One of the tests (`host/test_random.c`) gives everything that takes
bytes from outside (the link, APRS, the GPS, Bluetooth, memos, map tiles) wrong ones by the thousand, and
`make -C host san` runs all of them again under the compiler's checks for misused memory and undefined behavior.
GitHub does the same for every push and pull request (`.github/workflows/build.yml`): the host tests, twice,
and the T-Beams' screens, then each board's firmware with ESP-IDF v5.5.7 and no compiler warnings, then each image
and its parts with their SHA-256 sums. The T-Deck's, the T-Beam Supreme's and the relay's are also started in Espressif's emulator, twice on one
flash, and asked over their cable (`host/emulator.py`), and the first two's Bluetooth is tried against a pretend tablet and a pretend Kestrel (`host/ble/build.sh`, `host/test_ble.py`: the radio's own
code on ESP-IDF's own Bluetooth stack, both built for a PC). It also runs the map builder's own tests
(`tools/mappack/test_build_mappack.py`: the script against a pretend LINZ) on Windows and Linux.

| Folder | |
|---|---|
| `main/` | the firmware: the T-Deck's hardware (`hw_tdeck.c`), SX1262 and the radio task for both boards (`radio.c`), what comes over the link (`aprs_svc.c`, `inbox.c`), services, screens |
| `main/tbeam/` | the T-Beams' hardware (`hw_tbeam1w.c`, `hw_supreme.c`), OLED drawing, screens, settings and Wi-Fi page |
| `main/relay/` | the relay on the T3-S3: its hardware (`hw_t3s3.c`), screen, settings, its Wi-Fi and its page |
| `components/tlink/` | the link: frames, speed header, Reed-Solomon, the state machine, what a relay does (`tl_relay.c`), the shared level's audio modem (for the DM-32UV too) |
| `components/tnb/` | the DM-32UV firmware's navigation, APRS, NMEA and weather modules, unchanged (`NOTICE.md` says from where) |
| `components/tjpgd/` | ChaN's TJpgDec, which decodes the aerial photo tiles and Tropo Chat's photos |
| `components/codec2/` | David Rowe's Codec2, the speech codec of the voice memos, unchanged (its `README.md` says from where; LGPL 2.1) |
| `tools/mappack/` | the map pack builder |
| `docs/` | the air protocol, the USB cable, maps, Tropo Chat, the T-Deck, the T-Beams |
| `host/` | tests and the screen simulator |

MIT licence (`LICENSE`); fonts and map data under their own (`LICENSES/`). Codec2 in `components/codec2/` is under
the LGPL 2.1 and its FFT under a BSD licence (`components/codec2/README.md`): a firmware image for the T-Deck
contains it.
