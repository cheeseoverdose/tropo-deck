<!-- SPDX-License-Identifier: MIT -->
<!-- Copyright (c) 2026 The Kerchunk Deck Authors -->
<!-- Copyright (c) 2026 The Tropo Deck Authors -->
# Tropo link: the air protocol

How Tropo Deck (the T-Deck), Tropo Beam (the T-Beam 1W) and Tropo (the DM-32UV's firmware) share a 70 cm channel,
and how two LilyGO radios pick their speed. It is the air protocol Kerchunk Deck speaks too. The reference code is `components/tlink` (MIT, plain C, no allocation in `tl_frame` and `tl_smodem`):
`tl_frame.c` is everything a radio needs to be heard and to hear on the shared level, `tl_smodem.c` is the shared
level as 8 kHz audio for radios without an FSK chip (the DM-32UV), and `tl_link.c` is the T-Deck's link state
machine. `host/test_link.c` and `host/test_smodem.c` test them.

## 1. Levels

Every transmission opens with a **header** on the **calling level**. Blocks of data may follow at another level.

| Level | On the air | Data rate | Blocks up to | Needs (estimate) | Who |
|---|---|---|---|---|---|
| 0 Shared | 2-FSK, Manchester, 2000 chips/s, +-4 kHz | 1 kbit/s | 127 bytes | -116 dBm | DM-32UV and T-Deck |
| 1 LoRa 0.3k | LoRa SF9, 20.8 kHz, CR 4/5 | 0.29 kbit/s | 128 | -134 dBm | T-Deck |
| 2 LoRa 0.9k | LoRa SF7, 20.8 kHz, CR 4/5 | 0.9 kbit/s | 255 | -129 dBm | T-Deck |
| 3 LoRa 2.6k | LoRa SF5, 20.8 kHz, CR 4/5 | 2.6 kbit/s | 255 | -124 dBm | T-Deck |
| 4 4.8k | GFSK 4800 bit/s, +-2.4 kHz, BT 0.5 | 4.8 kbit/s | 255 | -116 dBm | T-Deck |
| 5 9.6k | GFSK 9600 bit/s, +-2.4 kHz, BT 0.5 | 9.6 kbit/s | 255 | -113 dBm | T-Deck |
| 6 15k | GFSK 15000 bit/s, +-3.75 kHz, BT 0.5 | 15 kbit/s | 255 | -111 dBm | T-Deck |
| 7 LoRa 160 | LoRa SF10, 20.8 kHz, CR 4/5 | 160 bit/s | 120 | -137 dBm | T-Deck, weak signal |
| 8 LoRa 90 | LoRa SF11, 20.8 kHz, CR 4/5 | 90 bit/s | 80 | -139 dBm | T-Deck, weak signal |
| 9 LoRa 50 | LoRa SF12, 20.8 kHz, CR 4/5 | 50 bit/s | 80 | -142 dBm | T-Deck, weak signal |
| 10 LoRa 25 narrow | LoRa SF12, 10.4 kHz, CR 4/5 | 25 bit/s | 80 | -145 dBm | T-Deck, weak signal |
| 11 38k wide | GFSK 38400 bit/s, +-9.6 kHz, BT 0.5 | 38.4 kbit/s | 255 | -107 dBm | T-Deck, about 60 kHz wide |
| 12 100k wide | GFSK 100000 bit/s, +-25 kHz, BT 0.5 | 100 kbit/s | 255 | -103 dBm | T-Deck, about 150 kHz wide |
| 13 300k wide | GFSK 300000 bit/s, +-75 kHz, BT 0.5 | 300 kbit/s | 255 | -98 dBm | T-Deck, about 450 kHz wide (the chip's fastest) |

"T-Deck" in the last column is any LilyGO radio with the SX1262 (the T-Beam 1W too). The numbers are the ones on the
air: levels 7 to 13 came after 0 to 6 and were numbered after them, so a level never changes its number. The widths
are by Carson's rule (twice the deviation plus the bit rate); most of the power is in about the bit rate's width
(some 310 kHz at 300 kbit/s).

The **calling level** is level 0 by default, so DM-32UVs hear every header. A group of LilyGO radios only can choose
another one, and DM-32UVs then hear nothing (the radios say so on the screen when one is chosen):

- level 2 (LoRa SF7), for more reach;
- level 8 (LoRa SF11), 9 (LoRa SF12) or 10 (LoRa SF12 in 10.4 kHz), the **weak-signal** calling levels: every header,
  block and ACK is slow enough to be heard 10, 13 and 16 dB deeper than level 2. A header alone is 4.9 s, 8.9 s
  and 17.8 s on the air, and a full block 10.8 s, 19.7 s and 39.4 s, so they are for positions and short messages;
- level 12 (100 kbit/s), the **fast** calling level, for radios near each other: the header and the ACK take a few
  milliseconds instead of a quarter of a second each, which is what lets the wide levels move data at their own
  speed. Its header has a sync word of its own (`TL_SYNC_FSK_HDR`), so other stations' blocks don't set off a
  radio that is listening for headers. In the link's model, 190 KB at the 300k level moves at 38 kbit/s with the
  shared calling level and at 143 kbit/s with the fast one.

A radio's **top level** is the fastest it has: 0 for a DM-32UV ("shared level only"), 6 for a LilyGO radio (or lower
if its owner caps it), 11, 12 or 13 when its owner has chosen a **wide** level. The wide levels use more spectrum
than a 25 kHz channel, so they are never used unless both ends have set their top level to one. New Zealand's band
plan has no place for wide data: its owner picks a frequency that is clear (the radios offer 432.450 MHz, in the
plan's experimental block, and 432.500 MHz, which centers the 300k level inside 432.325 to 432.675 MHz).

The levels form a ladder, slowest to fastest: 10, 9, 8, 7, 1, 2, 3, 4, 5, 6, 11, 12, 13. A link moves one rung at a
time. Level 0 stands for the 4.8k rung when a LilyGO radio steps from it. Blocks never go slower than the header
that announces them: the ladder's bottom is level 1 on the shared and LoRa SF7 calling levels, and the calling level
itself on a weak-signal one or the fast one (where the top level is at least the calling level too).

Before it sends on a LoRa calling level, a radio also checks that no LoRa packet is arriving (the chip has detected
a preamble): a weak LoRa signal is under the noise, where listening for signal strength says nothing.

## 2. The shared level on the air

- 2000 chips a second, 2-level FSK, +-4.0 kHz deviation (3.5 to 4.7 kHz works); a chip of 1 is the upper frequency.
- Manchester: data bit 1 is chips `1 0`, bit 0 is chips `0 1`, most significant bit first. No DC, nothing under
  about 500 Hz, so FM audio paths pass it.
- A packet: preamble (alternating chips, `1 0 1 0 ...`), a 32-chip sync, then the payload's chips.
  - Header: sync = Manchester of `0x2DD4` (chips `0x59A6A665`), payload 24 bytes (48 chip bytes).
  - Block: sync = Manchester of `0x7E19`, payload `blen` bytes (2 x blen chip bytes).
- Preamble: a T-Deck sends 96 chips before a header and 32 before each block. A DM-32UV sends its transmitter's
  lead-in (300 ms, 600 chips, by default) as preamble before the header, then 32 chips before each block.
- The T-Deck's SX1262 hears it as fixed-length GFSK at 2000 bit/s, 14.6 kHz receive bandwidth, the sync matched
  exactly, no chip CRC or whitening; Manchester is undone in software, and a chip pair of `0 0` or `1 1` marks its
  byte as an erasure for the Reed-Solomon.

On the DM-32UV the audio path makes and hears it at 8000 samples a second, 4 per chip (`tl_smodem`):

- Transmit: +-PCM chips smoothed `[1 2 1]/4`; optionally a one-pole 500 Hz de-emphasis ahead of a transmitter with
  pre-emphasis. PCM about 560 gives 4 kHz on the DM-32UV (its notes: 435 gives 3.1 kHz, 725 gives 4.7 kHz).
- Receive: three demodulators side by side, as the DM-32UV's APRS receive does: the audio as received, two
  first-order high passes at 600 Hz, and a 4th-order Butterworth high pass at 600 Hz (against the 320-400 Hz hum its
  notes measured up to 1 dB under the tones). Each tracks the chip timing from zero crossings and hunts either sync in
  either polarity with up to 2 chips wrong; the first copy that decodes is used.
- Simulated through an FM receiver's audio (hum, emphasis, noise, frequency offset) it decodes 20 of 20 bursts at
  15 dB SNR with hum 10 dB under the signal and 20 of 20 at 25 dB with hum 1 dB under; the other way the SX1262 model
  sees no chip errors even through uncompensated pre-emphasis. Bench tests set the real numbers.

## 3. The header (24 bytes)

16 bytes of information then 8 bytes of Reed-Solomon parity (section 6), so a header survives 4 bad bytes, or 8
erased ones.

| Byte | DATA and UI | ACK |
|---|---|---|
| 0 | `0x40 + kind`: 1 DATA (blocks follow, acknowledge them), 2 UI (blocks follow, no acknowledgement), 3 ACK | same |
| 1-5 | source callsign | the acknowledging station |
| 6-10 | destination callsign (`QST`: everyone) | the station acknowledged |
| 11 | low nibble: the blocks' level; high nibble: the sender's top level | low: the **next level** it asks for; high: its top level |
| 12 | blocks that follow (0-16), and 3 flag bits (bit 5: sent before; 6: a relay's copy; 7: its sender is a relay) | bitmap of blocks received, low byte |
| 13 | each block's length, bytes before Manchester | bitmap, high byte |
| 14 | burst number | the burst it answers |
| 15 | DATA: 1 and how many KB of its message are still to come after this burst (0: it doesn't say, as an older firmware and a DM-32UV); UI: 0 | the signal it heard, -dBm (0: unknown; 255: a relay hands this back) |

A callsign is 5 bytes: six characters in 6 bits each (ASCII minus 0x20, spaces after short calls), then the SSID in 4
bits. Callsigns are in plain text on every transmission, which covers station identification.

## 4. Blocks

`[idx | burst<<4] [msg] [type | flags<<4] [offset, 3 bytes] [total, 3 bytes] data... [CRC-16] [padding] [parity]`

- `idx` 0-15: the block's place in the burst (for the ACK bitmap); the burst number's low 4 bits guard against
  confusing two bursts.
- `msg`: the sender's message number; with the source callsign it names the message being put together.
- `type`: 1 an AX.25 frame (APRS, without its FCS), 2 mail, 3 a waypoint, course or track, 4 a file, 5 text
  (section 7.1 has the last two's bytes).
- `offset`, `total`: where the data goes and the message's length; the data length is `min(capacity, total - offset)`.
- CRC-16/CCITT (init 0xFFFF, polynomial 0x1021) over everything before it.
- Parity: 16 bytes of Reed-Solomon on the shared and FSK levels (8 bad bytes, or 16 erased, are put right), 4 on LoRa
  (LoRa has its own coding and CRC).

A block of 127 bytes on the shared level carries 100 bytes of data: one APRS message frame. All blocks of a burst have
the same length; the header gives it.

## 5. A burst, the speed header and the next level

1. **Listen first.** A radio that heard a header keeps off the channel until that burst (and its ACK) is over:
   the header gives the level, the number and length of the blocks, so every radio can work out how long. Then it
   waits a random 20-220 ms, checks the channel's signal, and sends.
2. **Header** on the calling level.
3. **Gap** of 4 ms: the receiver switches to the announced level (about a millisecond on the SX1262).
4. **Blocks**, back to back, at that level; each has its own preamble and sync. A burst is at most 16 blocks and
   9 seconds. Nothing stays keyed past 2 min 30 s: the radio stops any transmission that reaches it, whatever happens.
5. **ACK** (DATA only): 25 ms after the burst, on the calling level, the receiver sends an ACK header: the bitmap of
   blocks that arrived, the signal it heard, and the **next level**, which it chooses (to and from an FM radio the
   times are longer: 5.1; with a relay about, everybody waits for that too: 9):
   - down one rung after two or more lost blocks (or none arriving);
   - up one rung only when the signal is 8 dB over the next rung's need and nothing was lost;
   - down to the fastest rung the signal holds with 3 dB to spare, when it has faded;
   - never above the lower of the two top levels: a DM-32UV is always answered and sent the shared level;
   - for a first contact (the burst came on the shared level) straight to the fastest rung with 8 dB to spare.
   The measured noise, above the thermal floor, raises every rung's need by as much.
6. **No ACK**: the sender tries again a rung lower, with one short block at first (64 bytes at most): it finds out whether
   anybody is there before it sends the rest again. After 6 bursts in a row with nothing new acknowledged, the message
   has failed.
7. The next burst carries what was not acknowledged, cut to the new level's block size.
8. **What doesn't fit.** One message's bursts may add up to 2 min 30 s. Before it is taken, and after each of its bursts, the sender
   reckons what the rest still needs: at the level that its station stays at, where a burst came whole and nothing faster was asked for;
   and while the level is still on its way up, or was taken down by what was lost lately, at the one that this leads to by how well the
   station is heard. So a photo right after a text is taken, although the text has got the level up by one rung only. When even that
   doesn't fit any more the message ends, and also after five bursts that didn't get it to a level where the rest does.

A station's top level rides in every header, so nobody has to say "I'm slow". A station heard for the first time
is sent a short burst (2 blocks) on the calling level, and its ACK sets the level from there.

UI bursts (APRS: positions, messages and their acks, weather) always go on the calling level to everyone, once. APRS
does its own acknowledgement and retries (message numbers, `ack`, up to three retries 30, 60 and 120 s apart), exactly
as on the DM-32UV's APRS channel.

### 5.1 To and from an FM radio

A station whose top level is the shared level sends and hears through an FM radio's audio path: a DM-32UV with a
computer on its cable (Tropo's data mode, its `docs/spec/link-data.md`). Its transmitter and its receive path take
longer to turn around than a LilyGO's chip, so with the shared level as the calling level (`tl_link.h`):

| | A LilyGO radio | An FM radio |
|---|---|---|
| Our ACK of its DATA burst | 25 ms after the burst, 96 chips of preamble | 150 ms after (`TL_FM_ACK_DELAY_MS`), 480 chips of preamble (`TL_FM_ACK_PREAMBLE`, 240 ms): its receive path, back from sending, still has the sync ahead of it |
| Waiting for its ACK of ours | the header's air time and 475 ms | 500 ms more (`TL_FM_ACK_WAIT_MS`): its transmitter's start and a 200 ms lead-in come before its header. A station not heard yet gets the longer wait too |
| Others keeping off the channel | until the ACK's time has passed | that much longer |

The FM radio itself acknowledges a burst at once when all its blocks have come, or when the time the header gives
for them has passed, and its computer waits 3 s for an ACK. It sends at most 4 blocks a burst. What is sent to it
waits in 1280 bytes for its computer to read (a 9 s burst on the shared level, 8 blocks, fits): a block that found
no room isn't in its ACK's bitmap, and comes again.

## 6. Reed-Solomon

Over GF(256) with field polynomial 0x11D, generator roots alpha^0 .. alpha^(n-1) (first consecutive root 0), codes
shortened from (255, 255 - n): the data, then n parity bytes. Erasures are positions known to be bad.

## 7. APRS on the link

An APRS frame is an AX.25 UI frame without its FCS (the block's CRC and parity cover it): destination `APZTDK` from a
T-Deck (the DM-32UV keeps its own), the source, no digipeaters, control 0x03, PID 0xF0, then the information field.
Positions, messages and weather are the formats the DM-32UV already sends and parses.

A message is to one station, by its callsign, with a number: that station's radio acknowledges it, and until it does the message
goes again after 30, 60 and 120 s. **A message to everyone** is for `ALL` in the callsign's place, without a number, and nobody
answers it, so it is sent three times, 20 and 40 s apart. A station shows the same words from the same sender once in ten minutes.
Those for `QST` and `CQ` are read as well, as the APRS specification has it, and its bulletins (`BLN` and a digit or a letter).
The DM-32UV's firmware shows only what is for its own callsign so far.

### 7.1 Text and files

A computer behind a station's radio sends these as DATA bursts to one station (acknowledged), or text as UI bursts
to everyone: Tropo Pi through a DM-32UV does. The message's bytes, once its blocks are put together:

| Type | Bytes |
|---|---|
| 5, text | UTF-8 |
| 4, a file | `01` (the version), the name's length (1 byte), the name (UTF-8, 60 bytes at most), the content's CRC-32 (4 bytes, little endian), the content |

On these radios (`main/inbox.c`) a text goes in the Messages list, from its sender, in lines of 67 characters (ten at
most; a character the screen can't draw shows as `?`). A file is checked against its CRC-32 and kept as
`inbox/<name>` on the card, or in the radio's own flash (`/data/inbox`) without a card; the name loses anything of a
path or that a FAT card won't take, and a second file of a name gets a number before it. A line in Messages says
what came and where it is, or that it didn't arrive whole or that there was nowhere to keep it.

## 8. The DM-32UV's side

Tropo (github.com/cheeseoverdose/tropo; `CONFIG_TROPO_LINK`, its `docs/spec/tropo-link.md` and, for the data mode a
computer on its cable uses, `docs/spec/link-data.md`), with the same `tl_frame`, `tl_rs` and `tl_smodem` files in
`core/klink` (only the copyright lines differ; change both):

- Tools > APRS > **Tropo link** On: APRS works on the link's channel (432.650 MHz until set, typed on the Frequency
  row) instead of 144.575; Off: back to AFSK on APRS's frequency, as it was.
- Transmit: each APRS frame alone in a UI burst on the shared level, from the frame's own source callsign to `QST`,
  top level shared, no digipeater path in the frame; PCM through the board's `tx_pcm_start` (the path APRS's tones and
  SSTV use) after APRS's TX delay as lead-in (300 ms, 600 chips), at 5/4 of APRS's level (4 kHz wanted, PCM about
  558), 25 kHz. A frame of up to 330 bytes is up to 4 blocks; the longest burst is 5.4 s with a 1 s TX delay.
- Receive: on the link's channel the receive path runs `tl_smod_rx` instead of the AFSK decoder; a UI header on the
  shared level opens a burst, its type 1 blocks are put together and handed to APRS as frames off the air. ACKs,
  DATA bursts and other levels are left alone, unless a computer on the cable has the link's data mode on: then a
  DATA burst to the radio's callsign is taken and acknowledged by the radio, and its blocks and every header go to
  the computer, which also sends its own bursts through the radio (5.1).
- The modem's state is borrowed from the RTOS heap while it sends or listens (about 2 KB each way).
- Host tested both ways through the same radio models as `host/test_smodem.c`, and through the DM-32UV's radio core
  (a beacon out, a T-Deck's message and position in, the ack back). Still for the bench: the deviation, the transmit
  polarity (`invert`), whether its transmitter wants the de-emphasis, the receive path's hum on 70 cm, and the
  carrier against the IC-9700 with its GPS lock (the T-Deck has a frequency trim).

## 9. Relays

A relay is a radio that passes on what the others send, so that two that can't hear each other reach each other: a LilyGO T3-S3
with the firmware in [t3-s3-relay.md](t3-s3-relay.md). `components/tlink/src/tl_relay.c` is what it does, and
`host/test_relay.c` tries it on a pretend channel, with up to six radios of which each hears some of the others.

It keeps **one burst at a time, and no messages**. So "delivered" means what it always did, that the station a message is for has
it, and nothing of anybody's stays on the relay.

- **For everybody** (UI bursts: positions, messages, weather, packets). It sends the burst once more, as it was but for a bit in the
  header, 10 to 40 ms after its end. The others leave it that time.
- **For one station** (DATA bursts: files, photos, voice memos, mail, texts). It waits for that station's own ACK. When none comes
  it sends the burst on, hears the ACK, and hands that back to the sender. The next level in it is the lower one of what the two
  halves of the way can do. When the station has only part of a burst, the relay fills in what it has of the rest before it
  hands the ACK back.
- **Two that hear each other are left to it.** A sender that goes on with its next burst before the relay has done anything had
  its ACK by itself: those two are left alone from then on, for five minutes at a time, or until the sender marks a burst as sent
  before. The same goes for a station that the relay hasn't heard in the last two hours.

| After a DATA burst's end | |
|---|---|
| 25 ms | the station's own ACK |
| that, and 61 ms (five LoRa SF7 symbols and 30 ms; 40 ms on a level without LoRa) | nobody has answered: the relay's copy goes |
| 25 ms after the copy | the station's ACK of it |
| 61 ms after that | the relay hands it back. When the sender doesn't go on although there is more, once again |

**What the other radios do about it.** One that has heard a relay in the last 45 minutes knows that one is there (bits 6 and 7 of
the header's byte 12, or an ACK that is handed back). It waits for an ACK as long as the relay may take, and longer when it hears
its own burst go out again; an answer that comes later still counts, until its next burst has gone. It leaves the relay its time
after everybody's bursts. And as a sender that it can't hear may be in the middle of a message (byte 15 says so), it keeps off after
each ACK for as long as one more burst can take, with the relay's turn after that: the station that the message is for does so too.
After no answer it waits longer, and a time that is different for each, as two that don't hear each other may have sent at once.

**What two at once cost isn't the signal's doing.** Two that don't hear each other do send at the same time now and then, and the relay
loses some blocks by it. While half of a burst gets there its next level goes by its strength alone, up or down, so nobody gets slower
for that.

**With radios that have older firmware.** What is for everybody goes through a relay for them too, and so does a file *to* one. A file
*from* one doesn't: it gives up waiting before the relay's answer is there. Two that hear each other notice nothing of the relay.

**Two relays about.** Each sends what is for everybody on once, as there may be somebody who hears only the one of them. A DATA
burst goes through the one that hears its station best; the other one's turn is only when nobody answers that. Nothing goes through
two relays in a row.

**How much it takes.** Everything that goes through a relay is on the air twice, so it takes twice as long, on a channel that all of
them share. In the model, with both halves strong: a text in 3 to 6 s, 6 KB in 45 s, 30 KB in 95 s.

Not yet tried on the air.
