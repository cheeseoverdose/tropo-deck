<!-- SPDX-License-Identifier: MIT -->
<!-- Copyright (c) 2026 The Tropo Deck Authors -->
# The T-Deck: which radio is inside it, and a tablet on its cable

**Not yet run on a T-Deck.** What is here passes its tests on a computer: the firmware's own code as two radios on two serial ports,
with each other and with a T-Beam Supreme, through Tropo Pi's end-to-end tests and with Tropo Tab's own program. The firmware also
starts in Espressif's emulator, answers there on its cable, and keeps what it is told (`host/emulator.py`).

The touch screen that some of them have is read as LilyGO's own example reads it, and has only been tried with a pretend finger. If it
puts things in the wrong place, **Settings > Touch screen** turns it off: everything works without it.

## Which one you have

LilyGO sells the T-Deck and the T-Deck Plus with one of two radios inside: for **433 MHz**, or for **868 and 915 MHz**. They look alike,
and nothing on the board tells the firmware which it is. So it asks, once, at the first start: **Which radio is in this T-Deck?** Your
order says which you bought. A tablet on its cable asks the same if nobody has answered yet.

With the wrong answer it hardly gets out or hears anything, as its filters and its aerial are for the other band. **Radio > Radio
inside** changes it at any time.

| | 433 MHz | 868/915 MHz |
|---|---|---|
| It starts on | 432.650 MHz (70 cm, on your amateur licence) | 865.000 MHz (licence-free) |
| It talks to | DM-32UVs with Tropo, and LilyGO radios for 433 MHz | T-Beam Supremes, and T-Decks for 868/915 MHz |
| Channels | 430 to 440 MHz | 864.25 to 867.75 and 915.25 to 927.75 MHz (what is allowed there, and the aerial it wants: `docs/tbeam-supreme.md`) |
| Calling level at the start | the DM-32UVs' (1 kbit/s) | LoRa SF7, as a T-Beam Supreme |
| CW | on 70 cm (`docs/cw.md`) | on 865.1 MHz to start with |
| WSPR beacon | 432.3015 MHz (`docs/wspr.md`) | none: the beacon is a 70 cm one |

A radio on one band can't hear one on the other. With a T-Beam Supreme beside it, a T-Deck for 868/915 MHz needs nothing set but its
callsign: the two start on the same channel and level.

The third choice, **868/915, tried on 70 cm**, puts that T-Deck on the DM-32UVs' channel at the least power that it has (-9 dBm), for
trying things on a table. The top line says BENCH.

## On the cable of a tablet

A T-Deck on the USB-C cable of a tablet with [Tropo Tab](https://github.com/cheeseoverdose/tropo-tab), or of a Tropo Pi, is that one's
radio, in the place of a DM-32UV: its GPS track, APRS, messages, photos and files over the link, mail, packet radio, the maps' own
position, and its settings (`docs/cable.md`). Everything on the T-Deck itself goes on meanwhile.

1. Any USB cable that carries data, with the tablet's OTG adapter if it needs one.
2. Plug it in while the T-Deck is on. The tablet asks once whether Tropo Tab may use it.
3. The radio's page is More > **T-Deck** on the tablet. If it says that the T-Deck hasn't been told which radio is inside it, choose it
   there. Then set your callsign, if it has none.

**Settings > Tablet or Pi on USB** on the T-Deck shows whether one is there, and what waits for it. A T-Deck that has been on a tablet's
cable once keeps what comes over the link while it is away (40 messages, 1 MB at most) and hands it over the next time; **Keep what
comes for it** turns that off. It is in the T-Deck's own Messages all the same.

- **It charges from the tablet.** The T-Deck's charger takes what it needs from the socket, and the firmware has no say in that, as it has
  on a T-Beam Supreme. How much that is hasn't been measured. If the T-Deck comes and goes on the cable, or the tablet says that it takes
  too much, charge the T-Deck on a charger first: with a full battery it takes a good deal less. On a long day away from power, unplug it
  when you don't need it.
- **By cable only.** The T-Deck's Bluetooth is for a Kestrel (`docs/bluetooth.md`). The T-Beam Supreme does both.
- A Kestrel DROP that the tablet reads becomes the T-Deck's own weather too.
