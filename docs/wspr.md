# WSPR beacon

A T-Deck or a T-Beam with the 433 MHz radio can send WSPR: the two-minute beacon that WSJT-X receivers decode far below the noise.
The message is the radio's callsign, the locator of where it is and its power. (With the 868/915 MHz radio there is no such page: the
beacon is on 70 cm.)

**Sending only.** The radio chip (SX1262) gives the firmware decoded LoRa and FSK packets, never the raw signal a
WSPR decoder needs, so these radios can't receive WSPR. A receiver with WSJT-X does: an IC-9700 on 432.300 MHz
USB, or anyone's WSPR receiver on 70 cm. A DM-32UV can't send it either (it only makes FM).

**Not yet run on a radio.** What has been checked, on a computer:

- the message's coding: identical to the reference encoder's output for 2240 messages;
- the signal as this chip makes it, put through the reference decoder (`wsprd`, from WSJT-X) in noise. With the
  chip's tones it decoded 20 of 20 at -28 dB and 16 of 20 at -29 dB (in 2500 Hz); a perfect signal got 20 and 17.
  About 1 dB is lost;
- the schedule and the settings (`make -C host test`).

What has **not** been checked is the thing most likely to stop it working: **drift**. See below.

## How it is made

A WSPR signal is four tones 1.4648 Hz apart, 162 symbols of 0.683 s, 110.6 s in all, starting one second into an
even minute of UTC. The chip sends a bare carrier and the firmware retunes it for each symbol. Its synthesizer
moves in steps of 0.954 Hz, so the tones sit on steps 0, 2, 3 and 5: within 0.26 Hz of where they should be.

- **Frequency:** 432.301500 MHz, which is 1500 Hz above the 70 cm WSPR dial frequency of 432.300 MHz (USB). The
  audio offset can be set from 1400 to 1600 Hz, the 200 Hz that receivers search.
- **Time:** from the GPS. A radio with no GPS fix takes the phone's clock when the companion app is opened
  (`docs/companion.md`). A transmission up to 2.5 s late still decoded.
- **Locator:** from the GPS, or one you set for when there is no fix.
- **Callsign:** as WSPR carries it: one or two characters, a digit, up to three letters (ZL1ABC). The SSID is left
  off.
- **Power:** its own setting, low unless you raise it: 10 dBm (10 mW) on a T-Deck, 20 dBm (100 mW) on a T-Beam 1W.
  Less power means less heat in the oscillator, and WSPR needs very little.

## Drift: the part to test on the bench

A WSPR receiver follows a signal that drifts steadily by up to about 3 Hz over the 110 seconds. In the same test, a
signal drifting 3 Hz still decoded (with 3 to 4 dB lost) and one drifting 4 Hz or more never did, however strong. At 432 MHz, 3 Hz is seven
parts in a billion. These boards' oscillators (TCXOs) are good for a radio like this, but they warm up while the
chip transmits, and nobody has measured by how much they move in 110 s. Expect to have to work at this:

1. **Calibrate the frequency first.** The frequency trim in the radio's own settings, against the IC-9700: the signal has to land in
   the 200 Hz window. One step of the trim is 4.3 Hz at 432 MHz.
2. **Send one** and watch WSJT-X's WSPR waterfall. A trace that slopes is drift.
3. **Drift correction** moves the carrier the other way, evenly from the first symbol to the last, in whole
   synthesizer steps: set it to the drift you see, with its sign reversed. A steady drift of 14 Hz corrected by
   14 decoded 15 of 20 at -28 dB, and 40 Hz corrected by 40, 18 of 20. Corrected 3 Hz short, it only decoded when
   strong.
4. A drift that **bends** (fast at first, then settling) is only partly taken out by a straight correction: bent
   6 Hz still decoded (2 dB worse), bent 14 Hz mostly didn't. Lower power and a radio that has been on for a while both make
   the bend smaller.

If it won't decode at any setting, the oscillator isn't steady enough for WSPR on this band, and no setting here
will change that.

## Using it

- **T-Deck:** Home > **WSPR beacon**. **T-Beam:** Menu > **WSPR beacon**. The companion app has the same settings
  under **WSPR beacon**.
- **Beacon:** off, or every 4, 10, 20 or 60 minutes. Every 10 minutes is the usual manners (one slot in five);
  which slot is taken from the callsign, so two radios don't always land on each other.
- **Send one:** one transmission at the next even minute, whether the beacon is on or not. While one is going the
  same row stops it.
- **Status** says when the next one starts, or why it can't: no time yet, no position, a callsign WSPR can't
  carry, the radio off, too hot.

**While it sends, the radio is deaf to the link for 110 seconds**: messages and files sent to it then get no
answer. So a slot is passed up when the link is in use (something of yours queued, or anything heard on it in the
last 15 seconds), and a transmission that can't start within 2 seconds of its slot isn't sent.

One transmission is 110.6 s on the air, inside the 2 min 30 s limit every Tropo radio keeps. On the T-Beam 1W the
amplifier's temperature is checked at every symbol and the transmission stops if it gets too hot.
