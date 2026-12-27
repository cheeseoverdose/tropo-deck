# CW

Real Morse on the air from a T-Deck, a T-Beam or a T-Display P4, to and from any CW station on 70 cm: an IC-9700 in
CW mode works it, and so does another Tropo radio.

**Not yet run on a radio.** Morse's coding, the decoder (at 8, 15 and 28 words a minute, and with an unsteady
fist), finding a carrier in noise, the limit on one over and the page's sound timing pass their tests on a
computer (`make -C host test`), and so does the T-Display P4's keyer. The part that drives the radio chip builds for
the ESP32-S3 and the ESP32-P4 without a warning, and has not run.

## What it is, and what it isn't

The radio chip (SX1262) has no CW mode and no audio, so:

- **Sending is real CW:** the chip's bare carrier, on while the key is down. Any CW receiver hears it.
- **Receiving is a carrier detector.** The chip listens in its 9.7 kHz filter and the firmware reads the signal
  strength every 4 ms. A carrier that comes and goes is taken as keying: timed, decoded to letters, and played as a
  tone. It hears *a carrier*, not a pitch, so anything in the filter keys it, and two stations at once are a
  jumble. It needs the signal 8 dB above the noise (you can set 4 to 20): an ear at a proper CW receiver digs 10
  to 15 dB deeper. Good for across town or line of sight, not for weak-signal work. A carrier that stays for ten
  seconds without a break is taken as the new noise level, so something that comes on and stays doesn't block it.
- **SSB can't be done** at all: there is no way to put audio on the carrier.

**In CW mode the radio is off the link**: no messages, files or APRS until you leave it. CW mode ends when its
screen closes, when the page turns it off or its Wi-Fi goes off, or by itself after ten minutes with no keying
either way.

## The frequency

432.400 MHz to start with (the band plan's spot for legacy modes), any frequency from 430 to 440 MHz. The other
station has to be within a couple of kilohertz: the radios' oscillators aren't calibrated to each other, which is
why the filter is as wide as it is. Calibrate with the frequency trim in the radio's settings if you can.

## A Morse key

**There is no key jack on these boards** (the T-Deck, T-Deck Plus and T-Beam 1W have no 3.5 mm socket, and the
T-Display P4's is for headphones), so a key goes on two wires:

| Board | The key's two wires | 
|---|---|
| T-Beam 1W | **IO17 and GND**, the same pin as the IO17 button: pressing the button keys too |
| T-Deck, T-Deck Plus | across the **trackball's press switch** (GPIO 0 and GND): pressing the trackball keys too |
| T-Display P4 | **IO25 and GND** on the expansion header, for a hand key or the dot paddle; **IO32 and GND** for the dash paddle (`docs/t-display-p4.md`). On LilyGO's keyboard: its space bar, or its left and right arrows as paddles |

For a key with a headphone plug, wire a 3.5 mm socket: tip to the pin, sleeve to GND. It is a straight key's contact:
closed is key down. A paddle needs a keyer in front of it, except on the T-Display P4, which has an iambic one (mode A
or B, at the speed set for typed text). On the T-Deck the pin is also the one that puts the board in flashing mode if
it is held closed while the board is reset, so keep the key up when you switch on.

The key works while CW mode is on. Its contact is read every 4 ms and counts once it has held for 6 ms, so a
bouncing contact keys once.

## On the radio

- **T-Deck:** Home > **CW**. Type and it is keyed at the set speed. The trackball's press is the key. The screen
  shows what is heard and what was sent; Left and Right on a row change the speed, frequency (12.5 kHz steps),
  power and the level a carrier counts at. There is no tone from the T-Deck's own speaker yet: the phone page
  plays it.
- **T-Display P4:** Home > **CW**. The bottom of the screen is the key: one to hold down, or two paddles. **Hand key**
  chooses which, and what the header's pins are. The speaker sounds what is heard and what you send, at a pitch and a
  loudness of your own (**More**). **Type something to send** opens the keyboard; on LilyGO's you just type.
- **T-Beam:** Menu > **CW**. IO17 is the key, BOOT steps the speed, holding BOOT leaves. The screen shows what is
  heard and what you keyed, and the LED lights with a carrier.

## From the phone: hearing it

The companion app (`docs/companion.md`) has a **CW** card: turn CW mode on, press **Sound**, and the page plays
what the radio hears as a 700 Hz tone and the radio's own keying at 600 Hz. The radio logs every key-down and
key-up with its time; the page fetches them four times a second and plays them half a second late, so the rhythm
is the sender's own however unevenly Wi-Fi delivers them. The card also shows the decoded text, keys text you type,
and has the settings. With the T-Beam this is how you hear CW: leave its Wi-Fi screen open, turn CW mode on from
the page, and a key on IO17 works there too.

## Limits

- One over (keying with gaps under 2 seconds) is 2 min 30 s at most, as everything a Tropo radio sends: the carrier
  drops, says why, and stays off for 5 seconds.
- Its own power setting, 10 dBm on a T-Deck or a T-Display P4 and 20 dBm on a T-Beam 1W unless you raise it. The
  T-Beam's amplifier temperature is checked before each key-down.
- Identify with your callsign as the rules require: nothing here adds it for you.
