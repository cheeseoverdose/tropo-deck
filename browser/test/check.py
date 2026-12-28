# SPDX-License-Identifier: MIT
# Copyright (c) 2026 The Tropo Deck Authors
#
# check.py <program> [storms]: the engine as the P4 has it, but on this computer (run.c), over the pages in pages/ and some that are made here:
# how big each comes out, what is done to some of them and what comes of that, and what has been meant to break it. storms: for each page
# so many rounds of taps, letters, turns of the screen and answers cut short, one after the other at random
import os, re, subprocess, sys, tempfile

here = os.path.dirname(os.path.abspath(__file__))
prog, storms = os.path.abspath(sys.argv[1]), int(sys.argv[2]) if len(sys.argv) > 2 else 0
work = tempfile.mkdtemp(prefix="webcheck")
HEAD = '<!doctype html><meta charset=utf-8><meta name=viewport content="width=device-width">'
made = {					# more of one thing than anybody would write, or all of it one inside the other
    "divs": "<div>" * 5000 + "x", "spans": "<span>" * 5000 + "x", "tables": "<table><tr><td>" * 1200 + "x", "lists": "<ul><li>" * 1200 + "x",
    "flexes": "<div style=display:flex>" * 700 + "x", "grids": "<div style=display:grid>" * 700 + "x", "floats": "<div style=float:left>" * 700 + "x",
    "fields": "<fieldset><input value=x>" * 900, "cells": "<table><tr>" + "<td>1" * 60000, "span9": "<table>" + "<tr><td colspan=999 rowspan=999>x" * 300,
    "word": "x" * 300000, "words": "Of many words " * 40000, "marks": "&amp;&lt;&notanentity;&#x1F600;&#99999999;" * 10000, "ruby": "<ruby>a<rt>b" * 1500,
    "rules": "<style>a" + "(" * 100000 + "{color:red}" + "@media all{" * 5000 + "</style>x", "sels": "<style>" + ",".join("a b c d e" for _ in range(9000)) + "{color:red}</style>x",
    "vars": "<style>:root{--a0:1px;" + "".join(f"--a{i}:calc(var(--a{i-1}) + var(--a{i-1}));" for i in range(1, 60)) + "}p{width:var(--a59)}</style><p>x",
    "attrs": "<p " + " ".join(f"a{i}=1" for i in range(20000)) + ">x", "opts": "<select>" + "<option>one" * 20000 + "</select>",
    "svg": "<svg width=100 height=100>" + "<g>" * 9000 + "<rect width=50 height=50 />", "frames": "<iframe src='https://frames.test/' width=300 height=200></iframe>",
}
at = {n[:-5]: f"{here}/pages/{n}" for n in sorted(os.listdir(f"{here}/pages")) if n.endswith(".html")}
for n, body in made.items():
    at[n] = f"{work}/{n}.html"
    open(at[n], "w").write(HEAD + body)
with open(f"{work}/map", "w") as f:
    for n, p in at.items():
        f.write(f"https://{n}.test/ {p}\n")
    for n in ("pics", "margins", "empty", "flow", "flexible"):
        f.write(f"https://{n}.test/pics/* {here}/pages/pics/\n")

def run(page, do="", flags="", **more):
    env = dict(os.environ, V="1", FONTS=os.environ.get("FONTS", f"{here}/../fonts/web.fonts"), **more)
    if do:
        env["DO"] = do
    r = subprocess.run([prog, f"{work}/map", f"https://{page}.test/", f"{work}/out.ppm", flags, more.get("ROWS", "1200")], env=env, capture_output=True, text=True, errors="replace", timeout=600)
    return r.returncode, r.stdout + r.stderr

bad = n = 0
def check(what, ok, more=""):
    global bad, n
    n += 1
    if not ok:
        bad += 1
        print(f"FAILED {what} {more}")

# how big each page is, as it was when these were last looked at: "check.py <program> sizes" says them anew
sizes = {}
for l in open(f"{here}/pages/sizes"):
    if l[0] != "#":
        p, w, h = l.split()
        sizes[p] = (int(w), int(h))
for p in at:
    c, o = run(p, HEIGHT="100")		# (a page is at least as high as the screen: on one that is hardly there it is as high as what is in it)
    m = re.search(r"page (\d+) x (\d+), \d+ things", o)
    check(p, c == 0 and m, o[-300:])
    if m:
        got = (int(m[1]), int(m[2]))
        if os.environ.get("SIZES"):
            print(p, *got)
        else:
            check(p, sizes.get(p) == got, f"is {got[0]} x {got[1]}, and was {sizes.get(p)}")

# what the engine says, by its names in api/webapi.h
said = re.search(r"enum \{[^}]*?(WEB_SAY_BUSY[^}]*)\}", open(f"{here}/../api/webapi.h").read())[1]
SAY = {k: i + 1 for i, k in enumerate(re.findall(r"^\s*WEB_SAY_(\w+)", said, re.M))}
def last(o, what):		# what was said last of something
    return ([l for l in o.split("\n") if l.startswith(f"say {SAY[what]} ")] or [""])[-1]

if not os.environ.get("SIZES"):
    # typed into: the caret goes along, and the page isn't put together anew for each letter
    c, o = run("form2", "tap 60 133;type zl;type x")
    check("typing", c == 0 and re.match(r"say \d+ \d{5,} ", last(o, "CARET")), last(o, "CARET"))
    # the screen is turned with something typed: it is still there, and so is the caret
    c, o = run("turn", "tap 100 200;type hello;size 1040 412 150;type x")
    check("turned", c == 0 and "page 1040 x 412" in o and re.match(r"say \d+ \d{5,} ", last(o, "CARET")), last(o, "CARET"))
    # looked for: it goes round
    c, o = run("wide1", "find light;again -1;again 1")
    check("found", c == 0 and re.search(rf"say {SAY['FOUND']} (\d+) \1 \n(.*\n)*?say {SAY['FOUND']} 1 ", o) is not None, o[-400:])
    # a part of a page that is moved by itself says so, and what isn't one doesn't
    c, o = run("wide1", "look 270 288;look 100 60")
    check("moves", c == 0 and "moves 3" in o and "moves 0" in o, o[-300:])
    # what comes up over a page is blocked, and said to be
    for p in ("pop1", "pop3"):
        c, o = run(p, flags="p")
        check(f"{p} blocked", c == 0 and re.search(rf"say {SAY['POPUPS']} [1-9]", o) is not None, o[-300:])
        c, o = run(p)
        check(f"{p} let be", c == 0 and re.search(rf"say {SAY['POPUPS']} [1-9]", o) is None, o[-300:])
    # a picture that is shown bigger than it is comes out the same whatever kind of file it is in, over all of its place
    c, o = run("pics")
    with open(f"{work}/out.ppm", "rb") as f:
        head = f.readline() + f.readline() + f.readline()
        px, wide = f.read(), int(head.split()[1])
    def off(a, b):		# how far apart two of them are, from 0 to 255: the one that begins at row a from the one at row b
        d = [abs(px[(y + a) * wide * 3 + x * 3 + k] - px[(y + b) * wide * 3 + x * 3 + k]) for y in range(4, 236, 7) for x in range(4, 356, 7) for k in range(3)]
        return sum(d) / len(d)
    check("pictures made bigger", c == 0 and off(0, 240) < 8 and off(480, 240) < 8, f"{off(0, 240):.1f} {off(480, 240):.1f}")
    # boxes are where Chromium has them (rows.py), but for as much as four dots of rounding
    cases = {}
    for l in open(f"{here}/pages/rows"):
        if l[0] != "#":
            p, k, x, *runs = l.split()
            cases.setdefault(p, {}).setdefault(int(k), {})[int(x)] = [tuple(int(d, 16) * 17 for d in r[:3]) for r in runs for _ in range(int(r[3:]))]
    other = {				# (what is known to differ)
        "margins": {47: "a field set's name is in its box, not on its edge", 51: "fields have round corners"},
        "empty": {},
        "flow": {25: "a bar shows that there is more", 38: "how borders that run together share their dots", 53: "no outlines", 54: "no columns"},
        "flexible": {51: "how a button looks"} }
    for p in cases:
        c, o = run(p, HEIGHT="100", ROWS="40000")
        with open(f"{work}/out.ppm", "rb") as f:
            head = f.readline() + f.readline() + f.readline()
            px, wide = f.read(), int(head.split()[1])
        off = []
        for k, lines in cases[p].items():
            worst = 0
            for x, want in lines.items():
                have = [px[i:i + 3] for i in range((k * len(want) * wide + x) * 3, ((k + 1) * len(want) * wide + x) * 3, wide * 3)]
                worst = max(worst, sum(not any(len(h) == 3 and max(abs(h[i] - w[i]) for i in range(3)) <= 60 for w in want[max(y - 4, 0):y + 5])
                    for y, h in enumerate(have)))
            if worst > 1 and k not in other[p]:
                off.append(f"{k} ({worst} dots)")
        check(f"{p}: boxes where other browsers have them", c == 0 and not off, " ".join(off))
    # little memory: the page stops short, or the engine says that it is out of it, and nothing worse
    for p in ("cells", "words", "divs", "opts"):
        for mb in ("3", "6"):
            c, o = run(p, MEMORY=mb)
            check(f"{p} in {mb} MB", c == 0 or "STOPPED: memory" in o, o[-300:])
    for i in range(storms):
        for k, p in enumerate(at):
            if p in ("words", "marks", "rules", "sels", "cells", "opts", "attrs"):	# (slow: a storm takes minutes)
                continue
            seed = str(1 + i * len(at) + k)
            more = {"MEMORY": str(4 + int(seed) % 9)} if i % 2 else {}
            c, o = run(p, STORM=seed, ROUNDS="120", **more)
            check(f"storm {seed} on {p}", (c == 0 or (more and "STOPPED: memory" in o)) and "runtime error" not in o and "ERROR: " not in o, o[-600:])
    print(f"browser: {n} checks, {bad} failed")
for f in os.listdir(work):
    os.remove(f"{work}/{f}")
os.rmdir(work)
sys.exit(bad != 0)
