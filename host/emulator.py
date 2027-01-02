# SPDX-License-Identifier: MIT
# Copyright (c) 2026 The Tropo Deck Authors
"""Starts a board's firmware in Espressif's emulator (qemu-system-xtensa), twice on one flash: that it comes to run, that it answers a
computer on its cable (docs/cable.md), keeps what that one sets over the second start, and goes on running for a while, with nothing in
its log that a crash writes. Then new firmware comes by that cable, as it does by Bluetooth (main/renew.h): it is what starts next, with all
that the one before kept; firmware that crashes is started once, and then the one before it again. Where it doesn't, it says where in the code each of the two processors is. The emulator has no radio, no
Wi-Fi, no screen, no card and no GPS: the firmware finds them missing. It has no USB socket either: the cable is on its second serial
port (main/cable_usb.c).

    python3 host/emulator.py <build folder> [seconds]

The folder is one of idf.py's, built with emulator.defaults on top of the T-Beam Supreme's own or of the relay's, or with
emulator.tdeck.defaults on top of the T-Deck's, and merge-bin. .github/workflows/build.yml does all of that."""
import binascii
import hashlib
import json
import os
import re
import shutil
import signal
import socket
import struct
import subprocess
import sys
import tempfile
import time
import zlib

RUNS = re.compile(rb"running: (\d+) KB free")
CRASH = re.compile(rb"Guru Meditation|abort\(\) was called|assert failed|[Ss]tack (smashing|overflow)|rst:0x(?!1 )")


def where(monitor, elf):
    """What each processor is at, by the emulator's own word"""
    s = socket.socket(socket.AF_UNIX)
    s.settimeout(3)
    s.connect(monitor)
    s.sendall(b"info registers -a\n")
    got = b""
    try:
        while got.count(b"(qemu)") < 2:
            got += s.recv(65536)
    except socket.timeout:
        pass
    s.close()
    for cpu in re.split(rb"CPU#", got)[1:]:
        at = [m.decode() for m in re.findall(rb"\bPC=([0-9a-fA-F]{8})", cpu)[:1] + re.findall(rb"\bA00=([0-9a-fA-F]{8})", cpu)[:1]]
        at = ["0x%08x" % (int(a, 16) if i == 0 else int(a, 16) & 0x3FFFFFFF | 0x40000000) for i, a in enumerate(at)]
        print("processor", cpu[:1].decode(), "is at", " and came from ".join(at))
        print(subprocess.run(["xtensa-esp32s3-elf-addr2line", "-pfiaC", "-e", elf] + at, capture_output=True, text=True).stdout)


class Cable:
    """A computer on its cable: docs/cable.md's frames, one question at a time"""

    def __init__(self, path):
        self.s, self.seq = socket.socket(socket.AF_UNIX), 0
        self.s.settimeout(0.5)
        self.s.connect(path)

    def ask(self, cmd, payload=b""):
        """The answer after its status, which has to be 0"""
        for _ in range(5):              # (as the tablet does: once more where nothing comes)
            self.seq = self.seq % 255 + 1
            body = struct.pack("<BBH", cmd, self.seq, len(payload)) + payload
            self.s.sendall(b"\xa5\x5a" + body + struct.pack("<H", binascii.crc_hqx(body, 0xFFFF)))
            got, until = b"", time.time() + 3
            while time.time() < until:
                try:
                    got += self.s.recv(4096)
                except socket.timeout:
                    pass
                at = got.find(b"\xa5\x5a" + bytes([cmd | 0x80, self.seq]))
                if at < 0 or len(got) < at + 6:
                    continue
                n = struct.unpack_from("<H", got, at + 4)[0]
                if len(got) < at + 8 + n:
                    continue
                body = got[at + 2:at + 6 + n]
                assert struct.unpack_from("<H", got, at + 6 + n)[0] == binascii.crc_hqx(body, 0xFFFF), "a bad sum on the cable"
                assert n and body[4] == 0, "refused: %r" % body[4:]
                return body[5:]
        raise AssertionError("nothing came back on the cable")

    def settings(self):
        out = b""
        while True:
            d = self.ask(0x70, struct.pack("<BBI", 0, 0, len(out)))
            out += d[4:]
            if len(out) >= struct.unpack_from("<I", d, 0)[0] or len(d) <= 4:
                return json.loads(out.decode())

    def put(self, **new):
        r = json.loads(self.ask(0x70, b"\x01" + json.dumps(new).encode()).decode())
        assert r == {"refused": []}, r


def talk(path, n):
    """What a tablet does first: which radio it is, its settings, some of them changed. The second start still has them"""
    c = Cable(path)

    def who():
        return dict(line.split("=", 1) for line in c.ask(0x02).decode().splitlines() if "=" in line)

    v, s = who(), c.settings()
    print("on its cable: %s, %s, firmware %s" % (v["board"], v["radio"], v["git"]))
    relay = v["board"] == "T3-S3"
    assert (v["board"], s["board"]) in (("T-DECK", "LilyGO T-Deck"), ("T-BEAM-SUPREME", "LilyGO T-Beam Supreme"), ("T3-S3", "LilyGO T3-S3")), (v, s["board"])
    if n == 1:
        assert s["call"] == ("RELAY1" if relay else ""), s      # (a relay has a name as it comes)
        c.put(call="ZL0TST", ssid=7, power_dbm=14)
        if v["board"] == "T-DECK":      # (which of LilyGO's two it is, the program can't see: it is told, once)
            assert v["radio"] == "SX1262, 433 MHz", v
            c.put(deck=1)
        if relay:
            c.put(place="37.78701 S, 175.27930 E", ap_pw="a longer one")
        v, s = who(), c.settings()
    assert (s["call"], s["ssid"], s["power_dbm"]) == ("ZL0TST", 7, 14), s
    assert (v["radio"], float(s["freq_mhz"])) == ("SX1262, 865 MHz", 865.0), (v, s)
    if relay:
        own = {r["id"]: r["value"] for g in s["own"] for r in g["rows"]}
        assert (own["passes"], own["place"], own["ap_on"], own["ap_pw"]) == (True, "-37.78701, 175.27930", True, "a longer one"), own
    for _ in range(20):                 # all of it, again and again: nothing is left behind of any (its log says what is free)
        assert c.settings() == s
    c.s.close()


def called(image, name):
    """The program out of an image of the whole flash, as another build of it that calls itself so: its sum and its SHA-256 are made anew"""
    app, at = bytearray(image[0x10000:]), 24
    for _ in range(app[1]):
        at += 8 + struct.unpack_from("<I", app, at + 4)[0]
    end = at // 16 * 16 + 16
    assert app[0] == 0xE9 and app[23] == 1 and hashlib.sha256(app[:end]).digest() == bytes(app[end:end + 32]), "no program where one should be"
    new = name.encode().ljust(32, b"\0")
    for a, b in zip(app[0x30:0x50], new):
        app[end - 1] ^= a ^ b
    app[0x30:0x50] = new
    return bytes(app[:end]) + hashlib.sha256(app[:end]).digest()


def renew(path, image, name):
    """Another build of it sent down the cable"""
    c, new = Cable(path), called(image, name)
    v = dict(line.split("=", 1) for line in c.ask(0x02).decode().splitlines() if "=" in line)
    assert "PROGRAM" in v["features"].split(","), v
    how = lambda b: dict(zip(("room", "layout", "size", "got"), struct.unpack_from("<4I", b)), trial=b[24])                       # noqa: E731
    s = how(c.ask(0x71, b"\0"))
    assert s["layout"] == zlib.crc32(image[0x8000:0x9000]) and s["room"] >= len(new), (s, len(new))
    t0, s = time.time(), how(c.ask(0x71, b"\1" + hashlib.sha256(new).digest()[:8] + struct.pack("<II", len(new), s["layout"]) + v["board"].encode()))
    while s["got"] < len(new):
        s = how(c.ask(0x71, b"\2" + struct.pack("<I", s["got"]) + new[s["got"]:s["got"] + 976]))
    c.ask(0x71, b"\3")
    print("new firmware by its cable: %d KB in %d s, \"%s\"" % (len(new) // 1024, time.time() - t0, name))
    c.s.close()


def runs_as(path, name):
    c = Cable(path)
    v, s = dict(line.split("=", 1) for line in c.ask(0x02).decode().splitlines() if "=" in line), c.settings()
    assert v["git"] == name, v
    assert (s["call"], s["ssid"], s["power_dbm"]) == ("ZL0TST", 7, 14), s
    time.sleep(6)                       # (long enough that it is found good: a computer talks to it)
    assert c.ask(0x71, b"\0")[24] == 0, "it is on trial still"
    c.s.close()


def run(flash, elf, octal, ram, seconds, d, n, does=(), crashes=False, again=20, twice=None):
    """One start of it. does: what is done on its cable once it runs. crashes: it has to. twice: a start that goes wrong is made once more, and only
    one that goes wrong then too counts. So it is for the T-Deck's, with its octal memory: there the emulator falls over in most of our runs (the others'
    never have). Each of the chip's processors is a thread of it, and an entry of the one's table of where its memory lies is wiped while that one reads by
    it (seen with gdb, in the emulator's cputlb.c). Most times that ends the emulator, and now and then the chip in it crashes, on code that is right"""
    twice = octal == "true" if twice is None else twice
    log, monitor, cable = (os.path.join(d, "%s%d-%d%s" % (what, n, again, "" if twice else "b")) for what in ("log", "monitor", "cable"))
    shutil.copyfile(flash, flash + ".before")
    q = subprocess.Popen(["qemu-system-xtensa", "-M", "esp32s3", "-m", ram, "-display", "none", "-serial", "file:" + log,
                          "-serial", "unix:%s,server=on,wait=off" % cable, "-monitor", "unix:%s,server,nowait" % monitor,
                          "-drive", "file=%s,if=mtd,format=raw" % flash, "-global", "driver=ssi_psram,property=is_octal,value=" + octal,
                          "-global", "driver=timer.esp32s3.timg,property=wdt_disable,value=true"],
                         # (with octal memory beside the chip the emulator reads a byte before that, and falls over where the computer has nothing there.
                         # With each larger piece of its own memory laid out by itself there is something)
                         env=dict(os.environ, MALLOC_MMAP_THRESHOLD_="4096", MALLOC_MMAP_MAX_="1000000"))
    t0, up, wrong = time.time(), None, None
    try:
        while time.time() - t0 < 4 * seconds + 60 and q.poll() is None:
            time.sleep(0.5)
            text = open(log, "rb").read() if os.path.exists(log) else b""
            if CRASH.search(text):
                break
            if up is None and RUNS.search(text):
                up = time.time()
                try:
                    for what in does:
                        what(cable)
                except (AssertionError, OSError, KeyError, ValueError) as ex:
                    wrong = "%s: %s" % (type(ex).__name__, ex)
                    break
            if up is not None and time.time() - up > seconds:
                break
        try:
            q.wait(1 if wrong else 0)
        except subprocess.TimeoutExpired:
            pass
        if q.returncode in (-signal.SIGSEGV, -signal.SIGABRT) and again:
            print("(the emulator itself fell over. Once more, with the flash as it was)")
            os.replace(flash + ".before", flash)
            return run(flash, elf, octal, ram, seconds, d, n, does, crashes, again - 1, twice)
        text = open(log, "rb").read()
        if crashes:
            ok = bool(CRASH.search(text))
            print("--- start %d: %s" % (n, "it crashes, as it was made to" if ok else "IT DOESN'T CRASH"))
            return ok
        ok = up is not None and wrong is None and not CRASH.search(text) and q.poll() is None
        print("--- start %d: %s" % (n, "it runs, %d s after the power came on, and answers" % (up - t0) if ok else "IT DOESN'T RUN" if up is None
                                   else "IT DOESN'T GO ON"), wrong or "")
        lines = text.decode("utf-8", "replace").replace("\r", "").splitlines()
        print("\n".join(line[:200] for line in (lines[-80:] if ok else lines)))        # (all of it where it went wrong: the reason can be far up)
        if not ok and q.poll() is None:
            where(monitor, elf)
        if not ok and twice:
            print("(once more, with the flash as it was: it can be the emulator's own fault)")
            q.kill()
            q.wait()
            os.replace(flash + ".before", flash)
            return run(flash, elf, octal, ram, seconds, d, n, does, crashes, again, False)
        return ok
    finally:
        q.kill()
        q.wait()


def main():
    folder, seconds = sys.argv[1], int(sys.argv[2]) if len(sys.argv) > 2 else 20
    with open(os.path.join(folder, "config", "sdkconfig.json")) as f:
        built = json.load(f)            # (the two boards' flash and their memory beside the chip aren't the same)
    size, octal = int(built["ESPTOOLPY_FLASHSIZE"].replace("MB", "")) << 20, "true" if built.get("SPIRAM_MODE_OCT") else "false"
    ram = "2M" if built.get("KD_BOARD_RELAY") else "8M"
    with tempfile.TemporaryDirectory() as d:
        flash = os.path.join(d, "flash.bin")
        with open(os.path.join(folder, "merged-binary.bin"), "rb") as f:
            image = f.read()
        with open(flash, "wb") as f:
            f.write(image + b"\xff" * (size - len(image)))
        start = lambda n, s, *does, **kw: run(flash, os.path.join(folder, "tropo_deck.elf"), octal, ram, s, d, n, does, **kw)           # noqa: E731
        # (the first firmware that comes to it doesn't run: the one from the cable is there again. Then one after another, into either half of its flash)
        first = image[0x10030:0x10050].split(b"\0")[0].decode()
        good = [start(1, seconds, lambda c: talk(c, 1)),
                start(2, seconds, lambda c: talk(c, 2))] if built.get("KD_BOARD_RELAY") else [     # (that has room for one alone)
                start(1, seconds, lambda c: talk(c, 1)),
                start(2, seconds, lambda c: talk(c, 2), lambda c: renew(c, image, "it crashes")),
                start(3, 0, crashes=True),
                start(4, 3, lambda c: runs_as(c, first), lambda c: renew(c, image, "the second")),
                start(5, 3, lambda c: runs_as(c, "the second"), lambda c: renew(c, image, "the third")),
                start(6, 3, lambda c: runs_as(c, "the third"))]
    sys.exit(0 if all(good) else 1)


main()
