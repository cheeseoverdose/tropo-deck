# Voice memos

Hold the T-Deck's trackball down, or the button on the T-Display P4's Voice screen, talk, let go: what you said goes
to a station over the link and plays out of the radio that gets it. Up to 30 seconds at a time.

**Not yet run on a radio.** The parts that don't need the hardware pass their tests on a computer
(`make -C host test`): the filters, the level setting, the files, the choice of quality, recording and playing
against a microphone and a speaker that stand in for the T-Deck's, and memos going between two radios over the real
link code. The speech codec as it is built for the ESP32-S3 has been run in Espressif's emulator of that chip,
where it packed a test signal to the same bytes as on a PC (all but one byte in 1600). The firmware builds without
a warning. **What has not been tried at all is the real microphone and the real speaker.** The microphone chip's
set-up has never been run here. It is the one LilyGO's own test of the board uses, checked against their schematic
and against two projects that do record on real T-Decks, and what those report is built in (see "What real boards
are reported to do" below). The volume it starts with is an estimate. The microphone test (below) is there to find
out.

## What it is, and what it isn't

- **A memo, not a live channel.** The link is acknowledged data: what you say is recorded, packed, sent as a small
  file at whatever speed the two radios have, and played when all of it has arrived. Expect a few seconds to
  about a minute between letting go and the other radio speaking, depending on the link. Nobody can break in
  while you talk, and two memos can cross.
- **For T-Decks and T-Display P4s**, which have the microphone and the speaker. A T-Beam, or a DM-32UV with its Tropo
  Pi, gets a memo as a file (below) and can't record one.
- What is below is written about the T-Deck. The T-Display P4 has all of it on touch screens of its own; its microphone
  and speaker are on another chip (an ES8311), just as untried, and the same microphone test is there.
- **Not something another radio hears as voice.** It is not FM and not DMR, D-STAR or C4FM: an IC-9700 on the
  channel hears the link's data. The radio chip can't send or receive FM audio.
- **Inside the 2 min 30 s rule**, like every file: a memo that wouldn't fit in that much time on the air to the
  station it is for is not recorded that long in the first place.

## Sending one

**Home > Voice** (or `v` on Home, or **Stations heard >** a station **> Voice memo**).

1. **To**: pick one of the stations heard, or type a callsign. It is kept for next time.
2. **Hold the trackball down and talk.** Recording starts a third of a second after the press (a shorter press is
   OK, as everywhere). The bar shows how loud the microphone hears you, and the screen counts the seconds.
3. **Let go.** The memo is packed (a bar shows it) and sent. The top line then follows it: waiting for the
   channel, sending with a percentage, and "ZL2ABC has it" when the other radio has acknowledged all of it.

The space bar does the same without holding: once to start, once more (or OK) to send. Backspace throws a
recording away, while you talk or while it is packed. **Play my last** plays what you sent, and **Send it again**
sends it to whoever **To** names now.

Leaving the screen while you are still talking throws the recording away. Once you have let go it is sent wherever
you go next. Three memos (or other files) may be on their way at once: a fourth has to wait until one of them has
arrived or has been given up, and the screen says so.

The trackball's press is also the pin that puts a T-Deck into flashing mode if it is held down while the board
resets: don't hold it while you switch on.

### What is cut, and the level

The first 0.15 s and the last 0.1 s are dropped (the click of the press), the quiet before you start and after
you stop is cut off, rumble below 150 Hz is filtered out, and the level is set so the loud parts of your speech sit
where the codec wants them, whatever the microphone's gain. If nothing that comes and goes like speech was heard,
nothing is sent and the screen says **Nothing heard**. A press under half a second isn't a memo either.

Before any of that, clicks on the microphone's line are taken out (below). And if the microphone's converter sent
nothing at all, the screen says **No sound from the microphone** instead: that is the chip, not your voice.

## How good, how big, how long on the air

Speech is packed with [Codec2](https://github.com/drowe67/codec2), the open speech codec made for amateur radio,
in one of three of its modes:

| Quality | Codec2 mode | A second of speech | How it sounds |
|---|---|---|---|
| Best | 3200 bit/s | 400 bytes | clear |
| Good | 1300 bit/s | 175 bytes | plainly a codec, easy to follow |
| Small | 700C | 100 bytes | thin and robotic; takes some listening |

**Quality > Auto** (as it starts) takes the best one that is on the air for no more than two and a half times as
long as it took to say, or 20 s if that is longer; if none is that quick, the smallest. Naming a quality uses that
one whenever it fits in the station's time on the air.

To a station on the shared level (a DM-32UV's computer, or a T-Deck that hasn't been heard on a faster level
yet), with every block getting through the first time:

| You talk for | Auto sends | Size | On the air | As Small | As Best |
|---|---|---|---|---|---|
| 3 s | Best | 1.2 KB | 14 s | 5 s | 14 s |
| 5 s | Good | 0.9 KB | 11 s | 7 s | 23 s |
| 10 s | Good | 1.8 KB | 20 s | 12 s | 45 s |
| 30 s | Good | 5.3 KB | 59 s | 34 s | 2 min 11 s |

Between two LilyGO radios with a good signal the link steps up, and 30 s at the best quality (12 KB) is on the
air for about a quarter of a minute. At the deepest weak-signal level almost nothing fits in 2 min 30 s; the
screen then says the link to that station is too slow for voice.

## Memos that come

A memo is played as soon as it has arrived (turn **Play them as they come** off if you'd rather not), unless the
T-Deck is recording, packing or playing something else: then it waits. Either way it gets a line in **Messages**,
it is kept, and Home shows how many haven't been played.

**Voice > Memos** lists them, the newest first, with who sent each, when, and how long it is. OK plays one, `R`
answers it (back to the Voice screen with its sender as **To**), `D` deletes it, `A` deletes them all. Backspace
stops one that is playing; so does the talk key. The newest 30 are kept, in `voice/` on the card (in the radio's
own flash without a card), named by a running number, the time they came (UTC) and the sender:
`00012_20261222-231405_ZL2ABC-7.c2`.

**Volume** has ten steps of 3 dB.

## The microphone test

**Voice > Microphone test** turns the microphone on and shows the level of the two inputs its converter sends
while the screen is open. Talk: a bar that moves is an input with a microphone on it. (The board has more than one
microphone, and both bars may move.)

- **Gain**: the microphone amplifier, 0 to 37.5 dB (30 dB to start with: the T-Deck's microphones are quiet ones).
  Speech should reach the middle of the bar and stay out of its end; "Too loud at times" means it reached full
  scale. Because the level is set again after recording, the gain only has to keep speech well above the noise and
  below the top.
- **Input**: Auto records both inputs and keeps the louder one. If the other input ever picks up something louder
  than your voice, name the right one here.

The line under the bars also says what the test found wrong:

- **Its converter is on, and sends nothing.** The chip answers but no sound comes out of it (one value, over and
  over). The test sets it up again every second for as long as the screen is open. If it stays like that, it is
  worth an issue.
- **Clicks on its line, 45 a second: taken out.** Samples misread on the way from the converter, counted over the
  last second. They are removed from recordings and kept out of the bars; the count is there so you can say what
  your board does.

If neither bar moves and the line says neither, the microphone isn't being heard: that is worth an issue too, with
what the screen showed.

## What real boards are reported to do

None of this has been seen here: it is taken from LilyGO's code and schematic and from projects that record on
real T-Decks, and built in so the first try on a radio has the best chance.

- **All four of the converter's inputs are turned on.** LilyGO's schematic has a microphone on each and joins
  both of the converter's data lines to one pin, without saying which a board has. With only the first two inputs
  on, boards are reported to give silence; LilyGO's own code turns on all four, and so does this.
- **The converter's high-pass filter is on and the gain starts at 30 dB.** The microphones are reported to be
  quiet, and without the filter an input's own offset is reported to take up most of the range at that gain.
- **Clicks.** About three samples in a thousand are reported to come out thousands away from the sound around
  them, in ones, twos and threes. A sample that stands that far out from the three before it and the three after
  is given their middle value, before anything else is done with the recording. Speech is left as it is: in 52 s
  of real recorded speech not one sample was changed while its peaks stayed under a fifth of full scale, and
  fewer than one in ten thousand with it at full scale. With such clicks put into that speech, the noise they
  make went from louder than the speech to 20 dB or more below it.
- **A converter that doesn't start.** If nothing but one value has come 0.6 s after the microphone is turned on,
  it is set up once more and the memo starts from there. One project reports its converter staying silent after a
  cold start; it runs the chip's clock differently from this firmware, so it may never happen here.
- **The trackball's press and the microphone.** LilyGO's page says the press can't be used while the microphone
  is on. That comes from an example of theirs that makes the press's pin an output of the microphone's I2S; the
  pin itself has nothing to do with the microphone, and this firmware leaves it alone.

## The file

A memo is an ordinary Codec2 file, the kind Codec2's own `c2enc` writes and `c2dec` plays: seven bytes (`C0 DE
C2`, the version, the mode, a zero), then the frames. It travels as a file on the link (`docs/air-link.md` 7.1)
under a name like `voice-00012.c2`.

- A **T-Deck** that gets a `.c2` file it can play treats it as a memo: kept in `voice/`, listed, played. That
  goes for memos up to a minute long made by anything else, in the three modes above.
- A **T-Beam** or a **Tropo Pi** keeps it as a file like any other (the T-Beam's phone page offers it for
  download, `docs/companion.md`). On a computer with Codec2's tools it plays with, for example,
  `c2dec 1300 voice-00012.c2 - | aplay -f S16_LE -r 8000` (the file says its own mode; the mode on the command line
  is only there because `c2dec` wants one).
- A `.c2` file in a mode that isn't built in here, or one that isn't Codec2 at all, is kept in `inbox/` as a file.

## What's inside

- `main/voice.c`: everything but the chips. Recording is 16 kHz from the microphone, with the clicks taken out,
  brought to the codec's 8 kHz through a 47-tap half-band filter; playing goes the other way through the same
  filter. The speaker starts once enough of a memo is unpacked that it can't run dry, which on a chip that unpacks
  faster than talking is at once.
- `main/hw_tdeck.c`: the microphone's converter (Everest ES7210, I2C address 0x40, clocked over I2S on pins 48, 21,
  47 and 14, all four inputs on), powered down except while recording or testing, and the speaker (MAX98357A),
  which the beeps share: a beep that comes while a memo plays isn't sounded.
- `components/codec2/`: Codec2 2.0.0, unchanged, with only the three modes built. It is under the LGPL 2.1; where
  it is from and what that means here is in its `README.md`.
- The voice task has a 32 KB stack in the PSRAM (Codec2 used 18.8 KB of it at the most in the emulator) and a
  codec takes about 35 KB of memory while it is in use. With voice the T-Deck's image is 150 KB bigger.

## Not there yet

- Voice on the phone page: playing the memos a T-Beam or a T-Deck has received, and recording one with the
  phone's microphone (which is what would give the T-Beam voice).
- Tropo Pi playing and sending these memos over the link.
- Live voice. Between two LilyGO radios on a fast level there is room for it; it is a different thing from a memo
  and isn't started.
- How long packing takes on the real chip isn't known: it is some fraction of the memo's length, and the screen
  shows how far it is.
