<!-- SPDX-License-Identifier: MIT -->
<!-- Copyright (c) 2026 The Tropo Deck Authors -->
# The T-Deck: which radio is inside it, its screen, and a tablet on its cable or by Bluetooth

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

## The screen goes out by itself

Thirty seconds after anything was last pressed the screen goes out, and the keyboard's light with it: on the battery it is the hungriest thing
there is. Everything else goes on: the GPS and your track, the radio, a tablet.

- **Any key puts it on again**, and does nothing else that time. The ball does too, rolled or pressed, and so does a finger on the touch
  screen, unless that is turned off. The page is the one that you left.
- **A new message puts it on**, on the radio or in Tropo Chat, and says who it is from.
- It stays on while a voice memo is being recorded, and while there is a code on it for a tablet.
- With the screen out the ball held down is no talk key and no Morse key, so nothing goes out from inside a pocket.
- **Settings > Screen off after** has 15 and 30 seconds, 1, 2 and 5 minutes, and Never. The tablet has the same on the T-Deck's page.

## The GPS page

**G** on Home, on a T-Deck that has a GPS (the Plus has one; without one the tile isn't there): whether it has a fix, how far off that may be, and
the satellites it has it from. They are where they are in the sky, north up and the horizon on the rim: filled, the fix goes by it; hollow, it is
heard; a dot, it is known to be up there and isn't heard. The bars are how strong each of them is. With no fix yet it says what it is waiting for.

Press the ball for **Details**, all of it in lines: the position, also in NZTM as on a Topo50 map, height, speed, the dilution (HDOP; up to 2 is good), the
best signal, whether SouthPAN's corrections are in use, and how long the first fix took. A tablet has the same page for the radio that it is
connected to.

## On the cable of a tablet

A T-Deck on the USB-C cable of a tablet with [Tropo Tab](https://github.com/cheeseoverdose/tropo-tab), or of a Tropo Pi, is that one's
radio, in the place of a DM-32UV: its GPS track, APRS, messages, photos and files over the link, mail, packet radio, the maps' own
position, and its settings (`docs/cable.md`). Everything on the T-Deck itself goes on meanwhile.

1. Any USB cable that carries data, with the tablet's OTG adapter if it needs one.
2. Plug it in while the T-Deck is on. The tablet asks once whether Tropo Tab may use it.
3. The radio's page is More > **T-Deck** on the tablet. If it says that the T-Deck hasn't been told which radio is inside it, choose it
   there. Then set your callsign, if it has none.

The tablet can switch the T-Deck off: the button is on its page there. Everything but the processor is without power then, and that sleeps until you
press the ball. To take the battery off it altogether, use the slide switch on its side.

**Settings > Tablet or Pi** on the T-Deck shows whether one is there, and what waits for it. A T-Deck that a tablet has been connected
to once keeps what comes over the link while it is away (40 messages, 1 MB at most) and hands it over the next time; **Keep what
comes for it** turns that off. It is in the T-Deck's own Messages all the same.

- **It charges from the tablet.** The T-Deck's charger takes what it needs from the socket, and the firmware has no say in that, as it has
  on a T-Beam Supreme. How much that is hasn't been measured. If the T-Deck comes and goes on the cable, or the tablet says that it takes
  too much, charge the T-Deck on a charger first: with a full battery it takes a good deal less. On a long day away from power, unplug it
  when you don't need it.

**Without the cable, by Bluetooth.** The two are paired once. On the T-Deck, Settings > Tablet or Pi > **Pair a tablet** turns Bluetooth on and
shows six digits, for two minutes at a time. On the tablet, More > **Radio by Bluetooth** > Search, and type them there. (With the T-Deck on
the tablet's cable that page pairs the two with one press, and nobody types anything.) From then on the tablet connects by itself when the
T-Deck is near, up to about ten metres. All of it works as on the cable; the cable is needed to charge from the tablet. Up to four
tablets are remembered, and one at a time is connected.

- **New firmware comes by Bluetooth too**, from the tablet's More > **LilyGO firmware**, once the T-Deck has a Tropo newer than 1.89 on it: that
  has room for a second copy. The T-Deck goes on working while it comes, a minute or two, and then starts again with it; the tablet is back on
  it by itself. The firmware before stays until the new one has come whole and has run. If the new one doesn't start, it goes back to the one
  before; if it starts and the tablet can't find it any more, switch it off and on within ten minutes and it does, too.
- It is off until you turn it on, and it is remembered. **Bluetooth** on that page turns it off again, and **Forget the tablets** has each pair
  again.
- A Kestrel that the T-Deck reads by Bluetooth (`docs/bluetooth.md`) goes on beside it. A Kestrel takes one connection at a time, though: let
  the T-Deck read it or the tablet, not both.
- Should the T-Deck crash twice in a row with a tablet's Bluetooth on, it leaves that off by itself, and says so on that page, until you turn
  it on again.
- A Kestrel DROP that the tablet reads becomes the T-Deck's own weather too.
