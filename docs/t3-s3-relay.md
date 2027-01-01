<!-- SPDX-License-Identifier: MIT -->
<!-- Copyright (c) 2026 The Tropo Deck Authors -->
# Tropo Relay on the LilyGO T3-S3 (868/915 MHz)

A small box for a high place. Put it where it hears two Tropo radios that can't hear each other, and what one sends gets to the other. It
works as it comes, with nothing to set, and needs no memory card: leave the slot empty.

**Not yet run on a T3-S3.** On a computer it builds without a warning, starts in Espressif's emulator, and its own code, as a relay between two
pretend T-Beam Supremes that don't hear each other, passes all of Tropo Pi's end-to-end tests. How far it reaches, how long a battery lasts and
its Wi-Fi are to be found out on a real one.

## What you need

- A **LilyGO T3-S3 with the SX1262 for 868/915 MHz** (V1.2 or V1.3). LilyGO sells the same board with other radios (SX1276, SX1278, SX1280,
  LR1121): those won't do.
- **The aerial on it before it has power.** Sending without one can damage the radio.
- A USB-C supply, or one lithium cell on its battery plug. Take one with protection built in, as the board has none for the cell, and see that
  plus and minus are the same way round as on the board: leads from different makers aren't. The V1.3 charges it from a 5 V solar panel too.
- **The newest firmware on your other 868/915 MHz radios** (T-Deck, T-Beam Supreme). One that has an older one can't *send* a text, a file, a photo or mail
  through the relay: it gives up too soon. Its positions and APRS messages do go through, and so does what the others send to it.

## What goes through it

| | |
|---|---|
| Positions, APRS messages and their acks, weather | yes, and on to everybody in reach |
| Texts, files, photos, voice memos, mail | yes, with the same checks: "delivered" means that the other station has it |
| Packet radio (the tablet's, a Tropo Pi's) | yes |
| **Tropo Chat** | by Wi-Fi, as everywhere: [below](#tropo-chat-and-its-wi-fi) |
| CW, WSPR | no: those are carriers, not messages |
| A DM-32UV, a T-Deck or a T-Beam for 433 MHz | no: they are on another band |

On a T-Deck (Radio > **Stations and levels**) and a T-Beam (Radio > **Stations, levels**) each station that comes through a relay says so; the signal
there is the relay's then.

It repeats what it hears once, and keeps nothing of it. Two that hear each other are left to it. What goes through it is on the air twice, so it takes
twice as long: a text a few seconds, a 30 KB photo a minute and a half. Nothing goes through two relays in a row; two that hear the same radios get along.
How it works is in [air-link.md, section 9](air-link.md#9-relays).

## Put it on the board

**From the tablet:** the aerial on, the T3-S3's USB-C plug into the tablet, and More > **LilyGO firmware** in
[Tropo Tab](https://github.com/cheeseoverdose/tropo-tab). It fetches the newest image and writes it. Done again later it keeps its settings. If the
tablet doesn't find it: hold **BOOT**, press **RST**, let go of BOOT.

**From a computer**, in Chrome or Edge: https://espressif.github.io/esptool-js/, **Connect**, **Erase Flash** if it had other firmware, then `tropo-relay.bin` from
the [newest release](https://github.com/cheeseoverdose/tropo-deck/releases/latest) at flash address `0x0`, **Program**, and press **RST**.

It starts as **RELAY1** on **865.000 MHz** with LoRa SF7 at 22 dBm, where the other radios start too, and passes things on at once. Settings that are worth
a minute, on the tablet's page (More > **T3-S3 relay**, with it on the cable) or on [its own](#tropo-chat-and-its-wi-fi):

- **Where it stands**, as latitude and longitude. It is then on everybody's map, with its battery.
- **Another name**, if you have two: 3 to 6 letters and digits, and a number. It needs no callsign, as its band needs no licence. When it hears another
  radio with its own name, its screen says so.
- **Another channel or calling level**, if yours have one. It has to be the same on all of them.

Every ten minutes, and soon after it starts, it sends a beacon: that it is a relay, where it stands, and its battery. The other radios know by that, and by what it
repeats, that it is there. They wait for it then, and for 45 minutes after they last heard it.

## Its screen and its button

**BOOT** pressed is the next page; held, it does what the last line says. After a minute the screen goes dark, and a press puts it on again. **RST** restarts it.

| Page | | Held |
|---|---|---|
| Its name | the channel, how much it has passed on, and who that was from last. Here it also says what is wrong: no radio chip, its name in use | sends its beacon now |
| It hears | the radios that it hears by themselves, how strong, and how long ago | |
| Its own Wi-Fi | name, password, address, and how many are on it | turns it off or on |
| Your Wi-Fi | when that is on: which, and its address there | turns it off |
| Tropo Relay | version, how long it has been on, battery, where it stands | turns the screen over |

Its light blinks with each thing that it passes on. At the top right is the battery, or **USB** with none in it.

## Tropo Chat and its Wi-Fi

[Tropo Chat](chat.md) is a board on a Wi-Fi, and nothing of it goes on the air. So the relay brings a Wi-Fi along: **Tropo-RELAY1**, with eight digits for a password, which
are on its screen. A tablet, a T-Deck or a T-Beam that joins it has Tropo Chat there, with no router and no internet. The relay has a copy of the board itself, with the
newest five photos, so what one leaves there waits for the next to come by.

On **your Wi-Fi as well** it ties the two together: what is written at home is on the relay's Wi-Fi too, and the other way about. It is off until you turn it on and give
it your Wi-Fi's name and password.

Its page is at **http://192.168.77.1** on its own Wi-Fi, where a phone that joins is shown it by itself, and on your Wi-Fi at the address on its screen. It has all of its
settings, what it has passed on, and whom it hears. Android may say that this Wi-Fi has no internet: stay on it. Anybody on either Wi-Fi can open the page.

The Wi-Fi takes more of the battery than all the rest. In the hills, turn it off: the page **Its own Wi-Fi** on its screen, BOOT held.

## Where to put it

High up, with a clear view to both sides, beats any power. Its aerial upright, clear of metal. If its page says that it hears both of yours, and neither weaker than about -115 dBm, they
have a good way through it; LoRa SF7 goes down to some -125 dBm.

**It looks after itself**, as nobody is near to press RST. Every ten seconds it asks its radio chip whether that still listens, and sets it up again if not; and if
anything in it hangs, it starts again by itself. It starts with its settings as they were, and passes things on at once. Its page says so if the chip had to be set up
again: then look at its supply.

## The rules (New Zealand)

It only works from **864.25 to 867.75 MHz**, where RSM's General User Radio Licence for Short Range Devices lets anybody send without a licence of their own, and says nothing
against repeating. In the 33 cm ham band that isn't so: the radio amateurs' general licence leaves repeaters out, and one needs a licence of its own. So the relay can't be set to that band,
though your other radios can. The rules are the ones published in 2022 and 2025; RSM's site has today's.

## Build it

```
idf.py -B build-relay -D SDKCONFIG=build-relay/sdkconfig \
       -D "SDKCONFIG_DEFAULTS=sdkconfig.defaults;sdkconfig.defaults.relay" build merge-bin
```

`build-relay/merged-binary.bin` is the one-file image. Its own files are in `main/relay/`; the relaying is `components/tlink/src/tl_relay.c`. `make -C host test` has both of
them tried on a computer (`host/test_relay.c`, `host/relay_sim_main.c`), and `make -C host relay-shots` draws its screen.
