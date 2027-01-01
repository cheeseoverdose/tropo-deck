<!-- SPDX-License-Identifier: MIT -->
<!-- Copyright (c) 2026 The Tropo Deck Authors -->
# Tropo Beam on the LilyGO T-Beam Supreme (868/915 MHz, u-blox GPS)

The T-Beam 1W's program (`docs/tbeam-1w.md`: the same screens, menu, settings page, phone app and Tropo Chat) on the T-Beam
Supreme with the SX1262 for 868/915 MHz and a u-blox MAX-M10S or an L76K. And it is a radio for a tablet: plugged into
one with [Tropo Tab](https://github.com/cheeseoverdose/tropo-tab) (or into a Tropo Pi) it takes the DM-32UV's place,
with its GPS track, APRS, link, files, mail, packet radio and settings on the tablet's pages (`docs/cable.md`).

**It runs on a T-Beam Supreme** since 29 December 2026, with a fix from its GPS. Not confirmed on one yet: Bluetooth, the
motion sensor, and the radio's reach. Everything is tried on a computer first: it builds without a warning, every screen
has been drawn and driven button by button (`make -C host supreme-shots`), and the firmware's own code, run as two radios
on two serial ports, passes Tropo Pi's end-to-end tests. The firmware also starts in Espressif's emulator (QEMU, built with
its flash in DIO mode, the one that has): it lays out its storage, finds a pretend u-blox, sets it up and has a fix from
it. The pins, supplies and addresses are from LilyGO's own files for the board.

## Who it can talk to

Only radios on its own band: another T-Beam Supreme, or a T-Deck with the 868/915 MHz radio inside (`docs/t-deck.md`): the two
start on the same channel and calling level. **A DM-32UV and the 433 MHz boards can't hear it, nor it them.** So it doesn't start on the shared level the
DM-32UVs need but on LoRa SF7, which reaches farther; every radio on the channel has to have the same calling level.

## The channel (New Zealand)

It starts on **865.000 MHz**.

| | |
|---|---|
| 864.25 to 867.75 MHz | Licence-free: RSM's General User Radio Licence for Short Range Devices has 864 to 868 MHz at up to 1 W EIRP. This radio's most is 22 dBm (158 mW): some 300 mW EIRP with a 3 dBi aerial. Spots: 865, 866 and 867 MHz |
| 915.25 to 927.75 MHz | The 33 cm ham band, on your amateur licence, with licence-free devices in it as well. Spots: 925.900 MHz (narrow), 926.500 MHz (wide), from NZART's band plan. **It wants a 915 MHz aerial:** the 868 one reflects a good part of the power there |

868 to 870 MHz can't be picked: it is for devices of 2 mW. The edges are kept 250 kHz away, for the wide
levels. The rules are the ones published in 2022 and 2025; RSM's site has today's.

## Buttons

| | Pressed | Held (0.6 s) |
|---|---|---|
| **BOOT** | next: page, row, more | OK: open, choose, the page's own thing |
| **PWR** | the page or row before, less | back out; from any page, Home |

**PWR** turns it on (half a second) and, held 6 seconds, off, whatever the firmware is doing. Menu > **Switch off**
does it as well, and so does the tablet that it is connected to, by its cable or Bluetooth: the button is on the radio's own
page there. With a USB plug in, it would only start again, so it goes to sleep instead, its radio, GPS and screen without power, and
**BOOT** wakes it. **RST** restarts it. Morse (Menu > CW) is keyed with BOOT.

## GPS

Which GPS is on the board, and at what speed it talks, is found at every start; About and the tablet show it. A u-blox
is told to give a fix a second, to work out the satellites' orbits ahead (a quicker fix next time), and to use
**SouthPAN**, New Zealand's and Australia's own corrections, with the settings LINZ publishes for its generation. An
L76K is left as it is.

**The GPS page** is the one before Home (press PWR there): whether it has a fix, how far off that may be, and the satellites where they are in
the sky: filled, the fix goes by it; a ring, it is heard; a dot, it is only known to be there. Hold BOOT for how strong each of them is (G GPS,
R GLONASS, E Galileo, C BeiDou, S SouthPAN), and again for the rest in lines. The tablet has the same page.

The GPS remembers where the satellites were from the 18650: without a battery in, every start is a cold one, half a
minute or more under open sky.

**When it sits still it goes nowhere.** Indoors a GPS wanders by tens of meters at a walking pace, and what adds that up
makes kilometers of a day on a table. So the T-Beam works out whether it moves at all (`main/still.c`): from how far off
the u-blox says that it may be, from its speed by the satellites' Doppler, and from the board's motion sensor, which
knows a table from a hand. While it sits still the trip computer adds nothing, the track gets no points, and everything
that asks gets one place and no speed. A walk is noticed within some 10 seconds, and the way since it began still counts.
About shows what the motion sensor feels: **lies still**, **moves a little** or **is carried**. In a simulated GPS
(`host/test_still.c`) eight hours on a table came to:

| | Before | Now | Now, with no motion sensor |
|---|---|---|---|
| Under open sky | 0 | 0 | 0 |
| By a window | 13 km | 20 m | 350 m |
| In a room | 29 km | 110 m | 1.8 km |

The T-Beam 1W and the T-Deck have no motion sensor in use, and go by the GPS alone: the last column.

## Power

- **One 18650**, flat or button top as the holder takes it, plus the way the board says: the wrong way round can
  damage it. USB-C charges it (500 mA).
- **From the USB socket it takes 500 mA at most**, all told, which a tablet can give. While a tablet that runs on its
  own battery is on the cable, the 18650 isn't charged from it, unless you turn on **Charge its battery from here** on
  the tablet's page for it. A charger always charges it.
- Never transmit without an aerial on it.

## With the tablet

Any USB cable that carries data, with the tablet's OTG adapter if it needs one. The tablet asks once whether Tropo Tab
may use it. Everything else is on the tablet: the radio's page is More > **T-Beam Supreme**. The T-Beam goes on by
itself without the tablet, and hands over what came meanwhile (up to 40 messages) once it is plugged in again.

**Without the cable, by Bluetooth.** The two are paired once, on the tablet's page More > **Radio by Bluetooth**: with the
T-Beam on the cable by one press, else with the six digits that Menu > **Bluetooth** shows, for two minutes at a time. From
then on the tablet finds it whenever it is near, on, and has no cable in, and does all that it does over the cable but charge
it. Up to four tablets are remembered, and one at a time is connected. Menu > Bluetooth, BOOT
held, turns Bluetooth off, or has it forget them. (If the T-Beam ever crashes twice in a row with it on, it leaves it off by itself, and that page says
so.) How it works is in `docs/cable.md`.

## Flash it

**From the tablet:** put the aerial on, plug the T-Beam into it by USB-C, and go to More > **LilyGO firmware**. It fetches the
newest image and writes it. With Tropo on the T-Beam already its settings, tracks and messages stay; other firmware is wiped.

**From the tablet by Bluetooth,** on the same page, once the T-Beam has a Tropo newer than 1.89 on it: that has room for a second
copy. The T-Beam goes on working while it comes, a minute or two, and says on its screen how far it is. Then it starts again, and
the tablet is back on it by itself. The firmware before stays on it until the new one has come whole and has run. If the new one
doesn't start, it goes back to the one before; if it starts and the tablet can't find it any more, switch it off and on within ten
minutes and it does, too.

**From a computer**, in Chrome or Edge:

1. Put the aerial on. Plug the T-Beam in by USB-C.
2. Open https://espressif.github.io/esptool-js/ and press **Connect**; pick **USB JTAG/serial debug unit**. If it
   isn't there: hold **BOOT**, press **RST**, let go of BOOT, and connect again.
3. If it had other firmware on it (Meshtastic, say), press **Erase Flash** first. This wipes that firmware's settings.
4. Flash address `0x0`, file `tropo-supreme.bin`, **Program**. Then press **RST**.
5. Menu > Radio > Callsign, or on the tablet's page. It won't send without one.

The image is in the [newest release](https://github.com/cheeseoverdose/tropo-deck/releases/latest). Flashed like this it takes the settings with it.
Meshtastic or LilyGO's own can always be flashed back.

## Build it

```
idf.py -B build-supreme -D SDKCONFIG=build-supreme/sdkconfig \
       -D "SDKCONFIG_DEFAULTS=sdkconfig.defaults;sdkconfig.defaults.supreme" build merge-bin
```

`build-supreme/merged-binary.bin` is the one-file image. The board's file is `main/tbeam/hw_supreme.c`, the GPS's
`main/tbeam/ublox.c`.

Not used yet: the microSD slot, the magnetometer, the BME280 (its place in the weather is the Kestrel's) and the two M.2
sockets. Of the motion sensor (QMI8658) only the accelerometer is.
