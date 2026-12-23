<!-- SPDX-License-Identifier: MIT -->
<!-- Copyright (c) 2026 The Kerchunk Deck Authors -->
<!-- Copyright (c) 2026 The Tropo Deck Authors -->
# The Kestrel DROP over Bluetooth (T-Deck, T-Display P4)

A T-Deck or a T-Display P4 can read a Kestrel DROP D3 by Bluetooth and use it as its own weather meter: the reading
shows on Home and the Weather page, and can go out in the radio's APRS position beacon. It is the only Bluetooth
device the radio talks to, and it is only ever read. The T-Beam's build has no Bluetooth. Everything below is the same
on both; on the T-Display P4 the Bluetooth is in its second chip, which has to have the right firmware
(`docs/t-display-p4.md`).

**Not yet run on a radio.** What the Kestrel sends, the app's side of it, the weather module and the beacon pass
their tests on a computer (`make -C host test`). The part that drives the Bluetooth stack
(`main/kestrel_nimble.c`) is the same sequence of calls that Kerchunk Deck used, cut down to this one device; it
builds for both chips without a warning, and that is all that is known of it.

Bluetooth stays off until it is wanted: it starts the first time the Kestrel is turned on or its **Device** list is
opened (and when the radio is switched on with the Kestrel already on). After that it idles, with nothing scanned
for and nothing connected, whenever the Kestrel is off. A radio that never uses a Kestrel never starts it. On the
T-Display P4 it stops altogether a minute after the Kestrel is turned off, so its chip can be off too.

## Using it

Home > **Kestrel**.

- **Kestrel DROP: On.** With none chosen yet, the first DROP heard is taken. Or pick yours under **Device**, which
  lists what is about, Kestrels first.
- A DROP advertises (as `D3 - <serial>`) only while nothing is connected to it, so **close the Kestrel LiNK app**
  or turn the phone's Bluetooth off. It takes one connection at a time.
- The status line says what is happening: looking, connecting, looking it over, reading it every 15 s.
- The rows under it are the last reading: temperature, humidity, the pressure where you are, density altitude.
- **Forget this Kestrel** lets it go, to take another.

A reading counts for ten minutes. While it does, it is the radio's weather and comes before any APRS weather
station's.

## Weather in the beacon

**Weather in my beacon: On** puts the reading at the front of the position beacon's comment, as
`15.3C 62% 992hPa`: temperature, humidity and the pressure reduced to sea level with the GPS's height (left out
when the GPS has no height). It is the form a DM-32UV with a Kestrel bridged by Tropo Pi sends, and every Tropo
radio reads it as that station's weather. With no reading under ten minutes old the beacon goes out as usual.

## What it reads

The DROP's measurement service (`12630000-cc25-497d-9854-9b6c02c77054`), every 15 s: temperature, humidity, heat
index, dew point, station pressure, density altitude. Each value is a flag byte (0x07 a reading, 0x00 none) and the
number, little endian. The reading is turned into the same `$WIMDA` sentence Tropo Pi's Kestrel bridge sends a
DM-32UV, so the weather module treats it exactly as that radio does. The DROP's settings (`12630100`..) and its
command channel (`85920000`..) are never touched, and nothing is paired.
