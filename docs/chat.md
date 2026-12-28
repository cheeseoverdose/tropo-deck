<!-- SPDX-License-Identifier: MIT -->
<!-- Copyright (c) 2026 The Tropo Deck Authors -->
# Tropo Chat

One board of short messages, with photos, that every Tropo device on the same Wi-Fi has a copy of: a
[Tropo Pi](https://github.com/cheeseoverdose/tropo-pi), a [tablet](https://github.com/cheeseoverdose/tropo-tab), a T-Display P4. What
is posted on one shows on all of them, with the name of who wrote it. It needs no radio, no internet and no computer in the
middle, and nothing of it goes on the air. Anybody with a Tropo device on that Wi-Fi can read it, and post on it.

On the T-Display P4 it is at the top of **Messages**. The T-Deck and the T-Beam 1W don't have it yet. The DM-32UV, which
has no Wi-Fi, is left out of it.

## On the T-Display P4

- **Your name** goes with what you post. It is asked for the first time, and can be changed on the page.
- **Message to everyone** writes one, up to 400 letters. With LilyGO's keyboard on, just type.
- **The camera beside it** posts a photo: one that is there, or one taken now, with a few words or without. **Send > Tropo
  Chat** on a photo's own page does the same. It goes as a JPEG of 1280 dots and 256 KB at most, and without the
  time, the place and the callsign that the photo's own file has.
- **A photo** opens at a tap. The arrow at the top keeps it with the P4's own photos: on the board it stays only as long as
  its message does.
- **A message of yours** can be taken down: tap it, or for a photo the bin on its page. It goes from every device, also from one that was
  off, once that is back.
- **Who is here now** is said at the top. One that was away gets what it missed from any of the others.
- A new one says so over whatever is up, with a buzz if the P4 buzzes, and is counted on the Messages tab.

The board is the newest hundred. It is kept in the P4's own flash; photos are in `chat/` on the card, or the newest eight in the
flash without one. The Wi-Fi rests while the screen is off and nothing uses it, and so does this: what was posted meanwhile
comes when the screen is on again.

## How it works

Small UDP packets to everybody on the network, port 48767. Every 20 seconds each device says that it is there, with a digest of the
messages it has; two whose digests differ tell each other what they have and what they lack, until all have the
same. So nothing is lost by a packet that is, and it doesn't matter who is switched on when. A photo is fetched over TCP, the same port, by who has
its message, from any that has it. The packets are described at the top of Tropo Pi's `pi/chat.py`, which is the same thing in Python.

| | |
|---|---|
| `main/chat.c` | the board and what is said about it, with no network in it |
| `main/chatnet.c` | its sockets, in a task of their own |
| `main/p4/chatscr.c` | its page on the T-Display P4 |
| `host/test_chat.c` | the board tried by itself: text, order, wrong packets, wrong clocks, what is written down and read again |
| `host/test_chat.py` | one of these radios' and two of Tropo Pi's own on one network, until all three have the same board and the same photos |

None of this is locked: whoever is on the Wi-Fi can read and post, and could post under any name. Don't use it on a
network of strangers for anything they shouldn't see.
