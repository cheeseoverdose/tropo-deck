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
the touch panel, the motion sensors, the USB socket and LilyGO's keyboard, and the code that finds the GPS, have been run
against pretend chips. Everything that touches the board itself (the screen, touch, sound, the camera, the radio, Wi-Fi) is
waiting for a real one, and so is every figure for the battery. **Settings > Hardware** lists each part and whether it
answered: look there first.

## Which one to get

LilyGO sells several boards under this name. This firmware is for the **T-Display-P4 V1.0** with:

| | Get | Not |
|---|---|---|
| Screen | **TFT**, 4.05 inch | AMOLED: another panel and another touch chip |
| Radio | **SX1262** | LR2021: another chip, which this firmware has no driver for |
| Frequency | **400-520 MHz** | 830-945 MHz: another module and another inside antenna |

LilyGO's keyboard board for it, the **T-Display-P4-Keyboard**, works with it too: **LilyGO's keyboard**, below. The microSD
card has the same map pack on it as the T-Deck's (`docs/maps.md`).
It can be any card up to 2 TB, formatted **exFAT**, which is how cards of 64 GB and up (SDXC) are sold, or **FAT32**,
and it can go in or come out while the radio is on. **The card**, below, has the rest.

## Flash it from the tablet

With [Tropo Tab](https://github.com/cheeseoverdose/tropo-tab) 1.73 or newer:

1. Plug the P4 into the tablet with a USB-C cable for data, by the socket LilyGO calls **Basic USB** (of the two on the
   bottom, the one farther from the headphone socket). Charge the P4 first if its battery is flat: it charges from the tablet.
2. On the tablet: **More > LilyGO firmware**, **T-Display P4**, **Install**. It takes a few minutes.
3. It isn't found: hold **BOOT** of the pair of buttons for the P4 (the lower pair on the side with the Ethernet socket),
   press **Reset**, let go of BOOT, and press Install again.

The first time this replaces LilyGO's own firmware and all that it kept. After that it updates the same way, and everything
stays: the settings, the waypoints, the tracks and the messages. **About**, and the foot of the start screen, say which release
the P4 has: the number after "Tropo P4".

## Flash it from a computer (Windows, Chrome or Edge)

`tropo-p4.bin` is in the release [Tropo P4](https://github.com/cheeseoverdose/tropo-deck/releases/tag/p4), always the newest
one. (Each build is under **Actions**, **Build firmware**, **tropo-p4-firmware** too.)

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

## The apps

It starts on a screen with them, one under the other. The DM-32's is there while its cable is in:

| App | What it is | Its tabs |
|---|---|---|
| **433 radio** | the radio inside, and nothing else | **Radio** (its channel, what it is doing, voice, CW, WSPR, photos to send, its settings), **Messages**, **Stations** |
| **DM-32** | a DM-32UV on the USB socket, through its programming cable. Not there without it | **Radio**, **Messages**, **Pictures**, **GPS**, **More**: see **The DM-32 app**, below |
| **GPS and maps** | where you are | **GPS** (your position, mark it, waypoints, courses, the trip, the map's layers, the tides, the camera and photos, the place by the stars, the weather), **Map**, **Navigate** |
| **Tides** | high and low water where you are, today and on any other day | **Tides**, **Days**, **Places**: see **The tides**, below |
| **Web browser** | pages from the internet, over Wi-Fi | none: its own buttons, at the foot of the page. See **The web browser**, below |
| **Tropo complete** | everything in one, as it was before there were apps | **Home**, **Map**, **Nav**, **Messages**, **Stations** |

The apps are made of the same screens as Tropo complete where it has them, under tabs of their own: a message is the same
message in either, and a setting changed in one is changed in all. A screen an app has no tab for comes up over it, with an
arrow back: the stations on the map, from the 433 radio's **Stations**, is the map with a round back button at its top
left.

**Back to the start screen:** the **Apps** button at the left of an app's tabs. Tropo complete has no such button, so
that it is exactly what it was: there, and in any app, **hold a finger on the bar at the very top** for half a second.

**The radio inside, off or held off** (its switch is on its page; and a DM-32UV on the cable holds it off: see **The DM-32 app**):
a message you write then waits for it, and says so, and goes once it is on again. A position beacon that would have gone meanwhile
doesn't pile up: one goes then, from where you are by then. A message nobody had answered when the P4 was switched off is not
delivered; tap it to send it again.

## The screen

Tropo complete has five tabs along the bottom: **Home**, **Map**, **Nav**, **Messages**, **Stations**. Everything else
opens from Home. A swipe in from the left edge goes back, like the arrow at the top.

| On the map | |
|---|---|
| Drag | move it; flick, and it glides |
| Pinch, or tap twice | zoom in; tap with two fingers to zoom out |
| Hold a finger on a spot | its grid reference, and: mark it, go there |
| Tap a waypoint or a station | what it is, how far, go there, message it. The small dots are where the stations were heard in the last day |
| The round button | back to where you are, and follow |
| Zoomed right out | the whole world, with every country's borders, if it is on the card: `docs/maps.md`, **The whole world** |
| Tap a photo | see it, send it, go there |
| The layers button | the topo map, the aerial photos or the sea floor, in its light colors or its dark ones; and stations, waypoints, the track and photos on or off. In the GPS and maps app, the sea floor in 3D too: see **The sea floor in 3D**, below |
| The waves button | the sea floor, on a map with no contour lines (`docs/maps.md`), and back again. It is there when the sea floor is on the card; with none of it in view, the map goes to it. It comes in the colors it had last |

- **The P4 BOOT button** on the side turns the screen off and on (on the camera's page it takes the photo). It also goes
  off by itself after two minutes (**Settings**). The radio and the track carry on, and a message still beeps and
  buzzes; the GPS rests when nothing needs it (**The battery**, below).
- **Night colors** (Settings): red lines on black, the map too.
- **The battery switch** on the other side is the way to turn the radio off (on LilyGO's keyboard there is another:
  **LilyGO's keyboard**, below). There is no "off" on the screen: LilyGO warns that this board can wake from deep sleep into
  its flashing mode.
- The camera looks out of a hole at the top of the TFT's glass. Nothing you need to read is drawn under it.

## Held sideways

Turn the radio on its side, either way, and every screen turns with it, in Tropo complete and in the apps, half a second
after it is held so. The tabs go to the radio's foot, whichever side that is, and nothing to read or press is behind the
camera's hole at the other end.

- **A page is two halves beside each other, as in a book.** What goes on under the foot of the left one is at the head of
  the right one. Drag either of them; at rest neither has a line cut through. That is as much of a page at once as upright.
- The map takes all of the screen there is beside the tabs, with what you picked at its left and the buttons at its right.
- The keyboard on the screen is as wide as that, with the figures in a block of their own at its right.
- The pointer, the camera, a photo, CW and a voice memo's key have a layout of their own.
- The compass, the pointer and the map's arrow go by what is up on the screen, whichever way that is.
- It doesn't turn while a finger holds something, such as the key to talk, nor while the compass is being calibrated;
  lying flat it stays as it was.
- **Settings > Screen > Turns**: with the radio, or always upright, or always sideways.

## LilyGO's keyboard

The **T-Display-P4-Keyboard** has 68 keys with a light behind them and a 21700 cell of its own. The P4 lies on it on its
side. It is found when the radio starts and whenever it is pushed on, "Keyboard on" says so, and from then on every screen
is drawn sideways and works from the keys as well as with a finger, in Tropo complete and in the apps. Switch both off
before you push it on or pull it off all the same: the supplies are on the same pins.

**When you aren't using it, slide the keyboard's own switch to OFF.** That is LilyGO's warning: left on, it runs its cell
down until that shuts itself off, and only an outside charger for 21700 cells, one that can start a flat one, brings it back.

| Key | Anywhere |
|---|---|
| Arrows | mark one thing after another, with a line round it; a page goes along when there is more of it. Left and right move a slider |
| Enter, or the space bar | presses what is marked, as a finger would: held down, it is held |
| Esc | back |
| Tab, Shift + Tab | the next tab, the one before |
| F1 to F5 | each of the tabs |
| The key with a window | the start screen with the apps |
| Fn + up, down, left, right | a page back or on, its beginning, its end |

| Key | On a map |
|---|---|
| Arrows | move it, for as long as they are down |
| Shift + arrows | go to its buttons (Esc: back to moving it). On the sea floor in 3D they turn and tilt it |
| I and O, or + and - | closer and farther |
| C, or the space bar | to where you are |
| Enter | what is in the middle, or that spot, with what can be done there; in 3D how deep it is too |
| G, M | go to that; mark a waypoint there |
| L, A | what the map shows; the next of the maps on the card |
| N, V | in 3D: north to the top, and from straight above |

- **Messages.** With a station's messages open, just type: the first letter begins the answer, Enter sends it, Esc leaves
  it. The key with the microphone is for a voice memo to that station. Wherever something is typed there is no keyboard on
  the screen while this one is on, and all of the text shows.
- **Voice:** hold the space bar, or the key with the microphone, and talk. **The camera:** either of them takes the photo.
  **Photos:** left and right are the one before and the one after.
- **CW:** the space bar is the hand key; with paddles chosen, they are the left and right arrows. The keyboard's chip takes
  up to 60 ms to be sure of a key, by its data sheet, which is most of a dot at 15 words a minute: the space bar will do for
  slow Morse, the arrows, whose dots the keyer makes, for faster. **IO25 and IO32 key nothing while the keyboard is on:** on
  its pins they belong to its other radios.
- **Settings > Keyboard** (there while it is on): how bright its keys are, and all of the above under **What its keys do**.
  They are lit for half a minute after the last key or touch, and hardly at all in the night colors. Its three small
  lights: green, Caps Lock; red, the radio sends; yellow, a message you haven't read, blinking when the screen is off.
- **Upside down?** The P4's top is to your right on it, by LilyGO's drawings. If yours lies the other way, hold it up so
  that you could read it: after a second it turns round, and stays so. **Turns** in Settings has no say while it is on.
- **Which battery.** By LilyGO's circuit diagrams the P4's own switch chooses: on, it runs on its own battery; off, on the
  keyboard's cell, if the keyboard's switch is on. So with the keyboard on, **off is both switches off**. A charger on the
  P4 charges the one that is chosen. Set **Battery** > **Size** to that one's for the time left. Neither gives the wide USB
  socket its 5 V.
- **The compass** has steel beside it now, the cell: calibrate it again with the keyboard on, and again without.
- **Its other radios** (a CC1101, an nRF24L01 and an NFC chip on a small board of their own) are on the same wires as the
  P4's radio. Nothing here uses them: they are kept asleep, so that they don't disturb it.

## The sea floor in 3D

A layer of the map in the **GPS and maps** app: the layers button > **Sea floor in 3D**, or the round **3D** button on the
flat map, which goes to the same place as close in. (Tropo complete's map hasn't got it.) It is the map of Tropo Pi's 3D
page: the coast from Cape Colville to White Island and the sea off it. It goes on the card by itself (`docs/maps.md`:
380 MB, ready made). **Not for navigation**, as it says on the screen.

| | |
|---|---|
| One finger | moves it; flick, and it glides |
| Two fingers | pinch to come closer, turn them to turn it, drag both up or down to tilt it; a tap with two goes out |
| Tap on the sea floor | how deep it is there, now and on the chart, which survey says so and how good that is. Then **Go closer**, **Go here**, or **Mark it**: a waypoint |
| Tap on a name | what it is |
| Tap on a waypoint, a station or a photo | the same card as on the flat map, with how deep it is there; a waypoint can be looked at from **Closer** |
| Tap twice | closer; tap, then down again and drag up or down: closer and farther with one finger |
| The needle | north to the top |
| **2D** / **3D** | straight down on it, and back |
| The round button with the cross | after you: it goes along, and turns with your course until you turn it yourself. Again: it stays where it is |
| The layers button | another map; places and wrecks to go to; stations heard, waypoints, photos and your track, on or off; and **How it is drawn** |

- **What is on it** is what the flat map has on it, by the same switches: waypoints, each on a stalk down to the sea floor
  it marks; stations heard, by the P4's own radio and by a DM-32UV on the cable; photos where they were taken; your track; a
  day of a DM-32UV's track. A waypoint, a station or a photo picked from its list opens here when this is the map that was
  chosen and it lies on it. What lies behind an island is hidden by it.
- **Going somewhere**: a line on the water from you to there in magenta, a ring where it is, and along the top how far, which
  way and how long, as on the flat map.
- **What is written on it**: a spot depth over 50 m, and a pinnacle or a reef whose top is deeper than 60 m, only when it is looked at
  from right in (some 650 m across the glass held upright; **Go closer** on a depth's card is as near). There were too many to see the
  ground for them.
- **How it is drawn**: the seabed's colors and shading, depth lines, spot depths, names, the no-fishing area; dark, bright, or
  high contrast for the sun; and the **depth stretch**: the ground is drawn twice as tall as it is, or as it is, or up to
  five times. The depths it says stay as they are.
- **Where you are** is an arrow on the water as the tide has it now, with a line down to the bottom marked every 10 m, and
  a card with the depth under you. Between two fixes it goes on along your course, so that it doesn't start and stop with
  the GPS.
- **The tide** is worked out in the P4 for eight places on the open coast, from Great Barrier Island to Whale Island, and for
  anywhere between them by how near each is. (Until the P4 knows the date it reckons with mean sea level.)
- **Turn the radio on its side** and it is drawn that way, like every other screen.
- **How it draws.** While it moves it is drawn at a third of its size and enlarged, forty times a second or so; when it
  rests, whole, in about a quarter of a second, and a finger that comes back in the middle of that is followed at once.
  At a boat's speed, going along with you, it is drawn whole every dot or two instead. Those are figures worked out on a
  computer, from the P4's instructions and its memory: **How fast it draws**, on until you turn it off, says above the
  scale what it manages. It takes both cores.
- **What it needs.** About 20 MB of the P4's memory, which it gives back when the camera wants it, when another app is
  opened, and two minutes after its page was last up; it opens again where it was.

## The tides

**Tides** on the start screen, or in **GPS and maps**. It has the tides of the port nearest to where the GPS says you are,
and goes along with you; with no fix it is the port nearest to where you last were. With a DM-32UV on the cable and no fix
of its own the P4 goes by the radio's. There is nothing to put on the card, and it needs no network: the P4 works them out.

- **Tides**: the next high and the next low, when, how high and how long until then; how high the sea is now, whether it is
  rising or falling, and a curve of it from six hours ago to eighteen on; and the highs and lows of the next two days.
- **Days**: a week of them on a page, and on or back a week at a time. Tap a day for its curve.
- **Places**: 192 of them, the nearest first. Tap one to have its tides instead of the nearest's, or **Find a place** by a
  part of its name (with LilyGO's keyboard on, just type). **Whichever is nearest** goes back to the GPS.

The nearest port is the nearest in a straight line: on a narrow piece of land that can be one on the other coast, and then
you pick yours. Times are New Zealand's, summer time and all, also for the Chathams, whose own clocks are 45 minutes on.
Heights are over chart datum, which is about the lowest the tide gets.

**How good they are.** They are made from LINZ's own printed tables (Toitū Te Whenua Land Information New Zealand, CC BY 4.0),
2025 to 2027, for 87 ports; the other 105 places go by the tide at one of those, a set time earlier or later, as LINZ's
Nautical Almanac has it (its 2013-14 table; the page says which port, and "roughly" where LINZ calls it approximate). Held
against LINZ's table for a year that was kept back, at the 84 ports that have a year to spare, they are 1.4 minutes and
3.3 cm off (the rms over all of them; the tables themselves are rounded to 10 cm), and at the worst port 95 of 100 tides
are within 7 minutes. That is the tables; the sea does what the wind and the air pressure have it do as well. **Don't
navigate by it**: LINZ's published tables are the ones for that.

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

- The round button takes it, and so does the P4's **BOOT** button on the side, so the radio can be turned away from you,
  to what is in front of you. The **Photo** tab at the edge of the screen points to it: of the four buttons at the left
  it is the third from the top (the one below it is Reset, which starts the radio again). It takes the photo as it goes
  down. A click and a short buzz: it is taken. A low note and a long buzz: it isn't, and the screen says why. The hand
  that holds the radio presses nothing on the glass meanwhile. (**Settings > Beep** turns the click off, not the buzz.)
- The clock beside the round button waits 3 or 10 seconds first, with a tick each second.
- Pressed while the camera still starts, or while the last photo is being saved, it is taken as soon as that is over.
- A photo is 1280 x 720, a JPEG file in `photos/` on the card (without a card the radio keeps 30 in itself). Its file
  says when it was taken, where, if the GPS had a fix, and the callsign, the way phones write it: photo programs and
  maps on a computer read it.
- **Photos** on Home has them all, and the JPEG files other stations sent. Tap one to send it, see it on the map, go to
  where it was taken, turn it or delete it; tap the picture for the whole screen, swipe for the next one.
- The phone app shows them too, and saves them to the phone (`docs/companion.md`).
- The camera is off unless its page is open, and rests after three minutes there with nobody touching it. The screen stays
  on for as long, whatever its own time is, unless the battery saver is at work.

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
- **A DM-32UV on the USB socket does it on FM**, both ways and in color: **SSTV** then asks which of the two radios is to
  send (**Pictures through the DM-32**, below).
- **With the radio inside, sending only.** The tones themselves agree with another SSTV encoder's on a computer. How clean the stepped carrier
  comes out of the chip hasn't been measured: try it on your own receiver, at low power, before anybody else's.

## The battery

Tap **Battery** on Home for what is being drawn from it now, by the battery's own gauge, and, after the first minute of
each, the average with the screen on and with it off and how long it will last at that. LilyGO says 3 to 5 hours with
its own firmware and the screen on; nobody has measured this one yet, so that page is where to find out.

What nothing is using is off:

| | |
|---|---|
| Screen off | the panel and the touch chip are off, not only the light, and the processor runs at a quarter of its speed. The radio goes on listening, and a message still beeps |
| GPS | rests with the screen off, unless something needs it: a target, position beacons or WSPR while the radio is on, the phone app, a tablet on the USB cable. While a track is being recorded it rests only when the radio has lain still for five minutes, wakes when it is moved, and has a look every ten minutes |
| Wi-Fi and Bluetooth chip | on only for the Wi-Fi, the phone app's hotspot or the Kestrel. On a network, it goes off five minutes after the screen does |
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

## GPS status

**GPS status**, under **Nav** and in **GPS and maps**, says how the GPS is doing, each second: whether it has a fix, how far off that may be, and
while it has none what it waits for. Under that are its satellites: where each is in the sky, north up and the horizon at the rim. Filled, your
position comes from it; a ring, it is heard and not used; a dot, it is up there and isn't heard. The bars say how strong each of them is. Further
down are the position (NZTM as on a Topo50 map, and in degrees), height, speed, the dilution (HDOP; up to 2 is good), whether SouthPAN's corrections are
in use, and how long the first fix took. A tablet on its cable has the same page for it.

## Star fix

**Star fix**, in **GPS and maps** or under **Nav**, finds where you are with no GPS at all: the P4 photographs the stars, names them, and
works out over which place on the Earth it stands. What it goes by is its camera, its tilt sensor and the time, and nothing else.
It works as Star fix in Tropo Tab does, and says the same things.

**It has never seen a real sky, nor run on a real P4.** The camera is on the front and looks up while the P4 lies on its back,
which is what this wants, but how much its lens lets in isn't published. **Practice** shows by day whether the camera does
what is asked of it; the first clear night shows the rest.

1. Wait for a clear, dark sky, an hour and a half after sunset, away from lamps. Find something solid: a table, a deck, hard
   ground. Not a boat or a car. Let the P4 cool there for ten minutes: its tilt sensor drifts while it does.
2. Tap **Start**, lay the P4 on its back and let go. The screen goes black while the camera looks, for 8 to 12 seconds. Until
   it beeps, don't touch it, or the table.
3. When it beeps, turn it a quarter turn on the spot (half a turn on **Low**) and let go. It sees that it lies still and goes on
   by itself. For **High** and **Super high** it asks for a thin book under one end, then under one side.
4. The place comes up with how sure it is of it: see it on the map with a ring round it, mark it, or take **another reading** at the
   same spot, which is averaged with it.

**The first fix of all has two photos with the book**, under an end and under a side, whatever the accuracy. Which way round the camera sits
in the P4 can't be told from photos taken lying flat, and with that wrong the place is a hundred kilometres and more out. The stars in
those two show it once and for all, and how true the tilt sensor is as well, which every later fix is better for. The first fix also
measures how long the lens is and how it bends: the first photo may take up to a minute for that.

- **The stars** say which way the camera looked to a few thousandths of a degree. The star straight overhead then depends on **which way is
  down**, and that the tilt sensor only knows to about a degree, which is 111 km. Turned on the spot, the P4 carries that error round with
  it, so it shows, and cancels. An error that grows with the slope of what it lies on doesn't: that is what the book is for. The stars say
  by how much the P4 was really lifted, and so how true the sensor is. This is kept; **High** and **Super high** measure it again each time.
- **Down isn't quite down**: hills draw a plumb line to them, and the tilt sensor feels that too. It moves a fix by 280 m at half the towns
  of New Zealand and by 730 m at Kaikōura. The first rough place says by how much it leans there, and the place is put right by that,
  twice over. All of LINZ's map of it for the North Island is in the P4, a point every 1.8 km, and the South Island's at every 5.5 km. **How
  gravity leans**, on Star fix's page, gets LINZ's map for all of New Zealand and one of the whole world (a point every 9 km) over
  Wi-Fi and puts them on the card, 20 MB of them. Beyond New Zealand it needs that one: without it a fix says that it doesn't know how
  gravity leans there, and is less sure of itself.
- **The time**: each second it is out moves the place 370 m to the east or west. On Wi-Fi it asks one of the internet's clocks. Else it is the
  clock on a socket's, if one is plugged in (**A better clock**, below); or the P4's own, as its GPS or a phone last set that, right to about half
  a second; or the clock chip's, which may be some seconds out. The page says which, and so does the fix. The GPS's time may come into it, but
  never its position: with a GPS fix there as well, the page of a star fix says how far apart the two are, once it is done.
- **What is kept**: each fix is a text file in `stars/` on the card (or in the radio), with every dot of every photo and what the tilt sensor said, and
  a small picture of each photo when there is a card. One that failed is kept too, with why. If your first ones don't work, those files are
  what is needed to put it right.

How good it is, from 480 made-up nights for each line, with a tilt sensor, a lens and a clock that are out by as much as such things
are (`host/test_star.c` has a short run of it; `p4-sim --stars 1 40` goes through the pages themselves for forty nights, with
somebody who makes mistakes):

| | Photos | Half of them within | 19 of 20 within |
|---|---|---|---|
| Low | 2, and 2 more the first time | 0.5 km | 1.1 km |
| Medium | 4, and 2 more the first time | 0.5 km | 1 km |
| High | 6 | 0.4 km | 0.9 km (the first of all: 1.1 km) |
| Super high | 12 | 0.25 km | 0.5 km |
| Super high, and another reading | 24 | 0.2 km | 0.4 km |

What a fix says of itself is wider than that for the lower ones, some 2 km for a Low one: with so few photos it can't tell a good one from a poor one.

### A better clock

Away from Wi-Fi the P4's own clocks gain or lose a second or two a day, and each second is 370 m. A **DS3231** is a clock chip on a small
board with a coin cell of its own, sold for a few dollars, which gains or loses a fifth of a second a day at the most indoors, and a
little over two fifths if it is the cheaper kind of the chip (DS3231M). Plugged into one of the two small sockets beside the expansion
header (QWIIC1 and QWIIC2 in LilyGO's pictures of the board), it keeps the time for Star fix with the P4 off.

Adafruit's board has the sockets' own plug (STEMMA QT, which is Qwiic). The common one with six pins in a row takes a cable with that
plug on one end and loose sockets on the other (JST SH, four wires, 1 mm apart), which go on its pins so:

| The board's pin | The cable's wire | |
|---|---|---|
| GND | black | ground |
| VCC | red | 3.3 V |
| SDA | blue | IO46, or IO48 |
| SCL | yellow | IO45, or IO47 |

Its other two pins, 32K and SQW, stay empty.

- **3.3 V only, which is what the sockets have.** Not the 5 V of the expansion header: the board's own resistors would put 5 V on two of
  the P4's pins, which they aren't made for, and a six-pin board charges its coin cell from 5 V, which a plain CR2032 mustn't be.
- **Either socket.** It is looked for on both, and **Settings > Hardware** says where it answers (**Clock on a socket**). With LilyGO's
  keyboard on it has to be on the wires IO46 and IO45, which are the keyboard's own two and are shared with it; the other socket's are
  the keyboard's as well, and not for sharing. After the keyboard has been on, a clock on that other socket is found at the next start.
- **The internet's clock sets it**, by itself, whenever the P4 is on Wi-Fi and the clock hasn't been set for a day, or has lost the time.
  An answer that took longer than 0.4 s to come doesn't: it may be out by half of that. The GPS doesn't set it: what that says comes late,
  by a part of a second that isn't known closely enough.
- **How fast it runs** shows when it is set the next time, a day or more later: it is compared with the internet's clock first. What it gains
  or loses is taken off from then on, and Star fix's page says how much that is.
- **What a fix goes by**: the internet's clock for ten minutes or so after that has answered, then the clock on the socket, for as long
  as it may be closer than the half second of the GPS's time: a day after it was set, and between two and three once it has been measured.
  Then as before; and where neither a GPS nor a phone has set the P4's own clock, the clock on the socket still. The page and the fix say
  how far out it may be. That is reckoned at 5 parts in a million of the time since it was set (0.43 s a day, what the cheaper kind of the
  chip is sold as) until it has been measured, and at 2 after.
- **Just switched on**, the P4 reads it as one of its seconds begins, which takes a second: until then the page says that its time is
  being read.
- **Its coin cell** is what keeps it going with the P4 off. Without one it starts from nothing each time, and the page says that it hasn't
  the time.

**No real one has been on it.** The chip's side of the wires is made up from its data sheet (`host/test_ds3231.c`): set to within a
millisecond there, and read to within a hundredth of a second.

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

## Wi-Fi: a network, or a hotspot

The Wi-Fi sign at the top of the start screen, or Settings > **Wi-Fi and hotspot**. One of three, at the top of the page:

- **Off.** It takes no power.
- **Wi-Fi**: the P4 joins a network that is there already, at home or your phone's own hotspot, for the web browser.
  Pick it from the list and type its password once; the P4 keeps eight networks and goes back to one by
  itself whenever it finds it (**Join by itself** turns that off), also after it has been switched off. It then has the
  time from the internet too, for when the GPS can't see the sky. A network whose password wasn't taken isn't tried
  again until you ask, and one you left stays left. One that hides its name you type in once, name and password; from then on it
  is tried whenever none of the others is around.
- **Hotspot**: the P4 makes a network of its own, which your phone, tablet or computer joins for the phone app
  (`docs/companion.md`): files, messages, CW and the WSPR beacon. The page shows a code to point the phone's camera at,
  the name and the password. It turns itself off 10 minutes after the phone's last request (3 with the battery saver
  on), goes back to what was chosen before, and never comes on by itself.

It is one or the other: opening the phone app while the P4 is on a network asks before it takes it off. The sign in the
bar at the top is dim until the P4 is on a network. With the screen off and nothing using it, the Wi-Fi goes off after
five minutes, and on again with the screen.

What it won't join, and says so: networks protected the way they were before 2006 (WEP, the first WPA), which anybody near
can break in minutes, and those that want a user name of their own for everybody, as a company's or a school's do. A
network with no password asks first. The chip is 2.4 GHz only, so a network that is only on 5 GHz isn't in the list.

### Tropo Chat

**Messages > Tropo Chat** is a message board for every Tropo device on the same Wi-Fi, the Pi and the tablet among them: words
and photos, with your name, and nothing of it on the air. It is there with the radio off too. [chat.md](chat.md) has all of it.

### A message to everyone

**Messages > Send to everyone** writes one message, by the radio inside, for every T-Deck, T-Beam and P4 in range on the same
channel. It is sent three times, 20 and 40 seconds apart, for nobody's radio answers such a message: you don't see who got
it. What is said that way is one conversation in the list, **Everyone**, and each message in it says who it is from. Asked who
a new message is to, **Everyone** is the first choice. Photos, files and voice memos go to one station. A DM-32UV neither
sends nor shows these yet.

## With a tablet, or a Pi

Plug the P4 into a tablet with [Tropo Tab](https://github.com/cheeseoverdose/tropo-tab), or into a Raspberry Pi with
[Tropo Pi](https://github.com/cheeseoverdose/tropo-pi), and it is that one's radio, in the DM-32UV's place: its GPS, its track
and waypoints on the big map; APRS, messages, photos and files, email and packet radio over its link; and its settings, on
the tablet's page **More > T-Display P4**. All of it goes on working on the P4 as well.

- **The socket** is the USB-C one farther from the headphone socket, the one you flash the P4 by, and the cable has to be one
  for data. A tablet needs an OTG adapter. The other sockets are for the DM-32's cable: a tablet isn't heard on them.
- **Tropo Tab 1.60 or newer.** An older one keeps the P4 in reset for as long as it is plugged in, its screen dark; nothing
  is harmed, and it starts again once it is unplugged. A Pi restarts it once each time it opens the port.
- **It charges from the tablet**, which can't be stopped from here. With the P4's battery switch off it doesn't charge: it runs
  from the tablet alone, and stops when the cable comes out. How much it takes from a tablet nobody has measured yet. If the
  tablet lets go of it again and again, charge the P4 first, or put a USB hub with a supply of its own between them.
- **While the cable is out** what comes over the link waits for the tablet, up to 40 messages and files, and is handed over
  once it is back. That begins once a tablet has been on it; Settings > **Tablet** has the switch, and says what is on the
  cable. The bar at the top has the USB sign in the battery's place while something is.
- While a DM-32 is on the P4's other socket its own radio is held off, as below, and the tablet says so.
- **Switch off** on the tablet's page for the P4 turns it off from there. Reset, the lowest of the four buttons on its side, starts it again.
  The board has nothing that cuts its own supply, so it sleeps as deeply as it can, as LilyGO's own example does, and a little of the
  battery goes on being used: for weeks in a drawer use its battery switch.

How the two talk is in [cable.md](cable.md). Tested with this firmware's own code run on a computer, against Tropo Pi's
and Tropo Tab's programs; not yet between a real P4 and a real tablet.

## Wi-Fi and Bluetooth: the second chip

The ESP32-P4 has neither. A second chip, an ESP32-C6, has both, and Tropo P4 starts it the first time the Wi-Fi, the
phone app or the Kestrel is turned on. It needs **LilyGO's network adapter firmware** in it (version 2.12.3 is what this was
built against). Some boards came with another one, and then the Wi-Fi's page says that the chip doesn't answer. All the
rest works without it: the radio, maps, GPS, messages, voice.

To put the right firmware in the C6, follow **Flashing the Coprocessor Network-Adapter Firmware** in LilyGO's
[T-Display-P4 README](https://github.com/Xinyuan-LilyGO/T-Display-P4#flashing-the-coprocessor-network-adapter-firmware).
It takes a serial port with 3.3 V levels (a USB adapter, or a Raspberry Pi's own serial pins; never 5 V) on the small
socket on top marked C6 UART, and LilyGO's helper firmware in the P4 for a moment; flash Tropo P4 again after.

- **Kestrel** (`docs/bluetooth.md`): as on the T-Deck. When it says **No Bluetooth**, turning the Kestrel off and on
  there tries the chip again.
- With neither Wi-Fi nor the Kestrel on, the chip is off. If it stops answering, the radio carries on without it and
  starts it afresh the next time one of them is wanted.

## The web browser

It wants a network: **Wi-Fi**, above. Touch the bar at the top and type an address, or what you are looking for
(DuckDuckGo looks for it; Settings has Mojeek and Wikipedia too). Pages come out as they do on a phone, laid out for the
P4's own width, upright or sideways. Two fingers apart or together make everything bigger or smaller, for every page
until you change it back.

- **The buttons at the foot**: back, forward, bookmarks and history, tabs, the menu, and the apps. They and the address go
  away as you read down a page, and come back when you go up a little. Sideways they are all in the one bar at the top.
- **Tabs**: up to twelve. One page is in memory at a time: another tab's is fetched again when you go to it, and is where
  you left it. **Hold a finger on a link** to open it in a new tab, bookmark it or download it.
- **Files** go in the `inbox` folder on the card, or in the P4 itself without one, with what came over the radio: the phone
  app has them, and so has a computer with the card in it. A photo is among the P4's own photos too.
- **Forms** work: the keyboard comes up, lists open as a page of their own. With LilyGO's keyboard you type straight into
  the page; the arrows and space move it, Tab goes from button to button, Ctrl and L is the address, Ctrl and T a new tab,
  Ctrl and F finds words on it.
- Leave the browser and come back, and it is as it was. After a minute and a half its memory is given back to the rest,
  and the page is fetched again when you return.

**Pop-ups.** What comes up over a page and covers it, to ask for your e-mail address or whether you agree to be watched,
isn't shown. A strip says how many were blocked, and **Show** brings them up when you want them after all. The switch is in
the browser's settings (the menu, **Settings**), and so are the ones for advertisements and trackers, which aren't fetched
at all, and for pictures.

**What it does to be safe:**

- It runs no scripts. That is where most of what is wrong with browsers is, and most of what watches you. It is also what
  some sites can't do without: ones that are really programs (maps, banks, chats, webmail) won't work here. News,
  Wikipedia, forums, weather, club and shop pages mostly do.
- Everything goes by HTTPS wherever the site can, tried first even where the address says otherwise, and the site's
  certificate is checked against the same list of authorities other browsers have. The lock beside the address says so,
  **Not private** warns when it isn't, and touching either says who vouches for it. A certificate that is wrong stops the
  page; you can open it all the same, once, after a warning. It is there for a router or a camera of your own.
- A page from outside gets nothing from your own network, so it can't try your router's password.
- Sites know you by their cookies. Those are gone when the browser closes, unless you turn on **Stay signed in**. **Forget
  everything** is under it.
- What reads the page is a program of its own, with no way to the network, the card or the radio but through the P4's own
  code (`browser/README.md`). If a page upsets it, only it is closed, and it says so; the radio goes on.

A very long page stops short when the memory for it is used up, and says that it did. Letters that the P4 has none for
(Chinese and Japanese among them) are shown as boxes. Video and sound aren't played.

## The DM-32 app

A DM-32UV running Tropo, on its programming cable in the P4's wide USB socket: what Tropo Pi does with the radio
(its `pi/README.md`), on the P4's screen. Like the rest of Tropo P4 it **has not been run on the board**: the cable's
side has been run against parts of Tropo's own code and a made-up radio, and the USB port's side against a made-up
port with each kind of cable in it (**How it is built**).

**The app is there while something is in that socket.** It comes up on the start screen a moment after the cable goes in, and is
gone again when that has been out for four seconds; so is the small handheld in the bar at the top, and a photo's way in an
email. To feel for a cable the P4 runs the USB port while the start screen is up, and there the P4's own radio is held off for a
DM-32UV as it is in the app. Settings > **Always show the DM-32** has the app there without a cable as well: for the messages, emails
and tracks that are kept here, a codeplug, or when a satellite comes. The start screen doesn't run the port then. (A port that
made the P4 stop isn't run by itself again: the app is always there then, and the **Battery** page has a line to let it be tried once
more.)

**The USB socket only has power while the P4 is fed from outside**: through one of its USB-C sockets, by a charger,
a power bank or LilyGO's battery pack. On its own battery alone, or the keyboard's, the socket has no 5 V, the cable's
chip is dead and the P4 sees nothing in it, so the app isn't there either. The app's first page says so whenever no cable is found, and says outright
that the socket has no power when the P4 can tell it is running on its battery. The wide socket and the USB-C socket
beside it (not the Basic USB one) are the same port: use one or the other.

**Leave the USB port on** is the switch at the very top of the app's first page:

- **Off**, as it starts: the USB port and the link to the radio shut down when you go on to another app, and start again when
  you come back to this one or to the start screen.
- **On**: they keep running in the other apps, with the start screen up and with the screen off. The radio's messages
  still come up over whatever you are doing, and a tap on one opens it in the DM-32 app. A small handheld at the top of
  the screen says the link is running, and the DM-32 row on the start screen says how it stands. It is kept, so the
  port and the link then start with the P4 as well. It uses more battery.

**The cable** is the radio's ordinary programming cable, a USB serial cable. Ones with a CH340 or CH341, a CP210x, an
FT232 or FT231X, an older PL2303 (USB 067B:2303), or a chip that follows the USB serial class by the book (a CH9102,
a CH343) are known. Any other is named on the page, with its USB numbers, as not one this can use.

| Tab | What is on it |
|---|---|
| **Radio** | The cable and the radio found on it; the radio's channel, frequency, mode and power, **RX** or **TX** as it happens, its battery. Then where each thing below stands |
| **Messages** | APRS text messages through the radio's own APRS, on its APRS frequency and under its callsign: conversations by station, a new one to any callsign, how each of yours went (waiting, sending, delivered, not delivered, refused), with or without asking the station to acknowledge. One that didn't get there goes again at a tap. Hold a message to delete it; the bin deletes the conversation, from the radio's list too. One that comes is said over whatever is up, and counted on the tab |
| **Pictures** | Slow scan TV through the radio: the picture it is hearing as it comes, in color, or the last one; **Send a photo**, or a test picture; **All photos**. See below |
| **GPS** | The radio's own position (grid reference, height, speed, satellites, how old its fix is, how far it is from the P4), **Show on map** and **Go to it**; its waypoints and its courses, each to show on the map, go to, or copy into the P4's own; **Its track by the day**: see below; its trip computer |
| **More** | **Mail**: email through your home station: see below. **Packet radio**: a terminal, a mailbox, and who is on the channel: see below. **Voice memos** sent as packets: see below. **DMR data** and **70 cm link**: messages, photos and files: see below. **Satellites**: when they pass, and the radio on one: see below. **Voice on FM**: see below. **APRS beacon**: the radio's callsign, frequency, position and path, and **Send position now**, followed until the radio says it went, waited for a clear channel, or failed and why. A radio on another country's APRS frequency sends nothing, and can be set to New Zealand's 144.575 MHz from here. **Weather station**: a Kestrel DROP's readings sent on down the cable as they come, for the radio to show and to put in its beacons. **Codeplug**: its channels, zones, contacts and RX groups, backed up, changed and written: see below. **Firmware**: a newer Tropo fetched, and put on the radio: see below. **Contour map**: what the radio draws contour lines from, loaded into it: see below. **The cable and the radio**: what is in the socket, the radio's Tropo, how many questions were answered |

With that it does what Tropo Pi does with one radio down its cable. Still the Pi's alone: being the mail's home
station, several radios at once, and RadioFoundry's own Codeplug Editor (CSV and CHIRP files). NZART's repeater maps and
band plans, which the Pi keeps as well, aren't on the P4 either.

Good to know:

- The radio keeps its newest eight messages, until it is switched off. The P4 keeps what it saw of them, and yours, up
  to 200 in its own memory, card or no card, and they are there again when it is switched on. One of yours that was
  still waiting for the radio when the P4 was switched off isn't sent later by itself: it says so, and a tap sends it.
- With **Leave the USB port on** off, nothing is sent down the cable while another app is up (the start screen isn't one), and the port's own
  electronics are off. The socket's 5 V isn't the P4's to switch: a cable left in it keeps its power for as long as the
  P4 is fed from outside.
- While the cable is in and the port is on, the P4's processor doesn't slow down with the screen off, which costs some
  battery.
- A cable that isn't found: take it out and put it in again with the screen on.
- A message of yours waits for the one before it: the radio takes one at a time.

### Pictures through the DM-32

Open **Tools > SSTV** on the DM-32UV: it only hears and sends pictures with that screen of its own open, and the
**Pictures** tab says so until it is.

- **Hearing**: the radio measures the tone on its FM channel 4000 times a second and hands that down the cable; the P4
  reads the picture out of it, in color, whatever the mode: Robot 36 and 72, Martin 1 and 2, Scottie 1, 2 and DX, PD 50,
  90, 120 and 180. It is drawn as it comes, straightened when it has ended, and kept with your photos (in `inbox` on
  the card; without a card the newest 30 in the P4's own memory), from where it can be sent on like any other. This
  goes on in other apps while **Leave the USB port on** is on: a picture that begins and one that has come are said
  over whatever is up.
- **Sending**: **Send a photo** here, or **SSTV** beside any photo. The page has the mode, how long it takes and the channel
  it goes out on. The radio waits for the channel to be clear, does its own checks and uses its own power; **Stop** here
  or PTT on the radio ends it. It goes on when you leave the page, and the Pictures tab leads back to it. Your callsign
  and the time are along the top of the picture, and the callsign after it.
- **Send a test picture** has four that need no photo: color bars, gray steps, a grid with a circle (a picture that leans shows there)
  and a test card, with your callsign on them. They are to see how a picture comes out at the other end.
- It is ordinary SSTV on FM: any FM receiver with an SSTV program beside it draws it, and so does another DM-32UV with
  Tropo.

### Voice on FM

Under **More**, and on the first page. Hold the button and talk, up to 30 seconds, and let go: the P4 brings the quiet
parts of it up to the loud ones, sends it down the cable, and the DM-32UV puts it on its FM channel, with its callsign
in Morse after it. **It isn't live**: it goes out once you have let go, and what the radio hears isn't heard here.

- The channel has to be FM, in an amateur band, and one the radio may send on; the page says which of these it isn't.
  A channel with a short time-out takes only as much as fits in it.
- With LilyGO's keyboard on, the space bar or the key with the microphone is the button. A press while it is on the air
  stops it, as PTT on the radio does.
- Leave the page while you are talking and nothing is sent.

### Its track by the day

The DM-32UV logs a point of its track every 5 to 50 m while its GPS has a good fix, and writes over the oldest when its
memory is full. The P4 copies it whenever the radio is on the cable, only what is new: all of a full one takes a couple of
minutes, by the speed of the cable, and goes on in other apps while **Leave the USB port on** is on. **GPS > Its track by
the day** has every day it went anywhere, by New Zealand's clock:

- Each day has a drawing of its track, how far it went, from when to when, how much it climbed and how high it was. **On
  the map** puts it on the P4's map as a yellow line, its start green and its end red, with all of it on the screen; it
  stays there, in the other apps and on the sea floor in 3D as well, until you tap the cross beside its name.
- **GPX file** writes the day, with the radio's waypoints near it, to `inbox/` on the card, where the phone app finds it
  too; the row at the foot of the list writes every day in one file. A maps program on a computer or a phone opens it.
- **Deleting a day** (the bin on its page, or on the list for several at once) takes it from the P4 and from the radio's
  own track, which the radio does in its own time, a few seconds for each. With the radio away it waits until that radio
  is on the cable again, and the page says so. What the radio logs later that day is a new track of it.
- The days are in `dm32/` on the card, in a folder for each radio, and stay there when the radio's own track is cleared
  or written over. Without a card they are kept in the P4's own memory, apart from the card's. With no radio on the cable
  the last one's are shown.

### Packet radio

**More > Packet radio**, with its switch on, makes the DM-32UV a 1200 baud modem on the FM channel it is on: it hands the
P4 every packet it hears and sends the P4's, while its own APRS goes on as before. Leave **Tools > APRS > KISS on USB**
off on the radio. The page says what the channel can do: sending takes FM simplex in the amateur band, on a channel the
radio may transmit on; on a repeater's it only hears. It is off each time the P4 is switched on, and ends within 30
seconds when the cable comes out or the USB port goes off.

- **Terminal.** **Connect** to a BBS, a node or another station (`ZL2BBS-1`; out of reach, `ZL2BBS-1 via ZL2DIG`), then
  write and send; **Enter** alone is an empty line, which is *more* on most BBSs. Not connected, what you write goes to
  everyone listening, and what others say that way shows here too. Somebody can connect to you as well: it is said over
  whatever is up. Its letters are all of one width, 41 across the screen and 80 with the P4 on its side, which is what
  BBSs write for. The three dots have **Disconnect**, **Save it as a text file** (in `inbox/`) and **Clear it**. With
  LilyGO's keyboard on, typing begins a line.
- **Mailbox.** Your own little BBS: stations connect to your callsign with number 1, see what is for them (`L`), read it
  (`R 3`), leave a message for you or somebody else (`S ZL3KEA`) and say bye (`B`). What is left for you is said over
  whatever is up and counted on More; you can answer, or leave one for a station to collect. Up to 60 messages, kept in
  the P4's own memory over a restart.
- **Stations heard.** Everyone on the channel: when, how often, direct or through which digipeater. One that sends APRS has
  its place and how far that is, what it is, how it moves, its height, what it says and its weather; repeaters and events
  that are sent as objects have lines of their own, and so has what an iGate passes on from the internet. For APRS put the
  radio on 144.575 MHz (432.575 on 70 cm). **Message** writes to a station through the radio's own APRS, **Connect** is the
  terminal, and **On the map** and **Go to** do that.
- **On the map** they are with the P4's own stations, each with a picture of what it is and an edge that says how it was
  heard: green direct, blue through a digipeater, purple from the internet. An arrow is the way it moves, and a dashed
  line where the one you tapped has been. Pale: nothing for half an hour. **Stations heard** under the map's layers shows
  and hides them.
- **Monitor** is each packet as it went by, yours in color.
- **Setup**: the numbers after your callsign for the terminal and the mailbox, where what you say to everyone goes and
  through which digipeaters, an identification beacon (off unless you set one), and apps on the Wi-Fi.
- **Apps on the Wi-Fi**: with **Let apps use the radio** on, the radio is a KISS TNC for APRSdroid, PinPoint, YAAC, Xastir and others on a
  phone or a laptop. In the app choose KISS over TCP: `192.168.4.1` on the P4's hotspot, or the P4's address on your Wi-Fi, which the page
  says, and port 8001. Each app gets every packet that is heard and sends its own; up to four at a time. Packet stays on while one is
  connected, with the terminal and the mailbox off unless you have it on yourself. It is off at first: anyone on the same Wi-Fi could use
  it, though the radio sends nothing that isn't from its own callsign.

Connected mode is AX.25 2.2 (modulo 8, 128 bytes a packet, two of them out at a time, which fits the radio's queue), the
same as Tropo Pi's, so it works with it and with FBB, BPQ and JNOS BBSs and nodes. Every packet carries your callsign: the
radio sends no others. Use a packet channel of the band plan for it, not the APRS one.

### Voice memos as packets

**More > Voice memos.** Hold the button and talk, up to 30 seconds, and let go: the P4 packs it with Codec2 and the DM-32UV
sends it in packets, for another P4 or a Tropo Pi with packet on to put together and play. It is in Tropo Pi's own format, so
either hears the other. **Say your callsign in it.** Packet comes on for it by itself, and goes off again after.

- **To** a station or to anyone. The station it is for asks for the pieces it missed, twice at the most; anyone else has
  silence in their place. **Sound** is Clear (Codec2 at 1300 bits a second: 10 s of it is about 20 s on the air) or Short
  (700: about half that, and harder to follow).
- One that comes while packet is on is said over whatever is up. Tap it to hear it; hold it to send it on or delete it. How
  much of it is missing is beside it. The newest 16, heard and sent, are kept in the P4's own memory.
- Codec2 is open, nothing is hidden, and each memo begins with a line of plain text that says what it is and where its format
  is written down. No memo is on the air for more than two and a half minutes, the pieces asked for again among them.

This isn't **Voice on FM**, which any FM radio hears as it is.

### Messages, photos and files as data

There are two ways, each with a row of its own under **More**, a switch that is off each time the P4 is switched on, and one
list of all that was said, with the photos in it. Another P4 has both, and so has a Tropo Pi with its radio.

- **DMR data** is to one other station's DM-32UV, as DMR's own data. Both radios have to be on the same DMR channel: simplex, in an
  amateur band, without a privacy key. Each needs your callsign (its **Tools > APRS**) and a DMR ID of its own. **The other
  station** is that radio's DMR ID, with a name to call it by.
- **70 cm link** is to any station on the link: a Tropo Pi with its radio, a T-Deck, a T-Beam, another P4's own radio. The
  DM-32UV has to be on the link's channel (FM, 25 kHz wide); the page says which that is, and **Channel** sets it in the radio.
  This radio has the slow level of the link alone.

Write on the line at the foot of the list; the button with the picture sends a photo, the one beside it a file from `inbox/`.
**Send** on a photo's own page asks which way too, while one of these is on.

| | DMR data | 70 cm link |
|---|---|---|
| A message | 500 letters | 600 letters, to one station or to everyone |
| A photo: small, medium, large | 4, 8 or 16 KB: about 30 s, 1 min, 2 min | 2, 5 or 10 KB: about 35 s, 1 min 15 s, 2 min 30 s |
| A file | 16 KB once it is packed, which makes a GPX file or a text many times smaller | 10 KB |

The times are worked out from how fast each goes when nothing is lost. **Test the link**, on DMR data's page, sends a short piece
to see whether the other radio is there, or 5.5 KB to see how fast it really is.

- **A photo is made to fit first**, as sharp as so many bytes let it be, which takes some seconds. It goes as a WebP: that small,
  a JPEG is hardly a picture any more. With **Time and place** on it says when, where and by whom it was taken. Photos that come
  are among the P4's own, and can be sent on; they can't be turned.
- **What is said under each of yours**: *waiting to go*; *going*, with how much of it has; *received*, when all of it is there.
  Over DMR there is a step before that, *the radio there has it*: the other radio has acknowledged every piece, and the P4 or the
  Pi behind it hasn't answered. It may be off, or have its switch off, or be a station of another callsign, which doesn't answer.
  *Not delivered*: tap it for why, and to send it again.
- A piece that doesn't get there goes again by itself. Nothing of yours is on the air for more than two and a half minutes, that
  included: what doesn't fit in it stops, and says so.
- What comes is said over whatever is up, and counted on More. The newest 120, both ways together, are kept in the P4's own
  memory. What was still waiting when the P4 was switched off isn't sent later by itself.
- Every piece begins with your callsign in plain text, and nothing is encrypted: the radio sends no data on a channel with a
  privacy key. What each piece says, and how files are packed, is written down for anyone to read: DMR data in Tropo Pi's guide
  (its `pi/README.md`), the link in `docs/air-link.md`.

### Mail

Email where there is no phone signal. What you write on the P4 goes by radio to your own home station and out from there; what has
come for you comes back the same way, when you check in. It is Tropo Pi's mail (**Mail** in its `pi/README.md` has all of it), so
the P4 checks in with a Tropo Pi, and there are three kinds of station:

- **In the field**: this P4, with its DM-32UV on the cable.
- **The home station** is a Tropo Pi with a DM-32UV of its own, on all the time and on the internet, set up there under **More >
  Mail > At home**: it reads the mailbox and sends the mail. That part isn't one for a P4.
- **A relay**, where those two can't hear each other: a third DM-32UV somewhere that hears both, on a Tropo Pi or on another P4.

All of them use your callsign, each with a number of its own after it: by custom 7 in the field, 10 at home and 2 for the relay.

**To begin**: More > **Mail** > **In the field**, and **Home station**, its callsign with the number (`ZL1ABC-10`). The radio needs
your callsign (its **Tools > APRS**), and to be on the mail channel, 144.650 MHz FM unless you change it at every station. Then
**Check in now** calls home, what is in the outbox goes, what waits for you comes, and the radio is out of packet mode again.

- **Write**: to up to ten addresses, a subject, 1500 letters, photos and files. A photo is made to fit, **Small**, **Medium** or
  **Large** (2.5, 4.1 or 5.9 KB); a file may be 5 KB once it is packed, which a GPX file of a day's walk often is. A bar shows how
  much of a minute on the air it comes to, which is the most for one email. It is kept as you write it. **To the outbox** and it
  goes at the next check-in. A photo's own page has **In an email** under **Send**. Leave **Let them answer** on, and your home
  station lets what they write back through.
- **What comes**: the text, 1500 letters of it at a time (**Get the rest next time** for more), photos made small enough at home,
  and files up to 5 KB. The photos are then among the P4's own, and the files in `inbox/`. A line at the end says what was too big
  to come. Mail from anybody you haven't approved stays at home, as do sign-in codes, bank notices and newsletters.
- **A check-in** puts each station on the air for two and a half minutes at most, some 6.5 KB a minute: a few ordinary emails each
  way. What didn't fit is listed under **Waiting at home**: tap one to have it first next time. A piece that is lost goes again in
  the station's next turn. **Stop the check-in** stops it at once.
- **Nothing is crossed off before it is there.** An email leaves the outbox once home has the whole of it and its check is right;
  home is told that you have one once the P4 has written it down. **Gone** then says *At home*, and after the next check-in
  *Mailed*, or why it didn't go.
- The newest 80 that came and 30 that went are kept in the P4's own memory, card or no card, and up to 20 to go.

In **Setup** (the gear):

- **Check-ins go by**: **FM packet**, on the mail channel; **DMR data**, on a DMR simplex channel, to the station that DMR data's
  page has as the other one, a little quicker; or the **70 cm link**, on the link's channel, where each frame is acknowledged and
  takes nearly twice as long. On the link this station's number has to be the radio's own (the page says so when it isn't). The home
  station has to be set to the same one.
- **Relay**, with FM packet: **Off**; **If it has to**, when home doesn't answer two calls, and by whichever way worked last the next
  time; or **Always**. Everything then goes on the air twice, so each end has half the time.
- **Power**: the radio's own setting, or one of its five levels, which is put on the radio before mail's first frame and taken off
  some seconds after its last. The P4 writes down what the radio had before it changes it: switched off in the middle, or with the
  cable pulled out, it puts that back when it finds the radio again. If you change the power on the radio meanwhile, yours stays.

**A relay** needs its radio left on the mail channel, the P4 fed from outside and **Leave the USB port on** on. It sends only inside
a check-in that your field station began, and only what your own field and home stations sent.

Mail goes on the air in the open, for anyone to read, and only personal mail may (New Zealand's amateur licence: nothing for
business, nothing encrypted). The form of it is written down in Tropo Pi's guide.

### Satellites

**More > Satellites** is Tropo Pi's page of the amateur satellites: the 70 or so it lists, with what each has on the air,
when they pass over where you are, and the DM-32UV told to follow one. All of it but following works with no radio on the
cable, and none of it sends anything: the PTT stays yours.

- **Elements first.** When a satellite passes is worked out from the elements of its orbit, which are good for a week or
  two. AMSAT publishes them every day at `www.amsat.org/tle/daily-bulletin.txt`; the P4 has no internet of its own, so they
  come in one of two ways. **From the card**: save that page as a file into a folder named `sat` on the card (`.txt`, `.tle`
  or `.kep`; a file from CelesTrak does as well), and the P4 reads it when the card goes in. **From your phone**: save it
  there, or copy its text, while the phone has the internet; then open the P4's own page on it (**Phone app**) and hand it
  over under **Satellites**. They are kept in the P4's own memory, card or no card, a newer set takes an older one's place
  and never the other way, and the page says how old they are.
- **The list** has the next pass of each in the coming day, the soonest first: when, from where, how high and where it is
  at its top. **FM**, **Linear**, **Packet**, **Pictures** and **All** choose which. It is for where the P4's GPS says you are,
  or the DM-32UV's, or the last place it knew. Passes that top out under 10° don't count, or whatever you make that under
  **Elements**.
- **One of them**: the pass drawn across the sky as on a map, north up, the horizon its rim, with the satellite on it while
  it is up; what it has on the air, with the tone, the notes AMSAT has, and the frequencies to use this moment; what
  Doppler does to them from its rise to its set; its passes in the next two days, each drawn at a tap; whether it is in
  sunlight. **Your own frequencies** takes others for one whose have changed.
- **The radio's ten.** The DM-32UV holds up to ten, with their elements and frequencies. Add one from its page, and **Load
  into the radio** gives it all of the ten, in place of what it held: it takes them whole or not at all, and the P4 reads
  them back. Only FM and packet modes with both frequencies on the radio's 2 m and 70 cm can go, with elements under 30
  days old; the list says what keeps one out.
- **Tune the radio to it.** The radio goes to its frequencies with the tone set, shows it on its own screen, and corrects
  both for Doppler through the pass from its own GPS and clock, as when you pick a pass on its Tools > Satellite. The page
  shows where Doppler has it. **Stop following**, or Back on the radio, puts its channel back. One picked on the radio
  itself shows here too.
- **Tune by itself** has the radio go to each of its ten as it rises, and back to the channel it was on when it sets: the
  higher one when two are up. It says so over whatever is on the screen. It goes on in other apps while **Leave the USB
  port on** is on, waits for the radio's GPS fix, and leaves alone a pass you stopped.

Which satellites are working changes from day to day, and Tropo Pi's list of what operators heard needs the internet:
`status.amsat.org` has it. Frequencies and tones are AMSAT's as they were on the day the page shows. Satellites in high
orbits aren't worked out.

### The codeplug

More > **Codeplug** has what the radio works with: its channels, zones, contacts (talkgroups and people, for DMR) and RX groups (the
talkgroups that a DMR channel lets you hear), and its name and DMR ID. It is what Tropo Pi's **Codeplug** page is, on the P4.

- **It is backed up by itself.** A few seconds after the radio is found on the cable, and every ten minutes after that, the P4 asks it
  whether anything is another than it was, which takes a moment, and keeps a copy when it is. **Read it from the radio** does that
  now. The VFO, and the channel you were last on in each zone, don't count. The newest 30 of each radio stay, in the P4's own memory.
- **It can be changed with the radio on the cable or not.** Tap a channel, a zone, a contact or a group to change it, **+** for a new
  one, and the glass to find one by a part of its name. A channel has its frequencies (what it sends on goes along when you change
  what it hears), mode, power and time-out; for FM its tones, bandwidth and 1750 Hz burst; for DMR its color code, timeslot, contact
  and RX group. What the radio couldn't have isn't taken, and the page says why. Names are sixteen letters, eight for the radio's own,
  and written without macrons: the radio has none.
- **Your changes stay on the P4 until Write**, over a restart too, and the page counts them. **Discard** goes back to what the radio
  has. **Write** first reads the radio's codeplug again and keeps that as a backup, then writes only the parts that differ and checks
  them. A DM-32UV takes all of it before it puts any of it in: with the cable pulled out or either of them switched off in the middle,
  it has the old one or the new one, never some of each.
- **If the radio's codeplug has changed since you began**, on its keys say, nothing is written and the page asks. **Write anyway** puts
  each channel, zone, contact and group that you changed in whole, and leaves everything else as the radio has it now.
- **Backups** lists them, with why each was made. One can be written to the radio it came from, whole, after what that has now is kept
  as well; or opened, to look at or to change; or saved as a file.
- **Files** go through `inbox/`: **Save as a file** makes a `.bin` that the Codeplug Editor and RadioFoundry's tools on a computer
  open, and **Open a file** brings one of theirs in as changes, so that you see what it would change before you write it.

What this doesn't show (APRS settings, locations, talker alias, quick keys) stays as it is, and so do the settings that the radio keeps
in there for itself, but for a backup that goes back whole. The radio needs a Tropo with the fast codeplug protocol; the page says so
when it is too old.

### Tropo on the radio

More > **Firmware** puts a build of Tropo on the DM-32UV down its cable, with the radio on and running Tropo: no key has to be held, and
it takes a minute or two. The radio's codeplug, settings and codec stay. It is Tropo Pi's **Firmware** page.

- **Look for a newer build** goes to the page on GitHub where each change of Tropo that builds is released, over Wi-Fi, and fetches the
  newest if it isn't here. **Take one from a file** takes one out of `inbox/`: a build's `.bin` with the `.json` of the same name beside
  it. A build is only taken when that says it is for the DM-32UV and its SHA-256 is right. The newest three stay in the P4's own memory,
  and the one that the radio runs.
- **Install** first keeps the radio's codeplug as a backup. The Tropo on the radio then makes way for a small program, RadioFoundry's,
  that says what is in the radio's memory; only what differs is written, 4 KB at a time, each read back at once and all of it again at the
  end. Then the radio starts again, and the page says which Tropo it has come back with. What starts the radio and its codec are never
  written.
- **Stop** works until the first of it is written: the radio is then started again as it was. After that it goes on to the end. The page
  can be left, and so can the app: the USB port stays on until it is over.
- **Cut short?** The cable pulled out, or the P4 switched off: the radio waits for as long as it is on. Put the cable back in, open the
  page and **Go on with it**. Don't switch the radio off in between: it may have half of each, and then doesn't start.
- **A radio that doesn't start**, or that has its maker's firmware, takes Tropo only in its update mode: see below.
- The first time, a copy of the radio's codec is read out of it and kept here, for that. It takes nine seconds more.
- It isn't begun with the radio's battery under 20 %, while the codeplug is being written or the contour map loaded, or while a mail
  check-in goes on.

### A radio that doesn't start

More > Firmware > **If the radio doesn't start** puts Tropo on a DM-32UV in its update mode: one that was switched off in the middle of
an installation, that has its maker's firmware, or that has lost its codec. Its maker's own loader takes it, which is there whatever has
become of the rest of the radio.

- The page says what to do with the radio: switch it off, hold **PTT and the side key just below it**, and switch it on with both held. The
  green light comes on and the screen stays dark. The P4 sees that by itself, and goes on.
- That wipes the radio's whole program, its codec too, and writes both again. It takes about three minutes. Its codeplug and settings are
  kept somewhere else and stay. When the radio has started, all of its program is looked at once more, as with an ordinary installation.
- **The codec** is what DMR voice needs. It is the maker's, and in no build of Tropo. When Tropo has been put on the radio from here before,
  a copy of the radio's own is here. Otherwise **Take the codec from a file** takes it out of the maker's firmware file, put into `inbox/`:
  `DM32.01.01.049.bin` or any other that Tropo's own tools know, by its SHA-256.
- **Cut short?** The page asks for the radio to be switched off and on again with the keys held, and begins anew. Until it has been done to
  the end the radio doesn't start, and the P4 says so wherever it looks for the radio, also after it was switched off itself.
- **Stop** works while the radio is waited for, not while it is being written.

### The radio's contour map

More > **Contour map** loads what Tropo draws contour lines on the radio's own map from: heights of the North Island, 6.5 MB, in the same
file that Tropo Pi has for it.

- **Fetch the map** gets that file from Tropo Pi's page on GitHub, over Wi-Fi, and puts it on the card as `maps/north-island.topo`. It can
  as well be copied there on a computer (it is `pi/maps/north-island.topo` in Tropo Pi). It is only used when its own checksums are right.
- **Load it** takes about 20 minutes. The page and the app can be left, and everything else with the radio goes on meanwhile; the USB port
  stays on until it is over. Only what the radio hasn't already is sent, 4 KB at a time, and all of it is checked at the end. The piece by
  which the radio knows that it has a map goes last, so it has the whole of one or none.
- **Stop** it, pull the cable out or switch the P4 off, and what the radio has got so far stays in it: **Go on** loads the rest.
- **Look at it** says what the radio has: this map, so much of it, another one, or none. **Take it off the radio** is over in a moment.
- It lies where the second part of the radio's DMR ID database goes, the callsigns that it shows for DMR IDs. About 17,000 of them fit
  beside it. With more than that in the radio nothing is loaded until you have said that they may go.
- Putting another Tropo on the radio leaves it there. The radio's Navigation settings > **Contour lines** switches the lines off and on.

### The P4's own radio, and a 5 W radio beside it

A DM-32UV sends 5 W. A cable's length from the P4, on 70 cm, that puts more into the P4's receiver than the +10 dBm
its radio chip is made to stand (roughly +6 dBm at a metre and +16 dBm at 30 cm into the antenna inside, by the
distances, not by measurement). On 2 m there is far less to worry about. So:

- **Once a DM-32's cable is plugged in and found, the P4's own radio is held off**, whatever its setting says. Until
  then it listens as usual, with the DM-32 app up too. When the cable goes, the P4's radio stays off for another 30
  seconds, so that a plug that works loose doesn't switch it on beside a radio that is sending.
- That is so in every app while **Leave the USB port on** is on: **433 radio** then says it is held off for the DM-32.
  With it off, leaving the DM-32 app puts the P4's radio back on, even with the DM-32 still plugged in, and says so.
- **Protect the P4's radio** is the switch for all of it, on the app's page for the P4's own radio (the row is on the
  app's first page and under More). Switched off, the P4's radio listens whenever it is turned on, with a DM-32
  connected too, and nothing protects its receiver: the app asks before it lets go, and its first page then says
  **Listening, not protected** in the warning color. Switching it back on takes effect at once. Either way it is kept
  until it is changed.
- **Off means off the antenna**, here and whenever the radio is switched off under Radio: the radio module's own
  switch between sending and receiving is held on the sending side, with nothing sent, which takes the receiver off
  the antenna; and the antenna switch is turned to the port that isn't in use. Once a second the radio chip is asked
  what it is doing: anything but standby is put back to standby. **Keep the MMCX1 socket empty** unless **Antenna**
  says it is the one in use.
- That first switch is inside the radio module, and how it is wired is taken from how such modules are made, not from
  a drawing of this one. If it is wired otherwise, the antenna switch still does its part.
- **None of it holds with the P4 switched off at its battery switch**: the switches have no power then, and nothing
  says where they rest. Keep the DM-32UV on low power or a couple of metres away, or leave the P4 on with its radio
  off.
- With the P4's radio on and listening it has to be on its antenna: only distance or low power protect it. That is so
  whenever it isn't held off as above. The P4 only knows of a DM-32 on its cable: one that is merely near it, it can't
  know of.
- A transmitter this close can also get into the cable, which shows as the cable dropping out, not as damage:
  clip-on ferrites on the cable help, a USB isolator more.

## What isn't there

Ethernet isn't used, nor are the other radios on LilyGO's keyboard. The camera takes photos, not video. A file that isn't
a photo is picked in the phone app, as on the T-Deck. FM voice, DMR and receiving SSTV can't be done with the radio
chip inside; FM voice, SSTV both ways and DMR data can be with a DM-32UV on the USB socket.

## How it is built

- `main/p4/hw_p4*.c` is the board: pins, addresses and the order of turning things on are LilyGO's own, as facts;
  the code is this project's, apart from the start-up values of the TFT and of the camera (`hi8561_init.inc`,
  `ov2710_init.inc`) and the numbers for the camera's colors (`camtune.c`), all Apache-2.0. `main/p4/` has the screens
  too: `draw.c` (letters and shapes), `ui.c` (fingers, lists, sheets), `keys.c` (the keyboard), and one file for each
  page.
- Photos: `hw_p4_cam.c` runs the camera (an OV2710 on the MIPI-CSI lines, with the P4's own image processor),
  `jpgenc.c` packs JPEG, `picture.c` reads what a file says of itself and draws it at any size, `photo.c` is the store,
  and `sstv.c` works out slow scan TV's tones.
- The sea floor in 3D: `sea3d.c` is its page, and `relief.c` draws the ground: squares of 128 x 128 cells in thirteen
  sizes, with the light on each dot worked out beforehand (`tools/sea3d/`), from the nearest to the farthest, in bands
  small enough for the chip's own cache, one core from the top and the other from the bottom until they meet.
  `rows_p4.S` enlarges the moving picture with the P4's vector unit, eight dots at a time; `rows.c` tries it against
  plain C when the page opens and uses it only if it does the same. `deep.c` is the radio's side: the second core, the
  memory, the GPS and the track, the tide, and a task that reads the squares; what else is on it, and the cards of that,
  `map.c` draws with what it draws the flat map's with; `squares.c` finds them on the card and `sqpack.c`
  unpacks them. `host/deep_card.c` makes a small map for the tests.
- The screen has three frames, so that drawing never waits for the panel, and the bars round the 3D map aren't drawn
  again while only the map moves. Their memory is the same from the start on (`hw_p4_lcd.c`): ESP-IDF's driver would
  take it from the heap anew each time the screen comes on, and is built to ask there (`main/CMakeLists.txt`).
- `components_p4/` is Espressif's ESP-Hosted, which reaches the C6, and Espressif's USB serial drivers, which open the
  DM-32UV's cable (its `README.md` says from where).
- Held sideways: `held.c` works out which way that is from what the motion sensor feels, `draw.c` draws every letter and
  shape turned, straight into the frame (the panel can't turn it), and `ui.c` sets a page in two halves (`draw_book`): the
  page's own drawing is run three times, once to measure it and find where it may be cut (`ui_cut`), and once for each half.
  A page that lays itself out asks for a half with `ui_pane`.
- LilyGO's keyboard: `kbd.c` is what its keys are, and its two chips down their two wires, which are worked by hand because
  both of the P4's own I2C ports are taken. There is nothing of the P4 in it, so `host/test_kb.c` runs it on a computer
  against a made-up board, bit by bit: pushed on and pulled off at any moment, keys faster than they are asked for, a wire
  that is stuck. `hw_p4_kb.c` has its pins, its light and its other radios' sleep. `ui.c` marks what Enter would press, and
  Enter is one finger more, so that whatever a finger does it does. A page with keys of its own takes them first
  (`scr_t.key`). The tests go over every page they come to with the arrows, and check that everything a finger could press
  can be come to; then keys are pressed at random (`p4-sim --shake-keys`), with the board pulled off and put on.
- The clock on a socket: `ds3231.c` finds the DS3231, watches for the moment one of its seconds begins, and sets it at such a
  moment, down the keyboard's two wires or the second socket's, by hand as well. Nothing of the P4 is in it either:
  `host/test_ds3231.c` runs it against a made-up chip that gains, is set at any moment of a second on any day up to 2099, loses
  its battery, is pulled off in the middle of a byte and won't take what it is told. `hw_p4_kb.c` has its pins and hands what it
  says to the other tasks; `starscr.c` has what Star fix makes of it (when it is set, how fast it runs, which clock a fix goes
  by), and `p4-sim` lives with a made-up one for some days.
- The apps: `launch.c` has the start screen and each app's tabs; `ui.c` draws whichever app's tabs are up, and
  `ui_go` takes a screen to its tab in an app that has one, or puts it over what is up in one that hasn't. Tropo
  complete's tabs and screens are unchanged: every picture `make -C host p4-shots` took of them before the apps is the
  same byte for byte after, but for twelve of pages that were scrolled down, where a card's rows came apart once its top
  had gone over the top of the glass, and don't any more. Since they turn with the radio they are still that upright, but
  for one more row in Settings; the tests turn every page they come to both ways, and check that whatever could be pressed
  upright can be, that none of it is behind the camera's hole, and that no text is cut short.
- Star fix: `starfix.c` is its sums, Tropo Tab's `web/starfix.js` in C, and knows nothing of the P4: the dots in a picture, which stars they are, which way was
  down, and what place that makes. `starscr.c` is its pages, and does the heavy work in the task that writes the photos. The camera
  (`hw_p4_cam.c`, `hw_sky`) then gives all 1920 x 1080 of its dots as its chip has them, ten bits each and past the P4's own image processor, for looks of just under two
  seconds that are laid on top of one another; the chip's start-up table for that is Espressif's (`ov2710_full.inc`). How those bits lie in the P4's
  memory isn't written down anywhere, so each picture is asked (`raw10.h`): read any way but the right one it is nonsense. The stars and the maps of
  how gravity leans are in `star_data.inc`, which `tools/stars.py` makes from Tropo Tab's. `host/test_star.c` holds the sums to Tropo Tab's, to made-up nights and to made-up
  pictures as the chip would give them, faulty dots and all; the simulator has a whole night over it, with somebody who turns the P4 when it asks.
- The tides: `tidecalc.c` adds up 64 waves, each at a speed of the moon's or the sun's, whose sizes and delays at each port
  are in `tidedata.inc`; `tides.c` is the pages. LINZ prints when it is high and how high, not the waves:
  `tools/tides.py` works them back out of its tables, by fitting them to the times and heights of some 4,000 highs and lows
  a port. `host/test_tides.c` holds the result against 3,255 of those (0.9 minutes and 3.2 cm off, rms), and against LINZ's
  table for a month of 2028 at Tauranga that wasn't used (within 3 minutes and 8 cm).
- The web browser: the program that reads and draws pages is NetSurf, changed for this screen and memory, built by itself
  (`browser/`, GPL 2) and kept in a partition of its own. `webload.c` reads it into memory when the browser is opened and puts
  it where a program may be run from; `webtask.c` is the task it runs in, on the second core, with a stack and memory of its
  own, and catches it when it falls. It draws the page in strips of 64 rows, those that are seen first, so that moving a page
  is only copying. `webscr.c` has the pages and buttons, `webkeep.c` the bookmarks, history and settings. All that is
  fetched goes through `webnet.c` (what may be fetched, four at a time, HTTPS before HTTP), `webwire.c` (one connection, its
  TLS and the look at its certificate, by ESP-IDF's mbedTLS) and `httpc.c` (HTTP itself). `host/test_http.c` gives that last
  one answers cut at every byte and spoilt at random; `host/test_webnet.c` speaks to pretend sites on the same computer with
  good, old, forged and mislabelled certificates (`host/web_server.py`), under the thread checker too. In the simulator the
  real engine reads pages from a pretend web (`host/webnet_host.c`), or from files of your own (`WEBMAP=`).
- The DM-32UV: `main/dm32_link.c` is the radio's debug link from the computer's side (Tropo's
  `docs/spec/debuglink.md`): a request in a frame, and the wait for its answer, one at a time. `main/dm32.c` is the
  cable's one owner, as Tropo Pi's `pi/radio_link.py` is: it finds the radio, keeps asking it how it is, and does what
  the screens (`p4/dmscr.c`, `p4/dmair.c`) queue for it. `dm32_tv.c` and `dm32_say.c` are its pictures and voice, which go
  before everything else because the radio plays them as they come; `p4/tvrx.c` reads slow scan TV out of what the radio
  measured, a little at a time; `p4/dmkeep.c` writes the messages down. `dm32_trk.c` copies the radio's track when there
  is nothing else to ask it, from the last place in its log that `p4/dmtrk.c` has, which keeps it in a file for each day;
  `p4/dmdays.c` has its pages. `p4/hw_p4_usb.c` is the USB socket. `host/test_dm32.c` runs the first two
  against a radio made up in `host/fake_dm32.c`, with answers late, garbled, in pieces and missing, the cable pulled
  out and the radio switched off in the middle of everything; with `NAVSIM=` the path of Tropo's own
  `tests/host/navSim`, it also reads the radio's real navigation code through its real debug link. The made-up radio
  itself was checked against Tropo Pi's own link code and decoders, which read out of it what was put in.
  Pictures were checked three ways: `host/test_tvrx.c` reads made-up signals in every mode, with noise, off tune, with a
  clock that is wrong and with pieces missing; Tropo Pi's own reader, given the same signals, draws the same pictures to
  within 2 parts in 255; and what the P4 sends down the cable was put through the radio's own transmitter code and read
  back, in all eleven modes. `p4-sim --again` is the P4 switched on after `p4-sim`, with what that left in its memory.
  `host/test_dmtrk.c` keeps a track with real files: walks, deletes, answers that don't come, the P4 switched off and the
  card changed at any moment, hundreds of times over, each time against a plain list of what should be there; and with
  `NAVSIM=` the radio's own navigation code gives its track, and deletes a part of it.
- Its packet radio: `p4/pkt.c` is the protocol, Tropo Pi's `packet.py` in C, which knows neither the radio nor the screens;
  `dm32_pkt.c` moves the frames, `p4/dmpkt.c` has the pages and the mailbox's file, and `p4/dmheard.c` the stations.
  `p4/kiss.c` has the apps on the Wi-Fi: `host/test_kiss.c` connects to it as they do, with frames in pieces, nonsense, one that
  reads nothing and one too many.
  `host/test_pkt.c` has two of the engines talk to each other, and use each other's mailbox, over a channel that loses up
  to 30 of 100 frames and repeats some. The same was done with Tropo Pi's own engine at either end, and 60,000 made-up
  frames, good and bad, read alike by both. Voice memos are `p4/pkmemo.c` and `p4/dmmemo.c`; `host/test_pkmemo.c` sends 400
  of them over such a channel, and they too were sent to Tropo Pi's own code and back.
- Its data: `p4/dmrdata.c` and `p4/linkdata.c` are Tropo Pi's `dmr_link.py` and `tlink.py` in C, which know neither the radio nor
  the screens; `dm32_dgram.c` and `dm32_70cm.c` move what they make to the radio and back, `p4/ddbox.c` is the list, and
  `p4/dmdata.c` has the pages and the files. `p4/webp.c` makes and reads WebP with libwebp, `p4/pack.c` packs files with zlib
  (both in `components_p4/`). `host/test_dmdata.c` has another of the same engines at the far end of a made-up radio
  (`host/fake_data.c`), with pieces lost, the radio full, silent, off its channel and pulled out in the middle, and 200,000
  damaged pieces. Each engine was also run against Tropo Pi's own code at either end, some 700 times, over radios that lost up to
  60 of 100 pieces: whatever was said to be there was there, to the byte.
- Its mail: `p4/maillink.c` is the field's and the relay's part of Tropo Pi's `mail_link.py` in C, `p4/mailfmt.c` the form of an
  email and `p4/json.c` the lists the two stations send each other; none of them knows the radio or the screens. `p4/dmmail.c` keeps
  the emails (a file each, from which the list can be made again) and hands the frames to packet radio, DMR data or the link,
  `p4/dmmailscr.c` has the pages, and `dm32_power.c` the power. `host/test_mail.c` has some 500 check-ins with a home station made up
  from the guide alone (`host/fake_home.c`), directly and by a relay, over a channel that loses up to 45 of 100 frames, then damaged
  frames, lists and emails, and the power with the P4 and the radio switched off in the middle. The same engine then checked in with
  Tropo Pi's own code, as its field station and as its relay, 1,680 times by all three ways, and 9,000 emails were packed by one and
  read by the other.
- Its codeplug: `p4/cplug.c` is the records, Tropo Pi's `codeplug_edit.py` in C; `dm32_cps.c` is the way down the cable, Tropo's fast
  codeplug protocol (its `docs/spec/cps-fast.md`); `p4/dmcps.c` has the backups and the order in which things are done, so that the
  radio is never written to before its own codeplug is in a file here; `p4/dmcpsscr.c` has the pages. `host/test_cps.c` reads and
  writes a radio made up from the specification (`host/fake_cps.c`), with answers lost and spoilt, its memory locked or failing, its
  codeplug changed meanwhile, and the cable pulled out after each request of a write in turn; edits of every kind on both sides are
  merged 400 times and each record looked at. With `CPSSIM=` the path of Tropo's own `tests/host/cpsSim`, the radio's real code is read
  and written as well. Random edits, some 12,000, made by Tropo Pi's editor and by this one left the same codeplug, byte for byte.
- Tropo for it: `dm32_fw.c` puts it on the radio as RadioFoundry's `stub/stubtool.py` does. `dm32_stub.h` is the small program from there,
  byte for byte (MIT, the RadioFoundry Authors): Tropo's stub entry takes it into the radio's memory, and from then on it is talked to in
  its own frames. `p4/dmfw.c` fetches the builds with the web browser's own way to the internet (`p4/webnet.c`: over HTTPS and nothing
  else), checks and keeps them, and writes down that one was begun before anything is sent; `p4/dmfwscr.c` is the page. `host/test_fw.c` puts
  builds on a made-up radio that keeps count of what is written where (`host/fake_stub.c`): over cables that lose or spoil up to 300 of 1000
  frames, with the cable pulled out at either end after each request in turn, the P4 switched off in the middle and gone on with, and a
  memory that doesn't keep what it is given. The same code put 54 images on the simulated radio in RadioFoundry's own tool, each in the
  right place and nothing beside it.
- In its update mode: `dm32_boot.c` speaks to the maker's loader (RadioFoundry's `docs/spec/hardware-dm32.md` 13.2) as their
  `tools/serial_loader.py` does, and `p4/hrcodec.c` makes the codec's place behind Tropo out of the maker's file, or knows a right one, as their
  `tools/hrc7000_codec.py` does. Nothing of the codec is in here: what is known of the maker's files is where in them it is, and their
  SHA-256. `host/test_fw.c` has a made-up loader: with things lost and spoilt on the way, the cable pulled out before each of the first things
  it is told and at many later ones, and one that takes a piece twice. The same code gave 40 images to the pretend loader in RadioFoundry's
  own tool, which refused some of the blocks the first time; and the codec's place came out the same as theirs, byte for byte, for all 13 of
  the files that they know, with made-up contents.
- Its contour map: `dm32_topo.c` is the way down the cable, the codeplug's protocol straight into the radio's memory, as Tropo's
  `tools/topo_write.py` loads it; `p4/dmtopo.c` has the file and the page. `host/test_topo.c` loads made-up maps into the made-up radio
  that the codeplug's test has: over cables that lose or spoil what they carry, with the cable pulled out after request after request and
  gone on with, beside DMR ID databases of both kinds that fit and don't. With `TOPOSIM=` the path of Tropo's own `cpsSim`, built with
  its contour map (`CONFIG_NAV_TOPO=y`), the radio's real code takes it as well.
- Its satellites: `p4/satcalc.c` is Tropo Pi's sums in C (SGP4), `p4/sats.c` keeps the elements and works the passes out a
  piece at a time in the task that writes the photos, `p4/satlist.inc` is Tropo Pi's list (`tools/satlist.py` makes it),
  `dm32_sat.c` is the radio's side and `p4/dmsat.c` the pages. `host/test_sat.c` checks the sums against two references that
  aren't from here: positions to a thousandth of a millimeter against the model's own C++ code, and 186 passes over three
  places against Skyfield, each rise and set to a third of a second. Passes are looked for with an orbit that is about right,
  in numbers the P4 has the hardware for, and made exact with the model: none was missed among two thousand of made-up
  orbits, each looked at every ten seconds. `host/test_sats.c` keeps them with real files. The
  loading was run against the radio's own store and command, built from Tropo's source (`host/sat_sim.c` says how; `make
  test SATSIM=`), and, with answers lost and late, against the made-up radio 400 times.
  `p4/hw_p4_usb.c` and Espressif's serial drivers, as they are, were run on a computer against a made-up USB host port:
  a CH340, a CP210x, an FT232, a PL2303 and a CH9102 as real ones describe themselves, each opened and set to 115200
  baud the way its chip is told, written to and read from, stuck, refusing, and pulled out at every moment of being
  opened and in the middle of a write; and the port itself shut down and started again at each of those moments, over a
  hundred times in a run, with cables coming and going, and what was left in it found again each time. That run is what
  found the two changes made to Espressif's driver (`components_p4/README.md`). Shutting down goes through Espressif's
  own code, in the order its examples have; a plug put in or pulled out within some millionths of a second of its last
  step can still trip a check in there that restarts the P4. The radio's guard (**The P4's own radio, and a 5 W radio beside it**) was run the same
  way against a made-up radio chip.
- The card: `sdcard.c` is what happens to it (found, lost, tried again, started again, kept for reading), with no
  hardware in it, so that `host/test_card.c` can run it on a computer under the radio's own file system code, against
  cards of 32 GB to 2 TB that other programs formatted and filled, with reads failing and cards pulled out in the
  middle of a write. `hw_p4_sd.c` is the slot. The file system is ESP-IDF's FatFs with three changes, made to a copy of
  it when the firmware is built (`tools/fatfs_exfat.cmake` says what and why): exFAT on, and two for an exFAT card that
  was pulled out half way through a write, which FatFs as it comes can't get past.
- The radio's reset and interrupt pins are on an I/O expander here, so `main/radio.c` asks the chip for its events
  over SPI instead of waiting for a pin: a thousand times a second while something is coming in, about 120 while not.
- `hw_p4_cable.c` is the socket the board is flashed by, for a tablet or a Pi: UART 0, whose speed they may put up. What
  they ask is answered by `main/cable.c`, as on the T-Beam Supreme, and `tablet.c` has what only this board can say: its
  settings and its state, read and changed on the screens' task, which they belong to.
- `battery.c` decides what is off, and `hw_p4_power.c` is the net under the savings that could stop the board: the first
  few times each is noted in flash before it is done and crossed off after.
- The program runs from PSRAM, so saving a track point doesn't stop the screen or the radio.
- `tools/p4assets/make_assets.py` makes the letters and icons (Atkinson Hyperlegible Next and Mono, OFL-1.1; Tabler Icons,
  MIT).

```
idf.py -B build-tdp4 -D IDF_TARGET=esp32p4 -D SDKCONFIG=build-tdp4/sdkconfig \
       -D SDKCONFIG_DEFAULTS=sdkconfig.defaults.tdp4 build merge-bin
```

`build-tdp4/merged-binary.bin` is the one-file image. It is for the ESP32-P4 these boards have, older than revision 3;
a newer chip refuses it, and needs `CONFIG_ESP32P4_SELECTS_REV_LESS_V3` taken out of `sdkconfig.defaults.tdp4`. The log
comes out of the Basic USB socket at 115200 baud, until a tablet or a Pi speaks to it there. A serial monitor has to keep
that port's RTS and DTR off: they go straight to the processor's reset and to BOOT, so one that has RTS on keeps the P4 in
reset, its screen dark, until it lets go.
