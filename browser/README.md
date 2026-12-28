<!-- SPDX-License-Identifier: MIT -->
<!-- Copyright (c) 2026 The Tropo Deck Authors -->
# The web browser's engine

What reads a web page and draws it on the T-Display P4. It is [NetSurf](https://www.netsurf-browser.org/), a small
browser that lays out its own pages and needs neither an operating system nor megabytes of anything, as etonedemid
extended it for the Nintendo Switch with what newer sites use
([netsurf-switch](https://github.com/etonedemid/netsurf-switch)), and changed again here for a screen of 540 by 1168
pixels, a finger, and a few megabytes of memory.

The rest of the browser is the P4's own and in `main/p4/`: its screens (`webscr.c`), the task the engine runs in
(`webtask.c`), and everything that touches the network (`webnet.c`, `webwire.c`, `httpc.c`). `docs/t-display-p4.md` says
what it can do and how it is used.

## A program of its own

NetSurf is under the GNU GPL, version 2. The rest of this repository isn't. So the engine is built by itself, by the
`Makefile` in this folder, into a file of its own, `web.bin`, that has a partition of its own in the P4's flash. The P4
reads it into memory when the browser is opened, tells it what it may do in the few calls of `api/webapi.h`, and gives
the memory back when the browser is closed. It has no files, no network and no clock but what it is handed there.

That is as good for safety as it is for the license. A page that upsets the engine closes the engine, not the radio; and
nothing a page says can reach the network except through the P4's own code, which decides what is fetched and from whom.

## What is in here

| Folder | What | From | License |
|---|---|---|---|
| `tree/netsurf` | the browser | netsurf-switch, commit `93d00ff098eb` | GPL-2.0-only |
| `tree/libcss`, `libdom`, `libhubbub`, `libparserutils`, `libwapcaplet`, `libnsutils`, `libnsgif`, `libnsfb`, `libnspsl` | its libraries | the same | MIT |
| `dec/zlib` | what is packed | [zlib](https://github.com/madler/zlib) 1.4, `99623ef70973` | Zlib |
| `dec/libpng`, `dec/libjpeg`, `dec/libwebp` | pictures | [libpng](https://github.com/pnggroup/libpng) 1.6.59, `cd952f49f95b`; [libjpeg-turbo](https://github.com/libjpeg-turbo/libjpeg-turbo) 3.2.2, `1c00544ba99e`; [libwebp](https://github.com/webmproject/libwebp) 1.6.0, `4fa219123383` | libpng-2.0; IJG and BSD-3-Clause; BSD-3-Clause |
| `dec/plutosvg`, `dec/plutovg` | drawings (SVG) | [plutosvg](https://github.com/sammycage/plutosvg) 0.0.8, `fd8a080b3d0b`; [plutovg](https://github.com/sammycage/plutovg) 1.3.3, `e37550c3e921` | MIT; its rasterizer FTL |
| `dec/tlsf` | the engine's own memory | [tlsf](https://github.com/mattconte/tlsf) 3.2, `046e30310544` | BSD-3-Clause |
| `front/` | what NetSurf asks of whatever it runs on, for the P4 | written here, but for `stb_truetype.h` ([stb](https://github.com/nothings/stb), 1.28), which draws the letters | GPL-2.0-only, some files MIT; stb is in the public domain, or MIT |
| `api/` | what the engine and the P4 say to each other, and how the engine is put in place | written here | MIT |
| `p4/`, `conf/`, `own/` | what stands in for an operating system; settings of the libraries; its own pages' look and words | written here | GPL-2.0-only; as the library; MIT |
| `fonts/web.fonts` | the letters pages are drawn with | made by `fonts.py` from [Atkinson Hyperlegible Next and Mono](https://www.brailleinstitute.org/freefont/) and, for what those lack, DejaVu Sans | OFL-1.1; Bitstream Vera |

Each folder has its own license text with it (`COPYING`, `LICENSE`); the GPL is `COPYING` here. Only what the
engine is built from is kept: NetSurf's other front ends, its network code, its JavaScript and the libraries for those
are left out.

**What was changed** says so at its first line, in every file. The bigger things:

- *Fits the screen.* Flex and grid layouts (`layout_flex.c`, `layout_grid.c`) were written anew; CSS variables follow the
  cascade (`libcss/src/select/vars.c`); `calc()`, `min()`, `clamp()` and media queries are worked out for the P4's width; what is
  made bigger, smaller or turned is drawn so, as far as that is worth its while; pictures and buttons stand on their line of text; what is wider than its box scrolls in
  it by itself.
- *Looks as it does elsewhere.* What pages count on is where today's browsers have it: which margins run together and which
  don't, how lines get their height and what stands on them, how fields, buttons and ticks are sized (`layout.c`), and what a
  page looks like that says nothing about it (`resources/default.css`). Round corners, shadows, gradients (behind letters and
  in them), pictures that fill a box or fit in it, and lists' marks are drawn (`redraw.c`, `front/`). `make test` holds some
  260 small cases to where Chromium has their boxes, to within four dots.
- *Fits the memory.* A page takes less for each box, style and letter; a photo is unpacked straight to the size it is
  shown at, when it is shown; and there is a limit to all of it. A page that is too long stops short, and says so.
- *Pop-ups.* What comes up over the page and covers it isn't shown (`layout.c`), and how many that were is told to the P4,
  which offers to show them.
- *Safe.* No scripts are run. Fonts from sites aren't used. Limits on how deep, how many and how big were put wherever a
  page could ask for more than there is. Cookies are kept as the current draft of RFC 6265 has it, per site
  (`front/cookies.c`); advertisers' and trackers' addresses are never asked (`front/ads.c`).

## Build it

The P4's firmware does it by itself (`browser.cmake`): `idf.py build` runs the Makefile here with the same compiler, and
`idf.py flash` writes `web.bin` to the partition `web`. By hand, with ESP-IDF's tools in the path:

```sh
make p4                  # build/p4/web.bin
make                     # for this computer: build/host/libweb.so, which the simulator of the P4 (host/) loads
make test                # the engine over its own pages, test/pages, and some that are meant to break it (test/rows.py: what Chromium makes of some)
make san-test            # the same under the compiler's checks for misused memory, with storms of random taps
```

`web.bin` is the code, the constants and the letters, with a list of every address in it that depends on where it is put
(`pack.py` makes it, `api/webfix.c` puts it right). It has to be the one that was built with the firmware: a number in
`api/webapi.h` goes up whenever the two would no longer understand each other, and the P4 refuses one that isn't its own.
