<!-- SPDX-License-Identifier: MIT -->
<!-- Copyright (c) 2026 The Tropo Deck Authors -->
# Tropo P4: the LilyGO T-Display P4

Everything Tropo Deck does, on a 4-inch touch screen: Topo50 maps, aerial photos and the sea floor, navigation, APRS
messages, voice memos, stations, weather and the Kestrel, the phone app, the WSPR beacon and CW. And what the board's
camera makes possible: photos that know where they were taken, on the map, sent to other stations, and as slow scan TV.
It shares the radio link, and everything behind the screens, with the T-Deck and the T-Beam 1W, so all three talk to
each other and to DM-32UVs.

**Not yet run on a T-Display P4.** What has been done, on a computer: the firmware builds for the ESP32-P4 without a
warning, every screen has been drawn and worked with a pretend finger, by script and then at random while messages,
positions, photos and the GPS came and went (`make -C host test`, `make -C host p4-shots`), and the photos, slow scan
TV, the compass, the keyer and the QR code pass tests of their own. The drivers of the radio, the camera, the screen,
the touch panel and the motion sensors, and the code that finds the GPS, have been run against pretend chips. Everything
that touches the board itself (the screen, touch, sound, the camera, the radio, Wi-Fi) is waiting for a real one, and so
is every figure for the battery. **Settings > Hardware** lists each part and whether it answered: look there first.

## Which one to get

LilyGO sells several boards under this name. This firmware is for the **T-Display-P4 V1.0** with:

| | Get | Not |
|---|---|---|
| Screen | **TFT**, 4.05 inch | AMOLED: another panel and another touch chip |
| Radio | **SX1262** | LR2021: another chip, which this firmware has no driver for |
| Frequency | **400-520 MHz** | 830-945 MHz: another module and another inside antenna |

LilyGO's keyboard add-on isn't used. The microSD card has the same map pack on it as the T-Deck's (`docs/maps.md`).
It can be any card up to 2 TB, formatted **exFAT**, which is how cards of 64 GB and up (SDXC) are sold, or **FAT32**,
and it can go in or come out while the radio is on. **The card**, below, has the rest.

## Flash it (Windows, Chrome or Edge)

GitHub builds it with the others: **Actions**, **Build firmware**, the newest run, **tropo-p4-firmware**;
`tropo-p4.bin` in it is the one to flash.

1. Plug a USB-C cable into the socket LilyGO calls **Basic USB** (of the two on the bottom, the one farther from the
   headphone socket). The other one isn't for flashing.
2. Open https://espressif.github.io/esptool-js/, press **Connect** and pick the port (a CH343). No port: Windows may
   need WCH's CH343 driver. It can't connect: hold **BOOT** of the pair of buttons for the P4 (the lower pair on the
   side with the Ethernet socket; the upper pair is the C6's) until the flashing starts.
3. Flash address `0x0`, file `tropo-p4.bin`, **Program**. Then press **Reset** of the same pair.

This replaces LilyGO's own firmware, which can always be flashed back. Flashing a newer Tropo P4 the same way clears its
settings (the callsign among them); waypoints, courses and tracks stay.

**If it stays dark after a flash, a crash or a flat battery:** LilyGO says these boards can get stuck in their
flashing mode. Unplug the USB, turn the battery switch off, press Reset, wait a few seconds, and turn it on again.

## First steps

1. **Antenna.** The radio starts on the antenna inside the case. For range, put a 70 cm antenna on the socket
   marked **MMCX1**, with an MMCX adapter lead (MMCX2 goes nowhere), then Home > **Radio** > **Antenna**. Never send
   with that chosen and nothing on the socket.
2. Home > **Set your callsign**. It sends nothing without one.
3. Home > **Radio** > **Frequency**: 432.650 MHz until you choose, the same as your other radios.
4. Put the map card in.
5. **Nav** > **Compass** > **Calibrate it**, if you want the map's arrow and the pointer to turn while you stand still.

## The screen

Five tabs along the bottom: **Home**, **Map**, **Nav**, **Messages**, **Stations**. Everything else opens from Home. A
swipe in from the left edge goes back, like the arrow at the top.

| On the map | |
|---|---|
| Drag | move it; flick, and it glides |
| Pinch, or tap twice | zoom in; tap with two fingers to zoom out |
| Hold a finger on a spot | its grid reference, and: mark it, go there |
| Tap a waypoint or a station | what it is, how far, go there, message it |
| The round button | back to where you are, and follow |
| Tap a photo | see it, send it, go there |
| The layers button | the topo map, the aerial photos or the sea floor, in its light colors or its dark ones; and stations, waypoints, the track and photos on or off |
| The waves button | the sea floor, on a map with no contour lines (`docs/maps.md`), and back again. It is there when the sea floor is on the card; with none of it in view, the map goes to it. It comes in the colors it had last |

- **The P4 BOOT button** on the side turns the screen off and on. It also goes off by itself after two minutes
  (**Settings**). The radio and the track carry on, and a message still beeps and buzzes; the GPS rests when nothing
  needs it (**The battery**, below).
- **Night colors** (Settings): red lines on black, the map too.
- **The battery switch** on the other side is the way to turn the radio off. There is no "off" on the screen: LilyGO
  warns that this board can wake from deep sleep into its flashing mode.
- The camera looks out of a hole at the top of the TFT's glass. Nothing you need to read is drawn under it.

## The card

- **Size and format.** microSD cards up to 2 TB: SD, SDHC and SDXC. Formatted exFAT or FAT32, with or without a
  partition table, a Mac's included. A card formatted some other way (NTFS, a Mac's own format, Linux's) or not at all
  is named for what it is under Settings > **microSD card**; a computer has to format it, because nothing in the radio
  wipes a card.
- **In and out.** A card put in is found within a few seconds, and one taken out is missed as soon. The map, the photos,
  the memos and the files that came are then where the card is; without one, photos, memos and files go into the radio
  itself. The list of messages stays where it was when the radio was turned on. Tapping the card's row in Settings
  looks at once.
- **Pulling it out while something is being saved** loses that one file, as it would in a camera. Everything already
  saved stays whole, and the card goes on working in the radio afterwards. A computer's check of the card (Windows:
  Properties > Tools > Check; a Mac: First Aid) tidies away what such a cut leaves behind.
- **A card that gives trouble.** A read or a write that fails is tried three times. If the card still answers and
  only that place on it fails, only that file or that square of the map is lost: the rest goes on. If tries keep going
  wrong the card is started again at half the speed (20 MHz for 40), once. If nothing gets through, it is turned off and
  on and started from nothing, after 3 seconds, then 6, and so on up to a minute. Settings > **Hardware** has the card's
  size, format and speed, and how many reads or writes have slipped since the radio was turned on.
- **A worn-out card** still reads and takes nothing more. The radio says so, keeps it for the map and stops writing to
  it: time for another card. Tapping its row tries it again.
- **What is free** on it is in its row in Settings. A big card takes a moment to count.

It runs at 3.3 V and 40 MHz on four lines; the faster UHS modes aren't used. exFAT is Microsoft's, and Espressif, whose
file system code this is, leaves it off for that reason: see their "Optional exFAT Support" before selling anything
with this firmware in it.

## The camera

Home > **Camera**. It is on the front, over the screen, so the page shows you what it sees as a mirror does. The photo
is the right way round, and upright however you held the radio.

- The round button takes it, and so does the BOOT button on the side. The clock beside it waits 3 or 10 seconds first.
- A photo is 1280 x 720, a JPEG file in `photos/` on the card (without a card the radio keeps 30 in itself). Its file
  says when it was taken, where, if the GPS had a fix, and the callsign, the way phones write it: photo programs and
  maps on a computer read it.
- **Photos** on Home has them all, and the JPEG files other stations sent. Tap one to send it, see it on the map, go to
  where it was taken, turn it or delete it; tap the picture for the whole screen, swipe for the next one.
- The phone app shows them too, and saves them to the phone (`docs/companion.md`).
- The camera is off unless its page is open, and rests after three minutes there with nobody touching it.

### Sending a photo

**Send** is beside the photo, here and on the map; the camera button in a message thread and **Photo** on a station's
page start from the other end. It goes as an ordinary file over the link, checked block by block, so every Tropo station
can take one: a P4 shows it in the thread, in Photos and on the map; a T-Deck, a T-Beam or a Tropo Pi keeps it in its
inbox, for the phone app or a computer to open.

The page packs it in up to four sizes and says how long each would be on the air to that station. It picks the biggest
that takes under a minute; tap another to change that. Roughly, by photos packed on a computer:

| Size | File | To a LilyGO radio, good signal | To a DM-32UV with Tropo Pi |
|---|---|---|---|
| Full, 1280 x 720 | 50 to 120 KB | 35 to 85 s | too big |
| Large, 800 x 450 | 22 to 55 KB | 15 to 40 s | too big |
| Medium, 512 x 288 | 9 to 21 KB | 6 to 14 s | when it is under 14 KB |
| Small, 320 x 180 | 4 to 9 KB | 3 to 6 s | 45 to 100 s |

**Say when and where** (on unless you turn it off) keeps the time, the place and your callsign in the file that is sent.

### Slow scan TV

**SSTV** beside a photo sends it as a picture any SSTV program draws: Martin 1, Scottie 1, PD 90 or Robot 36, with your
callsign and the time along its top, and the callsign again as the FSK ID after it.

- **The receiver has to be on upper sideband (USB)**, on the dial frequency the page shows, with an SSTV program
  listening: an IC-9700 with MMSSTV on a computer, or Robot36 on a phone beside its speaker. The chip can't make FM
  audio; what it can do is step a bare carrier to where each tone of the picture would be, and that is what a
  sideband receiver hears as SSTV. An FM radio can't draw it.
- It starts on 432.220 MHz, in the narrow-mode part of New Zealand's 70 cm plan, which has no place of its own for
  SSTV; PD 90, a minute and a half; 14 dBm. All three can be changed.
- It listens on the frequency first and gives way to anybody it hears. While it sends, the link hears nothing.
- **Sending only.** The tones themselves agree with another SSTV encoder's on a computer. How clean the stepped carrier
  comes out of the chip hasn't been measured: try it on your own receiver, at low power, before anybody else's.

## The battery

Tap **Battery** on Home for what is being drawn from it now, by the battery's own gauge, and, after the first minute of
each, the average with the screen on and with it off and how long it will last at that. LilyGO says 3 to 5 hours with
its own firmware and the screen on; nobody has measured this one yet, so that page is where to find out.

What nothing is using is off:

| | |
|---|---|
| Screen off | the panel and the touch chip are off, not only the light, and the processor runs at a quarter of its speed. The radio goes on listening, and a message still beeps |
| GPS | rests with the screen off, unless something needs it: a target, position beacons, WSPR, the phone app. While a track is being recorded it rests only when the radio has lain still for five minutes, wakes when it is moved, and has a look every ten minutes |
| Wi-Fi and Bluetooth chip | on only for the phone app or the Kestrel |
| Sound chip and amplifier | off four seconds after the last sound |
| Compass, camera | on only while a page that needs them is open |
| Radio | while nothing is coming in it is asked for news about 120 times a second instead of 1000 (on the shared and the LoRa calling levels); its oscillator stops when the radio is turned off |

- **Saver**: half the light, the screen off after 30 seconds, and the phone app's Wi-Fi off after 3 minutes without a
  phone instead of 10. It comes on by itself below 20%; it can also be on always, or never.
- **GPS rests with it** can be turned off, for a fix that is there the moment the screen is.
- Turning the screen's chip off, slowing the processor and turning the Wi-Fi chip off could each stop a board they
  don't suit. If the radio stops in the middle of one, turn it off and on: it leaves that one out from then on, and says
  so on this page, where it can be tried again.
- The time left is worked out for a battery of 1000 mAh, which is LilyGO's own for this board. Another one: **Size**.

## The compass

Two sets of motion sensors are fitted to these boards, and the firmware finds which. Calibrate it once, away from steel:
turn the radio every way it goes until the bar is full. After that the pointer, and your arrow on the map when you
stand still, follow the way you hold it. Directions are from true north: the difference to magnetic north (19 degrees
at Cape Reinga, 27 at Stewart Island) comes from the World Magnetic Model 2025.

If north comes out a quarter or a half turn wrong, the sensor sits another way round than was assumed here: set
**Turned by** on the Compass page until it agrees with the map. While you walk the GPS gives the direction, as on
the T-Deck.

## CW

Home > **CW** (`docs/cw.md`). The tone comes out of the speaker, for what is heard and for your own keying. Key it on
the screen (a hand key, or two paddles with an iambic keyer, mode A or B), type, or wire a key to the expansion header
on the side:

| | Pin | |
|---|---|---|
| Hand key, or the dot paddle | **IO25** | to the ground pin beside it |
| Dash paddle | **IO32** | to the ground pin beside it |

LilyGO's picture of the case names every pin. **5 V and 3.3 V are on the same header:** check with a meter before
connecting anything. The key only has to close to ground.

The 3.5 mm socket is for headphones, not for a key. By LilyGO's drawing a plug in it takes the sound from the
speaker; start with the volume low.

## Wi-Fi and Bluetooth: the second chip

The ESP32-P4 has neither. A second chip, an ESP32-C6, has both, and Tropo P4 starts it the first time you turn on the
phone app or the Kestrel. It needs **LilyGO's network adapter firmware** in it (version 2.12.3 is what this was
built against). Some boards came with another one, and then the phone app says that the chip doesn't answer. All the
rest works without it: the radio, maps, GPS, messages, voice.

To put the right firmware in the C6, follow **Flashing the Coprocessor Network-Adapter Firmware** in LilyGO's
[T-Display-P4 README](https://github.com/Xinyuan-LilyGO/T-Display-P4#flashing-the-coprocessor-network-adapter-firmware).
It takes a serial port with 3.3 V levels (a USB adapter, or a Raspberry Pi's own serial pins; never 5 V) on the small
socket on top marked C6 UART, and LilyGO's helper firmware in the P4 for a moment; flash Tropo P4 again after.

- **Phone app** (`docs/companion.md`): point the phone's camera at the code on the screen to join. The Wi-Fi stays on
  when you leave the page, with a sign in the bar at the top, and turns itself off 10 minutes after the phone's last
  request (3 with the battery saver on).
- **Kestrel** (`docs/bluetooth.md`): as on the T-Deck. When it says **No Bluetooth**, turning the Kestrel off and on
  there tries the chip again.
- With neither of them on, the chip is off. If it stops answering, the radio carries on without it and starts it afresh
  the next time one of them is wanted.

## What isn't there

Ethernet, the USB-A socket and the keyboard add-on aren't used. The camera takes photos, not video. A file that isn't a
photo is picked in the phone app, as on the T-Deck. FM voice, DMR and receiving SSTV can't be done with this radio
chip.

## How it is built

- `main/p4/hw_p4*.c` is the board: pins, addresses and the order of turning things on are LilyGO's own, as facts;
  the code is this project's, apart from the start-up values of the TFT and of the camera (`hi8561_init.inc`,
  `ov2710_init.inc`) and the numbers for the camera's colors (`camtune.c`), all Apache-2.0. `main/p4/` has the screens
  too: `draw.c` (letters and shapes), `ui.c` (fingers, lists, sheets), `keys.c` (the keyboard), and one file for each
  page.
- Photos: `hw_p4_cam.c` runs the camera (an OV2710 on the MIPI-CSI lines, with the P4's own image processor),
  `jpgenc.c` packs JPEG, `picture.c` reads what a file says of itself and draws it at any size, `photo.c` is the store,
  and `sstv.c` works out slow scan TV's tones.
- `components_p4/` is Espressif's ESP-Hosted, which reaches the C6 (its `README.md` says from where).
- The card: `sdcard.c` is what happens to it (found, lost, tried again, started again, kept for reading), with no
  hardware in it, so that `host/test_card.c` can run it on a computer under the radio's own file system code, against
  cards of 32 GB to 2 TB that other programs formatted and filled, with reads failing and cards pulled out in the
  middle of a write. `hw_p4_sd.c` is the slot. The file system is ESP-IDF's FatFs with three changes, made to a copy of
  it when the firmware is built (`tools/fatfs_exfat.cmake` says what and why): exFAT on, and two for an exFAT card that
  was pulled out half way through a write, which FatFs as it comes can't get past.
- The radio's reset and interrupt pins are on an I/O expander here, so `main/radio.c` asks the chip for its events
  over SPI instead of waiting for a pin: a thousand times a second while something is coming in, about 120 while not.
- `battery.c` decides what is off, and `hw_p4_power.c` is the net under the savings that could stop the board: the first
  few times each is noted in flash before it is done and crossed off after.
- The program runs from PSRAM, so saving a track point doesn't stop the screen or the radio.
- `tools/p4assets/make_assets.py` makes the letters and icons (Atkinson Hyperlegible Next, OFL-1.1; Tabler Icons, MIT).

```
idf.py -B build-tdp4 -D IDF_TARGET=esp32p4 -D SDKCONFIG=build-tdp4/sdkconfig \
       -D SDKCONFIG_DEFAULTS=sdkconfig.defaults.tdp4 build merge-bin
```

`build-tdp4/merged-binary.bin` is the one-file image. It is for the ESP32-P4 these boards have, older than revision 3;
a newer chip refuses it, and needs `CONFIG_ESP32P4_SELECTS_REV_LESS_V3` taken out of `sdkconfig.defaults.tdp4`. The log
comes out of the Basic USB socket at 115200 baud.
