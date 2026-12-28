# fonts.py <atkinson next package> <atkinson mono package> <DejaVuSans.ttf> <out.fonts>: the browser's typefaces in one piece
# "TWF1", how many, then for each: where, how long (from the start), what family (0 plain, 1 one width), bold, slanted, order (1: asked for what the others lack)
import io, sys, struct
from fontTools import subset, ttLib
from fontTools.merge import Merger
nx, mono, dj, out = sys.argv[1:5]
KEEP = {"cmap", "glyf", "loca", "head", "hhea", "hmtx", "maxp"}
def bare(f):
    for t in list(f.keys()):
        if t not in KEEP and t != "GlyphOrder": del f[t]
    g = f["glyf"]
    for n in g.keys():
        if hasattr(g[n], "program"): g[n].removeHinting()
    b = io.BytesIO(); f.flavor = None; f.save(b); return b.getvalue()
def one(pkg, name, w, style):
    tmp = []
    for s in ("latin", "latin-ext"):
        f = ttLib.TTFont(f"{pkg}/files/{name}-{s}-{w}-{style}.woff2")
        for t in ("GPOS", "GSUB", "GDEF", "STAT", "fpgm", "prep", "cvt ", "gasp", "DSIG", "meta", "name", "post", "OS/2"):
            if t in f and t not in ("OS/2", "post", "name"): del f[t]
        f.flavor = None; p = f"/tmp/_{s}.ttf"; f.save(p); tmp.append(p)
    return bare(Merger().merge(tmp))
def some(path, ranges):
    o = subset.Options(); o.layout_features = []; o.hinting = False; o.notdef_outline = False; o.glyph_names = False
    f = ttLib.TTFont(path); s = subset.Subsetter(o); s.populate(unicodes=[c for a, b in ranges for c in range(a, b + 1)]); s.subset(f)
    return bare(f)
N, M = "atkinson-hyperlegible-next", "atkinson-hyperlegible-mono"
faces = [(one(nx, N, 400, "normal"), 0, 0, 0, 0), (one(nx, N, 700, "normal"), 0, 1, 0, 0), (one(nx, N, 400, "italic"), 0, 0, 1, 0), (one(nx, N, 700, "italic"), 0, 1, 1, 0),
         (one(mono, M, 400, "normal"), 1, 0, 0, 0), (one(mono, M, 700, "normal"), 1, 1, 0, 0),
         (some(dj, [(0x100, 0x24F), (0x370, 0x3FF), (0x400, 0x52F), (0x1E00, 0x1EFF), (0x2000, 0x20CF), (0x2100, 0x23FF), (0x2460, 0x24FF), (0x2500, 0x27BF), (0x2B00, 0x2BFF)]), 0, 0, 0, 1)]
head = 8 + 12 * len(faces); at = head; table = b""; body = b""
for d, fam, bold, it, order in faces:
    d += b"\0" * (-len(d) % 4)
    table += struct.pack("<IIBBBB", at, len(d), fam, bold, it, order); body += d; at += len(d)
open(out, "wb").write(b"TWF1" + bytes([len(faces), 0, 0, 0]) + table + body)
print([len(f[0]) for f in faces], at, "bytes")
