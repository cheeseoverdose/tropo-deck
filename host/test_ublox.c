// SPDX-License-Identifier: MIT
// Copyright (c) 2026 The Tropo Deck Authors
// The T-Beam Supreme's talk with its u-blox (main/tbeam/ublox.c): the messages it makes against ones worked out by hand
// from u-blox's description, and what it makes of a receiver's bytes, whole, broken, and in among NMEA
#include "../main/tbeam/ublox.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int checks, failed;
#define CHECK(c) do { checks++; if (!(c)) { failed++; printf("ublox: line %d: %s\n", __LINE__, #c); } } while (0)

static int feed(ubx_rx_t *r, const uint8_t *p, size_t n)
{
	int whole = 0;
	for (size_t i = 0; i < n; i++)
		whole += ubx_feed(r, p[i]);
	return whole;
}

int main(void)
{
	uint8_t b[256];
	// The poll for the version, as u-blox's own u-center sends it
	static const uint8_t poll[] = { 0xB5, 0x62, 0x0A, 0x04, 0x00, 0x00, 0x0E, 0x34 };
	CHECK(ubx_frame(b, sizeof(b), UBX_MON, UBX_MON_VER, NULL, 0) == sizeof(poll) && memcmp(b, poll, sizeof(poll)) == 0);
	CHECK(ubx_frame(b, 7, UBX_MON, UBX_MON_VER, NULL, 0) == 0);

	// Settings: a value is as long as its key says
	size_t n = ubx_valset(b, sizeof(b), (ubx_kv_t[]){ { UBX_KEY_BAUD, 38400 } }, 1);
	static const uint8_t baud[] = { 0xB5, 0x62, 0x06, 0x8A, 0x0C, 0x00, 0x00, 0x03, 0x00, 0x00, 0x01, 0x00, 0x52, 0x40, 0x00, 0x96, 0x00, 0x00 };
	CHECK(n == sizeof(baud) + 2u && memcmp(b, baud, sizeof(baud)) == 0);
	n = ubx_valset(b, sizeof(b), ubx_southpan, ubx_southpan_n);
	CHECK(n == 8u + 4u + 4u * 5u + 12u);	// four of one byte, and the mask of eight
	CHECK(b[6 + 4 + 20] == 0x06 && b[6 + 4 + 23] == 0x50 && b[6 + 4 + 24] == 4 && b[6 + 4 + 31] == 0);	// PRN 122 alone
	n = ubx_valset(b, sizeof(b), ubx_say, ubx_say_n);
	CHECK(n == 8u + 4u + 6u * 5u + 6u);
	CHECK(ubx_valset(b, sizeof(b), ubx_orbits, ubx_orbits_n) == 8u + 4u + 5u);
	CHECK(ubx_valset(b, sizeof(b), ubx_sure, ubx_sure_n) == 8u + 4u + 5u && b[10] == 0x07 && b[11] == 0x00 && b[12] == 0x91 && b[13] == 0x20 && b[14] == 1);
	CHECK(ubx_valset(b, 20, ubx_say, ubx_say_n) == 0);
	CHECK(ubx_valset(b, sizeof(b), (ubx_kv_t[]){ { 0x00360006u, 1 } }, 1) == 0);	// a key with no such size

	// Its answers are read back by the reader, with NMEA around them and other bytes that look like a start
	static const char nmea[] = "$GNRMC,,V,,,,,,,,,,N*4D\r\n\xB5\xB5";
	uint8_t s[600];
	size_t at = 0;
	memcpy(s, nmea, sizeof(nmea) - 1);
	at += sizeof(nmea) - 1;
	uint8_t ver[40 + 5 * 30];
	memset(ver, 0, sizeof(ver));
	memcpy(ver, "EXT CORE 1.00 (3fda8e)", 22);
	memcpy(ver + 30, "000A0000", 8);
	memcpy(ver + 40, "ROM BASE 0x118B2060", 19);
	memcpy(ver + 70, "FWVER=SPG 5.10", 14);
	memcpy(ver + 100, "PROTVER=34.10", 13);
	memcpy(ver + 130, "GPS;GLO;GAL;BDS", 15);
	memcpy(ver + 160, "SBAS;QZSS", 9);
	n = ubx_frame(s + at, sizeof(s) - at, UBX_MON, UBX_MON_VER, ver, sizeof(ver));
	CHECK(n == sizeof(ver) + 8u);
	at += n;
	memcpy(s + at, nmea, 25);
	at += 25;
	static const uint8_t ack[2] = { UBX_CFG, UBX_CFG_VALSET };
	at += ubx_frame(s + at, sizeof(s) - at, UBX_ACK, UBX_ACK_ACK, ack, 2);
	ubx_rx_t r;
	memset(&r, 0, sizeof(r));
	char name[40] = "";
	int got = 0;
	for (size_t i = 0; i < at; i++)
		if (ubx_feed(&r, s[i])) {
			if (++got == 1)
				CHECK(ubx_version(&r, name, sizeof(name)) && strcmp(name, "u-blox M10 SPG 5.10") == 0);
			else
				CHECK(r.cls == UBX_ACK && r.id == UBX_ACK_ACK && r.len == 2 && r.buf[0] == UBX_CFG && !ubx_version(&r, name, sizeof(name)));
		}
	CHECK(got == 2);
	// A byte wrong anywhere: not a message
	n = ubx_frame(s, sizeof(s), UBX_MON, UBX_MON_VER, ver, sizeof(ver));
	for (size_t i = 0; i < n; i++) {
		memset(&r, 0, sizeof(r));
		s[i] ^= 0x10;
		int w = feed(&r, s, n);
		s[i] ^= 0x10;
		// (the length's low byte can make it wait for more, never take it)
		CHECK(w == 0);
	}
	// A version from a make it has no name for, and one with nothing readable in it
	memcpy(ver + 30, "00190000", 8);
	memset(ver + 70, 0xFF, 30);
	memset(&r, 0, sizeof(r));
	// Its fix, and how sure it is of it: 3.4 m, 0.12 m/s north and 0.5 west, 0.3 m/s sure
	uint8_t fix[92];
	memset(fix, 0, sizeof(fix));
	fix[20] = 3;
	fix[21] = 0x01;
	fix[40] = 0x48, fix[41] = 0x0D;				// 3400 mm
	fix[48] = 120;
	fix[52] = 0x0C, fix[53] = 0xFE, fix[54] = fix[55] = 0xFF;	// -500 mm/s
	fix[68] = 0x2C, fix[69] = 0x01;
	ubx_pvt_t pv;
	n = ubx_frame(s, sizeof(s), UBX_NAV, UBX_NAV_PVT, fix, sizeof(fix));
	CHECK(feed(&r, s, n) == 1 && ubx_pvt(&r, &pv) && pv.acc_mm == 3400 && pv.vn == 120 && pv.ve == -500 && pv.v_acc == 300);
	CHECK(!ubx_version(&r, name, sizeof(name)));
	fix[21] = 0;						// one that it doesn't stand by,
	n = ubx_frame(s, sizeof(s), UBX_NAV, UBX_NAV_PVT, fix, sizeof(fix));
	CHECK(feed(&r, s, n) == 1 && !ubx_pvt(&r, &pv));
	fix[21] = 1;
	fix[20] = 5;						// ... the time alone,
	n = ubx_frame(s, sizeof(s), UBX_NAV, UBX_NAV_PVT, fix, sizeof(fix));
	CHECK(feed(&r, s, n) == 1 && !ubx_pvt(&r, &pv));
	fix[20] = 3;						// ... one of an older kind, and another message
	n = ubx_frame(s, sizeof(s), UBX_NAV, UBX_NAV_PVT, fix, 84);
	CHECK(feed(&r, s, n) == 1 && !ubx_pvt(&r, &pv));
	n = ubx_frame(s, sizeof(s), UBX_MON, UBX_NAV_PVT, fix, sizeof(fix));
	CHECK(feed(&r, s, n) == 1 && !ubx_pvt(&r, &pv));

	n = ubx_frame(s, sizeof(s), UBX_MON, UBX_MON_VER, ver, sizeof(ver));
	CHECK(feed(&r, s, n) == 1 && ubx_version(&r, name, sizeof(name)) && strcmp(name, "u-blox") == 0);
	// Noise by the megabyte: nothing read past its end
	memset(&r, 0, sizeof(r));
	srand(5);
	for (int i = 0; i < 3000000; i++) {
		uint8_t c = (uint8_t)(rand() >> 7);
		if (rand() % 50 == 0)
			c = 0xB5;
		else if (r.state == 1)
			c = 0x62;
		if (ubx_feed(&r, c))
			ubx_version(&r, name, sizeof(name));
	}
	printf("ublox: %d checks, %d failed\n", checks, failed);
	return failed != 0;
}
