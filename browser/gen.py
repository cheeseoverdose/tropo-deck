# gen.py <tree> <own pages folder> <out.c>: NetSurf's style sheets and texts as C, for a machine without files
import re, sys, os
tree, own, out = sys.argv[1:4]
res = f"{tree}/netsurf/resources"
def css(b):		# without its comments and its blanks at the start of lines
    t = b.decode()
    t = re.sub(r"/\*.*?\*/", "", t, flags=re.S)
    return "\n".join(l.strip() for l in t.split("\n") if l.strip()).encode() + b"\n"
def arr(name, b, w):
    w.write(f"static const uint8_t {name}[] = {{\n")
    for i in range(0, len(b), 32): w.write(",".join(str(x) for x in b[i:i + 32]) + ",\n")
    w.write("};\n")
files = {}
for f in ("default.css", "internal.css", "quirks.css", "adblock.css", "user.css"):
    p = f"{own}/{f}" if os.path.exists(f"{own}/{f}") else f"{res}/{f}"
    files[f] = css(open(p, "rb").read()) if os.path.exists(p) else b"\n"
msgs = {}
for l in open(f"{res}/FatMessages", encoding="utf-8"):
    m = re.match(r"en\.(all|fb)\.([^:]+):(.*)", l.rstrip("\n"))
    if m: msgs[m[2]] = m[3]
if os.path.exists(f"{own}/messages"):
    for l in open(f"{own}/messages", encoding="utf-8"):
        l = l.rstrip("\n")
        if l and l[0] != "#": k, v = l.split(":", 1); msgs[k] = v
# only those that the code asks for
code = ""
for r, _, fs in os.walk(f"{tree}/netsurf"):
    for f in fs:
        if f.endswith((".c", ".h")): code += open(os.path.join(r, f), encoding="utf-8", errors="replace").read()
words = set(re.findall(r'"([A-Za-z0-9_]+)"', code))
use = {k: v for k, v in msgs.items() if k in words or re.match(r"(HTTP|SSLError|SSLCert|NSERROR|Err)", k)}
with open(out, "w") as w:
    w.write("// Made by gen.py from NetSurf's own files (GPL-2.0-only)\n#include <stddef.h>\n#include <stdint.h>\n")
    for i, (f, b) in enumerate(files.items()): arr(f"f{i}", b, w)
    w.write('#include "own.h"\nconst own_file_t own_files[] = {\n')
    for i, f in enumerate(files): w.write(f'\t{{ "{f}", f{i}, sizeof(f{i}) }},\n')
    w.write("\t{ NULL, NULL, 0 }\n};\n")
    b = "".join(f"{k}:{v}\n" for k, v in use.items()).encode()
    arr("m", b, w)
    w.write("const uint8_t *const own_messages = m;\nconst size_t own_messages_n = sizeof(m);\n")
print({f: len(b) for f, b in files.items()}, len(use), "texts of", len(msgs), len(b), "bytes")
