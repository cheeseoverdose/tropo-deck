<!-- SPDX-License-Identifier: MIT -->
<!-- Copyright (c) 2026 The Tropo Deck Authors -->
# Tropo Chat

One board of short messages, with photos, that every Tropo device on the same Wi-Fi has a copy of. What is posted on one shows on
all of them, with the name of who wrote it. It needs no radio, no internet and no computer in the middle, and nothing of it goes
on the air. Anybody with a Tropo device on that Wi-Fi can read it, and post on it.

| On | It is at |
|---|---|
| [Tropo Pi](https://github.com/cheeseoverdose/tropo-pi), the [tablet](https://github.com/cheeseoverdose/tropo-tab) | **Messages > Tropo Chat** |
| T-Display P4 | **Messages > Tropo Chat** |
| T-Deck | **Messages > Tropo Chat**, the first in the list |
| T-Beam 1W, T-Beam Supreme | **Menu > Tropo Chat**, or the first in the list of messages |
| The [relay](t3-s3-relay.md) on a T3-S3 | nowhere: it brings a Wi-Fi for it along, and keeps a copy for whoever comes by |

The DM-32UV, which has no Wi-Fi, is left out of it.

Not yet run on a T-Display P4, a T-Deck or a T-Beam: their programs have been tried against Tropo Pi's own on one computer's network, and
their pages by pressing every button on a computer.

## Getting on the Wi-Fi

It has to be the Wi-Fi that the others are on, at 2.4 GHz. It is off until you turn it on, and stays as you leave it; eight networks are
kept with their passwords, and it goes back to them by itself.

- **T-Display P4:** Settings > Wi-Fi ([t-display-p4.md](https://github.com/cheeseoverdose/tropo-deck/blob/t-display-p4/docs/t-display-p4.md)).
- **T-Deck:** **Settings > Wi-Fi**, or the Wi-Fi row on Tropo Chat's page. Turn it on, pick yours, type its password.
- **T-Beam:** the easy way is from a phone. Menu > **Wi-Fi: phone app**, join the T-Beam's own Wi-Fi, and on its settings page, under
  **Tropo Chat**, pick yours, type its password and **Save**. Then leave that screen on the T-Beam, and it goes on yours. Without a phone:
  Tropo Chat > **Wi-Fi**, and the password a letter at a time.

The phone app's Wi-Fi is the radio's own and another thing. While its screen is open the radio leaves yours, and it goes back afterwards.

A Wi-Fi with no password asks first: anybody can be on that one. Those protected the way they were before 2006, and those that want a user
name of their own for everybody, as a company's do, can't be used.

It takes some of the battery. In the hills turn it off; if you forget, it looks for a network it knows every three minutes and no more.
While it is on, a radio whose GPS hasn't given the time gets that from the internet, if the Wi-Fi has it.

## On the T-Deck

- Just type on its page, or **Write a message**: up to 400 letters, Enter posts it. The first time it asks for your name.
- **Post a photo** shows the JPEG files that came over the link, and any that you put on the card, in `photos/` or beside its folders. Pick
  one, look at it, Enter, and a few words with it or none. It goes as a JPEG of 1280 dots and 256 KB at most, upright, and without the
  time and the place that a phone or a camera writes in it.
- The trackball goes down the board, the newest first. **Enter** on a photo opens it, and Enter there keeps it in `inbox/`; on a message of
  yours it takes that down, from every device; on anybody else's it writes an answer.
- A new one says so at the bottom of whatever is up, with a beep if Beep for messages is on, and counts as MSG in the bar at the top. It
  puts the screen on if that was out.

## On the T-Beam

- **Write a message** offers the set replies (Menu > Replies, yours to change), or a letter at a time.
- The board's rows are its messages, the newest first: hold the first button to read one, and go on to the next with it from the end of
  one. Hold it to answer, or to take one of yours down.
- One button back from the top of the list are what it is, who else is here now, and your name.
- Its screen can't show a photo. It says that there is one.
- A new one wakes the screen, and the light blinks while it hasn't been seen.

## On the T-Display P4

- **Message to everyone** writes one, up to 400 letters. With LilyGO's keyboard on, just type.
- **The camera beside it** posts a photo: one that is there, or one taken now, with a few words or without. **Send > Tropo
  Chat** on a photo's own page does the same.
- **A photo** opens at a tap. The arrow at the top keeps it with the P4's own photos: on the board it stays only as long as
  its message does.
- **A message of yours** can be taken down: tap it, or for a photo the bin on its page.
- The Wi-Fi rests while the screen is off and nothing uses it, and so does this: what was posted meanwhile comes when the screen is
  on again.

## On all of them

**Who is here now** is said on its page. One that was away gets what it missed from any of the others, photos too, and a message that was
taken down goes from it as well. The board is the newest hundred. It is kept in the radio's own flash; photos are in `chat/` on the card,
or the newest eight in the flash without one, until their messages go.

## How it works

Small UDP packets to everybody on the network, port 48767. Every 20 seconds each device says that it is there, with a digest of the
messages it has; two whose digests differ tell each other what they have and what they lack, until all have the
same. So nothing is lost by a packet that is, and it doesn't matter who is switched on when. A photo is fetched over TCP, the same port, by who has
its message, from any that has it. The packets are described at the top of Tropo Pi's `pi/chat.py`, which is the same thing in Python.

| | |
|---|---|
| `main/chat.c` | the board and what is said about it, with no network in it |
| `main/chatnet.c` | its sockets, in a task of their own |
| `main/chatting.c`, `main/letters.c` | what the T-Deck's and the T-Beam's pages say of it, in letters that their screens have |
| `main/scr_chat.c` | the T-Deck's pages; `main/pics.c` gets its photos ready behind them |
| `main/tbeam/tb_chat.c` | the T-Beam's |
| `main/net.c`, `main/net_sta.c` | the Wi-Fi of those two |
| `main/p4/chatscr.c` | the T-Display P4's page (on its own branch) |
| `host/test_chat.c` | the board tried by itself: text, order, wrong packets, wrong clocks, what is written down and read again |
| `host/test_chat.py` | one of these radios' and two of Tropo Pi's own on one network, until all three have the same board and the same photos |
| `host/test_chat_ui.c`, `host/test_tb_chat.c` | the T-Deck's and the T-Beam's pages and their Wi-Fi, key by key |

None of this is locked: whoever is on the Wi-Fi can read and post, and could post under any name. Don't use it on a
network of strangers for anything they shouldn't see.
