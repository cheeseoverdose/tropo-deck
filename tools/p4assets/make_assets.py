#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 The Tropo Deck Authors
"""The T-Display P4's letters and icons, made into the arrays the firmware draws (main/p4/assets/*.inc).

Only needed to change them: what it writes is in the repository. It takes the typeface and the icons from their npm
packages, unpacked anywhere:

    npm pack @fontsource/atkinson-hyperlegible-next@5.3.1 @fontsource/atkinson-hyperlegible-mono@6.0.0 @tabler/icons@3.61.0
    python3 tools/p4assets/make_assets.py --fonts <its folder> --mono <its folder> --icons <tabler folder>
    (pip install fonttools brotli freetype-py cairosvg pillow)

The typeface is Atkinson Hyperlegible Next, drawn by the Braille Institute so that characters that look alike in
other faces (0 and O, 1, I and l, 8 and B) don't: callsigns are nothing but such pairs. Its sister with letters of one
width, Atkinson Hyperlegible Mono, is for the packet radio terminal. Both: SIL Open Font License 1.1.
The icons are Tabler's, MIT.

A glyph is 4 bits a pixel of coverage, two pixels a byte (the left one in the high half), each row padded to a byte.
"""
import argparse
import io
import os
import sys

# The character set: ASCII, Latin-1's upper half, and in the unused slots from 0x80 the long vowels of Maori and a few
# marks. The text in the firmware is one byte a character (DEG is 0xB0, as Latin-1 has it)
EXTRA = [0x0101, 0x0113, 0x012B, 0x014D, 0x016B, 0x0100, 0x0112, 0x012A, 0x014C, 0x016A, 0x2013, 0x2019, 0x2026,
         0x2191, 0x2193, 0x2212]
# The typeface has no o with a macron, small or capital: it is made of an o and the bar over the u that has one
BARRED = {0x014D: (0x6F, 0x75, 0x016B), 0x014C: (0x4F, 0x55, 0x016A)}	# the letter; one without its bar, and with it
ASCII = list(range(0x20, 0x7F))
LATIN = list(range(0xA0, 0x100))
FIGURES = [ord(c) for c in " +-.:0123456789"] + [0xB0, 0x2212]

# name, pixels, weight, characters: "all" (ASCII, Latin-1 and the extras), "ascii" (and the degree sign), "figures"; and
# "mono": from the typeface with letters of one width. At 19 pixels they are 12 wide: 80 of them across the screen held
# sideways, 41 upright
FONTS = [
    ("f24", 24, 500, "all"),
    ("f28", 28, 500, "all"),
    ("f34", 34, 500, "all"),
    ("f34b", 34, 700, "all"),
    ("f44b", 44, 700, "ascii"),
    ("f72b", 72, 700, "ascii"),
    ("f128b", 128, 700, "figures"),
    ("f19m", 19, 500, "all", "mono"),
]

ICONS = [
    # the tabs
    ("home", "home"), ("map", "map-2"), ("compass", "compass"), ("message", "message"), ("stations", "broadcast"),
    # the Home screen's tiles
    ("mic", "microphone"), ("cw", "wave-square"), ("wspr", "antenna-bars-5"), ("weather", "cloud"), ("kestrel", "bluetooth"),
    ("phone", "device-mobile"), ("radio", "radio"), ("settings", "settings"), ("info", "info-circle"),
    # the map
    ("locate", "current-location"), ("layers", "stack-2"), ("plus", "plus"), ("minus", "minus"), ("pin", "map-pin"),
    ("pin_add", "map-pin-plus"), ("goto", "navigation"), ("crosshair", "crosshair"),
    # everywhere
    ("back", "chevron-left"), ("next", "chevron-right"), ("up", "chevron-up"), ("down", "chevron-down"), ("close", "x"),
    ("check", "check"), ("send", "send-2"), ("erase", "backspace"), ("shift", "arrow-big-up"), ("trash", "trash"),
    ("play", "player-play"), ("stop", "player-stop"), ("edit", "pencil"), ("warn", "alert-triangle"), ("add", "plus"),
    ("route", "route"), ("flag", "flag"), ("trip", "walk"), ("record", "player-record"), ("undo", "arrow-back-up"),
    ("bolt", "bolt"), ("wifi", "wifi"), ("satellite", "satellite"), ("card", "device-sd-card"), ("chip", "cpu"),
    ("antenna", "building-broadcast-tower"), ("sun", "sun"), ("moon", "moon"), ("volume", "volume"), ("bell", "bell"),
    ("sunset", "sunset-2"), ("search", "search"), ("key", "keyboard"), ("clock", "clock"), ("power", "power"),
    ("reply", "corner-down-left"), ("target", "target"), ("mountain", "mountain"), ("waves", "ripple"),
    ("more", "dots-vertical"), ("refresh", "refresh"), ("lock", "lock"), ("qr", "qrcode"),
    # the camera, and the battery's page
    ("camera", "camera"), ("photo", "photo"), ("turn", "rotate-clockwise"), ("battery", "battery-3"), ("tv", "device-tv"),
    ("sleep", "zzz"),
    # the apps, and the DM-32UV on the USB socket. own: drawn here (tools/p4assets/own), not one of Tabler's
    ("apps", "layout-grid"), ("usb", "usb"), ("handheld", "own:handheld"), ("mail", "mail"), ("download", "download"),
    ("list", "list-details"),
    # packet radio, and what the stations that APRS tells of are
    ("terminal", "terminal-2"), ("plug", "plug-connected"), ("car", "car"), ("boat", "sailboat"), ("bike", "bike"),
    ("plane", "plane"), ("truck", "truck"),
    # how well a network is heard
    ("wifi1", "wifi-1"), ("wifi2", "wifi-2"),
    # the tides
    ("calendar", "calendar"), ("rise", "arrow-up"), ("fall", "arrow-down"),
    # the web browser
    ("world", "world"), ("bookmark", "bookmark"), ("unlocked", "lock-open"), ("history", "history"), ("textsize", "text-size"),
    ("newtab", "external-link"), ("keyshide", "keyboard-hide"), ("blocked", "ban"),
    # the place by the stars
    ("star", "star"),
]
ICON_SIZES = (32, 48, 64)


def out_bytes(f, name, data):
    f.write(f"static const uint8_t {name}[{len(data)}] = {{\n")
    for i in range(0, len(data), 24):
        f.write("\t" + ",".join(str(b) for b in data[i:i + 24]) + ",\n")
    f.write("};\n")


def pack4(rows):
    """rows of 0..255 into 4 bits a pixel"""
    out = bytearray()
    for r in rows:
        r = [min(15, (v * 15 + 127) // 255) for v in r]
        if len(r) & 1:
            r.append(0)
        for i in range(0, len(r), 2):
            out.append(r[i] << 4 | r[i + 1])
    return out


def crop(rows):
    """the rows and columns with something in them: x, y, rows"""
    ys = [i for i, r in enumerate(rows) if any(v > 7 for v in r)]
    if not ys:
        return 0, 0, []
    xs = [i for r in rows for i, v in enumerate(r) if v > 7]
    x0, x1 = min(xs), max(xs) + 1
    return x0, ys[0], [r[x0:x1] for r in rows[ys[0]:ys[-1] + 1]]


def load_face(folder, weight, face="next"):
    from fontTools.ttLib import TTFont
    import freetype
    faces = []
    for subset in ("latin", "latin-ext"):
        p = os.path.join(folder, "files", f"atkinson-hyperlegible-{face}-{subset}-{weight}-normal.woff2")
        t = TTFont(p)
        t.flavor = None
        b = io.BytesIO()
        t.save(b)
        b.seek(0)
        faces.append(freetype.Face(b))
    return faces


def put_bar(letter, plain, barred):
    """A letter with the bar that barred has and plain hasn't, over its middle. Each: [advance, left, top, rows]"""
    adv, left, top, rows = letter
    over = barred[3][:barred[2] - plain[2]]		# down to where the letter under it begins
    ink = [i for r in over for i, v in enumerate(r) if v > 40]
    bar = [r[min(ink):max(ink) + 1] for r in over]
    w = max(len(rows[0]), len(bar[0]))
    a, b = (w - len(rows[0])) // 2, (w - len(bar[0])) // 2
    wide = lambda r, at: [0] * at + r + [0] * (w - at - len(r))
    out = [wide(r, b) for r in bar] + [[0] * w] * (barred[2] - len(bar) - top)
    low = [wide(r, a) for r in rows]
    for i, r in enumerate(low):		# (an o is a little taller than a u: they may share a row)
        at = barred[2] - top + i
        if at < len(out):
            out[at] = [max(p, q) for p, q in zip(out[at], r)]
        else:
            out.append(r)
    return [adv, left - a, barred[2], out]


def make_fonts(folder, mono, path):
    import freetype
    with open(path, "w", encoding="ascii", newline="\n") as f:
        f.write("// SPDX-License-Identifier: OFL-1.1\n"
                "// Copyright 2020-2024 The Atkinson Hyperlegible Next Project Authors\n"
                "// (https://github.com/googlefonts/atkinson-hyperlegible-next)\n"
                "// f19m: Copyright 2020-2024 The Atkinson Hyperlegible Mono Project Authors\n"
                "// (https://github.com/googlefonts/atkinson-hyperlegible-next-mono)\n"
                "// Made by tools/p4assets/make_assets.py: don't edit\n")
        total = 0
        for name, px, weight, which, *face in FONTS:
            faces = load_face(mono if face else folder, weight, *face)
            for fc in faces:
                fc.set_pixel_sizes(0, px)
            slots = [0] * 256
            for c in ASCII:
                slots[c] = c
            slots[0xB0], slots[0xB7] = 0xB0, 0xB7	# the degree sign and the middle dot, in every one
            if which == "all":
                for c in LATIN:
                    slots[c] = c
            for i, c in enumerate(EXTRA):
                if which == "all" or c > 0x2000:
                    slots[0x80 + i] = c
            if which == "figures":
                slots = [c if c in FIGURES else 0 for c in slots]
            bits = bytearray()
            glyphs = []
            digit_w = 0
            got = {}
            def drawn(c):
                fc = next((x for x in faces if x.get_char_index(c)), None)
                if fc is None:
                    return put_bar(*(drawn(x) for x in BARRED[c])) if c in BARRED else None
                fc.load_char(chr(c), freetype.FT_LOAD_RENDER | freetype.FT_LOAD_NO_HINTING)
                g = fc.glyph
                bm = g.bitmap
                rows = [list(bm.buffer[y * bm.pitch:y * bm.pitch + bm.width]) for y in range(bm.rows)]
                return [round(g.linearHoriAdvance / 65536), g.bitmap_left, g.bitmap_top, rows]

            for s, c in enumerate(slots):
                if not c:
                    continue
                one = drawn(c)
                if one is None:
                    if c != 0xAD:
                        print(f"{name}: no U+{c:04X}", file=sys.stderr)
                    continue
                got[s] = one
                if 0x30 <= c <= 0x39:
                    digit_w = max(digit_w, got[s][0])
            ascent = round(faces[0].size.ascender / 64)
            line = round(faces[0].size.height / 64)
            for s in range(0x30, 0x3A):	# figures of one width: a number that changes doesn't shift about
                adv = got[s][0]
                got[s][1] += (digit_w - adv) // 2
                got[s][0] = digit_w
            for s in range(256):
                if s not in got:
                    glyphs.append((0, 0, 0, 0, 0, 0))
                    continue
                adv, left, top, rows = got[s]
                x, y, rows = crop(rows)
                w, h = (len(rows[0]), len(rows)) if rows else (0, 0)
                glyphs.append((len(bits), adv, left + x, ascent - top + y, w, h))
                bits += pack4(rows)
            cap = got[ord("0")]
            f.write(f"#define {name.upper()}_PX {px}\n#define {name.upper()}_ASCENT {ascent}\n"
                    f"#define {name.upper()}_LINE {line}\n#define {name.upper()}_CAP {len(cap[3])}\n")
            f.write(f"static const tglyph_t {name}_glyphs[256] = {{\n")
            for i in range(0, 256, 6):
                f.write("\t" + ",".join("{%d,%d,%d,%d,%d,%d}" % g for g in glyphs[i:i + 6]) + ",\n")
            f.write("};\n")
            out_bytes(f, f"{name}_bits", bits)
            total += len(bits) + 256 * 12
            print(f"{name}: {len(got)} characters, {len(bits)} bytes, ascent {ascent}, line {line}, digit {digit_w}")
        print(f"fonts: {total} bytes in the firmware")


def make_icons(folder, path):
    import cairosvg
    from PIL import Image
    with open(path, "w", encoding="ascii", newline="\n") as f:
        f.write("// SPDX-License-Identifier: MIT\n// Copyright (c) 2020-2026 Pawel Kuna (Tabler Icons, https://tabler.io/icons)\n"
                "// Made by tools/p4assets/make_assets.py: don't edit\n")
        bits = bytearray()
        offs = {s: [] for s in ICON_SIZES}
        for name, src in ICONS:
            where = os.path.join(os.path.dirname(os.path.abspath(__file__)), "own", src[4:] + ".svg") \
                if src.startswith("own:") else os.path.join(folder, "icons", "outline", src + ".svg")
            with open(where, encoding="utf-8") as h:
                svg = h.read().replace("currentColor", "#000")
            for s in ICON_SIZES:
                png = cairosvg.svg2png(bytestring=svg.encode(), output_width=s, output_height=s)
                a = Image.open(io.BytesIO(png)).convert("RGBA").getchannel("A")
                px = list(a.tobytes())
                offs[s].append(len(bits))
                bits += pack4([px[y * s:(y + 1) * s] for y in range(s)])
        for s in ICON_SIZES:
            f.write(f"static const uint32_t icon{s}_off[{len(ICONS)}] = {{ {', '.join(map(str, offs[s]))} }};\n")
        out_bytes(f, "icon_bits", bits)
        print(f"icons: {len(ICONS)} in {len(ICON_SIZES)} sizes, {len(bits)} bytes")
    with open(os.path.join(os.path.dirname(path), "icon_names.h"), "w", encoding="ascii", newline="\n") as f:
        f.write("// SPDX-License-Identifier: MIT\n// Copyright (c) 2026 The Tropo Deck Authors\n"
                "// Made by tools/p4assets/make_assets.py: don't edit\n#ifndef ICON_NAMES_H\n#define ICON_NAMES_H\nenum {\n")
        for name, _ in ICONS:
            f.write(f"\tIC_{name.upper()},\n")
        f.write("\tIC_COUNT,\n\tIC_NONE = 255\n};\n#endif\n")


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--fonts", required=True)
    ap.add_argument("--mono", required=True)
    ap.add_argument("--icons", required=True)
    ap.add_argument("--out", default=os.path.join(os.path.dirname(__file__), "..", "..", "main", "p4", "assets"))
    a = ap.parse_args()
    os.makedirs(a.out, exist_ok=True)
    make_fonts(a.fonts, a.mono, os.path.join(a.out, "fonts.inc"))
    make_icons(a.icons, os.path.join(a.out, "icons.inc"))


if __name__ == "__main__":
    main()
