<!-- SPDX-License-Identifier: MIT -->
<!-- Copyright (c) 2026 The Tropo Deck Authors -->
# The USB cable: a LilyGO radio with a tablet or a computer

A T-Beam Supreme or a T-Display P4 on the USB cable of a tablet with
[Tropo Tab](https://github.com/cheeseoverdose/tropo-tab), or of a Raspberry Pi with
[Tropo Pi](https://github.com/cheeseoverdose/tropo-pi), takes the DM-32UV's place there: the tablet copies its GPS
track, shows its APRS, sends and gets messages, files and mail over its link, runs packet radio through it, and reads
and changes its settings. This is how the two talk. `main/cable.c` answers, `main/cable_usb.c` (the T-Beam's) and
`main/p4/hw_p4_cable.c` (the P4's) are the USB socket, and Tropo Pi's `pi/radio_link.py` and `pi/radio_lily.py` ask.

It is the DM-32UV's own debug link (Tropo's `docs/spec/debuglink.md`), so most of what the tablet does needs nothing
new. Two things differ, because this radio does more by itself: it runs the whole link (`LINK`, operations from 16
up), and its settings are read and changed (`BOARD`).

**Not yet run on a radio.** `host/test_cable.c` asks every command here, also with wrong and random bytes, and
`host/cable_sim.c` runs the firmware's own code as a radio on a serial port of the computer (`build/cable-sim` the
T-Beam's, `build/cable-sim-p4` the P4's): two of either, with a pretend air between, pass Tropo Pi's end-to-end tests
(`tests/test_radio_lily_sim.py` there).

Which boards: the **T-Beam Supreme** and the **T-Display P4**. `cable.c` knows no board, for the T-Deck and the others to
take up; the `board_*` functions of `cable.h` are what each has to bring (`main/tbeam/tb_json.c`, `main/p4/tablet.c`).

## The port

**The T-Beam's** is the ESP32-S3's own USB serial port: a CDC serial port, 303A:1001 on every such board, so which board
it is comes from `VERSION`. It has no baud rate; any will do. DTR and RTS are the chip's boot and reset lines, and RTS up
with DTR down restarts it: leave them alone, raise both at once (Linux does, as it opens the port) or DTR first.

**The P4's** is a USB serial chip's, a CH343P (1A86:55D3, plain CDC), on the processor's UART 0: the USB-C socket that
LilyGO calls Basic USB. By LilyGO's circuit diagram (V1.0) the chip's **RTS goes straight to the processor's reset and DTR
to BOOT**, the button on the side, with nothing between. RTS on holds the radio in reset, its screen dark, for as long
as it is on; DTR on is the button held down. So **keep both off**, and where they were on let go of DTR first: a processor
that comes out of reset with BOOT down waits to be flashed. Linux puts both on as it opens a port, until the program has
set them, so the P4 starts again once each time a Pi opens it. The same goes for a serial monitor.

This port has a speed: 115200 baud, 8N1. `VERSION` says how fast it goes (`baud_max=921600`), and `BOARD` operation 4
changes it: the answer comes at the old speed, and what follows goes at the new one. It goes back to 115200 by itself
when no good frame has come within 2.5 s of the change, when what comes is garbled and nothing good has come for a second
(another program, that begins at the beginning), and after 15 s in which nobody asked for anything.

Until a program speaks to the radio the firmware's log goes out here as text, for a person at a serial monitor. From
the first good frame until the plug comes out only answers do, and the log is kept for `GET_LOG`. The P4 can't tell that
the plug has come out: there it is a minute in which nobody asked for anything.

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

## Commands

| | | |
|---|---|---|
| 01 | PING | what came, back |
| 02 | VERSION | `key=value` lines: `board=T-BEAM-SUPREME` or `T-DISPLAY-P4`, `radio=SX1262, 865 MHz` (as a person says it), `features=NAV,NAV_FORGET,PACKET,LINK_MSG,BOARD,MSG_ALL,POWER_OFF,SKY`, `req_max`, `reply_max`, and `baud_max` where the port has a speed |
| 06 | GET_LOG | lines lost u32, more to come u8, text |
| 09 | GET_VIEW | sections 0 (core), 13 (aprs) and 14 (aprs_set), as the DM-32UV's. `aprs.way=link`: this radio's APRS goes over its link, on the link's channel |
| 0B | INFO_CHIP | 30 bytes; its own number is the 12 at 7: "TBSUPR" or "TDISP4", and the chip's MAC address |
| 11 | APRS | 1: send the position now. 5: set a field: 3 the SSID, 27 the weather in the beacon (0 in it, 1 not), 29 the link's channel in Hz |
| 29 | NAV | the track, waypoints and courses, and forgetting a time span of the track: as the DM-32UV's |
| 2B | PKT | packet radio: as the DM-32UV's, the frames carried over the link to every station on it (type 1, AX.25). It ends 30 s after it was last asked. In its list of messages (4) the byte after an entry's state is 1 read, 2 to everyone; and with `MSG_ALL` among the features a message (5) goes to everyone when it is for `ALL` |
| 2F | LINK | below |
| 70 | BOARD | below |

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
| 24 | PEERS | | how many u8, the biggest file for a station not heard yet u32; 22 bytes each: callsign (10 bytes), its fastest level u8, the level in use u8, RSSI i16, heard so long ago u32 (s), the biggest file for it now u32 |
| 25 | SEEN | | (what came over the link has been read on the computer: read on the radio too) |

- **Codes** are the companion app's (`main/companion.h`): 0 it will go; 9 the radio has enough to do, ask again in half
  a second; any other says why it can't go, in a sentence for a person.
- **States** are the link's (`tl_link.h`): 0 waiting, 1 going, 2 sent (to everybody), 3 delivered, 4 failed, 5 the rest
  wouldn't have fitted in its time on the air.
- **Time on the air:** 2 min 30 s at most for one message or file, whatever is asked. One that can't fit is refused at
  BEGIN.
- **What comes** is kept for the computer until NEXT says it is safe there: up to 40 messages and 1 MB, the oldest
  thrown away past that. So a radio carried without its tablet hands over what came once it is plugged in again.
  Texts and files are in the radio's own list and flash all the same. Mail is kept only while a computer is there. A P4
  keeps nothing until a computer has been on it once, nor when that is switched off (Settings > **Tablet**).
- A computer that has asked nothing for 15 s is taken to be gone.

## BOARD: the radio's own settings and state

| Op | | Asked with | Answered with |
|---|---|---|---|
| 0 | GET | which u8 (0 the settings, 1 the state, 2 the GPS), offset u32 | the whole length u32, bytes from there: JSON |
| 1 | PUT | JSON: only the settings to change | JSON: `{"refused": [{"field": ..., "why": ...}]}` |
| 2 | HOST | flags u8. 1: the computer runs on a battery | |
| 3 | TIME | Unix time u64, ms | (refused while the GPS has the time) |
| 4 | SPEED | how fast the port is to be u32 | (not available on a port that has no speed, refused above `baud_max` or below 115200) |
| 5 | OFF | | how it is switched on again, as text for a person. A second later the radio is off (`POWER_OFF` is in its features) |

The T-Beam's JSON is the one of its own Wi-Fi settings page (`main/tbeam/tb_json.c`), and each setting is checked as
that page's and the buttons' are. `HOST` keeps a T-Beam from charging its 18650 out of a tablet's battery unless
**Charge its battery from here** is on (`usb_charge`); a charger always charges it. A P4 always charges: its charger can't
be told.

What every board has goes by the same names (`call`, `freq_mhz`, `freq_ranges`, `power_dbm`, `callings`, `levels`,
`track_m` ...). What only one has can go as groups that say themselves what they are, so the tablet needs no page made for
it. In the settings:

```
"own": [{"head": "Its screen", "rows": [
  {"id": "brightness", "name": "Brightness", "kind": "range", "min": 1, "max": 16, "value": 12},
  {"id": "night", "name": "Night colors", "note": "Red on black", "kind": "switch", "value": false},
  {"id": "sleep_s", "name": "Turn off after", "kind": "choice", "options": [[30, "30 seconds"], [0, "Never"]], "value": 30}]}]
```

`PUT` takes them by their `id` beside the others: `{"night": true, "call": "ZL0TST"}`. In the state, `own` is lines to show as
they are: `[["Antenna", "The one inside the case"]]`.

**The GPS** (GET 2, with `SKY` in the features) is what the radio's own GPS status page shows, made in `main/gps.c`:

```
{"has": true, "fix": true, "word": "3D fix", "why": "", "mode": 3, "used": 14, "heard": 19, "off_m": 3.1, "off_own": false, "hdop": 0.8,
 "vdop": 1.1, "pdop": 1.3, "corrected": false, "still": false, "ran_s": 754, "first_s": 34, "held_s": 720, "name": "L76K",
 "sky": [["G", 2, 62, 48, 44, 1], ["R", 9, 12, 190, 24, 0], ["C", 21, 36, 312, 37, 1]]}
```

`off_m` is how far off the place may be; `off_own` says that the GPS gives it itself (else it is 4 m for each of the HDOP). `first_s`: how long the
first fix took. What isn't known is left out. `sky` has each satellite's system (G GPS, R GLONASS, E Galileo, C BeiDou, J QZSS, S the corrections'),
its number there, degrees over the horizon and from north (-1: not known yet), dB-Hz (0: it isn't heard), and 1 when the fix goes by it.
