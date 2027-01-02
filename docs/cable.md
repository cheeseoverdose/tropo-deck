<!-- SPDX-License-Identifier: MIT -->
<!-- Copyright (c) 2026 The Tropo Deck Authors -->
# The USB cable: a LilyGO radio with a tablet or a computer

A T-Beam Supreme, a T-Deck or the relay on a T3-S3 on the USB cable of a tablet with
[Tropo Tab](https://github.com/cheeseoverdose/tropo-tab), or of a Raspberry Pi with
[Tropo Pi](https://github.com/cheeseoverdose/tropo-pi), takes the DM-32UV's place there: the tablet copies its GPS
track, shows its APRS, sends and gets messages, files and mail over its link, runs packet radio through it, and reads
and changes its settings. This is how the two talk. `main/cable.c` answers, `main/cable_usb.c` is the USB socket, and
Tropo Pi's `pi/radio_link.py` and `pi/radio_lily.py` ask.

It is the DM-32UV's own debug link (Tropo's `docs/spec/debuglink.md`), so most of what the tablet does needs nothing
new. Two things differ, because this radio does more by itself: it runs the whole link (`LINK`, operations from 16
up), and its settings are read and changed (`BOARD`).

**Not yet tried with a real radio on a real tablet's cable.** `host/test_cable.c` asks every command here, also
with wrong and random bytes, `host/test_deck.c` does it with the T-Deck's screens running behind it, and `host/cable_sim.c` runs the
firmware's own code as a radio on a serial port of the computer: two of them, with a pretend air between, pass Tropo Pi's
end-to-end tests (`tests/test_radio_lily_sim.py` there), two T-Decks, two T-Beam Supremes, one of each, and two T-Beam Supremes that only the relay
hears. `host/emulator.py` asks all three boards' real programs in Espressif's emulator.

Which boards: the **T-Beam Supreme**, the **T-Deck** and the **T3-S3**. The code that isn't about its own settings (`cable.c`, `cable_usb.c`,
`cable_ble.c`) knows no board; the `board_*` functions of `cable.h` are what each brings: the Supreme's and the T3-S3's are in
`main/tbeam/tb_json.c`, the T-Deck's in `main/scr_tablet.c`. These things are not the same on all of them:

- **The T-Deck starts it when it is needed.** It has less memory inside the chip to spare, so the driver and the task behind the
  socket begin once a computer has been on it for a second, and stay from then on.
- **`HOST` changes nothing on the T-Deck:** its charger isn't the firmware's to switch.
- **The T-Deck's Bluetooth is off until somebody turns it on**, on its own page or down the cable. It has other uses for the memory, and a
  Kestrel that it reads over the same stack (`main/bt.c`; `docs/bluetooth.md`): the two can be connected at once. The Supreme's is on from the
  start.
- **The T3-S3 is a relay** (`docs/t3-s3-relay.md`), and a radio for the tablet only while that is on its cable: what comes for it meanwhile isn't kept. It has no
  Bluetooth and no GPS (`NAV` isn't among its `features`, and its INFO says that it isn't ready), `HOST` changes nothing on it, and its name needn't be a callsign.

## The port

The ESP32-S3's own USB serial port: a CDC serial port, 303A:1001 on every such board, so which board it is comes from
`VERSION`. It has no baud rate; any will do. DTR and RTS are the chip's boot and reset lines, and RTS up with DTR down
restarts it: leave them alone, raise both at once (Linux does, as it opens the port) or DTR first (Tropo Tab does).

Until a program speaks to the radio the firmware's log goes out here as text, for a person at a serial monitor. From
the first good frame until the plug comes out only answers do, and the log is kept for `GET_LOG`.

The computer asks and the radio answers. It never sends unasked.

## Frames

`A5 5A`, then:

| Bytes | |
|---|---|
| 1 | the command; an answer has 0x80 added; `FF` refuses |
| 1 | a number of the computer's own, the same in the answer |
| 2 | the payload's length, low byte first (all numbers here are) |
| n | the payload: 1024 bytes at most each way |
| 2 | CRC-16/CCITT-FALSE of everything after `A5 5A` |

An answer's payload begins with a status: 0 done, 1 no such command, 2 a bad argument, 3 busy, 4 not available,
5 a bad CRC, 6 too long, 7 refused. A frame with a bad CRC or a length over 1024 is answered with `FF`, its payload
the status and the command. The rest of a frame has to come within half a second.

A line beginning with `$` between frames is a weather meter's sentence (`$WIMDA...`, from a Kestrel DROP the tablet
reads): it becomes the radio's own weather.

## By Bluetooth

A tablet with no cable in asks the same requests in the same frames over Bluetooth LE (`main/cable_ble.c`). The radio has a
service of its own, which carries the bytes of the frames and nothing else:

| | | |
|---|---|---|
| `383d0001-7ca6-4489-9efd-34e225a795d0` | the service | it is in what the radio says of itself on the air, and its name is in what it says when it is asked for more: `Tropo T-Beam 1A2B` or `Tropo T-Deck 1A2B`, the last of the chip's own number |
| `383d0002-…` | to the radio | write without response (or with one): a frame in as many pieces as it takes |
| `383d0003-…` | from it | notifications: the answer, in pieces of 495 bytes at most |

- **Who may ask:** what is asked for is this radio's track, its messages and its callsign on the air, so nothing is written
  or notified before the two are paired: LE Secure Connections only, with a code of six digits that the radio shows and the
  tablet types, and all of it encrypted. A tablet can pair only while the radio's **Bluetooth** page is open, for two minutes
  each time (BOOT for two more; on the T-Deck, **Pair a tablet**), or after the `bt_pair` setting has come down the cable (below). A code is good for one try.
  One that connects and isn't let in within 45 seconds is hung up on.
- Four tablets are remembered, over a restart too; a fifth takes the place of the first. One at a time is connected, and
  the radio isn't heard meanwhile. It says that it is there ten times a second for a minute after a start or a tablet's going, and while its
  page is open; later every 0.7 seconds.
- `HOST` does nothing by Bluetooth, as it is about the power on the cable. Each way in has frames of its own, and gets the answers to them,
  so one can be on the cable while another is connected by Bluetooth. A message that both hand over at once can be refused; it is offered again.
- **In the settings** (`BOARD`, GET 0) `bt` has what the tablet needs to pair without anybody typing, while the radio is on
  its cable: `on`, `up`, `there` (a tablet is connected), `paired` (how many are remembered), `name`, `addr`, and `code` while one may pair. PUT takes
  `bt_pair` (true: a tablet may pair for two minutes; it goes on for that) and `bt_on`.
- Should the radio crash twice in a row with it on, it starts without it, and says so (`crashed`, and on its page), until somebody turns it on or
  the power has been off: a radio with no Bluetooth is better than one that starts over and over.

**Not yet tried with a real radio.** `host/test_ble.py` runs this file on ESP-IDF's own NimBLE on a computer, as a T-Beam Supreme and as a
T-Deck, with a pretend tablet on a pretend air: heard, refused, paired, asked, gone and back, forgotten; and with a pretend Kestrel that the
T-Deck reads meanwhile.

## Commands

| | | |
|---|---|---|
| 01 | PING | what came, back |
| 02 | VERSION | `key=value` lines: `board=T-BEAM-SUPREME`, `board=T-DECK` or `board=T3-S3`, `radio=SX1262, 865 MHz` (as a person says it), `features=NAV,NAV_FORGET,PACKET,LINK_MSG,BOARD,MSG_ALL,POWER_OFF,SKY,PROGRAM`, `req_max`, `reply_max` |
| 06 | GET_LOG | lines lost u32, more to come u8, text |
| 09 | GET_VIEW | sections 0 (core), 13 (aprs) and 14 (aprs_set), as the DM-32UV's. `aprs.way=link`: this radio's APRS goes over its link, on the link's channel |
| 0B | INFO_CHIP | 30 bytes; its own number is the 12 at 7: "TBSUPR", "T-DECK" or "T3S3RL" and the chip's MAC address |
| 11 | APRS | 1: send the position now. 5: set a field: 3 the SSID, 27 the weather in the beacon (0 in it, 1 not), 29 the link's channel in Hz |
| 29 | NAV | the track, waypoints and courses, and forgetting a time span of the track: as the DM-32UV's |
| 2B | PKT | packet radio: as the DM-32UV's, the frames carried over the link to every station on it (type 1, AX.25). It ends 30 s after it was last asked. In its list of messages (4) the byte after an entry's state is 1 read, 2 to everyone; and with `MSG_ALL` among the features a message (5) goes to everyone when it is for `ALL` |
| 2F | LINK | below |
| 70 | BOARD | below |
| 71 | PROGRAM | new firmware for this radio: below |

## LINK: messages and files, whole

Operation 0 (POLL) is the DM-32UV's, with three bytes more after the callsign: the messages that wait for the
computer, its own that are going, and the ones coming in. A DM-32UV leaves the rest of the link to the computer. This
radio does it itself, so a message is handed over whole and fetched whole:

| Op | | Asked with | Answered with |
|---|---|---|---|
| 16 | BEGIN | the computer's number for it u32, type u8 (`docs/air-link.md`), flags u8 (1: acknowledged), its most time on the air u32 (ms), length u32, CRC-32 u32, the station (`QST`: everybody, not acknowledged) | a code u8 and its sentence |
| 17 | DATA | offset u32, bytes: in order | |
| 18 | GO | | a code and its sentence |
| 19 | JOBS | | how many u8; 18 bytes each, the newest first: number u32, state u8, level u8, bytes there u32, of u32, time on the air u32 (ms) |
| 20 | CANCEL | number u32 | |
| 21 | NEXT | the last one that is safe on the computer u32 (0: none) | how many wait u8, then the oldest: number u32, type u8, level u8, RSSI i16, its age u32 (s), length u32, from (10 bytes), to (10 bytes) |
| 22 | TAKE | number u32, offset u32 | bytes from there |
| 23 | COMING | | how many u8; 19 bytes each: type u8, bytes there u32, of u32, from (10 bytes) |
| 24 | PEERS | | how many u8, the biggest file for a station not heard yet u32; 22 bytes each: callsign (10 bytes), its fastest level u8, the one that most of a big file would go at u8, RSSI i16, heard so long ago u32 (s), the biggest file for it now u32 |
| 25 | SEEN | | (what came over the link has been read on the computer: read on the radio too) |

- **Codes** are the companion app's (`main/companion.h`): 0 it will go; 9 the radio has enough to do, ask again in half
  a second; any other says why it can't go, in a sentence for a person.
- **States** are the link's (`tl_link.h`): 0 waiting, 1 going, 2 sent (to everybody), 3 delivered, 4 failed, 5 the rest
  wouldn't have fitted in its time on the air.
- **Time on the air:** 2 min 30 s at most for one message or file, whatever is asked. One that can't fit is refused at
  BEGIN.
- **What comes** is kept for the computer until NEXT says it is safe there: up to 40 messages and 1 MB, the oldest
  thrown away past that. So a radio carried without its tablet hands over what came once it is plugged in again.
  Texts and files are in the radio's own list and flash all the same. Mail is kept only while a computer is there. A T-Deck
  keeps them once it has been on a computer's cable, and until **Keep what comes for it** is turned off
  (Settings > Tablet or Pi).
- A computer that has asked nothing for 15 s is taken to be gone.

## BOARD: the radio's own settings and state

| Op | | Asked with | Answered with |
|---|---|---|---|
| 0 | GET | which u8 (0 the settings, 1 the state, 2 the GPS), offset u32 | the whole length u32, bytes from there: JSON |
| 1 | PUT | JSON: only the settings to change | JSON: `{"refused": [{"field": ..., "why": ...}]}` |
| 2 | HOST | flags u8. 1: the computer runs on a battery | |
| 3 | TIME | Unix time u64, ms | (refused while the GPS has the time) |
| 5 | OFF | | how it is switched on again, as text for a person. A second later the radio is off (`POWER_OFF` is in its features; a relay can't) |

A T-Beam's JSON is the one of its own Wi-Fi settings page (`main/tbeam/tb_json.c`), a T-Deck's is made in
`main/scr_tablet.c`, and each setting is checked as that page's and the buttons' are. `HOST` keeps a T-Beam from charging its 18650 out of a tablet's battery unless
**Charge its battery from here** is on (`usb_charge`); a charger always charges it.

What every board has goes by the same names (`call`, `freq_mhz`, `freq_ranges`, `power_dbm`, `callings`, `levels`,
`track_m` ...). What only one has can go as groups that say themselves what they are, so the tablet needs no page made for
it. In the settings:

```
"own": [{"head": "Which T-Deck it is", "first": true, "rows": [
  {"id": "deck", "name": "Radio inside", "kind": "choice", "options": [[0, "433 MHz (70 cm)"], [1, "868 or 915 MHz"]], "value": 0}]},
        {"head": "Its screen", "rows": [
  {"id": "brightness", "name": "Brightness", "kind": "range", "min": 1, "max": 16, "value": 12},
  {"id": "night", "name": "Night colors", "note": "Red on black, and dark maps", "kind": "switch", "value": false}]}]
```

| Kind | Its value |
|---|---|
| `switch` | true or false |
| `range` | a whole number from `min` to `max` |
| `choice` | the number of one of `options` |
| `text` | words, `max` letters at most |
| `secret` | the same, for a password: the radio takes one and never gives it back, so its value is "" |
| `place` | latitude and longitude in degrees: `"-37.78701, 175.27930"`, or "" for none. The page can fill in where the tablet is |

`PUT` takes them by their `id` beside the others: `{"night": true, "call": "ZL0TST"}`. In the state, `own` is lines to show as
they are: `[["Its map", "None on its card"]]`.

**`names`** is for a board where one of the settings that all have is something else: `{"call": "Its name: 3 to 6 letters and digits. It needs no callsign"}`. The
page then says that in the place of its own words for it. The relay does so. Its state has whom it hears (`hears`: `call`, `rssi`, `ago_s`), and neither `gps` nor `unread`.

**The GPS** (GET 2, with `SKY` in the features) is what the radio's own GPS page shows, made in `main/gps.c`:

```
{"has": true, "fix": true, "word": "3D fix", "why": "", "mode": 3, "used": 19, "heard": 26, "off_m": 3.1, "off_own": true, "hdop": 0.7,
 "vdop": 1.0, "pdop": 1.2, "corrected": false, "still": false, "ran_s": 754, "first_s": 34, "held_s": 720, "name": "u-blox M10 SPG 5.10",
 "sky": [["G", 2, 62, 48, 44, 1], ["R", 9, 12, 190, 24, 0], ["S", 122, 36, 312, 37, 0]]}
```

`off_m` is how far off the place may be; `off_own` says that the GPS gives it itself (else it is 4 m for each of the HDOP). `corrected`: with SouthPAN's
corrections. `first_s`: how long the first fix took. What isn't known is left out. `sky` has each satellite's system (G GPS, R GLONASS, E Galileo, C BeiDou, J QZSS,
S the corrections'), its number there, degrees over the horizon and from north (-1: not known yet), dB-Hz (0: it isn't heard), and 1 when the fix goes by it.

**`first`** is for what has to be answered before the rest is worth anything: the page puts that group at its top, with nothing chosen,
until the radio leaves the word out. A T-Deck asks so which radio is inside it (`deck`), for as long as nobody has said it, on
its own screen or from here. Its frequency, their ranges and the calling levels go with the answer, and so does what it says of
itself: `radio` is in its settings too, as VERSION has it, and they are read again after every PUT.

## PROGRAM: new firmware for the radio

On a radio with `PROGRAM` among its features, by Bluetooth or the cable alike (`main/renew.h`). Its flash has room for two programs (`partitions.csv`,
`partitions-supreme.csv`): the one that runs, and beside it the one that comes, while the radio goes on with what it does.

| Op | | Asked with |
|---|---|---|
| 0 | STATE | |
| 1 | BEGIN | 8 bytes that tell this firmware from any other (the first of its SHA-256), its size u32, the CRC-32 of the table of the flash that it was built for u32, the board's name as VERSION has it |
| 2 | DATA | where in it u32, the bytes |
| 3 | END | |
| 4 | DROP | |

Each is answered with how it stands: how large one may be u32, the CRC-32 of the radio's own table u32, the size of what is coming u32 (0: nothing is), how much of it is here
u32, its 8 bytes, and a byte that is 1 while the firmware that runs is on trial. What can't be is refused (status 7), and the reason follows as text for a person.

- **The firmware** is the program alone: what the image of the whole flash has from 0x10000 on, up to the end of its SHA-256.
- **DATA goes in order.** A piece from anywhere else is left, and the answer says where to go on. 976 bytes of it are two of Bluetooth's packets, with what is round them.
- **After a break** (the radio went out of reach, the tablet was off), BEGIN with the same 8 bytes goes on from where it was. With others it begins at the beginning.
- **END** has the chip look at all of it, by the sums that are in it. If it is whole, it is what starts next, a second and a half later. If not, nothing has changed.
- **On trial** is what starts for the first time. It is good once a computer talks to it, or after ten minutes. If it crashes before that, or the radio is switched off, the
  one before it starts again.
- **The table of the flash** and what starts the program don't go this way: firmware with another table is refused, and goes on by the chip's own loader
  (`docs/tbeam-supreme.md`, Flash it). Radios with a Tropo up to 1.89 have a table with room for one program, and need that once. Settings, pairing, tracks and messages are
  in the same place in both.
