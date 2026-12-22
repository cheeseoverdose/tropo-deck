# Codec2

[Codec2](https://github.com/drowe67/codec2) is David Rowe's open speech codec for amateur radio: speech at 700 to
3200 bit/s. The T-Deck's voice memos are Codec2 (`docs/voice.md`, `main/voice.c`): what the microphone hears is
packed with it before it goes over the link, and unpacked with it before the speaker plays it.

## Where it is from

`src/` and `include/codec2/codec2.h` are files of Codec2 2.0.0, unchanged, from commit
`e39d3f90b64ab2273fc292034e23a773ad026355` of `main` (18 December 2026). Only what the three modes built here need
is taken: the codec itself, its FFT and its codebooks. Nothing of its modems, its tools or its tests is here.

- `src/codebook*.c` are made by Codec2's own build (`generate_codebook`, from the tables in its `src/codebook/`),
  not written by hand. The comments in them that named each table's folder on the building computer now name it in
  Codec2's tree; nothing else in them is touched. To make them again: build Codec2 with CMake and take them from
  the build folder's `src/`.
- `include/codec2/version.h` is likewise made by Codec2's build, from its `cmake/version.h.in`.

## What is Tropo Deck's

- `CMakeLists.txt`: the build. The modes are chosen with Codec2's own switches: 3200, 1300 and 700C are built, the
  others left out. `__EMBEDDED__`, Codec2's switch for small computers, keeps the codebooks in flash.
- `port/codec2_port.c`: where the codec's memory comes from (the PSRAM on the radio).

## Licence

Codec2 is under the GNU Lesser General Public License, version 2.1 (`COPYING` here, which is
`LICENSES/LGPL-2.1-only.txt`): its files say so in their headers, and those that carry no header are covered by the
same file. The FFT in it (`kiss_fft.c`, `kiss_fftr.c`, `_kiss_fft_guts.h` and their headers) is Mark Borgerding's
KISS FFT, under the BSD licence in those files (`LICENSES/BSD-3-Clause.txt`).

Tropo Deck's own source is MIT (`LICENSE`). A firmware image with voice in it contains Codec2, so the LGPL's terms
apply to that part of it: this copy of Codec2, the build files and everything else the image is made from are in
this repository, so anyone can change Codec2 and build the firmware with their version of it (`README.md`, Build
it).
