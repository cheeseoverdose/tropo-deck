#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 The Tropo Deck Authors
#
# Tropo Chat between a radio and Tropo Pi: test_chat's node (main/chat.c and main/chatnet.c, on this computer's network) beside two of
# Tropo Pi's own (its pi/chat.py), which is what a tablet has as well. What one writes comes to all, photos with their every byte, both
# ways; one that was off gets what it missed; what is taken down goes everywhere; and in the end all three have the same.
#
#   test_chat.py NODE CHAT.PY
import importlib.util
import io
import json
import os
import random
import socket
import struct
import subprocess
import sys
import tempfile
import threading
import time
import zlib

node, chat_py = sys.argv[1:3]
spec = importlib.util.spec_from_file_location("chat", chat_py)
chat = importlib.util.module_from_spec(spec)
spec.loader.exec_module(chat)
from PIL import Image  # noqa: E402

fails = checks = 0


def check(ok, what):
    global fails, checks
    checks += 1
    if not ok:
        fails += 1
        print("  FAIL", what)


def until(f, s=15):
    end = time.monotonic() + s
    while time.monotonic() < end:
        v = f()
        if v:
            return v
        time.sleep(0.05)
    return f()


class Relay:
    """Everybody: what comes to it goes to all of them. (On one computer there is no broadcast to several of its own addresses.) It
    says from whom it came by having a socket at a port of that one's own"""

    def __init__(self, port, all_):
        self.port, self.all, self.lose = port, all_, 0.0
        self.s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        self.s.bind(("127.0.9.9", port))
        threading.Thread(target=self.run, daemon=True).start()

    def run(self):
        while True:
            d, frm = self.s.recvfrom(2048)
            for a in self.all:
                if a != frm[0] and random.random() >= self.lose:
                    raw(d, frm, (a, self.port))


# A packet as if from the one who sent it: the answers go to that one, as on a network
RAW = socket.socket(socket.AF_INET, socket.SOCK_RAW, socket.IPPROTO_RAW) if os.geteuid() == 0 else None


def raw(d, frm, to):
    udp = struct.pack(">HHHH", frm[1], to[1], 8 + len(d), 0) + d
    ip = struct.pack(">BBHHHBBH4s4s", 0x45, 0, 20 + len(udp), 0, 0, 64, 17, 0, socket.inet_aton(frm[0]), socket.inet_aton(to[0]))
    RAW.sendto(ip + udp, to)


class Node:
    """The radio's program"""

    def __init__(self, at, port, folder, *more):
        os.makedirs(folder, exist_ok=True)
        self.p = subprocess.Popen([node, "node", at, "127.0.9.9", str(port), folder, *more], stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True)

    def __call__(self, line):
        self.p.stdin.write(line + "\n")
        self.p.stdin.flush()
        return self.p.stdout.readline().rstrip("\n")

    def board(self):
        digest, n = self("board").split()
        out = []
        for _ in range(int(n)):
            i, t, flags, kind, who, text, size, here = self.p.stdout.readline().rstrip("\n").split("\t")
            out.append({"id": i, "t": int(t), "flags": int(flags), "kind": int(kind), "who": who, "text": text.replace("\x1f", "\n"), "bytes": int(size), "here": here == "1"})
        return digest, out

    def close(self):
        self.p.stdin.close()
        self.p.wait(10)


def pi(at, port, folder, kind):
    c = chat.Chat(folder, kind=kind, ways=lambda: ["127.0.9.9"], port=port, at=at)
    threading.Thread(target=c.run, daemon=True).start()
    return c


def picture(side, colour):
    im = Image.effect_noise((side // 4, side * 3 // 16), 60).resize((side, side * 3 // 4)).convert("RGB")
    im.paste(colour, (20, 20, 120, 120))
    b = io.BytesIO()
    im.save(b, "JPEG", quality=80)
    return b.getvalue(), im.width, im.height


def main():
    port = 21000 + random.randrange(20000)
    tmp = tempfile.mkdtemp(prefix="chat-")
    relay = Relay(port, ["127.0.0.2", "127.0.0.3", "127.0.0.4"])
    p4 = Node("127.0.0.2", port, tmp + "/p4")
    a, b = pi("127.0.0.3", port, tmp + "/a", chat.PI), pi("127.0.0.4", port, tmp + "/b", chat.TABLET)

    def same():
        d = p4.board()[0]
        return d == "%016x" % a.board.digest() == "%016x" % b.board.digest()
    check(until(lambda: p4("here").startswith("2\tPi"), 30), "who is here: " + p4("here"))
    check(p4("here") == "2\tPi=\ttablet=", "they know that they have the same: " + p4("here"))

    # What one writes comes to all, with every sign there may be in it
    p4("name Kiri")
    p4("say At the ramp. K\u0101 pai \U0001f44d")
    check(until(lambda: [p["text"] for p in a._shown()] == ["At the ramp. K\u0101 pai \U0001f44d"] and len(b._shown()) == 1), "from the radio")
    m = a._shown()[0]
    check((m["who"], m["kind"], m["flags"], abs(m["t"] - time.time()) < 5) == ("Kiri", chat.P4, 0, True), m)
    a.post("Two lines,\nwith a tab\tin them", who="Pip")
    until(lambda: len(b._shown()) == 2)         # (one that is written after another stands under it)
    b.post("From the tablet", who="")
    check(until(lambda: len(p4.board()[1]) == 3), "to the radio")
    got = p4.board()[1]
    check([(p["who"], p["kind"], p["text"]) for p in got] == [("Kiri", 3, "At the ramp. K\u0101 pai \U0001f44d"), ("Pip", 1, "Two lines,\nwith a tab in them"), ("", 2, "From the tablet")], got)
    long_ = "\u0101" * 300
    a.post(long_)
    check(until(lambda: len(p4.board()[1]) == 4) and p4.board()[1][3]["text"] == "\u0101" * 240, "a text as long as may be")
    check(until(same), "all the same")

    # Photos, both ways, whole; and from whoever has them once the one that posted it has gone
    big = picture(1280, "red")
    a.post("Look", photo=big[0])
    check(until(lambda: p4.board()[1][-1]["here"]), "a photo to the radio")
    n = a._shown()[-1]
    with open("%s/p4/chat-%016x.jpg" % (tmp, n["id"]), "rb") as f, open(a.board.photo(n["id"]), "rb") as g:
        check(f.read() == g.read(), "every byte of it")
    data, w, h = picture(1000, "blue")
    assert len(data) < chat.PHOTO_MAX
    with open(tmp + "/mine.jpg", "wb") as f:
        f.write(data)
    p4("photo %d %d %s/mine.jpg From the radio" % (w, h, tmp))
    check(until(lambda: len(a._shown()) == 6 and all(c._say(c._shown()[-1])["photo"] == {"w": w, "h": h, "here": True} for c in (a, b))), "a photo from the radio")
    check(all(c.photo("%016x" % c._shown()[-1]["id"]) == data for c in (a, b)), "every byte of that")
    check(zlib.crc32(data) == a._shown()[-1]["photo"][3], "its check")

    # One that was off gets what it missed, and its photo from another than who posted it
    time.sleep(0.8)
    p4.close()
    b.post("While you were away")
    b.post("And a photo", photo=picture(640, "green")[0])
    until(lambda: all(c._say(c._shown()[-1])["photo"] for c in (a, b)) and a._say(a._shown()[-1])["photo"]["here"])
    b.close()
    time.sleep(0.3)
    p4 = Node("127.0.0.2", port, tmp + "/p4")
    check(len(p4.board()[1]) == 6, "what it had it has still")
    check(until(lambda: len(p4.board()[1]) == 8 and p4.board()[1][-1]["here"], 20), "what it missed, and the photo from another")

    # Taken down, at both ends; on a network that loses every third packet
    b = pi("127.0.0.4", port, tmp + "/b", chat.TABLET)
    relay.lose = 0.33
    mine = [p for p in p4.board()[1] if p["flags"] & 128]
    check(len(mine) == 2 and p4("down " + mine[1]["id"]) == "1" and p4("down " + mine[1]["id"]) == "0", mine)
    a.down("%016x" % a._shown()[1]["id"])
    for i in range(12):
        (a.post if i % 3 else lambda t: p4("say " + t))("Number %d" % i)
        time.sleep(0.05)
    check(until(lambda: len(p4.board()[1]) == 18 and len(a._shown()) == 18 and len(b._shown()) == 18 and same(), 60), (len(p4.board()[1]), len(a._shown()), len(b._shown())))
    check(not os.path.exists("%s/p4/chat-%s.jpg" % (tmp, mine[1]["id"])), "its photo went with it")
    relay.lose = 0.0

    # A hundred is all: what is over goes, everywhere the same
    for i in range(110):
        a.post("Line %d" % i)
        time.sleep(0.01)
    check(until(lambda: len(p4.board()[1]) == 100 and same(), 60), (len(p4.board()[1]), same()))
    check(p4.board()[1][-1]["text"] == "Line 109", p4.board()[1][-1])

    # One whose clock isn't set goes by theirs
    time.sleep(0.8)
    p4.close()
    p4 = Node("127.0.0.2", port, tmp + "/p4b", "noclock")
    check(until(lambda: len(p4.board()[1]) == 100, 30), "an empty one gets all of it")
    check(until(lambda: "=" in p4("here"), 30), "and hears from them that it has the same, and what the time is")
    p4("say What time is it")
    got = p4.board()[1][-1]
    check(got["text"] == "What time is it" and got["flags"] == 128 and abs(got["t"] - time.time()) < 130, got)
    check(until(lambda: a._shown()[-1]["text"] == "What time is it" and same()), "that too")

    # Off the network and on it again
    p4("off")
    check(until(lambda: p4("here") == "0"), "off the network nobody is here")
    a.post("Out of reach")
    time.sleep(1.5)
    check(p4.board()[1][-1]["text"] == "What time is it", "nothing comes")
    p4("on")
    check(until(lambda: p4.board()[1][-1]["text"] == "Out of reach", 40), "once it is back it does")
    p4.close()
    a.close()
    b.close()
    print("chat with Tropo Pi's: %d checks, %d failed" % (checks, fails))
    return 1 if fails else 0


if RAW is None:
    print("chat with Tropo Pi's: not run (it takes root, for a network of its own on this computer)")
    sys.exit(0)
sys.exit(main())
