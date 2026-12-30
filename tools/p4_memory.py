# SPDX-License-Identifier: MIT
# Copyright (c) 2026 The Tropo Deck Authors
"""Whether the T-Display P4's finished program can start, as far as the chip's own memory goes.

    python3 tools/p4_memory.py <build folder>/tropo_deck.elf <build folder>/sdkconfig

The program's static variables are laid out in it when it is linked, and what is left is what the program has for its tasks'
stacks and for what the hardware reads and writes by itself. As it starts, ESP-IDF sets 128 KB of that aside
(CONFIG_SPIRAM_MALLOC_RESERVE_INTERNAL), in one piece. When there is no such piece it stops, and starts again, and stops: the
screen stays dark, and nothing before that says why. So the build ends with this (CMakeLists.txt), and doesn't make a program
that can't start. What to do about it: main/p4/memory.lf"""
import os
import re
import struct
import sys

# The chip's own memory on the board's ESP32-P4, older than revision 3 (ESP-IDF's components/heap/port/esp32p4/memory_layout.c)
LOW_END, START_END, TOP = 0x4FF3AFC0, 0x4FF40000, 0x4FFC0000
BEFORE = 52 << 10			# what has been taken by then: the main task's stack, 32 KB of it (48,432 bytes in all, in the emulator)
SPARE = 16 << 10			# ... and what else may come


def symbols(elf):
    """name: address"""
    d = open(elf, "rb").read()
    if d[:6] != b"\x7fELF\x01\x01":
        raise SystemExit("%s isn't a program for this chip" % elf)
    shoff, = struct.unpack_from("<I", d, 32)
    size, count = struct.unpack_from("<HH", d, 46)
    heads = [struct.unpack_from("<IIIIIIIIII", d, shoff + i * size) for i in range(count)]
    out = {}
    for h in heads:
        if h[1] != 2:			# (the table of symbols)
            continue
        names = heads[h[6]][4]
        for at in range(h[4], h[4] + h[5], 16):
            name, value = struct.unpack_from("<II", d, at)
            end = d.index(b"\0", names + name)
            out[d[names + name:end].decode()] = value
    return out


def main():
    conf = dict(re.findall(r"^(CONFIG_\w+)=(.*)$", open(sys.argv[2]).read(), re.M))
    if conf.get("CONFIG_ESP32P4_SELECTS_REV_LESS_V3") != "y":
        return				# (the emulator's: another chip, laid out in another way)
    want = int(conf["CONFIG_SPIRAM_MALLOC_RESERVE_INTERNAL"], 0)
    top = TOP - int(conf["CONFIG_CACHE_L2_CACHE_SIZE"], 0)
    s = symbols(sys.argv[1])
    parts = [LOW_END - s["_heap_start_low"], START_END - LOW_END, top - s["_heap_start_high"]]
    # (what is taken before comes out of the first piece it fits in. Counted here as if it were the largest)
    left = max(parts) - BEFORE
    print("The P4's own memory: %d KB for the program as it runs, the largest piece %d KB; %d KB of that is set aside at the start"
          % (sum(parts) >> 10, max(parts) >> 10, want >> 10))
    if left < want + SPARE:
        os.remove(sys.argv[1])		# (it is there already, and the next build would take it for a good one)
        raise SystemExit("The program can't start: its largest free piece has to be %d KB and more. Something static has grown: "
                         "main/p4/memory.lf" % ((want + SPARE + BEFORE) >> 10))


main()
