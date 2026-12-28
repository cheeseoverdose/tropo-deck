# pack.py <web.elf> <web.fonts> <web.bin>: the engine as the P4 keeps it in its flash: its code and constants, what it writes, and where in
# them the addresses stand that depend on where the two are put (main/p4/webload.c does that). Linked with --emit-relocs, and at
# addresses that are whole pages: moved by whole pages, only the upper 20 bits of an address in the code change
import struct, sys, zlib, collections
b = open(sys.argv[1], "rb").read()
shoff, = struct.unpack_from("<I", b, 32); shent, shnum, shstr = struct.unpack_from("<HHH", b, 46); entry, = struct.unpack_from("<I", b, 24)
S = [struct.unpack_from("<10I", b, shoff + i * shent) for i in range(shnum)]
def nm(off, tab): o = S[tab][4] + off; return b[o:b.index(b"\0", o)].decode()
names = [nm(s[0], shstr) for s in S]
sec = {n: s for n, s in zip(names, S)}
TEXT, DATA = 0x48000000, 0x4C000000
def body(sections):
    lo = min(sec[n][3] for n in sections if n in sec); hi = max(sec[n][3] + sec[n][5] for n in sections if n in sec)
    o = bytearray(hi - lo)
    for n in sections:
        if n in sec: a = sec[n]; o[a[3] - lo:a[3] - lo + a[5]] = b[a[4]:a[4] + a[5]]
    return lo, o
tlo, text = body([".text", ".rodata"]); dlo, data = body([".data"])
assert tlo == TEXT and dlo == DATA, (hex(tlo), hex(dlo))
bss = sec[".bss"][3] + sec[".bss"][5] - (DATA + len(data))
text += b"\0" * (-len(text) % 16); data += b"\0" * (-len(data) % 16)
assert sec[".bss"][3] == DATA + len(data), "the zeros don't follow what is written"
symtab = next(i for i, s in enumerate(S) if s[1] == 2); st = S[symtab]
syms = [struct.unpack_from("<IIIBBH", b, st[4] + i * 16) for i in range(st[5] // 16)]
seg = {}
for i, n in enumerate(names): seg[i] = 0 if n in (".text", ".rodata") else 1 if n in (".data", ".bss") else None
rel = collections.defaultdict(list); kinds = collections.Counter()
for i, s in enumerate(S):
    if s[1] != 4 or seg.get(s[7]) is None: continue
    here = seg[s[7]]
    for k in range(s[5] // 12):
        off, info, add = struct.unpack_from("<IIi", b, s[4] + k * 12)
        t, sy = info & 255, syms[info >> 8]
        kinds[t] += 1
        if t in (0, 16, 17, 18, 19, 24, 25, 27, 28, 43, 44, 45, 51): 
            if t in (17, 18, 19) and seg.get(sy[5]) != 0 and sy[1]: sys.exit(f"a call out of the code: {nm(sy[0], st[6])}")
            continue
        if t in (33, 34, 35, 37, 38, 39, 52, 53, 54, 55, 56): continue		# (one address less another of the same part)
        to = seg.get(sy[5]) if sy[5] < 0xFF00 else None
        want = (sy[1] + add) & 0xFFFFFFFF
        if sy[5] == 0 or to is None: 
            if sy[5] == 0 and sy[1] == 0: continue				# (weak, and not there)
            if sy[5] == 0xFFF1: continue
            sys.exit(f"to nowhere: {nm(sy[0], st[6])} {hex(off)} {t}")
        img, base = (text, TEXT) if here == 0 else (data, DATA)
        at = off - base; w, = struct.unpack_from("<I", img, at)
        if t == 1:
            assert w == want, (hex(off), hex(w), hex(want)); rel[(3 if here == 0 else 5) + to].append(at)
        elif t == 26:
            assert here == 0 and w & 0x7F == 0x37 and w >> 12 == (want + 0x800 & 0xFFFFFFFF) >> 12, (hex(off), hex(w), hex(want)); rel[to].append(at)
        elif t in (20, 23):
            assert here == 0 and w & 0x7F == 0x17 and w >> 12 == (want - off + 0x800 & 0xFFFFFFFF) >> 12, (hex(off), hex(w), hex(want))
            if to == 1: rel[2].append(at)
        else: sys.exit(f"reloc {t} at {hex(off)} to {nm(sy[0], st[6])}")
out = b""
for k in range(7):
    last = 0; o = bytearray()
    for a in sorted(rel[k]):
        d = a - last; last = a; assert d % 2 == 0; d //= 2
        while d > 127: o.append(d & 127 | 128); d >>= 7
        o.append(d)
    out += struct.pack("<II", len(rel[k]), len(o)) + o + b"\0" * (-len(o) % 4)
fonts = open(sys.argv[2], "rb").read()
img = bytes(text) + bytes(data) + out + fonts
head = struct.pack("<4sHHIIIIIII", b"TWEB", 2, 1, len(text), len(data), bss, entry - TEXT, len(out), len(fonts), zlib.crc32(img))
open(sys.argv[3], "wb").write(head + img)
print(f"code {len(text) >> 10} KB, written {len(data) >> 10} KB, zeros {bss >> 10} KB, {sum(map(len, rel.values()))} addresses in {len(out) >> 10} KB, letters {len(fonts) >> 10} KB; {len(head + img)} bytes in all")
