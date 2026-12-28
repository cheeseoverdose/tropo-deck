# SPDX-License-Identifier: MIT
# Copyright (c) 2026 The Tropo Deck Authors
"""Starts a T-Beam Supreme's firmware in Espressif's emulator (qemu-system-xtensa), twice on one flash: that it comes to run, and goes
on running for a while, with nothing in its log that a crash writes. Where it doesn't, it says where in the code each of the two
processors is. The emulator has no radio, no Wi-Fi, no screen and no GPS: the firmware finds them missing.

    python3 host/emulator.py <build folder> [seconds]

The folder is one of idf.py's, built with CONFIG_ESPTOOLPY_FLASHMODE_DIO=y (the emulator's flash can't be read on four wires) and
merge-bin. .github/workflows/build.yml does all of that."""
import os
import re
import socket
import subprocess
import sys
import tempfile
import time

FLASH = 8 << 20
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


def run(flash, elf, seconds, d, n):
    log, monitor = os.path.join(d, "log%d" % n), os.path.join(d, "monitor%d" % n)
    q = subprocess.Popen(["qemu-system-xtensa", "-M", "esp32s3", "-m", "8M", "-display", "none", "-serial", "file:" + log, "-monitor",
                          "unix:%s,server,nowait" % monitor, "-drive", "file=%s,if=mtd,format=raw" % flash,
                          "-global", "driver=timer.esp32s3.timg,property=wdt_disable,value=true"])
    t0, up = time.time(), None
    try:
        while time.time() - t0 < 4 * seconds and q.poll() is None:
            time.sleep(0.5)
            text = open(log, "rb").read() if os.path.exists(log) else b""
            if CRASH.search(text):
                break
            if up is None and RUNS.search(text):
                up = time.time()
            if up is not None and time.time() - up > seconds:
                break
        text = open(log, "rb").read()
        ok = up is not None and not CRASH.search(text) and q.poll() is None
        print("--- start %d: %s" % (n, "it runs, %d s after the power came on" % (up - t0) if ok else "IT DOESN'T RUN"))
        print("\n".join(line[:200] for line in text.decode("utf-8", "replace").replace("\r", "").splitlines()[-80:]))
        if not ok and q.poll() is None:
            where(monitor, elf)
        return ok
    finally:
        q.kill()
        q.wait()


def main():
    folder, seconds = sys.argv[1], int(sys.argv[2]) if len(sys.argv) > 2 else 20
    with tempfile.TemporaryDirectory() as d:
        flash = os.path.join(d, "flash.bin")
        image = open(os.path.join(folder, "merged-binary.bin"), "rb").read()
        with open(flash, "wb") as f:
            f.write(image + b"\xff" * (FLASH - len(image)))
        good = [run(flash, os.path.join(folder, "tropo_deck.elf"), seconds, d, n) for n in (1, 2)]
    sys.exit(0 if all(good) else 1)


main()
