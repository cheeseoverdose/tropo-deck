#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
# Copyright (c) 2026 The Tropo Deck Authors
#
# The T-Beam Supreme's and the T-Deck's Bluetooth (../main/cable_ble.c) against a pretend tablet: the radio's own code on its own
# Bluetooth stack (ESP-IDF's NimBLE), both built for this computer, with a pretend chip under each and a pretend air between them (Google's
# bumble). Heard, refused, paired with the code, asked, gone, back again, forgotten. And a pretend Kestrel, which the T-Deck reads over the same
# stack (../main/kestrel_nimble.c), with the tablet and without it.
#
#   host/ble/build.sh "$IDF_PATH"
#   pip install bumble==0.0.236
#   python3 host/test_ble.py host/build/cable-ble-sim host/build/cable-ble-sim-tdeck
import asyncio
import hashlib
import json
import os
import struct
import sys
import tempfile
import time

from bumble import hci
from bumble.controller import Controller
from bumble.core import AdvertisingData, ProtocolError
from bumble.device import AdvertisingType, Device, Peer
from bumble.gatt import Characteristic, CharacteristicValue, Service
from bumble.host import Host
from bumble.keys import JsonKeyStore
from bumble.link import LocalLink
from bumble.pairing import PairingConfig, PairingDelegate
from bumble.transport import open_transport
from bumble.transport.common import AsyncPipeSink

BASE = "-7CA6-4489-9EFD-34E225A795D0"
SERVICE, TO, FROM = "383D0001" + BASE, "383D0002" + BASE, "383D0003" + BASE
KES = "1263%04X-CC25-497D-9854-9B6C02C77054"
PING, VERSION, BOARD, PROGRAM, NAV = 1, 2, 0x70, 0x71, 0x29
checks = 0


def check(ok, *what):
    global checks
    checks += 1
    if not ok:
        raise SystemExit("FAILED: %s" % (what,))


def crc16(b, crc=0xFFFF):
    for x in b:
        crc ^= x << 8
        for _ in range(8):
            crc = (crc << 1 ^ 0x1021) & 0xFFFF if crc & 0x8000 else crc << 1 & 0xFFFF
    return crc


class Air(LocalLink):
    """bumble's pretend air, which takes every device for one with a random address: from the one that it is connected as"""

    def send_acl_data(self, sender_controller, destination_address, transport, data):
        there, me = self.find_le_controller(destination_address), sender_controller.le_connections.get(destination_address)
        if there is not None and me is not None:
            asyncio.get_running_loop().call_soon(lambda: there.on_link_acl_data(me.self_address, transport, data))


class Chip(Controller):
    """bumble's pretend chip, with what the radio's stack asks of one and this doesn't know"""

    def on_hci_le_remove_device_from_resolving_list_command(self, command):
        self.send_hci_packet(hci.HCI_Command_Complete_Event(num_hci_command_packets=1, command_opcode=command.op_code,
                                                            return_parameters=hci.HCI_StatusReturnParameters(status=0)))

    def on_hci_read_remote_version_information_command(self, command):
        self._send_hci_command_status(hci.HCI_COMMAND_STATUS_PENDING, command.op_code)
        self.send_hci_packet(hci.HCI_Read_Remote_Version_Information_Complete_Event(
            status=0, connection_handle=command.connection_handle, version=9, manufacturer_name=0, subversion=0))

    def on_hci_le_set_data_length_command(self, command):
        return hci.HCI_StatusAndConnectionHandleReturnParameters(status=0, connection_handle=command.connection_handle)


class Asks(PairingDelegate):
    """Android's side of it: it has a keyboard and a screen, and somebody types the code"""

    def __init__(self):
        super().__init__(PairingDelegate.DISPLAY_OUTPUT_AND_KEYBOARD_INPUT)
        self.code, self.asked = 0, 0

    async def get_number(self):
        self.asked += 1
        return self.code


class Tablet:
    def __init__(self, link, address, keys):
        self.asks = Asks()
        c = Controller("tablet " + address, link=link, public_address=address)
        self.d = Device(name="tablet", address=hci.Address(address, hci.Address.PUBLIC_DEVICE_ADDRESS), host=Host(c, AsyncPipeSink(c)))
        self.d.pairing_config_factory = lambda connection: PairingConfig(sc=True, mitm=True, bonding=True, delegate=self.asks)
        self.keys, self.c, self.buf, self.seq, self.gone = keys, None, b"", 0, asyncio.Event()

    async def start(self):
        await self.d.power_on()
        self.d.keystore = JsonKeyStore("t", self.keys)

    async def hear(self, s=4.0):
        """What says it is one of these radios: {address: how often}"""
        out = {}

        def heard(a):
            at = str(a.address).split("/")[0]
            if any(str(u).upper().startswith("383D0001") for u in a.data.get(AdvertisingData.COMPLETE_LIST_OF_128_BIT_SERVICE_CLASS_UUIDS) or []):
                out[at] = out.get(at, 0) + 1
        self.d.on("advertisement", heard)
        await self.d.start_scanning(filter_duplicates=False)
        await asyncio.sleep(s)
        await self.d.stop_scanning()
        self.d.remove_listener("advertisement", heard)
        return out

    async def connect(self, address, s=8):
        self.gone.clear()
        self.c = await self.d.connect(hci.Address(address, hci.Address.PUBLIC_DEVICE_ADDRESS), own_address_type=hci.OwnAddressType.PUBLIC, timeout=s)
        self.c.on("disconnection", lambda reason: self.gone.set())
        self.peer = Peer(self.c)
        self.mtu = await self.peer.request_mtu(517)
        await self.peer.discover_services()
        await self.peer.discover_characteristics()
        self.to = self.peer.get_characteristics_by_uuid(TO)[0]
        self.frm = self.peer.get_characteristics_by_uuid(FROM)[0]
        await self.peer.discover_descriptors(self.frm)

    async def listen(self):
        self.came, self.buf = asyncio.Event(), b""

        def got(v):
            self.buf += bytes(v)
            self.came.set()
        await self.peer.subscribe(self.frm, got)

    async def ask(self, cmd, payload=b"", s=3.0, piece=None):
        """A request and its answer, in the cable's frames"""
        self.seq = (self.seq + 1) & 0xFF
        body = bytes([cmd, self.seq]) + struct.pack("<H", len(payload)) + payload
        f = b"\xa5\x5a" + body + struct.pack("<H", crc16(body))
        self.buf = b""
        step = piece or min(self.mtu - 3, 495)
        for i in range(0, len(f), step):
            await self.peer.write_value(self.to, f[i:i + step], with_response=False)
        end = time.monotonic() + s
        while True:
            if len(self.buf) >= 8 and len(self.buf) >= 8 + struct.unpack_from("<H", self.buf, 4)[0]:
                n = struct.unpack_from("<H", self.buf, 4)[0]
                check(self.buf[:2] == b"\xa5\x5a" and self.buf[3] == self.seq and len(self.buf) == n + 8, "a frame", self.buf[:12], len(self.buf))
                check(crc16(self.buf[2:6 + n]) == struct.unpack_from("<H", self.buf, 6 + n)[0], "its CRC")
                check(self.buf[2] == cmd | 0x80 and self.buf[6] == 0, "the answer", self.buf[2], self.buf[6])
                return self.buf[7:6 + n]
            self.came.clear()
            try:
                await asyncio.wait_for(self.came.wait(), max(0.01, end - time.monotonic()))
            except asyncio.TimeoutError:
                raise SystemExit("FAILED: no answer to %#x (%d bytes of one)" % (cmd, len(self.buf)))

    async def board(self, which=0):
        out = b""
        while True:
            d = await self.ask(BOARD, struct.pack("<BBI", 0, which, len(out)))
            out += d[4:]
            if len(out) >= struct.unpack_from("<I", d)[0]:
                return json.loads(out)


class Radio:
    """cable-ble-sim, or -tdeck: a word a line"""

    def __init__(self, sim, link, port, files, address="7C:DF:A1:12:1A:2B"):
        self.sim, self.link, self.port, self.files, self.address = sim, link, port, files, address
        self.deck = "tdeck" in sim

    def again(self):
        """The same one, switched off and on"""
        return Radio(self.sim, self.link, self.port + 100, self.files, self.address)

    async def start(self, crashed=False, build=None):
        self.t = await open_transport("tcp-server:127.0.0.1:%d" % self.port)
        self.chip = Chip("t-beam", host_source=self.t.source, host_sink=self.t.sink, link=self.link, public_address=self.address)
        self.chip.le_features &= ~hci.LeFeatureMask.LE_EXTENDED_ADVERTISING     # (asked the older way, as the radio does, a chip tells what it hears the older way)
        self.p = await asyncio.create_subprocess_exec(
            self.sim, "--port", os.path.join(self.files, "tty"), "--dir", os.path.join(self.files, "sd"), "--call", "ZL0TST-7", "--air", "0", "--hci", str(self.port),
            "--chip", "0x7CDFA1121A2B", *(["--deck", "1"] if self.deck else []), stdin=asyncio.subprocess.PIPE, stdout=asyncio.subprocess.PIPE, env=dict(os.environ, NVS_FILES=self.files, **({"CRASHED": "1"} if crashed else {}), **({"SIM_BUILD": build} if build else {})))
        while not (await self.p.stdout.readline()).startswith(b"ready"):
            pass

    async def say(self, word="view"):
        self.p.stdin.write(word.encode() + b"\n")
        await self.p.stdin.drain()
        what = "kes " if word.startswith("kes") else "view "
        while True:
            line = (await asyncio.wait_for(self.p.stdout.readline(), 5)).decode()
            if not line:
                raise SystemExit("FAILED: the radio ended")
            if line.startswith(what):
                return dict(x.split("=", 1) for x in __import__("re").split(r" (?=\w+=)", line[len(what):].rstrip("\n")))

    async def ends(self):
        """Its last word, once it has ended by itself"""
        last = ""
        while line := (await self.p.stdout.readline()).decode():
            last = line.strip()
        return last

    async def until(self, s=5.0, word="view", **want):
        end = time.monotonic() + s
        while True:
            v = await self.say(word)
            if all(v[k] == str(x) for k, x in want.items()):
                return v
            if time.monotonic() > end:
                raise SystemExit("FAILED: never %s, but %s" % (want, v))
            await asyncio.sleep(0.1)

    async def stop(self):
        if self.p.returncode is None:
            self.p.kill()
        await self.p.wait()
        self.chip.le_legacy_advertiser.stop()       # (it goes on by itself)
        self.link.remove_controller(self.chip)
        await self.t.close()


async def refused(what, code=None):
    try:
        await asyncio.wait_for(what, 10)
    except (ProtocolError, asyncio.TimeoutError, asyncio.CancelledError) as e:
        return e
    except Exception as e:      # (bumble has several)
        return e
    raise SystemExit("FAILED: it wasn't refused: %s" % code)


class Kestrel:
    """A Kestrel DROP: its measurement service, a characteristic a field, read and never written (../main/kestrel_parse.c)"""

    def __init__(self, link, address="F1:E2:D3:C4:B5:A6"):
        self.asked, self.v = 0, {1: struct.pack("<Bh", 7, 1534), 2: struct.pack("<BH", 7, 6240), 7: struct.pack("<BH", 7, 9876), 10: b"\x07" + (4120).to_bytes(3, "little"), 4: b"\0\0\0"}
        c = Controller("kestrel", link=link, public_address=address)
        self.d = Device(name="D3 - 2418765", address=hci.Address(address, hci.Address.PUBLIC_DEVICE_ADDRESS), host=Host(c, AsyncPipeSink(c)))
        self.d.add_service(Service(KES % 0, [Characteristic(KES % f, Characteristic.Properties.READ, Characteristic.READABLE, CharacteristicValue(read=self.reads(f))) for f in self.v]))
        self.c = None
        self.d.on("connection", self.came)

    def reads(self, f):
        def read(connection):
            self.asked += f == 1
            return self.v[f]
        return read

    def came(self, c):
        self.c = c
        c.on("disconnection", lambda reason: setattr(self, "c", None))

    async def on(self):
        await self.d.power_on()
        self.d.advertising_data = bytes(AdvertisingData([(AdvertisingData.COMPLETE_LOCAL_NAME, self.d.name.encode())]))
        await self.d.start_advertising(advertising_type=AdvertisingType.UNDIRECTED_CONNECTABLE_SCANNABLE, own_address_type=hci.OwnAddressType.PUBLIC, auto_restart=True)

    async def off(self):
        await self.d.stop_advertising()
        if self.c:
            await self.c.disconnect()


async def kestrel(tb, tab, link):
    """The T-Deck's other use of the stack, beside a tablet that is paired and away"""
    k = Kestrel(link)
    await k.on()
    check((await tb.say("kes"))["on"] == "0")
    await tb.say("kes-on")
    v = await tb.until(15, "kes", known=1, state=5, temp=1534, rh=6240, press=9876, da=4120)
    check(v["name"] == "D3 - 2418765" and k.asked >= 1, v)
    # The tablet comes meanwhile, and the two go on side by side
    check(list(await tab.hear(2)) == [tb.address], "not heard with a Kestrel connected")
    await tab.connect(tb.address)
    await asyncio.wait_for(tab.c.encrypt(), 5)
    await tab.listen()
    await tb.until(there=1)
    asked, end = k.asked, time.monotonic() + 17
    k.v[1] = struct.pack("<Bh", 7, -250)
    while time.monotonic() < end:
        b = os.urandom(1000)
        check(await tab.ask(PING, b) == b, "ping beside a Kestrel")
    check(k.asked > asked, "the Kestrel wasn't read with a tablet connected")
    await tb.until(3, "kes", state=5, temp=-250)
    print("a Kestrel read, and a tablet beside it")
    # The Kestrel goes and comes back: the tablet has nothing of it
    await k.off()
    await tb.until(5, "kes", state=2)
    check(await tab.ask(PING, b"still here") == b"still here")
    await k.on()
    await tb.until(15, "kes", state=5)
    check(await tab.ask(PING, b"still here") == b"still here")
    # The tablet goes and comes back: nor has the Kestrel
    await tab.c.disconnect()
    await tb.until(there=0)
    check((await tb.say("kes"))["state"] == "5" and k.c)
    await tab.connect(tb.address)
    await asyncio.wait_for(tab.c.encrypt(), 5)
    await tab.listen()
    await tb.until(there=1)
    # Its Bluetooth for a tablet turned off: hung up on, and the Kestrel is read on; and the other way round
    await tb.say("off")
    await asyncio.wait_for(tab.gone.wait(), 5)
    check((await tb.say("kes"))["state"] == "5" and k.c and await tab.hear(2) == {})
    await tb.say("on")
    await tab.connect(tb.address)
    await asyncio.wait_for(tab.c.encrypt(), 5)
    await tab.listen()
    await tb.until(there=1)
    await tb.say("kes-off")
    await tb.until(5, "kes", state=0)
    await asyncio.sleep(0.5)
    check(k.c is None and await tab.ask(PING, b"without it") == b"without it")
    await tb.say("kes-on")
    await tb.until(15, "kes", state=5)
    await tab.c.disconnect()
    await tb.until(there=0)
    print("each comes and goes by itself")
    # Switched off and on with both: both are back
    if k.c:
        await k.c.disconnect()      # (this air tells nobody that a chip has gone)
    await tb.stop()
    tb = tb.again()
    await tb.start()
    await tb.until(15, "kes", state=5, temp=-250)
    await tab.connect(tb.address)
    await asyncio.wait_for(tab.c.encrypt(), 5)
    await tab.listen()
    check(await tab.ask(PING, b"both") == b"both")
    await tab.c.disconnect()
    await tb.until(there=0)
    # A Kestrel alone: the radio says nothing of itself
    await tb.say("off")
    if k.c:
        await k.c.disconnect()      # (this air tells nobody that a chip has gone)
    await tb.stop()
    tb = tb.again()
    await tb.start()
    await tb.until(15, "kes", state=5)
    check((await tb.say())["on"] == "0" and await tab.hear(2) == {}, "heard with only a Kestrel wanted")
    v = await tb.say("on")          # ... and with the stack up already, a tablet's Bluetooth turned on
    check(v["up"] == "1" and list(await tab.hear(2)) == [tb.address], v)
    await tab.connect(tb.address)
    await asyncio.wait_for(tab.c.encrypt(), 5)
    await tab.listen()
    check(await tab.ask(PING, b"after it") == b"after it" and (await tb.say("kes"))["state"] == "5")
    await tab.c.disconnect()
    await tb.until(there=0)
    await tb.say("kes-off")
    await k.off()
    print("both at once from the start, and either alone")
    return tb


async def main(sim):
    tmp = tempfile.mkdtemp(prefix="tropo-ble-")
    link = Air()
    tb = Radio(sim, link, 47800 + os.getpid() % 100, tmp)
    print("--- " + ("the T-Deck" if tb.deck else "the T-Beam Supreme"))
    await tb.start()
    tab = Tablet(link, "C0:11:73:00:00:01", os.path.join(tmp, "keys.json"))
    await tab.start()

    # A T-Deck's is off until somebody turns it on: a tablet hears nothing of it
    if tb.deck:
        v = await tb.say()
        check((v["on"], v["up"], v["there"], v["paired"]) == ("0", "0", "0", "0") and await tab.hear(1) == {}, v)
        await tb.say("on")

    # It says that it is here, by its name and its service
    v = await tb.until(up=1)
    check((v["name"], v["addr"], v["open"], v["code"], v["paired"]) == ("Tropo T-Deck 1A2B" if tb.deck else "Tropo T-Beam 1A2B", tb.address, "0", "", "0"), v)
    h = await tab.hear()
    check(list(h) == [tb.address] and h[tb.address] >= 10, h)
    # (what it adds for one that asks isn't carried over this air: it is read off its chip)
    more = AdvertisingData.from_bytes(bytes(tb.chip.le_legacy_advertiser.scan_response_data))
    check(more.get(AdvertisingData.COMPLETE_LOCAL_NAME) == v["name"], more)
    print("heard %d times in 4 s" % h[tb.address])

    # Nothing without pairing: neither a request nor the answers
    await tab.connect(tb.address)
    check(tab.mtu == 517, tab.mtu)
    e = await refused(tab.peer.write_value(tab.to, b"\xa5\x5a\x01\x01\x00\x00", with_response=True), "a write")
    e2 = await refused(tab.peer.subscribe(tab.frm, lambda v: None), "the answers")
    check(getattr(e, "error_code", None) == 5 and getattr(e2, "error_code", None) == 5, e, e2)
    check((await tb.say())["there"] == "0", "let in without pairing")
    # ... and none may pair while its page isn't open: hung up on
    await refused(tab.c.pair(), "pairing with the page closed")
    await asyncio.wait_for(tab.gone.wait(), 5)
    check((await tb.until(there=0))["paired"] == "0", "paired with the page closed")
    print("nothing without pairing, and no pairing with the page closed")

    # The page open: a wrong code is refused, and another one is asked for next
    v = await tb.say("open")
    code = v["code"]
    check(v["open"] == "1" and len(code) == 6 and code.isdigit(), v)
    tab.asks.code = (int(code) + 1) % 1000000
    await tab.connect(tb.address)
    await refused(tab.c.pair(), "a wrong code")
    v = await tb.say()
    check(v["code"] != code and v["there"] == "0" and v["paired"] == "0", v)
    if not tab.gone.is_set():
        await tab.c.disconnect()
    print("a wrong code is refused, and good for one try")

    # The right one
    await asyncio.sleep(0.3)
    tab.asks.code = int((await tb.say())["code"])
    await tab.connect(tb.address)
    await asyncio.wait_for(tab.c.pair(), 10)
    check(tab.c.is_encrypted)
    v = await tb.until(there=1, open=0, paired=1)
    await tab.listen()
    ver = (await tab.ask(VERSION)).decode()
    check(("board=T-DECK\n" if tb.deck else "board=T-BEAM-SUPREME") in ver and "LINK_MSG" in ver, ver)
    t0 = time.monotonic()
    for i in range(40):
        b = os.urandom(1000)
        check(await tab.ask(PING, b) == b, "ping", i)
    print("paired; 40 KB there and 40 KB back in %.1f s" % (time.monotonic() - t0))
    check(await tab.ask(PING, b"in pieces" * 30, piece=20) == b"in pieces" * 30)
    s = await tab.board()
    check(s["bt"]["there"] and s["bt"]["paired"] == 1 and "code" not in s["bt"], s["bt"])
    check([r["value"] for g in s["own"] for r in g["rows"] if r["id"] == "bt_on"] == [True], s["own"])
    check((await tab.ask(BOARD, b"\x02\x01")) == b"")        # (HOST: about the cable's power, so nothing here)
    check(len(await tab.ask(NAV, b"\x00")) > 60)

    # One at a time: it isn't heard while a tablet is on it
    two = Tablet(link, "C0:11:73:00:00:02", os.path.join(tmp, "keys2.json"))
    await two.start()
    check(await two.hear(2) == {}, "heard while connected")

    # Gone and back: no code any more
    await tab.c.disconnect()
    await tb.until(there=0)
    asked = tab.asks.asked
    await tab.connect(tb.address)
    await asyncio.wait_for(tab.c.encrypt(), 5)
    await tab.listen()
    await tb.until(there=1)
    check(await tab.ask(PING, b"again") == b"again" and tab.asks.asked == asked)
    print("gone and back, with no code asked for")
    await tab.c.disconnect()
    await tb.until(there=0)

    # The same after the radio was off
    await tb.stop()
    tb = tb.again()
    await tb.start()
    await tb.until(up=1, paired=1)
    await tab.connect(tb.address)
    await asyncio.wait_for(tab.c.encrypt(), 5)
    await tab.listen()
    check(await tab.ask(PING, b"new start") == b"new start" and tab.asks.asked == asked)
    print("and after the radio has started again")

    # A tablet that forgot it pairs again, with a new code, while the page is open only
    await tab.c.disconnect()
    await tb.until(there=0)
    await tab.d.keystore.delete_all()
    await tab.connect(tb.address)
    await refused(tab.c.pair(), "pairing again with the page closed")
    if not tab.gone.is_set():
        await tab.c.disconnect()
    await tb.until(there=0)
    tab.asks.code = int((await tb.say("open"))["code"])
    await tab.connect(tb.address)
    await asyncio.wait_for(tab.c.pair(), 10)
    await tab.listen()
    check(await tab.ask(PING, b"paired again") == b"paired again")
    await tb.until(there=1, paired=1)
    print("a tablet that forgot it pairs again")

    # New firmware by Bluetooth (main/renew.h): the tablet goes away in the middle and goes on from there; the radio starts again with it, and the tablet finds it with no code
    asked, prog = tab.asks.asked, bytearray(os.urandom(150000))
    prog[0x30:0x50] = b"the next one".ljust(32, b"\0")
    how = lambda b: dict(zip(("room", "layout", "size", "got"), struct.unpack_from("<4I", b)))                                   # noqa: E731
    check("PROGRAM" in (await tab.ask(VERSION)).decode().split("features=")[1].split("\n")[0].split(","), "no room for new firmware")
    s = how(await tab.ask(PROGRAM, b"\0"))
    begin = b"\1" + hashlib.sha256(prog).digest()[:8] + struct.pack("<II", len(prog), s["layout"]) + (b"T-DECK" if tb.deck else b"T-BEAM-SUPREME")
    s, t0, left = how(await tab.ask(PROGRAM, begin)), time.monotonic(), False
    check((s["size"], s["got"]) == (len(prog), 0), s)
    while s["got"] < len(prog):
        s = how(await tab.ask(PROGRAM, b"\2" + struct.pack("<I", s["got"]) + prog[s["got"]:s["got"] + 976]))
        if s["got"] > 70000 and not left:
            left, at = True, s["got"]
            await tab.c.disconnect()
            await tb.until(there=0)
            await tab.connect(tb.address)
            await asyncio.wait_for(tab.c.encrypt(), 5)
            await tab.listen()
            s = how(await tab.ask(PROGRAM, begin))
            check(s["got"] == at, "it doesn't go on from where it was", s, at)
    took = time.monotonic() - t0
    await tab.ask(PROGRAM, b"\3")
    await tab.c.disconnect()            # (before it goes: over this air a tablet isn't told that it has)
    check(await asyncio.wait_for(tb.ends(), 10) == "restarting as the next one, 150000 bytes", "it didn't restart")
    with open(os.path.join(tmp, "sd", "program.bin"), "rb") as f:
        check(f.read() == bytes(prog), "what came isn't what was sent")
    await tb.stop()
    tb = tb.again()
    await tb.start(build="the next one")
    await tb.until(up=1, paired=1)
    await tab.connect(tb.address)
    await asyncio.wait_for(tab.c.encrypt(), 5)
    await tab.listen()
    check("git=the next one\n" in (await tab.ask(VERSION)).decode() and tab.asks.asked == asked, "another firmware, or a code asked for")
    print("new firmware by Bluetooth, 150 KB in %.1f s, and the same tablet on it again with no code" % took)

    if tb.deck:
        await tab.c.disconnect()
        await tb.until(there=0)
        tb = await kestrel(tb, tab, link)
        await tab.connect(tb.address)
        await asyncio.wait_for(tab.c.encrypt(), 5)
        await tab.listen()
        await tb.until(there=1)

    # Forgotten: hung up on, and its keys are worth nothing
    await tb.say("forget")
    await asyncio.wait_for(tab.gone.wait(), 5)
    await tb.until(there=0, paired=0)
    await tab.connect(tb.address)
    await refused(tab.c.encrypt(), "keys of one that was forgotten")
    if not tab.gone.is_set():
        await tab.c.disconnect()
    await tb.until(there=0)

    # Off: nothing to be heard, and it stays so
    v = await tb.say("off")
    check(v["on"] == "0")
    await asyncio.sleep(0.6)        # (whatever it was just about to say comes out yet: its task puts that right within a quarter of a second)
    h = await tab.hear(2)
    check(h == {}, "heard while off", h, tb.chip.le_legacy_advertiser.enabled, await tb.say())
    v = await tb.say("open")
    check(v["open"] == "0" and v["code"] == "", v)
    v = await tb.say("on")
    check(list(await tab.hear(2)) == [tb.address], "not heard once it is on again")
    print("forgotten, off, and on again")

    # The radio crashes with it on: once is once; twice in a row, and it comes up without it, until somebody turns it on or the power has been off
    async def again(crashed, up):
        nonlocal tb
        await asyncio.sleep(0.1)
        await tb.stop()
        tb = tb.again()
        await tb.start(crashed)
        await asyncio.sleep(1)
        v = await tb.say()
        check((v["on"], v["up"], v["crashed"]) == ("1", "1" if up else "0", "0" if up else "1"), v)
    await again(True, True)
    await again(True, False)
    check(await tab.hear(1) == {}, "heard though it was left off")
    v = await tb.say("open")
    check(v["open"] == "0" and v["code"] == "", v)
    await again(True, False)
    await tb.say("on")
    await tb.until(up=1, crashed=0)
    check(list(await tab.hear(1)) == [tb.address], "not heard once it is tried again")
    await again(True, False)
    await again(False, True)
    await again(True, True)
    print("left off after two crashes in a row")
    await tb.stop()


if __name__ == "__main__":
    for sim_ in sys.argv[1:]:
        asyncio.run(main(os.path.abspath(sim_)))
    print("Bluetooth: %d checks, 0 failed" % checks)
