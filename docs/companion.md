# The companion app

A T-Deck, a T-Beam or a T-Display P4 has a page of its own for a phone, tablet or computer: send a file or a message
to a station on the link, watch it go, and fetch the files other stations sent. Nothing is installed and nothing comes
from the internet: the radio is a Wi-Fi access point and serves the page itself.

**Not yet run on a radio.** The parts that decide what may be sent, the sending itself over the link, the state the
page is given and the page's own script pass their tests on a computer (`make -C host test`). The Wi-Fi and the web
server (`main/web.c`) build for the ESP32-S3 and the ESP32-P4 without a warning, and have not run.

## Open it

- **T-Deck** and **T-Display P4:** Home > **Phone app**. **T-Beam:** Menu > **Wi-Fi: phone app**. On the T-Display P4 it
  is also **Hotspot** on its Wi-Fi page.
- The screen shows the Wi-Fi's name (Tropo- and your callsign), its password (eight digits, made up the first time
  and kept) and the address.
- Join that Wi-Fi from the phone: on the T-Display P4, point the phone's camera at the code on its screen. The page
  opens by itself; if it doesn't, go to http://192.168.4.1 (on the T-Beam that is its settings page, with **Files and
  messages** at the top; the app itself is at http://192.168.4.1/app).
- The Wi-Fi is on only while that screen is open. Leaving the screen turns it off, and it turns itself off 10 minutes
  after the page's last request. On the T-Display P4 it stays on when you leave the screen, for those 10 minutes (3 with
  its battery saver on) or until you turn it off there, and the P4 then goes back to the Wi-Fi network it was on, if it
  was on one. A file already handed to the radio keeps going either way.

## Send a file

Pick the station (every station heard on the link is listed, or type a callsign), pick the file, **Send file**.
The page hands it to the radio, and the radio sends it when the channel is clear: one message, acknowledged block
by block, at the speed the other radio asks for (`docs/air-link.md`). The list under the button shows how much has
been acknowledged, the speed in use and the time on the air so far. **Stop** ends it after the burst that is going.

**How big it may be.** One file's bursts may add up to 2 min 30 s on the air at most, so the size depends on the
station:

| To | About |
|---|---|
| a radio on the shared level (a DM-32UV with Tropo Pi) | 14 KB |
| a LilyGO radio at 15 kbit/s, a good signal | 220 KB |
| a LilyGO radio with the wide levels turned on | the link's limit, 255 KB |
| a LilyGO radio on a weak signal | less: at LoRa 2.6 kbit/s some 40 KB |

The page shows the figure for the station picked. A station that hasn't been sent anything yet has no speed on
record: the first short burst finds it out, and a file that then can't fit is stopped there, a second or two of air
spent. A file the radio knows can't fit is refused before anything is sent.

Three files may be going or waiting at once. A name is kept as plain ASCII, 60 characters at most, with its ending
(`.jpg`) kept; other characters become `_`.

The other side keeps the file in `inbox/` on its card (a LilyGO radio) or in its computer's inbox (Tropo Pi), after
checking it with a CRC-32, and says so in its messages list.

## Messages

An APRS message to the station picked, exactly as the radio's own screen sends one (67 characters, numbered,
acknowledged, three retries). The quotes and dashes a phone types by itself become plain ones. The list shows the
last 30 messages in and out. On the T-Beam this is the easy way to write one. **Send to everyone**, the other button,
sends what is typed to every station in range, whichever is picked above.

## Files received

The files in `inbox/` (on the card, or in the radio's own flash without one): **Save to this device** downloads
one, **Delete** removes it from the radio.

A voice memo from a T-Deck (`docs/voice.md`) is a file too, named like `voice-00012.c2`. A T-Beam keeps it here
with the others; it is Codec2 speech, which Codec2's `c2dec` plays on a computer. A T-Deck plays its memos itself
and keeps them apart in `voice/`, so they are not in this list. The page doesn't play or record voice yet.

## Photos (T-Display P4)

A radio with a camera has a **Photos on the radio** card: those it has taken and the JPEG files other stations sent,
newest first, 24 at a time. Tap one to see it whole, with when and where it was taken; **Save to this device** keeps the
file, place and all, on the phone, and **Delete** takes it off the radio. Taking photos and sending them to stations is
done on the radio's own screen (`docs/t-display-p4.md`); one that is on the phone goes with **Send a file**.

## Satellites (T-Display P4)

The **Satellites** card gives a P4 the elements of their orbits, which it needs to say when they pass
(`docs/t-display-p4.md`, **Satellites**): choose AMSAT's file of them, or paste its text, and **Give them to the radio**. It
says how many the radio has and how old the newest are. The phone can't fetch them while it is on the radio's Wi-Fi: save
`www.amsat.org/tle/daily-bulletin.txt` before you join it.

## CW and WSPR

The same page has a **CW** card (turn CW mode on, hear it as a tone, see it decoded, key text: `docs/cw.md`) and a
**WSPR beacon** card with the beacon's settings (`docs/wspr.md`).

## The clock

When the page opens it offers the phone's time. A radio whose GPS has a fix ignores it; one without (a T-Deck with
no GPS, or indoors) takes it, so messages get their time and WSPR can keep its schedule (`docs/wspr.md`).

## What the page may do

The Wi-Fi is WPA2 with the radio's own password. Every request that changes something (a file, a message, stop,
delete, the clock) must carry a header only the radio's own page adds, so another site open in the phone's browser
can't make the radio transmit. What stations send (callsigns, message text, file names) is put on the page as text,
never as markup.

For programs: `GET /api/app` is the state as JSON; `POST /api/app/file?to=CALL&name=NAME` with the file as the
body and the header `X-Tropo: 1` sends one (`main/web.c` lists the rest).
